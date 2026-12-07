# Guía: grabar y probar las columnas

Esta guía explica, paso a paso, cómo grabar las 5 unidades de la prueba y cómo
comprobar que funcionan juntas. No hace falta saber programar: vas a copiar
comandos y leer lo que aparece en pantalla.

**Regla de oro:** si algo no sale como dice la guía, no improvises. Anotá qué
pasó (una foto de la pantalla sirve) y avisale al responsable.

---

## 1. Qué vas a hacer

1. Preparar la computadora (una sola vez).
2. Grabar las 5 unidades, una por una, y pegarle a cada una su etiqueta.
3. Hacer la prueba de arranque con una placa.
4. Armar las 5 unidades juntas y hacer la prueba de la instalación.
5. Mandarle los resultados al responsable.

Las 5 unidades de la prueba son:

| Etiqueta | Qué es |
|---|---|
| `INST 1 · G01 · U00 · MASTER · 100` | El **master**: tiene el módem (con chip y antena). Manda sobre las demás. |
| `INST 1 · G01 · U01 · SLAVE · 100` | Slave 1 |
| `INST 1 · G01 · U02 · SLAVE · 100` | Slave 2 |
| `INST 1 · G01 · U03 · SLAVE · 100` | Slave 3 |
| `INST 1 · G01 · U04 · SLAVE · 100` | Slave 4 |

---

## 2. Qué necesitás

- Una computadora (Windows, Mac o una Raspberry Pi) con conexión a Internet.
- La carpeta `columna-<versión>` que te pasó el responsable (viene en un `.zip`).
- Un cable USB de datos (no solo de carga) para conectar las placas.
- Las 5 unidades **armadas completas**: con su módulo de radio y su antena, y la
  fuente de alimentación conectada. El master además con el módem, su antena y el chip (SIM).
- Etiquetas y un marcador.

---

## 3. Preparar la computadora (una sola vez)

### 3.1 Instalar Python

1. Entrá a <https://www.python.org/downloads/> y descargá la última versión.
2. Instalala.
   - **En Windows:** en la primera pantalla del instalador, marcá la casilla
     **"Add python.exe to PATH"** antes de apretar "Install Now".
   - **En Mac:** seguí el instalador normalmente.

### 3.2 Descomprimir la carpeta

1. Copiá el `.zip` al Escritorio.
2. Hacé doble clic (o clic derecho → "Extraer todo") para descomprimirlo.
3. Te queda una carpeta llamada `columna-<versión>`.

### 3.3 Abrir una terminal en esa carpeta

La terminal es una ventana donde se escriben comandos.

- **Windows:** abrí la carpeta `columna-<versión>`, hacé clic en la barra de
  direcciones de arriba, escribí `cmd` y apretá Enter.
- **Mac:** abrí la app **Terminal**, escribí `cd ` (con un espacio al final),
  arrastrá la carpeta `columna-<versión>` adentro de la ventana y apretá Enter.

### 3.4 Instalar lo necesario

Copiá este comando en la terminal y apretá Enter:

- Windows: `py -m pip install -r requirements.txt`
- Mac: `python3 -m pip install -r requirements.txt`

Esperá a que termine. Si al final dice "Successfully installed", está listo.

> **En toda esta guía:** donde dice `python3`, en **Windows** escribí `py`.
> Por ejemplo, `python3 flash_unit.py` en Windows es `py flash_unit.py`.

### 3.5 Si usás una Raspberry Pi (en lugar de los pasos 3.1 a 3.4)

La Raspberry ya trae Python. En una terminal de la Raspberry, copiá estos
comandos de a uno (el responsable te pasa el link del paquete):

```
cd ~
curl -L -o columna.zip <LINK-DEL-PAQUETE>
unzip -o columna.zip
cd columna-<versión>
python3 -m venv venv
. venv/bin/activate
pip install -r requirements.txt
```

Cada vez que abras una terminal nueva, antes de usar los programas escribí:

```
cd ~/columna-<versión>
. venv/bin/activate
```

Si al grabar dice que no tiene permiso para usar el puerto USB, escribí
`sudo usermod -aG dialout $USER`, reiniciá la Raspberry y volvé a intentar.

---

## 4. Grabar una unidad

Repetí estos pasos para cada una de las 5 unidades. El programa sabe solo cuál
toca grabar: empieza por el master y sigue con los slaves.

1. **Conectá la unidad** a la computadora con el cable USB. La fuente de la
   unidad también tiene que estar conectada.
2. En la terminal escribí:

   ```
   python3 flash_unit.py
   ```

3. El programa te muestra qué unidad va a grabar, por ejemplo:

   ```
   Vas a grabar:  INST 1 · G01 · U00 · MASTER · 100
   ```

   Si es el **MASTER**, revisá que esa unidad tenga el módem con chip y antena.

4. Apretá **Enter**. El programa graba la placa (tarda más o menos un minuto)
   y después la prueba. **No desconectes nada mientras trabaja.**
5. Al final aparece uno de estos dos mensajes:

   - **`✅ RESULTADO: OK`**: escribí en una etiqueta exactamente el texto que
     aparece debajo (por ejemplo `INST 1 · G01 · U00 · MASTER · 100`) y pegala
     en la caja de esa unidad. Desconectá el USB y seguí con la próxima.
   - **`❌ RESULTADO: FALLÓ`**: **no la etiquetes**. Separala, sacale una foto
     a la pantalla y seguí con la próxima. Al final avisale al responsable.

Cuando ya grabaste todas, el programa dice:
"Todas las unidades de la lista ya están grabadas y probadas. ¡Listo!"

### Si una unidad falló y querés reintentarla

Escribí el número de la unidad con `--unidad`. Por ejemplo, para el slave 3:

```
python3 flash_unit.py --unidad 1/1/3
```

### Para revisar una unidad ya grabada (sin borrarla)

```
python3 flash_unit.py --solo-prueba
```

### Qué significa cada línea de la prueba

Cuando la prueba termina, verás líneas como estas:

```
CHECK identity=OK 1/G01/U00
CHECK radio=OK version=0x12
CHECK dio0=OK gpio=32 interrupts
CHECK frames=OK count=23 ...
CHECK modem=OK answered imei=...
CHECK gps=OK present, no fix yet sats=0
CHECK result=PASS
```

| Línea | Qué prueba | Si dice FAIL |
|---|---|---|
| `identity` | Que la unidad sepa quién es | Volvé a grabarla |
| `radio` | Que el módulo de radio responda | Revisar que el módulo de radio esté bien conectado |
| `dio0` | El cable DIO0 entre la radio y la placa (GPIO32) | Revisar ese cable/soldadura. Anotalo y avisale al responsable |
| `frames` | Que tenga las escenas grabadas | Volvé a grabarla |
| `modem` | El master debe tener módem; un slave no | Revisar que sea la unidad correcta (¿le tocaba ser master?) |
| `gps` | Solo informa, nunca da FAIL. En el master: `present` si el GPS (NEO-6M) responde, `absent` si no. En un slave dice `not used` | Si el master debería tener GPS y dice `absent`: revisar el cable del GPS (va al GPIO34). Bajo techo es normal `no fix` |

---

## 5. Prueba de arranque

Esta prueba reinicia una placa muchas veces y cuenta cuántas arranca bien. Hacela
con **una sola** unidad ya grabada (cualquiera), con el módulo de radio puesto.

### 5.1 Prueba automática (no tenés que tocar nada)

Conectá la unidad por USB y escribí:

```
python3 test_boot_cycles.py
```

Tarda unos 10 minutos. Al final dice cuántas veces arrancó bien, por ejemplo
"Arrancó bien 50 de 50 veces".

### 5.2 Prueba manual (desenchufando)

```
python3 test_boot_cycles.py --modo manual
```

El programa te va a pedir 20 veces que **desenchufes toda la alimentación**
(fuente y USB), cuentes hasta 3 y vuelvas a enchufar. Después de enchufar,
apretá Enter y esperá a que diga "arrancó bien".

**Anotá el resultado de las dos pruebas.** Si alguna vez dice "NO ARRANCÓ",
avisale al responsable: es importante.

---

## 6. Prueba de la instalación (las 5 juntas)

### 6.1 Armado

1. Poné las 5 unidades a unos metros una de otra, con el **master en el medio**.
   Si podés, poné las columnas de manera que las veas todas a la vez.
2. Conectá la alimentación de las 5.
3. Esperá **3 minutos**. Al principio pueden parpadear en amarillo: es normal,
   significa que todavía se están conectando. Después todas tienen que mostrar
   la **escena 3**, igual en las 5 (no cambia sola de escena hasta que la
   prueba lo pida).

### 6.2 Correr la prueba

Con la computadora conectada a Internet, escribí:

```
python3 test_installation.py --inst 1 --grupo 1 --unidades 5 --interactivo
```

El programa:

1. Espera a que el master se conecte.
2. Pide el estado de las 5 unidades y te muestra si respondieron.
3. Manda 10 órdenes, una por una. Para cada una te dice **qué tenés que ver**,
   por ejemplo "Una PELOTITA ROJA rebota en todas, en la misma posición".
4. Te pregunta: **"¿Todas las columnas se ven así y cambiaron al mismo tiempo?"**
   Mirá las 5 columnas y respondé `s` (sí) o `n` (no), y apretá Enter.

Prestá atención a esto en cada paso:

- **¿Todas muestran lo mismo?** (mismo dibujo, mismos colores)
- **¿Cambiaron todas juntas?** (no una antes que otra)
- **¿Se mueven al mismo ritmo?** (ninguna adelantada ni atrasada)

Si algo se ve raro, respondé `n` y, si podés, **filmá las columnas con el
celular**: un video corto ayuda muchísimo.

### 6.3 Prueba extra: apagar y prender un slave

Cuando termine la prueba anterior, desenchufá **un slave** (por ejemplo el U02),
esperá 10 segundos y volvé a enchufarlo. En menos de un minuto tiene que volver
a mostrar **exactamente lo mismo que las demás, al mismo ritmo**. Anotá si pasó.

---

## 7. Qué mandarle al responsable

Mandale todo esto por mensaje o mail:

1. El archivo **`registro_grabacion.csv`** (está en la carpeta `columna-<versión>`).
2. El archivo **`informe_prueba_...txt`** que creó la prueba de la instalación.
3. El resultado de las **pruebas de arranque** (por ejemplo "automática 50 de 50,
   manual 20 de 20").
4. Si pasó la prueba de **apagar y prender un slave**.
5. Fotos o videos de cualquier cosa rara.

---

## 8. Problemas frecuentes

| Qué pasa | Qué hacer |
|---|---|
| "No encontré ninguna placa conectada" | Probá otro cable USB (algunos solo cargan) u otro puerto de la computadora. En Windows, puede faltar el driver: avisale al responsable. |
| "No se pudo grabar" | Desconectá y volvé a conectar el USB y repetí. Si sigue, mantené apretado el botón **BOOT** de la placa mientras empieza a grabar. |
| Dice "Wrong boot mode" | Avisale al responsable (puede ser un problema conocido del pin GPIO2). |
| `python3` no se reconoce | En Windows usá `py` en lugar de `python3`. Si tampoco anda, reinstalá Python marcando "Add python.exe to PATH". |
| El master no aparece conectado en la prueba de instalación | Revisá que tenga el chip (SIM) y la antena del módem, y esperá 5 minutos más. |
| Una unidad "no respondió" | Revisá que esté enchufada y que tenga la antena de radio. |
| Las columnas parpadean en amarillo | Se están conectando. Si sigue después de 2 minutos, avisale al responsable. |

---

## 9. Reglas importantes

- **No cambies** el archivo `unidades.csv`.
- **No desconectes** la placa mientras dice "Grabando...".
- **Solo etiquetá** las unidades que dieron **RESULTADO: OK**.
- Escribí la etiqueta **exactamente** como aparece en pantalla: con ella se sabe
  qué grabarle a una unidad de repuesto si alguna se rompe.
- Ante cualquier duda, **preguntá** antes de seguir.
