#!/usr/bin/env python3
"""
test_installation.py - Prueba una instalación completa (un master y sus slaves) por MQTT.

Hace de "backend": manda órdenes numeradas a la instalación, pide el estado de cada unidad
y revisa que todas hayan aplicado la misma orden. Con --interactivo, además te pregunta si
las columnas se ven iguales y cambian al mismo tiempo.

Uso:
    python3 test_installation.py --inst 1 --grupo 1 --unidades 5 --interactivo

Antes de correrlo: todas las unidades encendidas, el master con su chip y antena, y la
computadora conectada a Internet.

Technical notes (developers): this script is a stand-in for the installation manager
(docs/ARCHITECTURE.md §12.4, §12.8). It numbers orders from the version in the retained
<prefix>/<inst>/scene topic, stamps "at" = now + 3 s (UTC), publishes them QoS 1 on
<prefix>/<inst>/cmd, and requests a roll call with "ROL" on <prefix>/<inst>/<g>/0/cmd.
Each unit's retained JSON status on <prefix>/<inst>/<g>/<u>/status must then report
"v" equal to the order's version.
"""

import argparse
import datetime
import json
import sys
import threading
import time

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Falta paho-mqtt. Corré:  python3 -m pip install -r requirements.txt")
    sys.exit(1)

LEAD_MS = 3000

STEPS = [
    (["FRM5", "BRI70", "ROT0", "BLK0"], "Todas muestran la ESCENA 5, quieta y con el mismo brillo."),
    (["ROT100"], "La escena 5 GIRA en todas, al mismo ritmo (ninguna adelantada ni atrasada)."),
    (["BLK500"], "Todas PARPADEAN a la vez (se prenden y apagan juntas)."),
    (["BLK0", "PPCFF0000", "PPK000000", "PPG1"], "Una PELOTITA ROJA rebota en todas, en la misma posición."),
    (["FIL1"], "Todas se van LLENANDO de rojo, LED por LED, al mismo ritmo."),
    (["SCLFF000000FF000000FF", "SCR1", "ROT1000"], "Cada tira de un color (rojo, verde, azul) y los colores ROTAN a la vez."),
    (["CLR"], "Todas vuelven a la PELOTITA ROJA rebotando (CLR deshace hasta antes del relleno)."),
    (["OUT0"], "La LUZ DE ESTADO (luminaria) de todas se APAGA."),
    (["OUT1"], "La luz de estado de todas se vuelve a PRENDER (si la entrada de habilitación está activa)."),
    (["AUT"], "Todas vuelven al MODO AUTOMÁTICO y cambian de escena juntas cada 2 minutos."),
]


class Installation:
    def __init__(self, args):
        self.args = args
        self.p = f"{args.prefijo}/{args.inst}"
        self.status: dict[int, dict] = {}
        self.status_time: dict[int, float] = {}
        self.online = None
        self.hello = None
        self.scene_v = 0
        self.lock = threading.Lock()
        self.connected = threading.Event()
        try:
            self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,
                                      client_id=f"prueba-instalacion-{int(time.time())}")
        except AttributeError:  # paho-mqtt 1.x
            self.client = mqtt.Client(client_id=f"prueba-instalacion-{int(time.time())}")
        self.client.on_connect = self.on_connect
        self.client.on_message = self.on_message

    def on_connect(self, client, userdata, flags, rc, properties=None):
        client.subscribe(f"{self.p}/#", qos=1)
        self.connected.set()

    def on_message(self, client, userdata, msg):
        topic = msg.topic
        payload = msg.payload.decode(errors="replace")
        parts = topic.split("/")
        with self.lock:
            if topic == f"{self.p}/scene":
                try:
                    self.scene_v = max(self.scene_v, int(json.loads(payload).get("v", 0)))
                except (ValueError, json.JSONDecodeError):
                    pass
            elif topic == f"{self.p}/log" and self.args.ver_log:
                print(f"      [log] {payload}")
            elif len(parts) == 5 and parts[2] == str(self.args.grupo):
                unit = int(parts[3]) if parts[3].isdigit() else -1
                if parts[4] == "status":
                    try:
                        self.status[unit] = json.loads(payload)
                        self.status_time[unit] = time.time()
                    except json.JSONDecodeError:
                        pass
                elif parts[4] == "online" and unit == 0:
                    self.online = payload.strip()
                elif parts[4] == "hello" and unit == 0:
                    try:
                        self.hello = json.loads(payload)
                    except json.JSONDecodeError:
                        pass

    def start(self):
        self.client.connect(self.args.broker, self.args.puerto_mqtt, keepalive=30)
        self.client.loop_start()
        if not self.connected.wait(15):
            print(f"No me pude conectar al broker {self.args.broker}. ¿Hay Internet?")
            sys.exit(1)

    def rollcall(self):
        self.client.publish(f"{self.p}/{self.args.grupo}/0/cmd", "ROL", qos=1)

    def send_order(self, cmds) -> int:
        with self.lock:
            v = self.scene_v + 1
            self.scene_v = v
        at = int(time.time() * 1000) + LEAD_MS
        order = {"v": v, "at": at, "cmds": cmds}
        self.client.publish(f"{self.p}/cmd", json.dumps(order), qos=1)
        return v

    def wait_versions(self, v: int, units: range, timeout: float) -> dict[int, dict]:
        """Wait until every unit reports a status with version >= v (fresh after the roll call)."""
        t_start = time.time()
        end = t_start + timeout
        while time.time() < end:
            with self.lock:
                got = {u: self.status.get(u) for u in units
                       if self.status.get(u) and self.status_time.get(u, 0) >= t_start
                       and int(self.status[u].get("v", 0)) >= v}
            if len(got) == len(units):
                return got
            time.sleep(0.5)
        with self.lock:
            return {u: self.status.get(u) for u in units
                    if self.status.get(u) and self.status_time.get(u, 0) >= t_start}


def ask(question: str) -> bool:
    while True:
        a = input(question + " (s/n): ").strip().lower()
        if a in ("s", "si", "sí"):
            return True
        if a in ("n", "no"):
            return False


def main() -> int:
    ap = argparse.ArgumentParser(description="Prueba una instalación completa por MQTT.")
    ap.add_argument("--broker", default="broker.hivemq.com")
    ap.add_argument("--puerto-mqtt", type=int, default=1883)
    ap.add_argument("--prefijo", default="columna", help="igual a CONFIG_APP_TOPIC_PREFIX del firmware")
    ap.add_argument("--inst", type=int, required=True)
    ap.add_argument("--grupo", type=int, default=1)
    ap.add_argument("--unidades", type=int, default=5, help="cuántas unidades tiene el grupo, master incluido")
    ap.add_argument("--interactivo", action="store_true", help="preguntar si se ve bien después de cada paso")
    ap.add_argument("--ver-log", action="store_true", help="mostrar los mensajes de log del master")
    args = ap.parse_args()

    units = range(0, args.unidades)
    inst = Installation(args)
    report = [f"Prueba de instalación {args.inst}, grupo {args.grupo}, {args.unidades} unidades - "
              f"{datetime.datetime.now().isoformat(timespec='seconds')}"]
    failed = False

    print(f"Conectando a {args.broker}...")
    inst.start()

    print("Esperando al master (puede tardar unos minutos si recién se encendió)...")
    end = time.time() + 300
    while time.time() < end and inst.online != "1":
        time.sleep(1)
    if inst.online != "1":
        print("❌ El master no aparece conectado. Revisá que esté encendido, con chip y antena.")
        return 1
    time.sleep(2)  # retained scene/hello arrive right after subscribing
    if inst.hello:
        loc = (f"{inst.hello.get('lat')},{inst.hello.get('lon')}" if inst.hello.get("lat") is not None
               else "sin GPS")
        print(f"✅ Master conectado. Firmware {inst.hello.get('fw')}, ubicación {loc}")
        report.append(f"Master: {json.dumps(inst.hello)}")

    print("\nPidiendo el estado de todas las unidades...")
    inst.rollcall()
    got = inst.wait_versions(0, units, 60)
    fws = {s.get("fw") for s in got.values()}
    crcs = {s.get("frames", {}).get("crc") for s in got.values()}
    for u in units:
        s = got.get(u)
        if not s:
            print(f"  ❌ Unidad {u}: no respondió")
            failed = True
            continue
        problems = []
        if u > 0 and not s.get("synced"):
            problems.append("reloj no sincronizado con el master")
        if s.get("online") is False:
            problems.append("figura desconectada")
        mark = "✅" if not problems else "❌"
        failed |= bool(problems)
        print(f"  {mark} Unidad {u}: fw {s.get('fw')}, señal desde el master {s.get('rssi_from_master')} dBm"
              + (f" -> {', '.join(problems)}" if problems else ""))
    if len(fws) > 1:
        print(f"  ❌ No todas tienen el mismo firmware: {fws}")
        failed = True
    if len(crcs) > 1:
        print(f"  ❌ No todas tienen las mismas escenas grabadas: {crcs}")
        failed = True
    report.append(f"Estado inicial: {json.dumps(got)}")

    print("\nAhora mando órdenes. Cada una se aplica 3 segundos después de enviarla.\n")
    for i, (cmds, expect) in enumerate(STEPS, 1):
        v = inst.send_order(cmds)
        print(f"Paso {i}/{len(STEPS)} - orden {v}: {', '.join(cmds)}")
        print(f"   Qué tenés que ver: {expect}")
        time.sleep(LEAD_MS / 1000 + 2)
        inst.rollcall()
        got = inst.wait_versions(v, units, 45)
        missing = [u for u in units if u not in got or int(got[u].get("v", 0)) < v]
        if missing:
            failed = True
            print(f"   ❌ No aplicaron la orden: unidades {missing}")
        else:
            print("   ✅ Todas las unidades aplicaron la orden.")
        visual = True
        if args.interactivo:
            visual = ask("   ¿Todas las columnas se ven así y cambiaron al mismo tiempo?")
            failed |= not visual
        report.append(f"Paso {i} v{v} {cmds}: faltan={missing} visual={'ok' if visual else 'MAL'}")
        print()

    name = f"informe_prueba_{datetime.datetime.now().strftime('%Y%m%d_%H%M')}.txt"
    with open(name, "w") as f:
        f.write("\n".join(report) + "\n")
    print("=" * 60)
    print("  ✅ PRUEBA OK" if not failed else "  ❌ LA PRUEBA TUVO ERRORES")
    print("=" * 60)
    print(f"Guardé el informe en {name}. Mandáselo al responsable.")
    inst.client.loop_stop()
    return 0 if not failed else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("\nCancelado.")
        sys.exit(1)
