# Anteproyecto

Fuentes LaTeX del anteproyecto del proyecto final. Usa la clase `UTNLSE` y los
logos de [`../latex/`](../latex/), compartidos con los demás documentos.

| Archivo | Contenido |
|---|---|
| `anteproyecto.tex` | Documento principal: carátula y metadatos |
| `contenido.tex` | Cuerpo del anteproyecto |
| `diagrama-*.tex`, `esquema-*.tex` | Figuras TikZ incluidas desde `contenido.tex` |
| `referencias.bib` | Bibliografía (biblatex + biber) |
| `latexmkrc` | Configuración de compilación |
| `build/anteproyecto.pdf` | PDF compilado (versionado) |

## Compilar por consola

Requiere una distribución TeX con `latexmk`, `pdflatex` y `biber` (MacTeX o
TeX Live completos).

```bash
cd docs/anteproyecto
latexmk              # compila; todo (auxiliares y PDF) queda en build/
latexmk -pvc         # recompila automáticamente al guardar
latexmk -c           # borra los auxiliares de build/, conserva el PDF
latexmk -C           # borra todo build/, incluido el PDF
```

`latexmkrc` define `build/` como directorio de salida y agrega `../latex//` a
`TEXINPUTS`, así que la clase y los logos se encuentran sin copiarlos.

## Qué se versiona

Solo los editables (`.tex`, `.bib`, `latexmkrc`) y `build/anteproyecto.pdf`.
El resto de `build/` está ignorado (ver [`.gitignore`](.gitignore)). Después
de cambiar las fuentes, recompilar y commitear el PDF junto con el cambio.
