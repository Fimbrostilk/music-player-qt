# Music Player Qt

Reproductor de música nativo en **C++20 y Qt 6**, para **Linux** (Qt Widgets + KDE Plasma / MPRIS2), **Windows** (Qt Widgets portable) y **Android 7.0+** (Qt Quick / QML táctil + servicio en segundo plano).

![Music Player Qt en KDE Plasma — Vista detallada de álbumes y salida Bit-Perfect](screenshots/music-player-qt-1.png)

![Motor de audio, DAC y Ruta de señal en vivo (Signal Path)](screenshots/music-player-qt-2.png)

## Descarga (Releases)

Descarga la última versión lista para usar desde la sección [Releases](https://github.com/Fimbrostilk/music-player-qt/releases):

- **Linux (`x86_64`)**: `music-player-qt-vX.Y.Z-linux-x86_64.AppImage` (`chmod +x` y ejecutar).
- **Windows (`x64`)**: `music-player-qt-vX.Y.Z-windows-x64.zip` (descomprimir y ejecutar `music-player-qt.exe`).
- **Android 7.0+ (`arm64-v8a`, API 24+)**: `music-player-qt-vX.Y.Z-android7-arm64-v8a.apk` (compatible desde Android 7.0 Nougat en dispositivos como el Samsung Galaxy S6 Edge).

## Funcionalidades

- **Biblioteca musical en SQLite** con escaneo recursivo en segundo plano (solo reindexa archivos nuevos o modificados).
- **Lectura rápida de metadatos y carátulas con TagLib 2**: soporte para MP3, FLAC, Opus, OGG, M4A/AAC, WAV, WavPack, WMA, APE y AIFF, incluyendo extracción y caché de carátulas incrustadas (con respaldo en `cover.jpg` / `folder.jpg`).
- **Navegación cómoda**: vistas por *Todas las canciones*, *Artistas*, *Álbumes* (modos *Iconos*, *Compacta* y *Detallada* de una sola línea al estilo Dolphin), *Favoritos* y buscador instantáneo.
- **Motor de audio audiófilo nativo unificado para Linux y Windows** (*Reproducción → Motor de audio, DAC y Ecualizador...*):
  - **Linux — PipeWire Nativo (`libpipewire-0.3`) y ALSA Directo Exclusivo (`hw:X,Y`)**: frecuencia nativa dinámica (`44.1–384 kHz`), reserva D-Bus `ReserveDevice1` y monitoreo en vivo de `/proc/asound`.
  - **Windows — WASAPI Compartido y WASAPI Exclusivo**: acceso directo al DAC sin mezclador de Windows (Event-driven con prioridad *Pro Audio* MMCSS y respaldo automático Push), detección de conexión/desconexión USB en vivo (`IMMNotificationClient`), sondeo real de formatos/frecuencias nativas del DAC y control de volumen Endpoint/Hardware (`IAudioEndpointVolume`).
  - **Modo Bit-Perfect**: pipeline PCM entero (`S32_LE` / `S24_IN_32` / `S24_3LE` / `S16_LE`) con bypass automático de EQ, ReplayGain y volumen por software.
  - **Reproducción Gapless**: transición continua muestra-a-muestra sin pausas entre pistas consecutivas.
  - **Ecualizador gráfico de 10 bandas (64-bit IIR biquad)** con 9 preajustes, preamplificador, limitador suave y **ReplayGain** (Track / Album + protección de picos).
  - **Resampling de alta precisión** seleccionable (**SoXR VHQ 28-bit**, FFmpeg Alta, Rápida) y **Ruta de señal en vivo (Signal Path)** con verificación de estado *Bit-Perfect*.
- **Playlists y cola de reproducción**: crear/renombrar/eliminar playlists, importar y exportar `.m3u` / `.m3u8` (escritorio), reordenar cola y guardar cola como playlist.
- **Integración con el sistema, apariencia e idiomas**:
  - **Linux**: MPRIS2 (`Qt6DBus`) para controles multimedia de KDE Plasma, atajos de teclado y pantalla de bloqueo; respeta el tema, acento y tipografía nativos de Qt/KDE por defecto, con diálogo *Ver → Apariencia...* para elegir entre el tema del sistema o temas populares de KDE Plasma (**Breeze Dark/Light**, **Catppuccin Mocha/Latte**, **Nordic**, **Dracula**, **Sweet**, **Gruvbox Dark**, **Tokyo Night**), además de color de acento, tipografía y barras de desplazamiento.
  - **Windows**: motor audiófilo nativo WASAPI + respaldo `Qt6Multimedia`, integración nativa con el **Centro de Control de Windows 11**, pantalla de bloqueo y teclas multimedia (**SMTC** con título, artista, álbum, carátula y línea de tiempo), fuentes Open Source embebidas (**0xProto Nerd Font** por defecto para interfaz e íconos, más *JetBrains Mono*, *Fira Code* e *IBM Plex Mono*) y todos los temas populares de KDE Plasma y color de acento personalizable desde *Ver → Apariencia...*.
  - **Idiomas**: **Español** e **English** (detección automática del sistema o cambio manual desde *Ver → Idioma / Language* o *Ver → Apariencia...*).
  - **Android 7.0+**: `ForegroundService` + `MediaSession` + notificación `MediaStyle` con carátula, pausa automática al desconectar auriculares y reproducción con pantalla apagada (`WakeLock`).
- **Letras sincronizadas (`.lrc`)**: desplazamiento automático siguiendo la canción, toque/clic en cualquier línea para saltar a ese instante, soporte para letras incrustadas o `.txt`.
- **Visualizador FFT en vivo**: analizador de espectro con picos, forma de onda (osciloscopio) y modo combinado (en escritorio vía `QAudioBufferOutput` y en Android vía `android.media.audiofx.Visualizer` + FFT C++).

## Compilación en Escritorio (Linux / Windows)

### Linux
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
./build/music-player-qt
```

### Windows (MSYS2 UCRT64)
Instala [MSYS2](https://www.msys2.org/) y, desde una terminal **MSYS2 UCRT64**, instala las dependencias y compila:
```bash
pacman -Sy --needed \
  mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-qt6-base \
  mingw-w64-ucrt-x86_64-qt6-multimedia mingw-w64-ucrt-x86_64-qt6-svg \
  mingw-w64-ucrt-x86_64-qt6-tools mingw-w64-ucrt-x86_64-taglib \
  mingw-w64-ucrt-x86_64-ffmpeg

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
./build/music-player-qt.exe
```

> En Windows la aplicación incluye fuentes Open Source embebidas (**0xProto Nerd Font** por defecto, además de *JetBrains Mono*, *Fira Code* e *IBM Plex Mono*) y temas populares de KDE Plasma seleccionables desde *Ver → Apariencia...*.
