# Plantilla LaTeX (UTNLSE)

Clase y recursos compartidos por los documentos LaTeX del proyecto
(anteproyecto, informe final).

- `UTNLSE.cls`: clase del documento. Opciones `[DOC]` (documento con carátula,
  por defecto) y `[RT]` (artículo).
- `logos/`: logos para la carátula (`\coverimage{logo-universidad3.png}`).

Para usarla desde un documento nuevo en `docs/<documento>/`, copiar el
`latexmkrc` de [`../anteproyecto/`](../anteproyecto/) y ajustar
`@default_files`: agrega `../latex//` a `TEXINPUTS` y compila en `build/`.
