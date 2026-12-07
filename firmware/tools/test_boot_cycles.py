#!/usr/bin/env python3
"""
test_boot_cycles.py - Reinicia una placa muchas veces y cuenta cuántas veces arranca bien.

Sirve para saber si el pin GPIO12 (la radio está conectada ahí) a veces impide que
la placa arranque. Si alguna vez no arranca, hay que avisarle al responsable.

Uso:
    python3 test_boot_cycles.py                    # 50 reinicios automáticos
    python3 test_boot_cycles.py --ciclos 100
    python3 test_boot_cycles.py --modo manual      # vos desenchufás y enchufás la alimentación

Modo automático: reinicia la placa por el USB (como apretar el botón EN). No hace falta tocar nada.
Modo manual: el script te pide que cortes TODA la alimentación (fuente y USB), esperes y vuelvas
a enchufar. Es la prueba más real, pero lleva más tiempo: con 20 ciclos alcanza.

Technical notes (developers): the strapping pins (including GPIO12, which decides the flash
voltage) are latched on every chip reset, EN included, so the automatic mode exercises the
same path as a power-on reset, with the radio still powered. Boot success = the firmware's
console answers `id show`. A GPIO12 failure shows up as "flash read err" and a boot loop.
See docs/ARCHITECTURE.md §12.7.
"""

import argparse
import sys
import time

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    print("Falta pyserial. Corré:  python3 -m pip install -r requirements.txt")
    sys.exit(1)

FAIL_MARKERS = ("flash read err", "invalid header", "ets_main.c")


def pick_port(requested):
    if requested:
        return requested
    ports = [p.device for p in serial.tools.list_ports.comports()
             if any(k in (p.device + " " + (p.description or "")).lower()
                    for k in ("usb", "uart", "cp210", "ch340", "slab", "acm"))]
    if len(ports) == 1:
        return ports[0]
    if not ports:
        print("No encontré ninguna placa conectada por USB.")
    else:
        print("Hay varios puertos; indicá cuál con --puerto. Encontrados: " + ", ".join(ports))
    sys.exit(1)


def answers_console(ser, wait_s: float) -> tuple[bool, str]:
    """True once the firmware's console answers `id show` (the unit fully booted)."""
    text = ""
    end = time.time() + wait_s
    next_probe = time.time() + 1.5
    while time.time() < end:
        text += ser.read(512).decode(errors="replace")
        if "ID provisioned=" in text:
            return True, text
        if any(m in text for m in FAIL_MARKERS):
            return False, text
        if time.time() >= next_probe:
            ser.write(b"\r\nid show\r\n")
            next_probe = time.time() + 1.5
    return False, text


def reset_by_usb(ser):
    """Pulse EN low through the USB adapter's RTS line (GPIO0 left high: normal boot)."""
    ser.dtr = False
    ser.rts = True
    time.sleep(0.15)
    ser.rts = False


def wait_for_port(port, timeout_s):
    end = time.time() + timeout_s
    while time.time() < end:
        if port in [p.device for p in serial.tools.list_ports.comports()]:
            return True
        time.sleep(0.3)
    return False


def main() -> int:
    ap = argparse.ArgumentParser(description="Cuenta cuántas veces arranca bien la placa.")
    ap.add_argument("--puerto")
    ap.add_argument("--ciclos", type=int, default=None, help="cantidad de reinicios (50 automático, 20 manual)")
    ap.add_argument("--modo", choices=("auto", "manual"), default="auto")
    args = ap.parse_args()
    cycles = args.ciclos or (50 if args.modo == "auto" else 20)
    port = pick_port(args.puerto)

    ok_count, failures = 0, []
    print(f"Prueba de arranque: {cycles} ciclos en modo {args.modo}, puerto {port}\n")
    for i in range(1, cycles + 1):
        if args.modo == "auto":
            with serial.Serial(port, 115200, timeout=0.2) as ser:
                reset_by_usb(ser)
                ok, text = answers_console(ser, 15)
        else:
            input(f"[{i}/{cycles}] Desenchufá TODA la alimentación (fuente y USB), contá hasta 3, "
                  "volvé a enchufar y apretá Enter... ")
            if not wait_for_port(port, 20):
                ok, text = False, "el puerto USB no volvió a aparecer"
            else:
                time.sleep(0.5)
                with serial.Serial(port, 115200, timeout=0.2) as ser:
                    ser.dtr = False
                    ser.rts = False
                    ok, text = answers_console(ser, 20)
        if ok:
            ok_count += 1
            print(f"  ciclo {i:3d}: arrancó bien")
        else:
            reason = next((m for m in FAIL_MARKERS if m in text), "no respondió")
            failures.append((i, reason))
            print(f"  ciclo {i:3d}: NO ARRANCÓ ({reason})")

    print("\n" + "=" * 60)
    print(f"  Arrancó bien {ok_count} de {cycles} veces.")
    print("=" * 60)
    if failures:
        print("\n❌ Hubo arranques fallidos. Avisale al responsable y pasale este resultado:")
        for i, reason in failures:
            print(f"   ciclo {i}: {reason}")
        print("\n(Para el responsable: ver docs/ARCHITECTURE.md §12.7 sobre GPIO12 y el eFuse de voltaje de flash.)")
        return 1
    print("\n✅ Todos los arranques fueron correctos.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("\nCancelado.")
        sys.exit(1)
