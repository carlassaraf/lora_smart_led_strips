# Guía de comandos y pruebas — Columna RGB

Este documento resume los comandos disponibles para operar el dispositivo, sus restricciones y una serie de casos de prueba sugeridos.

## Cómo se envían los comandos

Los comandos se envían de dos formas:

- **MQTT**: publicando un mensaje en el tema de comandos del dispositivo. Requiere que el dispositivo tenga conexión a internet.
- **SMS**: enviando un mensaje de texto al número del dispositivo. Funciona incluso **sin conexión a internet**, siempre que haya señal de red celular — es el canal de respaldo.

En ambos casos el formato es el mismo: **3 letras de comando + valor** (sin espacios ni separadores), por ejemplo `FRM5`, `BRI70`, `BLK200`.

**Mayúsculas/minúsculas**: por **MQTT** el comando debe ir en **mayúsculas exactas** (`FRM5`, no `frm5` — si no, se rechaza). Por **SMS** no importa (`frm5` funciona igual que `FRM5`), ya que se asume que se escribe a mano.

Solo **dos números de teléfono autorizados** pueden enviar comandos o recibir notificaciones por SMS. Un mensaje desde cualquier otro número es ignorado.

## Conexión MQTT

| Dato | Valor |
|---|---|
| Broker | `mqtt://broker.hivemq.com` (público, sin usuario/contraseña) |
| Client ID | Un ID distinto por dispositivo (ej. `COL-02`) — ver "Varios dispositivos" abajo |
| Tema para enviar comandos | `columna/led` |
| Tema donde el dispositivo publica logs/respuestas | `columna/log` |

Para enviar un comando, publicar el texto del comando (ej. `FRM5`) en `columna/led`. Para ver las respuestas, confirmaciones de conexión, y reportes de estado, suscribirse a `columna/log`.

### Varios dispositivos

Si hay más de un dispositivo, todos comparten los mismos temas (`columna/led` para comandos, `columna/log` para respuestas) — un comando publicado en `columna/led` le llega a todos. Cada dispositivo tiene su propio Client ID (ej. `COL-02`), y cada línea que publica en `columna/log` (y cada SMS que envía) empieza con ese ID, para poder distinguir de qué dispositivo es cada mensaje.

Al ser un broker público sin autenticación, cualquiera que conozca el nombre del tema podría publicar ahí — la validación de comandos del dispositivo (rechazo de valores fuera de rango, comandos inexistentes, etc.) mitiga la mayor parte del riesgo, y `NET0` permite cortar la conexión a internet por completo si en algún momento se necesita.

## Comandos disponibles

| Comando | Qué hace | Valores permitidos | Disponible por |
|---|---|---|---|
| `FRM` | Muestra un frame (imagen) específico | Número entero, entre 1 y la cantidad de frames cargados en el dispositivo | MQTT y SMS |
| `BRI` | Ajusta el brillo | Número entero entre 0 y 100 (%) | MQTT y SMS |
| `BLK` | Activa/ajusta el parpadeo del frame actual | Número entero en milisegundos (0 = sin parpadeo) | MQTT y SMS |
| `ROT` | Activa/ajusta la velocidad de rotación (efecto marquesina) | Número entero en milisegundos (0 = sin rotación) | MQTT y SMS |
| `INV` | Invierte el sentido de la rotación actual (y, en modo `FIL`, desde qué extremo se rellena) | No lleva valor | MQTT y SMS |
| `AUT` | Reanuda el modo automático (el dispositivo va cambiando de frame solo), continuando con el brillo/parpadeo/rotación que estaban configurados | No lleva valor | MQTT y SMS |
| `CLR` | Restaura el escenario (frame/brillo/parpadeo/rotación/ping-pong/relleno) que estaba activo antes del último `FRM`, `PPG` o `FIL` | No lleva valor | MQTT y SMS |
| `STA` | Pide un reporte de estado (frame actual, brillo, conexión, señal, etc.) | No lleva valor | MQTT y SMS |
| `NET` | Activa/desactiva la conexión a internet (MQTT) del dispositivo | `0` = desactivar, `1` = activar | Ver nota abajo |
| `PPG` | Activa/desactiva el modo "ping-pong" (unos pixeles rebotando de un extremo al otro) | `0` = desactivar, `1` = activar | MQTT y SMS |
| `PPC` | Color de la pelotita en modo ping-pong (también es el color de los píxeles en modo `FIL`) | Color en hexadecimal, `000000` a `FFFFFF` (ej. `FF0000` = rojo) | MQTT y SMS |
| `PPK` | Color de fondo en modo ping-pong | Color en hexadecimal, mismo formato que `PPC` (ej. `0000FF` = azul) | MQTT y SMS |
| `SCR` | Activa/desactiva el modo "colores rotativos" (cada una de las 3 salidas muestra un color sólido distinto, y van rotando entre salidas) | `0` = desactivar, `1` = activar | MQTT y SMS |
| `SCL` | Los tres colores del modo "colores rotativos" | Tres colores en hexadecimal, uno tras otro sin separadores (18 caracteres en total), ej. `FF000000FF000000FF` = rojo, verde, azul | MQTT y SMS |
| `FIL` | Activa/desactiva el modo "relleno" (los píxeles se van encendiendo de a uno hasta llenar la tira, y después vuelve a empezar) | `0` = desactivar, `1` = activar | MQTT y SMS |
| `OVR` | Fuerza el encendido de las tiras RGB y la luminaria, sin importar la entrada física de habilitación (ver nota abajo) | `0` = respetar la entrada física (normal), `1` = forzar habilitado | MQTT y SMS |

Cualquier comando con un valor fuera de rango, mal escrito, o que no exista, es rechazado (no produce ningún cambio).

### Sobre el comando `CLR`

Solo `FRM`, `PPG` y `FIL` "guardan" un escenario anterior para poder restaurarlo — ajustes como `BRI`/`BLK`/`ROT`/`INV`/`AUT` no cuentan como cambio de escenario. `CLR` restaura el último escenario guardado y lo descarta: enviarlo dos veces seguidas la segunda vez no hace nada (se rechaza, no hay nada guardado) hasta que un nuevo `FRM`, `PPG` o `FIL` guarde otro. No se conserva si el dispositivo se reinicia o se corta la energía.

Al enviar cualquiera de los comandos `FRM`, `BRI`, `BLK`, `ROT`, `INV`, `PPG1` o `FIL1`, el modo automático se pausa hasta que se envíe `AUT` (o el dispositivo se reinicie).

### Sobre el modo `PPG` (ping-pong)

La velocidad la controla `ROT` (mismo comando que la rotación de frames), y el brillo/parpadeo los controlan `BRI`/`BLK`, igual que con cualquier frame. `PPG0` no reanuda el modo automático por sí solo (usar `AUT` para eso) — pero si el modo automático estaba pausado por otro motivo antes de activar `PPG1`, y luego se pierde y recupera la conexión, el ping-pong sigue rebotando (no se apaga solo por una desconexión).

### Sobre el modo `SCR` (colores rotativos)

Cada una de las 3 salidas (tiras) muestra un color sólido fijo — los tres colores se cargan con `SCL` antes o después de activar el modo. Cada cierto tiempo, los colores rotan de una salida a la siguiente. La velocidad de rotación la controla `ROT` (mismo comando que la rotación de frames), y el brillo/parpadeo los controlan `BRI`/`BLK`, igual que con cualquier frame o el modo ping-pong. `SCR0` no reanuda el modo automático por sí solo (usar `AUT` para eso).

### Sobre el modo `FIL` (relleno)

Los píxeles se van encendiendo de a uno, con el color configurado por `PPC` (el mismo comando que el color de la pelotita en ping-pong), hasta que toda la tira queda encendida — ahí se mantiene un instante y vuelve a apagarse toda para empezar de nuevo. La velocidad la controla `ROT` (mismo comando que en los demás modos), el brillo/parpadeo los controlan `BRI`/`BLK`, y `INV` invierte desde qué extremo de la tira se empieza a rellenar (aplica de inmediato, aunque esté a mitad de un ciclo). `FIL0` no reanuda el modo automático por sí solo (usar `AUT` para eso). Activar `PPG1` o `SCR1` mientras `FIL` está activo lo desactiva automáticamente (y viceversa) — los tres modos son mutuamente excluyentes.

### Sobre el comando `NET`

Sirve para dejar el dispositivo únicamente accesible por SMS (por ejemplo, por seguridad, o para poder mandarle un comando por SMS sin esperar):

- **`NET0`** (desactivar) se envía por **MQTT**, mientras el dispositivo está conectado — corta la conexión a internet inmediatamente y deja de reintentar. El dispositivo confirma por SMS con "MQTT disabled via NET0. Device now running SMS-only. Text NET1 to reconnect."
- **`NET1`** (activar) se envía por **SMS**, ya que una vez desactivada la conexión no hay otra forma de llegar al dispositivo — se aplica en unos pocos segundos.
- Esta configuración **no se guarda**: si el dispositivo se reinicia o se corta la energía, vuelve a conectarse a internet automáticamente.

### Sobre el comando `OVR` y la entrada de habilitación física

El dispositivo tiene una entrada física (un pin) que determina si las tiras RGB y la luminaria pueden encenderse, independientemente de qué frame/brillo/modo esté configurado:

- Cuando esa entrada está **activa** (puenteada a masa), las tiras RGB y la luminaria funcionan con total normalidad, según los comandos que se hayan enviado.
- Cuando está **inactiva** (abierta, sin puentear — el estado por defecto si no se cableó nada), las tiras RGB y la luminaria permanecen **apagadas**, sin importar qué esté configurado. El resto del dispositivo (conexión, comandos, modo automático) sigue funcionando con total normalidad por dentro — solo se suprime la salida de luz, y se retoma exactamente donde estaba apenas la entrada vuelve a activarse.

`OVR1` fuerza el encendido de ambas salidas sin importar el estado de esa entrada física (por ejemplo, para pruebas de banco o instalaciones donde esa entrada no está cableada). `OVR0` vuelve al comportamiento normal (respeta la entrada física nuevamente). Esta configuración **no se guarda**: si el dispositivo se reinicia o se corta la energía, vuelve a respetar la entrada física (sin forzar el encendido).

El reporte de estado (`STA`) incluye si las tiras/luminaria están actualmente habilitadas y si el override está activo.

## Notificaciones automáticas

El dispositivo envía un SMS automático a **los dos números autorizados** (a diferencia de las respuestas a comandos/`STA`, que van solo a quien escribió) cuando:

- **Se enciende/reinicia** ("Device booted up").
- **Se conecta a MQTT** ("MQTT connected") — tanto la primera vez como cada vez que se reconecta tras un corte.
- **Pierde la conexión a internet** ("Connection lost").
- **Se desactiva la conexión con `NET0`** ("MQTT disabled via NET0...").

Además, apenas se conecta, el dispositivo publica "Connected and ready for commands" en el tema de log de MQTT, para saber exactamente cuándo empezar a enviar comandos por MQTT.

**Nota**: el SMS "MQTT connected" indica que la conexión se logró en ese momento, pero enviarlo por SMS obliga al dispositivo a interrumpir brevemente esa misma conexión para poder mandarlo — por eso es normal ver, justo después de ese SMS, un par de mensajes de conexión/desconexión seguidos en el log mientras se restablece solo. El mensaje "Connected and ready for commands" en `columna/log` es la señal confiable de que ya se puede enviar comandos, no el SMS.

**Importante**: si envían un comando o `STA` por SMS, la respuesta llega **solo al número que lo envió**, no a ambos.

Esto permite monitorear el estado de conectividad sin necesidad de estar revisando MQTT todo el tiempo. Cada mensaje (notificaciones, respuestas a comandos, reportes de estado) incluye además la fecha y hora al comienzo, para poder ordenar los eventos.

## Casos de prueba sugeridos

1. **Cambio de frame**: enviar `FRM5` y verificar que se muestre el frame correspondiente. Probar un valor fuera de rango (ej. `FRM999`) y verificar que se rechace sin cambios.
2. **Brillo**: enviar `BRI30`, verificar que baje el brillo. Probar un valor inválido (ej. `BRI150`) y verificar que se rechace.
3. **Parpadeo**: enviar `BLK300`, verificar que el frame actual parpadee. Enviar `BLK0` y verificar que se desactive.
4. **Rotación**: enviar `ROT100`, verificar el efecto de marquesina. Enviar `ROT0` y verificar que se detenga.
5. **Inversión**: con rotación activa, enviar `INV` y verificar que cambie el sentido.
6. **Reanudar automático**: tras cualquier comando manual, enviar `AUT` y verificar que el dispositivo retome los cambios de frame automáticos, conservando el brillo/parpadeo/rotación configurados.
7. **Estado por MQTT**: enviar `STA` y verificar que se reciba un reporte de estado.
8. **Estado por SMS**: enviar `STA` al número del dispositivo y verificar la respuesta con el estado completo.
9. **Comando de respaldo por SMS**: con el dispositivo sin conexión a internet, enviar un comando (ej. `FRM3`) por SMS y verificar la respuesta corta (`OK` o `ERR`) y el cambio real en el dispositivo.
10. **Restricción de números**: enviar un comando por SMS desde un número no autorizado y verificar que no haya respuesta ni cambio.
11. **Aviso de conexión**: provocar (o esperar) un corte de conexión a internet y verificar que llegue el SMS de aviso; restablecer la conexión y verificar el SMS de confirmación.
12. **Aviso de encendido**: reiniciar el dispositivo (o darle energía) y verificar que llegue el SMS "Device booted up".
13. **Bloqueo/desbloqueo remoto**: con el dispositivo conectado, enviar `NET0` por MQTT y verificar que se corte la conexión (dejará de responder por MQTT). Luego enviar `NET1` por SMS y verificar que se reconecte en pocos segundos.
14. **Modo ping-pong**: enviar `PPG1` y verificar que unos pixeles empiecen a rebotar de un extremo al otro de la tira. Probar `ROT100` (más rápido) y `ROT1000` (más lento). Probar `PPCFF0000` (pelotita roja) y `PPK0000FF` (fondo azul). Enviar `PPG0` y verificar que vuelva a mostrarse lo que había antes. Enviar `AUT` y verificar que el modo ping-pong se desactive y retome el modo automático.
15. **Restaurar escenario anterior**: con el modo automático corriendo, enviar `FRM5` (o `PPG1`/`FIL1`) y luego `BRI30`/`ROT200` para modificarlo. Enviar `CLR` y verificar que vuelva exactamente al estado de antes del `FRM5`/`PPG1`/`FIL1` (no al estado justo antes del `BRI30`/`ROT200`). Enviar `CLR` de nuevo y verificar que se rechace (no hay nada guardado).
16. **Modo relleno**: enviar `FIL1` y verificar que los píxeles se enciendan de a uno hasta llenar toda la tira, y que luego vuelva a apagarse todo y arranque de nuevo. Probar `ROT100` (más rápido) y `ROT1000` (más lento) -- sin enviar `ROT`, el ritmo por defecto es 200ms. Probar `PPCFF0000` (píxeles rojos). Enviar `INV` a mitad de un ciclo y verificar que el relleno salte a rellenarse desde el otro extremo. Enviar `FIL0` y verificar que vuelva a mostrarse lo que había antes. Enviar `AUT` y verificar que el modo relleno se desactive y retome el modo automático.
17. **Modos mutuamente excluyentes**: con `PPG1` activo, enviar `FIL1` y verificar que el ping-pong se detenga y arranque el relleno (no ambos a la vez). Repetir en el otro sentido (`FIL1` y luego `PPG1`), y también con `SCR1`.
18. **Entrada de habilitación y `OVR`**: con la entrada física desconectada/inactiva, verificar que las tiras RGB y la luminaria permanezcan apagadas sin importar el frame/brillo configurado. Enviar `OVR1` y verificar que se enciendan igual. Enviar `OVR0` con la entrada todavía inactiva y verificar que se vuelvan a apagar. Puentear la entrada a masa (activarla) y verificar que las salidas funcionen con normalidad sin necesidad de `OVR1`. Confirmar con `STA` que el reporte refleja correctamente el estado habilitado/deshabilitado y el override en cada paso.
