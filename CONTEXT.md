# Contexto del proyecto: `music-player-qt`

Documento de referencia rápida para proporcionar contexto en futuras conversaciones.

## Resumen general

- **Ruta local**: `/home/angel/Programs/music-player-qt`
- **Repositorio GitHub**: `https://github.com/Fimbrostilk/music-player-qt` (rama `main`, última Release: **`v1.3.0`**)
- **Lenguaje / Stack**: C++20, CMake ≥ 3.20, Qt 6 (Escritorio: **Qt Widgets**; Android: **Qt Quick / QML**), SQLite (`Qt6::Sql`), TagLib 2, `Qt6::Multimedia`.
- **Extras en Linux**: `Qt6::DBus` (MPRIS2) y motor audiófilo nativo (`libpipewire-0.3`, `libasound`, `libavformat`, `libavcodec`, `libavutil`, `libswresample` + SoXR).
- **Entorno de desarrollo**:
  - Sistema: EndeavourOS (KDE Plasma, tema oscuro púrpura), PipeWire 1.6+, FFmpeg 9.x compilado con `--enable-libsoxr`.
  - DACs USB de pruebas: `CX31993 384Khz HIFI AUDIO (hw:0,0)` (hasta 384 kHz, `S16_LE`/`S24_3LE`/`S32_LE`, mixer `PCM`) y `Sound Blaster Play! 3 (hw:2,0)` (hasta 96 kHz, `S16_LE`/`S24_3LE`, mixer `Speaker`).
  - Biblioteca de música de pruebas: `/run/media/angel/White/music`.
  - Dispositivo Android de pruebas: Samsung Galaxy S6 Edge Verizon (`SM-G925V`, Android 7.0 Nougat, API 24, `arm64-v8a`, sin custom ROM).

## Arquitectura y mapa de archivos

### 1. Núcleo compartido (`music_core`, librería estática para Escritorio, Android y Tests)

Definido en `CMakeLists.txt`.

- `src/models/`:
  - `Track.h/.cpp`: estructuras `Track`, `Playlist`, `RepeatMode` y helpers de formato.
- `src/core/`:
  - `LibraryDatabase.h/.cpp`: base de datos SQLite (`tracks`, `playlists`, `playlist_tracks`, `library_folders`), importación y exportación `.m3u`/`.m3u8`. Agrupa álbumes por `COALESCE(NULLIF(album_artist, ''), artist)` con `COLLATE NOCASE` para evitar fragmentar álbumes con colaboraciones.
  - `LibraryScanner.h/.cpp`: escaneo recursivo en segundo plano (`QtConcurrent`) que solo reindexa archivos nuevos o modificados.
  - `MetadataReader.h/.cpp`: lectura de metadatos con TagLib 2 (incluye `ALBUMARTIST`, extracción y caché de carátulas incrustadas y respaldo en `cover.jpg`/`folder.jpg`).
  - `LyricsParser.h/.cpp`: parser de `.lrc` sincronizados (con `[offset:]` y múltiples marcas de tiempo por línea) y texto plano.
  - `PlayerController.h/.cpp`: cola, shuffle, repeat, volumen/mute, selección de dispositivo y puente transparente entre `LinuxAudioEngine` (cuando `HAVE_LINUX_AUDIO_ENGINE` está definido y el backend no es `QtMultimedia`) y `QMediaPlayer` (Windows, Android y respaldo).
  - `MprisAdaptor.h/.cpp`: integración MPRIS2 (`Qt6::DBus`) para KDE Plasma y pantalla de bloqueo.
- `src/audio/` (**Motor audiófilo nativo Linux**):
  - `AudioConfig.h/.cpp`: `AudioEngineSettings` (persistencia `QSettings`), `EqualizerSettings`, `AlsaCardInfo`, `PipeWireSinkInfo`, `SignalPathInfo`.
  - `AudioDsp.h/.cpp`: ecualizador gráfico de 10 bandas (`31 Hz–16 kHz`) IIR biquad en `double` (Direct Form II Transposed), 9 preajustes, preamp, ReplayGain, volumen por software, limitador suave por encima de `0.985` y bypass bit-exacto en modo Bit-Perfect.
  - `LinuxHardwareProbe.h/.cpp`: enumeración de tarjetas ALSA `hw:X,Y`, parsers puros de `/proc/asound/cardX/stream0`, `/proc/asound/cardX/pcmYp/sub0/hw_params` y `pw-metadata clock.allowed-rates`, enumeración y suspensión/reanudación de sinks PipeWire (`pactl`), y control de mezclador hardware ALSA (`snd_mixer_*`).
  - `FfmpegDecoder.h/.cpp` *(compilado solo cuando `HAVE_LINUX_AUDIO_ENGINE=1`)*: decodificación directa a `Int32` (Bit-Perfect) o `Float32` (DSP), tags ReplayGain (`Track`/`Album` + `R128` de Opus con protección de picos) y resampling seleccionable (`SoXR VHQ 28-bit` / FFmpeg Alta / Rápida).
  - `LinuxAudioEngine.h/.cpp` *(compilado solo cuando `HAVE_LINUX_AUDIO_ENGINE=1`)*: hilo dedicado con salidas **PipeWire Nativo** (`PW_KEY_NODE_RATE` dinámico + `PW_KEY_TARGET_OBJECT` para enrutar directo al DAC omitiendo EasyEffects) y **ALSA Directo Exclusivo (`hw:X,Y`)** (`S32_LE`/`S24_3LE`/`S24_LE`/`S16_LE`), **Gapless** (precarga 5 s antes del final y transición continua muestra-a-muestra), tap de audio para el visualizador y `SignalPathInfo` en vivo.

### 2. Interfaz de Escritorio (`src/ui/`)

- `MainWindow.h/.cpp`:
  - Navegación por *Todas las canciones*, *Artistas*, *Álbumes*, *Favoritos*, playlists y buscador en tiempo real.
  - Vistas de álbumes al estilo Dolphin: *Iconos*, *Compacta* y *Detallada* (tabla de una sola línea con miniatura, artista, año, pistas y duración).
  - Opción para ocultar scrollbars (*Ver → Ocultar barras de desplazamiento*) e iconos adaptativos al tema de KDE Plasma.
  - Diálogo de 2 pestañas *Motor de audio, DAC y Ecualizador* (*Reproducción → Motor de audio, DAC y Ecualizador...* o clic en la barra de estado):
    - Pestaña 1: selector de motor/DAC, Bit-Perfect, Gapless, volumen Hardware/Software, calidad SoXR y **Ruta de señal en vivo (Signal Path)** actualizada cada 1 s desde `/proc/asound`.
    - Pestaña 2: ecualizador de 10 bandas + preamp + preajustes en tiempo real y ReplayGain.
- `VisualizerWidget.h/.cpp`: analizador FFT de espectro con picos, forma de onda y modo combinado.
- `LyricsWidget.h/.cpp`: visor de letras sincronizadas con salto por clic.

### 3. Port Android 7.0+ (`src/mobile/` y `android/`)

- `src/mobile/MobileBackend.h/.cpp`, `src/mobile/AndroidBridge.h/.cpp`, `src/mobile/qml/Main.qml`.
- `android/src/org/fimbrostilk/musicplayerqt/PlaybackService.java`: `ForegroundService`, `MediaSession`, notificación `MediaStyle` con carátula, `WakeLock`, pausa al desconectar auriculares y captura de audio vía `android.media.audiofx.Visualizer` + FFT C++.

### 4. Tests y CI/CD

- `tests/test_music_core.h/.cpp`: 11 pruebas (`QtTest`): parser LRC, CRUD SQLite, agrupación de álbumes con colaboraciones, playlists/M3U, cola/shuffle/repeat, `AudioDsp` (bypass Bit-Perfect, EQ y limitador), parsers de `/proc/asound` + PipeWire, y `FfmpegDecoder` + resampling SoXR.
- `.github/workflows/release.yml`: en cada push a `main` o tag `v*` compila y publica:
  - **Linux (`x86_64` AppImage)**: Qt 6.8.3 + motor nativo Linux (PipeWire, ALSA, FFmpeg).
  - **Windows (`x64` Portable ZIP)**: MSYS2 UCRT64 + `Qt6Multimedia`.
  - **Android 7.0+ (`arm64-v8a` APK)**: Qt 6.4.3 + NDK r23b + API 24/31 (`QT_ANDROID_VERSION_CODE = 4` en `v1.3.0`).

## Compilación y pruebas locales

```bash
cd /home/angel/Programs/music-player-qt
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
./build/music-player-qt
```

## Convenciones y detalles importantes (para no reintroducir bugs)

- **Advertencias**: compila con `-Wall -Wextra -Wpedantic` (mantener 0 warnings).
- **Compatibilidad multiplataforma**: todo código dependiente de FFmpeg/PipeWire/libasound va protegido bajo `#ifdef HAVE_LINUX_AUDIO_ENGINE` para no romper Windows ni Android.
- **Compatibilidad FFmpeg 6.x (CI Ubuntu 24.04) y 9.x (EndeavourOS)**: usar siempre la API moderna (`AVChannelLayout`, `ch_layout`, `swr_alloc_set_opts2`, `avcodec_free_context`) y manejar de forma segura la posible ausencia de `libsoxr`.
- **ALSA Directo Exclusivo**: siempre restaurar (`suspendPipeWireSink(..., false)`) el sink de PipeWire al pausar, detener, cambiar de backend, ocurrir error o cerrar la aplicación.
- **Qt 6.4 en Android (`Main.qml`)**: evitar `StackLayout` con `Repeater` dinámico (usar `Item` con `visible:`) y **no** pasar `-DQT_ANDROID_SDK_BUILD_TOOLS_REVISION` a CMake en CI (rompe la autodetección de `Qt6AndroidMacros.cmake`).
- **SQLite en bucles**: usar `bindValue(i, ...)` con `QString` no nulo en lugar de `addBindValue()`.
- **Diálogos Qt con `QLabel` multilínea**: configurar `QFormLayout::AllNonFixedFieldsGrow`, `setWordWrap(true)`, `setSizePolicy(Expanding, Minimum)` y `adjustSize()` para evitar recortes verticales.
- **Tema KDE**: respetar la paleta nativa del sistema (`QPalette`), sin colores fijos que choquen con temas oscuros/púrpura.
