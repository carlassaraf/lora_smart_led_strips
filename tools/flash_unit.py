#!/usr/bin/env python3
"""
flash_unit.py - Graba una unidad completa y la prueba.

Uso (desde la carpeta de la versión que te pasaron):

    python3 flash_unit.py                    # graba la próxima unidad de unidades.csv
    python3 flash_unit.py --unidad 1/1/3     # graba una unidad en particular (inst/grupo/unidad)
    python3 flash_unit.py --solo-prueba      # no graba, solo prueba la placa conectada

Pasos que hace solo:
  1. Arma la identidad de la unidad (instalación, grupo, unidad, rol, LEDs).
  2. Borra la placa y graba todo: firmware, tabla de particiones, escenas e identidad.
  3. Reinicia la placa y corre "id check" por el puerto serie.
  4. Muestra RESULTADO OK / FALLÓ y el texto para la etiqueta.
  5. Anota todo en registro_grabacion.csv.

Technical notes (developers): the identity image is generated with
esp_idf_nvs_partition_gen from the same keys components/identity reads;
offsets come from firmware/manifest.json written by make_release.py.
"""

import argparse
import csv
import datetime
import json
import os
import subprocess
import sys
import tempfile
import time

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    print("Falta pyserial. Corré:  python3 -m pip install -r requirements.txt")
    sys.exit(1)

HERE = os.path.dirname(os.path.abspath(__file__))
LOG_FILE = "registro_grabacion.csv"
LOG_FIELDS = ["fecha", "inst", "group", "unit", "role", "leds", "hwid", "fw", "resultado", "detalle"]
IDENTITY_SIZE = "0x6000"


def banner(text: str, ok: bool | None = None) -> None:
    line = "=" * 60
    print("\n" + line)
    if ok is True:
        print("  ✅  " + text)
    elif ok is False:
        print("  ❌  " + text)
    else:
        print("  " + text)
    print(line + "\n")


def pick_port(requested: str | None) -> str:
    if requested:
        return requested
    ports = [p for p in serial.tools.list_ports.comports()
             if any(k in (p.device + " " + (p.description or "")).lower()
                    for k in ("usb", "uart", "cp210", "ch340", "ch910", "slab", "acm"))]
    if not ports:
        print("No encontré ninguna placa conectada por USB. Revisá el cable y volvé a intentar.")
        sys.exit(1)
    if len(ports) == 1:
        print(f"Placa encontrada en {ports[0].device}")
        return ports[0].device
    print("Hay varias placas/puertos conectados:")
    for i, p in enumerate(ports, 1):
        print(f"  {i}) {p.device}  ({p.description})")
    choice = input("Escribí el número del puerto a usar y apretá Enter: ").strip()
    try:
        return ports[int(choice) - 1].device
    except (ValueError, IndexError):
        print("Número inválido.")
        sys.exit(1)


def read_units(path: str) -> list[dict]:
    with open(path, newline="") as f:
        rows = list(csv.DictReader(f))
    for r in rows:
        for k in ("inst", "group", "unit", "leds"):
            r[k] = int(r[k])
        r["role"] = r["role"].strip().lower()
        if r["role"] not in ("master", "slave") or (r["unit"] == 0) != (r["role"] == "master"):
            print(f"Fila inválida en {path}: {r} (la unidad 0 es el master, las demás son slave)")
            sys.exit(1)
        if r["leds"] not in (100, 300):
            print(f"Fila inválida en {path}: leds debe ser 100 o 300")
            sys.exit(1)
    return rows


def done_units(log_path: str) -> set[tuple]:
    if not os.path.exists(log_path):
        return set()
    with open(log_path, newline="") as f:
        return {(int(r["inst"]), int(r["group"]), int(r["unit"]))
                for r in csv.DictReader(f) if r.get("resultado") == "OK"}


def append_log(log_path: str, row: dict) -> None:
    new = not os.path.exists(log_path)
    with open(log_path, "a", newline="") as f:
        w = csv.DictWriter(f, fieldnames=LOG_FIELDS)
        if new:
            w.writeheader()
        w.writerow(row)


def sticker(u: dict) -> str:
    role = "MASTER" if u["role"] == "master" else "SLAVE"
    return f"INST {u['inst']} · G{u['group']:02d} · U{u['unit']:02d} · {role} · {u['leds']}"


def make_identity_image(u: dict, out_path: str) -> None:
    role = 1 if u["role"] == "master" else 2
    with tempfile.NamedTemporaryFile("w", suffix=".csv", delete=False) as f:
        f.write("key,type,encoding,value\n")
        f.write("identity,namespace,,\n")
        f.write(f"inst,data,u16,{u['inst']}\n")
        f.write(f"group,data,u16,{u['group']}\n")
        f.write(f"unit,data,u8,{u['unit']}\n")
        f.write(f"role,data,u8,{role}\n")
        f.write(f"leds,data,u16,{u['leds']}\n")
        csv_path = f.name
    try:
        r = subprocess.run([sys.executable, "-m", "esp_idf_nvs_partition_gen", "generate",
                            csv_path, out_path, IDENTITY_SIZE], capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout, r.stderr)
            print("No pude armar la identidad. ¿Instalaste los requisitos? "
                  "python3 -m pip install -r requirements.txt")
            sys.exit(1)
    finally:
        os.unlink(csv_path)


def flash(port: str, baud: int, fw_dir: str, identity_bin: str) -> bool:
    with open(os.path.join(fw_dir, "manifest.json")) as f:
        manifest = json.load(f)
    args = [sys.executable, "-m", "esptool", "--chip", "esp32", "--port", port, "--baud", str(baud),
            "--before", "default-reset", "--after", "hard-reset", "write-flash", "--erase-all"]
    for offset, name in manifest["images"]:
        args += [offset, os.path.join(fw_dir, name)]
    args += [manifest["identity_offset"], identity_bin]
    print("Grabando... (tarda alrededor de un minuto, no desconectes la placa)\n")
    r = subprocess.run(args)
    if r.returncode != 0:
        print("\nNo se pudo grabar. Probá esto, en orden:")
        print("  1. Desconectá y volvé a conectar el USB, y repetí.")
        print("  2. Mantené apretado el botón BOOT de la placa mientras empieza a grabar.")
        print("  3. Si dice 'Wrong boot mode', avisale al responsable: puede ser el pin GPIO2 del")
        print("     módulo de radio (está anotado en la documentación, sección 12.7).")
        return False
    return True


def run_check(port: str, timeout_s: int = 120) -> tuple[bool, dict, list[str]]:
    """Boot the unit, run `id show` and `id check`, parse the result."""
    info: dict = {}
    checks: list[str] = []
    print("Probando la placa (en el master puede tardar hasta dos minutos: espera al módem)...")
    with serial.Serial(port, 115200, timeout=0.2) as ser:
        ser.dtr = False
        ser.rts = False
        deadline = time.time() + 20
        buf = ""
        while time.time() < deadline and "columna>" not in buf and "identity:" not in buf:
            buf += ser.read(512).decode(errors="replace")
        time.sleep(2)
        ser.reset_input_buffer()

        def command(cmd: str, until: str, wait: float) -> list[str]:
            ser.write(f"\r\n{cmd}\r\n".encode())
            lines, text = [], ""
            end = time.time() + wait
            while time.time() < end:
                text += ser.read(512).decode(errors="replace")
                if until in text:
                    tail_end = time.time() + 0.5
                    while time.time() < tail_end:
                        text += ser.read(512).decode(errors="replace")
                    break
            for line in text.splitlines():
                line = line.strip()
                i = max(line.find("ID "), line.find("CHECK "))
                if i >= 0:
                    lines.append(line[i:])
            return lines

        for line in command("id show", "ID provisioned=", 10):
            if line.startswith("ID provisioned="):
                for part in line[3:].split():
                    if "=" in part:
                        k, v = part.split("=", 1)
                        info[k] = v
        for _ in range(2):
            lines = command("id check", "CHECK result=", timeout_s)
            checks = [l for l in lines if l.startswith("CHECK ")]
            if any(l.startswith("CHECK result=") for l in checks):
                break
    ok = any(l.startswith("CHECK result=PASS") for l in checks)
    return ok, info, checks


def explain(check_line: str) -> str:
    name = check_line.split()[1].split("=")[0] if len(check_line.split()) > 1 else ""
    hints = {
        "identity": "la placa no tiene identidad guardada",
        "radio": "el módulo de radio (RFM95) no responde: revisar que esté bien soldado/conectado",
        "frames": "no hay escenas grabadas",
        "modem": "el módem no coincide con el rol: un MASTER necesita el módem A7670 funcionando; "
                 "un SLAVE no debe tener módem",
    }
    return hints.get(name, "")


def main() -> int:
    ap = argparse.ArgumentParser(description="Graba y prueba una unidad.")
    ap.add_argument("--puerto", help="puerto serie (si no se indica, lo busca solo)")
    ap.add_argument("--unidades", default=os.path.join(HERE, "unidades.csv"), help="lista de unidades a grabar")
    ap.add_argument("--unidad", help="inst/grupo/unidad a grabar, por ejemplo 1/1/3")
    ap.add_argument("--firmware", default=os.path.join(HERE, "firmware"), help="carpeta con los .bin")
    ap.add_argument("--baud", type=int, default=460800)
    ap.add_argument("--solo-prueba", action="store_true", help="no graba, solo corre la prueba")
    ap.add_argument("--si", action="store_true", help="no pedir confirmación")
    args = ap.parse_args()

    log_path = os.path.join(HERE, LOG_FILE)
    port = pick_port(args.puerto)

    if args.solo_prueba:
        ok, info, checks = run_check(port)
        for c in checks:
            print("   " + c)
        banner("RESULTADO: OK" if ok else "RESULTADO: FALLÓ", ok)
        return 0 if ok else 1

    units = read_units(args.unidades)
    if args.unidad:
        try:
            i, g, n = (int(x) for x in args.unidad.split("/"))
        except ValueError:
            print("--unidad tiene que ser inst/grupo/unidad, por ejemplo 1/1/3")
            return 1
        matches = [u for u in units if (u["inst"], u["group"], u["unit"]) == (i, g, n)]
        if not matches:
            print(f"La unidad {args.unidad} no está en {args.unidades}")
            return 1
        unit = matches[0]
    else:
        done = done_units(log_path)
        pending = [u for u in units if (u["inst"], u["group"], u["unit"]) not in done]
        if not pending:
            print("Todas las unidades de la lista ya están grabadas y probadas. ¡Listo!")
            return 0
        unit = pending[0]

    banner(f"Vas a grabar:  {sticker(unit)}")
    if unit["role"] == "master":
        print("  Esta unidad es el MASTER: tiene que tener el módem A7670 con su antena y el chip (SIM).\n")
    if not args.si:
        input("Conectá la placa por USB y apretá Enter para empezar (Ctrl+C para cancelar)... ")

    with tempfile.TemporaryDirectory() as tmp:
        identity_bin = os.path.join(tmp, "identity.bin")
        make_identity_image(unit, identity_bin)
        if not flash(port, args.baud, args.firmware, identity_bin):
            append_log(log_path, {**{k: unit[k] for k in ("inst", "group", "unit", "role", "leds")},
                                  "fecha": datetime.datetime.now().isoformat(timespec="seconds"),
                                  "hwid": "", "fw": "", "resultado": "FALLÓ", "detalle": "no se pudo grabar"})
            banner("RESULTADO: FALLÓ (no se pudo grabar)", False)
            return 1

    time.sleep(1)
    ok, info, checks = run_check(port)
    print()
    for c in checks:
        hint = explain(c) if "=FAIL" in c else ""
        print("   " + c + (f"   <-- {hint}" if hint else ""))

    expected = (str(unit["inst"]), str(unit["group"]), str(unit["unit"]))
    got = (info.get("inst"), info.get("group"), info.get("unit"))
    if ok and got != expected:
        ok = False
        checks.append(f"CHECK identity=FAIL leída {got}, esperada {expected}")

    append_log(log_path, {
        "fecha": datetime.datetime.now().isoformat(timespec="seconds"),
        **{k: unit[k] for k in ("inst", "group", "unit", "role", "leds")},
        "hwid": info.get("hwid", ""), "fw": info.get("fw", ""),
        "resultado": "OK" if ok else "FALLÓ",
        "detalle": " | ".join(c for c in checks if "=FAIL" in c),
    })

    if ok:
        banner("RESULTADO: OK", True)
        print("Escribí esta etiqueta y pegala en la caja de la unidad:\n")
        print("      " + sticker(unit) + "\n")
        print("Después desconectá la placa y seguí con la próxima.")
        return 0
    banner("RESULTADO: FALLÓ", False)
    print("No la etiquetes. Separala y avisale al responsable con lo que aparece arriba.")
    return 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("\nCancelado.")
        sys.exit(1)
