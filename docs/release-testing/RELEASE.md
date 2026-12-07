# Releasing the firmware

How to go from a merged change to a release on the Raspberry Pi (flashing station).

## 1. Version and PR

1. Branch off `main`, make the change, and bump `firmware/version.txt` in its own commit
   `chore(version): bump firmware version`. Convention so far: **minor** for a
   feature (2.2.x -> 2.3.0), **patch** for a fix.
2. Push and open the PR. The repo is under the `carlassaraf` GitHub account but
   the active `gh` login is another one, so use the owner's token per command
   (don't switch the global account):

   ```bash
   TOKEN=$(gh auth token --user carlassaraf)
   git -c credential.helper= -c "credential.helper=!f() { echo username=carlassaraf; echo password=$TOKEN; }; f" push -u origin <branch>
   GH_TOKEN=$(gh auth token --user carlassaraf) gh pr create --base main ...
   ```
3. After the PR is merged: `git checkout main && git pull` (same token trick for fetch).

## 2. Build and package (on the dev Mac, from `main`)

```bash
source ~/.esp/esp-idf/export.sh      # ESP-IDF 6.0-dev, the one the project builds with
cd firmware                          # the ESP-IDF project lives here
idf.py build
python3 tools/make_release.py --units tools/unidades_prueba.csv
```

Check `firmware/version.txt` first: the release folder is named after it. Output is
`firmware/release/columna-<version>/` and `firmware/release/columna-<version>.zip`
(`release/` is git-ignored). Details of the contents:
[firmware/tools/README.md](../../firmware/tools/README.md) §2.

## 3. Get the zip to the Raspberry Pi (Cloudflare quick tunnel)

Serve **only the zip**, not the repo or the whole `release/` folder:

```bash
cd ..                                # back to the repo root
V=$(cat firmware/version.txt)
mkdir -p /tmp/serve && cp firmware/release/columna-$V.zip /tmp/serve/
cd /tmp/serve && python3 -m http.server 8765 --bind 127.0.0.1 &
cloudflared tunnel --url http://127.0.0.1:8765      # prints https://<random>.trycloudflare.com
```

On the Pi:

```bash
curl -LO https://<random>.trycloudflare.com/columna-<version>.zip
unzip columna-<version>.zip && cd columna-<version>
pip install -r requirements.txt
```

Then follow `GUIA_GRABACION_Y_PRUEBAS.md` inside the zip (`flash_unit.py` etc.).

**Close the tunnel when the Pi has the file**: stop `cloudflared` and the
`http.server` (`pkill cloudflared; pkill -f "http.server 8765"`). The URL is
random and public while it's up, and the firmware isn't secret-free to hand out.

## 4. Sanity checks

- `curl -sI <tunnel-url>/columna-<version>.zip` returns `200` and the expected size.
- On the Pi, `unzip -l` shows `firmware/manifest.json` and the `.bin` files.
- Release notes worth remembering: 18-20 dBm TX power needs a clean supply
  (240 mA peaks); watch the master's RFM95 reset counter after flashing.
