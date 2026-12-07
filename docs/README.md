# Documentation

Documentation is in English; only the university deliverables (currently the
anteproyecto) and the operator guide `GUIA_GRABACION_Y_PRUEBAS.md` are in
Spanish.

| Document | Contents |
|---|---|
| [`ARCHITECTURE.md`](ARCHITECTURE.md) | Firmware architecture: components, LoRa installations (§12), implementation status (§12.17) |
| [`MQTT_GUIDE.md`](MQTT_GUIDE.md) ([PDF](MQTT_GUIDE.pdf)) | Every MQTT topic and command of firmware 2.x, and the numbering rules for a backend |

## Subdirectories

| Directory | Contents |
|---|---|
| [`release-testing/`](release-testing/) | [`RELEASE.md`](release-testing/RELEASE.md) (release procedure), [`GUIA_GRABACION_Y_PRUEBAS.md`](release-testing/GUIA_GRABACION_Y_PRUEBAS.md) ([PDF](release-testing/GUIA_GRABACION_Y_PRUEBAS.pdf), flashing and testing the units, Spanish) |
| [`datasheets/`](datasheets/) | Vendor datasheets and manuals: SX1276 (LoRa), A76XX AT commands and MQTT note, ESP32 pinout |
| [`anteproyecto/`](anteproyecto/) | Anteproyecto (LaTeX sources and PDF, Spanish) |
| [`latex/`](latex/) | UTNLSE LaTeX class and logos shared by the thesis documents |
| [`tools/`](tools/) | `md2pdf.py`: regenerates the PDF of a Markdown document |
| [`graphify-out/`](graphify-out/) | Knowledge graph of the repository (see below) |

The MQTT app has its own documentation in [`../app/docs/`](../app/docs/).

## Regenerating a PDF

After editing a Markdown document that has a PDF next to it:

```bash
pip install -r docs/tools/requirements.txt     # once (Python-Markdown, Pygments)
python3 docs/tools/md2pdf.py docs/MQTT_GUIDE.md
```

It needs Google Chrome or Chromium installed (set `CHROME=/path/to/chrome`
if it isn't found). Commit the PDF together with the Markdown change.

## Knowledge graph (graphify)

[`graphify-out/`](graphify-out/) holds a [graphify](https://pypi.org/project/graphifyy/)
knowledge graph of the whole repository: firmware, app submodule, docs and
tools. Only `graph.json` and `GRAPH_REPORT.md` are tracked. The cache,
manifest and HTML view are regenerable and ignored. Which files are
scanned is set by [`../.graphifyignore`](../.graphifyignore).

Start with [`GRAPH_REPORT.md`](graphify-out/GRAPH_REPORT.md), which lists the
communities, the most-connected nodes and suggested questions. To query the
graph from the repo root:

```sh
graphify query "how does a slave apply a scene" --graph docs/graphify-out/graph.json
graphify explain "frame_mngr_apply_order()" --graph docs/graphify-out/graph.json
graphify export html --graph docs/graphify-out/graph.json   # local, untracked graph.html
```

To refresh it, run `graphify update ..` from `docs/` (the scan root is the repo) after code changes.
That redoes the AST part with no LLM. Re-extracting the docs (the semantic
part) uses the graphify skill in Claude Code. Commit the updated
`graph.json` and `GRAPH_REPORT.md` together.
