# KVita

Cliente **no oficial** de [Kick](https://kick.com) para **PS Vita** (homebrew): directos hasta 720p60 con decodificación por hardware, VODs, chat en tiempo real con emotes, favoritos, modo podcast, drops y predicciones con tu cuenta.

**[⬇️ Descargar KVita.vpk](https://github.com/Daezepam/KVita/releases/latest)**

<p align="center">
  <img src="docs/screenshots/favoritos.png" alt="KVita en PS Vita: pantalla de favoritos" width="720">
</p>

> ### ⚠️ Aviso
> - KVita es un proyecto **hecho por fans, con fines ilustrativos y educativos**. **No está asociado, respaldado ni patrocinado por Kick** ni por Sony. "Kick" es una marca de su respectivo dueño.
> - **No busca monetizarse**: es gratuito, sin anuncios ni donaciones, y no recoge datos de nadie.
> - Usa APIs **no documentadas** de Kick que pueden cambiar o dejar de funcionar en cualquier momento.
> - La parte de cuenta (escribir en el chat, drops, predicciones) usa la **sesión de tu navegador**, algo que Kick no ofrece de forma oficial. **Úsalo bajo tu propio riesgo**: Kick podría limitar o suspender cuentas que usen clientes no oficiales.
> - El software se entrega "tal cual", sin garantías (ver [LICENSE](LICENSE)).

*English: KVita is an unofficial, fan-made, non-commercial Kick client for the PS Vita, made for illustrative and educational purposes. It is not affiliated with, endorsed or sponsored by Kick. It uses undocumented APIs and your browser session for account features: use it at your own risk.*

---

## Funciones

- **Directos** en 360p, 480p o 720p (hasta 60 fps) con el decodificador de video de la consola. Calidad preferente en Ajustes y cambio rápido dentro de cada directo.
- **VODs**: en un canal offline, △ abre sus videos guardados (con miniatura, duración y vistas). Saltos de ±1 min y ±5 min con barra de progreso.
- **Chat en tiempo real** con colores, insignias y emotes; tus menciones se resaltan. Con cuenta vinculada puedes **escribir**, con un **teclado propio** (QWERTY con Ñ y acentos) y los **emotes del canal, globales y emoji**. Si Kick rechaza un mensaje (solo seguidores, modo lento…), la app te dice por qué.
- **Modo podcast**: solo audio, con salvapantallas que cuida las pantallas OLED, y chat opcional.
- **Temporizador** para detener el directo (15/30/60/90 min).
- **Favoritos** en lista o cuadrícula con miniaturas, ordenados (primero los que están en vivo, luego A-Z), historial de búsqueda y **avisos** cuando un favorito empieza directo.
- **Pantalla táctil** en toda la app (tocar abre, deslizar mueve la lista, los avisos del pie se pueden tocar) y **panel trasero** como L2 / R2.
- **Cuenta de Kick** (opcional): foto de perfil, cargar los canales que sigues a Favoritos, **drops** (progreso y reclamar) y **predicciones** (ver y apostar puntos del canal).
- **Temas** oscuro o claro y 5 colores de acento.
- 7 idiomas: español, inglés, portugués, francés, alemán, italiano y ruso.

## Instalación

1. Necesitas una PS Vita o PS TV con **HENkaku / Ensō** y **VitaShell**.
2. Descarga `KVita.vpk` de la [**última versión en Releases**](https://github.com/Daezepam/KVita/releases/latest).
3. Cópialo a la consola e instálalo con VitaShell.

Los datos se guardan en `ux0:data/kvita/` (favoritos, historial, ajustes, caché y, si la vinculas, tu cuenta). Si usabas una versión anterior que guardaba en `ux0:data/kickvita/`, se migran solos la primera vez.

## Vincular tu cuenta de Kick (opcional)

KVita funciona sin cuenta para ver directos y leer el chat. Para escribir, drops y predicciones:

1. En la Vita: **SELECT** (Ajustes) → **CUENTA DE KICK** → ✕. Aparece una dirección (`http://192.168.x.x:8080/`) y un QR.
2. Con el PC o el móvil **en la misma Wi-Fi**, abre esa dirección.
3. En el PC, con tu sesión iniciada en kick.com: **F12** → pestaña **Aplicación** → **Cookies** → `https://kick.com`. Copia el valor de **`session_token`** y pégalo en la página.
4. La Vita mostrará *"VINCULADA COMO @tuusuario"*.

### Seguridad de tu cuenta — léelo

- El `session_token` **da acceso a tu cuenta**. No lo compartas ni lo pegues en ningún otro sitio.
- Se guarda **sin cifrar** en `ux0:data/kvita/account.json`. Quien tenga tu tarjeta de memoria podría usarlo.
- La página de vinculación funciona **solo mientras esa pantalla está abierta** y va **sin cifrar por tu red local**: vincula únicamente en una Wi-Fi de confianza, nunca en una pública.
- Si crees que tu token se filtró, **cierra sesión en kick.com**: deja de valer al momento. Luego vuelve a vincular.
- Para quitar la cuenta de la Vita: Ajustes → **CERRAR SESIÓN**.
- El **log de depuración** viene apagado. Si lo activas para reportar un fallo, revísalo antes de compartirlo y **nunca compartas un volcado `.psp2dmp`**: es una copia de la memoria y puede contener tu sesión.

## Controles

**Favoritos / listas**

| Botón | Acción |
|---|---|
| ✕ | Ver el canal |
| △ | Quitar de favoritos (en resultados: añadir) |
| □ | Buscar canal |
| L | Cambiar entre lista y cuadrícula |
| R | Actualizar |
| SELECT | Ajustes |
| ○ | Volver |

Con la pantalla táctil: tocar una tarjeta o fila la abre, deslizar mueve la selección y tocar la barra de búsqueda o un aviso del pie hace lo mismo que su botón. En el panel trasero, las esquinas superiores son **L2 / R2** (subir / bajar 3).

**Viendo un directo**

| Botón | Acción |
|---|---|
| ✕ o tocar el video | Pausa / reanudar |
| □ / L2 trasero | Mostrar / ocultar el chat |
| △ | Modo podcast (solo audio) / volver al video |
| R / R2 trasero | Escribir en el chat (con cuenta vinculada) |
| L | Panel de predicción (↑↓ opción, ◄► cantidad, ✕ apostar) |
| SELECT | Calidad solo para este directo (360p → 480p → 720p) |
| START | Temporizador (15 → 30 → 60 → 90 min → apagado) |
| ○ | Volver |

**Canal offline y VODs**

| Botón | Acción |
|---|---|
| △ (pantalla de canal offline) | Ver los videos guardados del canal |
| ← → / L2 R2 traseros | Saltar ±1 minuto |
| L / R | Saltar ±5 minutos |
| △ | Modo podcast |
| SELECT | Calidad |
| ○ | Volver a la lista de videos |

Los saltos seguidos se juntan: el video se recarga una sola vez cuando dejas de pulsar.

**Teclado (búsqueda y chat)**

| Botón | Acción |
|---|---|
| Cruceta / tocar | Elegir tecla |
| ✕ | Escribir (mantén medio segundo en una vocal para el acento) |
| □ | Borrar |
| △ | Espacio |
| L | Mayúsculas |
| R | Letras ↔ números y símbolos |
| SELECT o tecla `:)` | Emotes (en el chat; L / R cambia de pestaña) |
| START | Enviar / buscar |
| ○ | Cerrar |

## Compilar

Probado en Windows con **MSYS2 + [VitaSDK](https://vitasdk.org)** (GCC 15).

1. Instala VitaSDK y sus paquetes (`vdpm`): vita2d, libcurl, mbedtls, libpng, libjpeg-turbo, libwebp, freetype, zlib, zstd, bzip2, lame, mpg123, libogg, libvorbis, flac, opus.
2. Compila **FFmpeg 7.0** para la Vita:
   ```bash
   wget https://ffmpeg.org/releases/ffmpeg-7.0.tar.xz
   tar xf ffmpeg-7.0.tar.xz && cd ffmpeg-7.0
   cp ../tools/ffmpeg/configure_vita.sh . && bash configure_vita.sh
   make -j4 && make install        # se instala en $VITASDK/arm-vita-eabi
   ```
3. En la carpeta del proyecto:
   ```bash
   make clean && make
   ```
   Sale `KVita.vpk`. Con `make DEV=1` sale `KVitaDev.vpk`, una versión de pruebas que se instala aparte (TITLE_ID `KVIT00002`, datos en `ux0:data/kvita-dev/`).

Los textos de la interfaz están en `tools/strings.py`. Si los cambias, regenera `src/i18n.c` con `python3 tools/gen_i18n.py`.

## Cómo se hizo

KVita se desarrolló con ayuda de **inteligencia artificial**, principalmente **[Claude](https://claude.ai) (Anthropic)**, que escribió gran parte del código, la interfaz y la documentación a partir de las ideas, maquetas, pruebas y decisiones del autor. Todo se compiló y se probó en una PS Vita real, y cada función se ajustó según esas pruebas.

## Reconocimientos

KVita no existiría sin estos proyectos:

- **[KickVita](https://github.com/korochi0w0/KickVita)** (MIT): referencia principal para el chat por historial, la sesión web de Kick y el seguimiento de drops.
- **[Vita IPTV](https://github.com/emrhky/VitaIPTV)** (MIT, emrhky): la secuencia del decodificador de video por hardware en HD, probada en consola, en la que se basa `src/hw_avcdec.c`.
- **[QR Code generator](https://github.com/nayuki/QR-Code-generator)** (MIT, Project Nayuki): el QR de la pantalla de vinculación.
- **[Montserrat](https://github.com/JulietaUla/Montserrat)** (SIL OFL 1.1, Julieta Ulanovsky y colaboradores): la tipografía.
- **[FFmpeg](https://ffmpeg.org)**, **[vita2d](https://github.com/xerpi/libvita2d)** y el **[VitaSDK](https://vitasdk.org)** con sus librerías (libcurl, Mbed TLS, libwebp, libpng, libjpeg-turbo, FreeType, zlib…).
- **Claude (Anthropic)**, asistente de IA con el que se programó la mayor parte del proyecto.
- La comunidad homebrew de PS Vita.

## Licencias

- El código propio de KVita se publica bajo la licencia **[MIT](LICENSE)**.
- **FFmpeg** se usa bajo la **GNU LGPL v2.1 o posterior** ([texto](assets/licenses/FFmpeg-LGPL-2.1.txt)):
  - Versión **7.0**, compilada **sin** `--enable-gpl` ni `--enable-nonfree` (opciones exactas en [`tools/ffmpeg/configure_vita.sh`](tools/ffmpeg/configure_vita.sh)).
  - Va **enlazado de forma estática** dentro de `eboot.bin`. Para cumplir la LGPL, el código completo de KVita está en este repositorio: puedes volver a compilarlo con otra versión o una versión modificada de FFmpeg siguiendo *Compilar*.
  - Código fuente de FFmpeg 7.0: <https://ffmpeg.org/releases/ffmpeg-7.0.tar.xz>.
- El resto de licencias de terceros están en [`assets/licenses/`](assets/licenses/) (incluidas también dentro del `.vpk`, en `licenses/`) y en [`assets/font_LICENSE_OFL.txt`](assets/font_LICENSE_OFL.txt).
