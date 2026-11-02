# Provisioning workflow: build → send to the Raspberry Pi → flash

This is the deployment path used when the flashing rig is a Raspberry Pi
(with `esptool` installed) instead of the dev machine talking to the ESP32
directly — e.g. the ESP32 is physically wired to a Pi that isn't reachable
except through a Cloudflare Tunnel.

It has three stages: build the binaries, get them onto the Pi, flash the
ESP32 from the Pi. Frame content (`gen_frames.py`) and firmware source
changes are built on the dev machine; the Pi only ever runs `esptool`.

## 1. Build the binaries

**Frames blob** (only needed when `FRAME*.BIN` content changed):

```bash
cd tools
python3 gen_frames.py          # regenerate FRAME001.BIN..FRAME022.BIN, if frame content changed
python3 build_frames_blob.py   # concatenates them -> tools/frames_blob.bin
```

**Firmware** (bootloader, partition table, app):

```bash
idf.py build
```

produces, under `build/`:

- `bootloader/bootloader.bin`
- `partition_table/partition-table.bin`
- `lora_rgb_controller.bin`

Copy whichever of the four `.bin` files changed (`bootloader.bin`,
`partition-table.bin`, `lora_rgb_controller.bin`, `frames_blob.bin`) into one
directory to send over — flat filenames, no need to preserve the `build/`
subfolder structure since the flash command below names them explicitly.

## 2. Send them to the Pi over Cloudflare

The Pi *pulls* the files rather than the dev machine pushing them, so no SSH
server or credentials on the Pi side are needed — just a temporary public
URL via `cloudflared`'s quick-tunnel mode.

**On the dev machine**, from the directory holding the `.bin` files:

```bash
python3 -m http.server 8000 &
cloudflared tunnel --url http://localhost:8000
```

`cloudflared` prints a random `https://<something>.trycloudflare.com` URL.
That tunnel exposes the `http.server` directory listing publicly for as long
as both processes run — fine for a quick transfer of non-sensitive firmware,
but kill both (`kill %1` for the server, Ctrl-C the tunnel) once the Pi has
what it needs.

**On the Pi:**

```bash
curl -O https://<something>.trycloudflare.com/bootloader.bin
curl -O https://<something>.trycloudflare.com/partition-table.bin
curl -O https://<something>.trycloudflare.com/lora_rgb_controller.bin
curl -O https://<something>.trycloudflare.com/frames_blob.bin
```

Quick tunnels are ephemeral — a fresh `cloudflared tunnel --url ...` run
gets a new random URL each time. For a transfer you'll repeat often, set up
a named tunnel (`cloudflared tunnel create` + a DNS route) for a stable
pull URL instead.

## 3. Flash from the Pi

Partition offsets for this project (from `build/flasher_args.json` and the
`frames` entry in `partitions.csv` — re-check both if `partitions.csv` ever
changes):

| File | Offset |
|---|---|
| `bootloader.bin` | `0x1000` |
| `partition-table.bin` | `0x8000` |
| `ota_data_initial.bin` | `0xF000` |
| `lora_rgb_controller.bin` | `0x20000` |
| `frames_blob.bin` | `0x320000` (`frames_0`) |

```bash
esptool --chip esp32 --port /dev/ttyUSB0 --baud 460800 \
    --before default_reset --after hard_reset \
    write_flash --flash_mode dio --flash_freq 40m --flash_size 4MB \
    0x1000   bootloader.bin \
    0x8000   partition-table.bin \
    0xF000   ota_data_initial.bin \
    0x20000  lora_rgb_controller.bin \
    0x320000 frames_blob.bin
```

This does a full reflash including `frames` — appropriate for first-time
provisioning or a clean reset. If the device already has frames provisioned
and you're only pushing a firmware update, drop the `0x320000 frames_blob.bin`
pair so the frames partition (and its NVS-tracked frame count) is left alone.

### Known issue: Debian's `esptool` package is missing its stub-flasher files

Raspberry Pi OS's `python3-esptool`/`esptool` apt package can be missing
`esptool/targets/stub_flasher/stub_flasher_32.json`, which esptool needs for
its default (stub) flashing mode. Symptom:

```
FileNotFoundError: [Errno 2] No such file or directory:
'/usr/lib/python3/dist-packages/esptool/targets/stub_flasher/stub_flasher_32.json'
```

Two fixes:

- **Quick, no reinstall needed:** add `--no-stub` (talks to the ROM
  bootloader directly, skipping the stub upload — a bit slower, but works
  with the broken package):

  ```bash
  esptool --chip esp32 --port /dev/ttyUSB0 --baud 460800 \
      --before default_reset --after hard_reset --no-stub \
      write_flash --flash_mode dio --flash_freq 40m --flash_size 4MB \
      0x1000   bootloader.bin \
      0x8000   partition-table.bin \
      0xF000   ota_data_initial.bin \
      0x20000  lora_rgb_controller.bin \
      0x320000 frames_blob.bin
  ```

  If `460800` is flaky in `--no-stub` mode (the ROM loader is pickier about
  baud than the stub), drop to `115200`.

- **Proper fix:** replace the apt package with pip's, which bundles the
  stub files:

  ```bash
  sudo apt remove python3-esptool esptool
  pip3 install --user esptool   # or: pipx install esptool
  ```

  Then the original command (without `--no-stub`) works normally.
