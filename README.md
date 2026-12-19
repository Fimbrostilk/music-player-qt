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
- **Motor de audio audiófilo nativo para Linux** (*Reproducción → Motor de audio, DAC y Ecualizador...*):
  - **PipeWire Nativo (`libpipewire-0.3`)**: ajuste dinámico de frecuencia de muestreo nativa (`44.1 / 48 / 88.2 / 96 / 176.4 / 192 / 384 kHz`) y enrutamiento directo al DAC USB o nodo PipeWire deseado (permitiendo omitir EasyEffects si se desea).
  - **ALSA Directo Exclusivo (`hw:X,Y`)**: acceso directo al hardware DAC sin mezclador del sistema, suspendiendo y restaurando automáticamente el sink correspondiente de PipeWire al reproducir, pausar o detener.
  - **Modo Bit-Perfect**: pipeline PCM entero (`S32_LE` / `S24_3LE` / `S16_LE`) con bypass automático de EQ, ReplayGain y volumen por software.
  - **Reproducción Gapless**: transición continua sin pausas entre pistas consecutivas.
  - **Ecualizador gráfico de 10 bandas (64-bit IIR biquad)** con 9 preajustes, preamplificador, limitador suave y **ReplayGain** (Track / Album + protección de picos).
  - **Resampling de alta precisión** seleccionable (**SoXR VHQ 28-bit**, FFmpeg Alta, Rápida) y **control de volumen por hardware del DAC (ALSA Mixer)**.
  - **Ruta de señal en vivo (Signal Path)**: lectura directa del kernel (`/proc/asound/cardX/pcmYp/sub0/hw_params` y `stream0`) mostrando formato PCM real, frecuencia, buffer/period y verificación de estado *Bit-Perfect*.
- **Playlists y cola de reproducción**: crear/renombrar/eliminar playlists, importar y exportar `.m3u` / `.m3u8` (escritorio), reordenar cola y guardar cola como playlist.
- **Integración con el sistema**:
  - **Linux**: MPRIS2 (`Qt6DBus`) para controles multimedia de KDE Plasma, atajos de teclado y pantalla de bloqueo, iconos adaptativos al tema del sistema y opción para ocultar barras de desplazamiento (*Ver → Ocultar barras de desplazamiento*).
  - **Windows / respaldo multiplataforma**: compatibilidad completa mediante `Qt6Multimedia`.
  - **Android 7.0+**: `ForegroundService` + `MediaSession` + notificación `MediaStyle` con carátula, pausa automática al desconectar auriculares y reproducción con pantalla apagada (`WakeLock`).
- **Letras sincronizadas (`.lrc`)**: desplazamiento automático siguiendo la canción, toque/clic en cualquier línea para saltar a ese instante, soporte para letras incrustadas o `.txt`.
- **Visualizador FFT en vivo**: analizador de espectro con picos, forma de onda (osciloscopio) y modo combinado (en escritorio vía `QAudioBufferOutput` y en Android vía `android.media.audiofx.Visualizer` + FFT C++).

## Compilación en Escritorio (Linux / Windows)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
./build/music-player-qt
```
