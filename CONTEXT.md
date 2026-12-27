# Contexto del proyecto: `music-player-qt`

Documento de referencia rápida para proporcionar contexto en futuras conversaciones.

## Resumen general

- **Ruta local**: `/home/angel/Programs/music-player-qt`
- **Repositorio GitHub**: `https://github.com/Fimbrostilk/music-player-qt` (rama `main`, última Release: **`v1.6.0`**)
- **Lenguaje / Stack**: C++20, CMake ≥ 3.20, Qt 6 (Escritorio: **Qt Widgets**; Android: **Qt Quick / QML**), SQLite (`Qt6::Sql`), TagLib 2, `Qt6::Multimedia`.
- **Extras en Linux**: `Qt6::DBus` (MPRIS2) y motor audiófilo nativo (`libpipewire-0.3`, `libasound`, `libavformat`, `libavcodec`, `libavutil`, `libswresample` + SoXR).
- **Extras en Windows**: motor audiófilo nativo WASAPI Compartido/Exclusivo (`ole32`, `avrt`, `uuid`, `ksuser` + FFmpeg/SoXR), fuentes Open Source embebidas (`0xProto Nerd Font` por defecto + íconos Nerd Font en `ThemeIcons`), `FILE_ATTRIBUTE_HIDDEN` en `.music-player-qt.db` y sincronización portable asíncrona no bloqueante.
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
  - `LibraryDatabase.h/.cpp`: base de datos SQLite local (`tracks`, `playlists`, `playlist_tracks`, `library_folders` con `portable_mtime`, esquema v3), importación y exportación `.m3u`/`.m3u8`, y **base de datos portable por carpeta de biblioteca (`<carpeta>/.music-player-qt.db`)**. La BD portable usa `PRAGMA journal_mode = DELETE`, guarda rutas relativas (`rel_path`), favoritos, `play_count`, `last_modified`, playlists y carátulas (`rel:<ruta>` o `cache:<hash>.jpg` + tabla `covers` con blobs JPEG deduplicados), permitiendo usar una biblioteca en cualquier computadora sin reescanear. Incluye detección de carpetas inaccesibles/desconectadas (`isFolderAccessible()`, incluyendo puntos de montaje vacíos) para conservar todos los datos cuando una unidad externa no está conectada. Agrupa álbumes por `COALESCE(NULLIF(album_artist, ''), artist)` con `COLLATE NOCASE` para evitar fragmentar álbumes con colaboraciones.
  - `LibraryScanner.h/.cpp`: escaneo recursivo en segundo plano (`QtConcurrent`) que solo reindexa archivos nuevos o modificados (tolerancia de ±2 s en `mtime` para FAT32/exFAT multiplataforma), omite carpetas inaccesibles y notifica `cancelled` en `scanFinished` para nunca borrar pistas si el escaneo se cancela.
  - `MetadataReader.h/.cpp`: lectura y escritura (`MetadataEdit`, `writeTrackMetadata`) de metadatos con TagLib 2 (título, artista, álbum, `ALBUMARTIST`, género, año, número de pista, extracción/caché y reemplazo o eliminación de carátulas incrustadas vía `setComplexProperties("PICTURE", ...)`, y respaldo en `cover.jpg`/`folder.jpg`).
  - `LyricsParser.h/.cpp`: parser de `.lrc` sincronizados (con `[offset:]` y múltiples marcas de tiempo por línea) y texto plano.
  - `PlayerController.h/.cpp`: cola, shuffle, repeat, volumen/mute, selección de dispositivo y puente transparente entre `LinuxAudioEngine` (cuando `HAVE_LINUX_AUDIO_ENGINE` está definido y el backend no es `QtMultimedia`) y `QMediaPlayer` (Windows, Android y respaldo).
  - `MprisAdaptor.h/.cpp`: integración MPRIS2 (`Qt6::DBus`) para KDE Plasma y pantalla de bloqueo, incluyendo control bidireccional de `Volume` sincronizado con mezclador hardware ALSA y estado de silencio (`muted`), más `xesam:albumArtist`.
  - `WindowsSmtcAdaptor.h/.cpp`: integración nativa Windows 10/11 SMTC (`SystemMediaTransportControls` vía WinRT/COM ABI + `AppUserModelID`) para mostrar título, artista, álbum, carátula asíncrona, barra de progreso/seek, shuffle/repeat y controles de reproducción en el Centro de Control y pantalla de bloqueo de Windows 11.
- `src/audio/` (**Motor audiófilo nativo unificado Linux + Windows**):
  - `AudioConfig.h/.cpp`: `AudioEngineSettings` (`PipeWireNative`, `AlsaDirect`, `WasapiShared`, `WasapiExclusive`, `QtMultimedia`), `EqualizerSettings`, `AlsaCardInfo`, `PipeWireSinkInfo`, `WasapiDeviceInfo`, `SignalPathInfo`.
  - `AudioOutputSink.h`: interfaz común de salida PCM (`PipeWireOutput`, `AlsaDirectOutput`, `WasapiOutput`).
  - `AudioDsp.h/.cpp`: ecualizador gráfico de 10 bandas (`31 Hz–16 kHz`) IIR biquad en `double` (Direct Form II Transposed), 9 preajustes, preamp, ReplayGain, volumen por software, limitador suave por encima de `0.985` y bypass bit-exacto en modo Bit-Perfect.
  - `LinuxHardwareProbe.h/.cpp` y `LinuxAudioOutputs.h/.cpp`: enumeración ALSA `hw:X,Y`, parsers de `/proc/asound`, PipeWire Nativo (`PW_KEY_NODE_RATE`) y ALSA Directo Exclusivo con reserva `ReserveDevice1` + respaldo `pactl`.
  - `WindowsHardwareProbe.h/.cpp` y `WindowsWasapiOutput.h/.cpp`: enumeración y sondeo de capacidades exclusivas WASAPI (`44.1–384 kHz`, `S32_LE`/`S24_IN_32`/`S24_3LE`/`S16_LE`), volumen `IAudioEndpointVolume`, monitor hotplug `IMMNotificationClient` y salida WASAPI Compartido / Exclusivo (Event-driven + Pro Audio MMCSS + respaldo Push).
  - `FfmpegDecoder.h/.cpp` y `NativeAudioEngine.h/.cpp` *(compilados cuando `HAVE_NATIVE_AUDIO_ENGINE=1`)*: decodificación directa a `Int32` (Bit-Perfect) o `Float32` (DSP), ReplayGain, resampling SoXR VHQ 28-bit, Gapless, tap FFT para el visualizador y `SignalPathInfo` en vivo.

### 2. Interfaz de Escritorio (`src/ui/`)

- `MainWindow.h/.cpp`:
  - Navegación por *Todas las canciones*, *Artistas*, *Álbumes*, *Favoritos*, *Carpetas* (explorador estilo Dolphin), playlists y buscador en tiempo real.
  - Vistas de álbumes al estilo Dolphin: *Iconos*, *Compacta* y *Detallada* (tabla de una sola línea con miniatura, artista, año, pistas y duración). En toda la sección central (tablas de pistas/álbumes, lista de artistas y encabezado) se muestran tooltips completos al pasar el cursor (sin marquesina).
  - Menú contextual en pistas, álbumes (Iconos/Compacta/Detallada), artistas y explorador de carpetas con edición de metadatos (individual o por lotes/álbumes) que actualiza etiquetas en disco, BD local, BD portable `.music-player-qt.db` y cola en vivo.
  - Panel *Ahora suena* y barra inferior con `MarqueeLabel` de una sola línea para título, artista y álbum (evitando solapamientos con la carátula en ventanas pequeñas) y botón compacto *Salida* junto a *Favorito* que abre directamente *Motor de audio, DAC y Ecualizador* y muestra la ruta de señal completa en tooltip.
  - Menú *Ver* con *Vista de álbumes*, *Vista de carpetas* (ambos sincronizados con *Iconos/Compacta/Detallada*), *Ocultar barras de desplazamiento* (aplicado a todas las vistas y diálogos con scroll) e iconos adaptativos al tema de KDE Plasma.
  - Diálogo de 2 pestañas *Motor de audio, DAC y Ecualizador* (*Reproducción → Motor de audio, DAC y Ecualizador...*, clic en la barra de estado o clic en *Salida* en *Ahora suena*), con altura limitada dinámicamente a la pantalla disponible:
    - Pestaña 1: selector de motor/DAC, Bit-Perfect, Gapless, volumen Hardware/Software, calidad SoXR y **Ruta de señal en vivo (Signal Path)** dentro de un `QScrollArea` actualizada cada 1 s desde `/proc/asound`.
    - Pestaña 2: ecualizador de 10 bandas + preamp + preajustes en tiempo real y ReplayGain (desplazable en pantallas compactas).
- `FolderBrowserWidget.h/.cpp`: explorador de carpetas de la biblioteca al estilo Dolphin con barra de migas de pan clicable, historial Atrás/Adelante/Subir/Inicio (atajos `Alt+Izq/Der`, `Retroceso`, `F2`, `F5` y botones del ratón), vistas *Iconos* (con miniaturas de carátulas sobre carpetas), *Compacta* y *Detallada*, renombrado de archivos/carpetas sincronizado con `LibraryDatabase::renameTrackPaths`, creación de subcarpetas, reproducción y edición de metadatos por álbum o archivo.
- `MetadataEditorDialog.h/.cpp`: editor nativo de metadatos (TagLib 2) con modo individual y modo por lotes/álbum (casillas por campo para preservar valores distintos, autonumeración secuencial `1..N`, cambio/eliminación de carátula incrustada).
- `MarqueeLabel.h/.cpp`: etiqueta reutilizable de una sola línea compatible con HiDPI y tema KDE (`QPalette`) con desplazamiento marquesina suave, pausa inicial/al pasar el cursor, desvanecimiento gradual (*smoothstep*) en los bordes sin saltos al reiniciar el ciclo y tooltip completo.
- `AppearanceManager.h/.cpp` y `ThemeIcons.h/.cpp`: personalización de temas populares de KDE Plasma (Sistema nativo, Breeze Dark/Light, Catppuccin Mocha/Latte, Nordic, Dracula, Sweet, Gruvbox Dark, Tokyo Night, Fusion Dark/Light), color de acento con contraste WCAG, tipografía, idioma (Español/English vía `resources/translations/music-player-qt_en.ts`) e íconos HiDPI desde `0xProto Nerd Font` en Windows (en Linux se mantienen nativos de Qt/KDE por defecto).
- `VisualizerWidget.h/.cpp`: analizador FFT de espectro con picos, forma de onda y modo combinado.
- `LyricsWidget.h/.cpp`: visor de letras sincronizadas con salto por clic y encabezado con `MarqueeLabel`.

### 3. Port Android 7.0+ (`src/mobile/` y `android/`)

- `src/mobile/MobileBackend.h/.cpp`, `src/mobile/AndroidBridge.h/.cpp`, `src/mobile/qml/Main.qml`.
- `android/src/org/fimbrostilk/musicplayerqt/PlaybackService.java`: `ForegroundService`, `MediaSession`, notificación `MediaStyle` con carátula, `WakeLock`, pausa al desconectar auriculares y captura de audio vía `android.media.audiofx.Visualizer` + FFT C++.

### 4. Tests y CI/CD

- `tests/test_music_core.h/.cpp`: 14 pruebas (`QtTest`): parser LRC, CRUD SQLite, BD portable multiplataforma (`.music-player-qt.db` entre equipos/rutas distintas con carátulas, favoritos, `play_count` y playlists sin reescanear), protección de datos con carpetas offline/desconectadas, escritura de metadatos/carátulas con TagLib 2 y renombrado de rutas en BD (`renameTrackPaths`), agrupación de álbumes con colaboraciones, playlists/M3U, cola/shuffle/repeat, `AudioDsp` (bypass Bit-Perfect, EQ y limitador), parsers de `/proc/asound` + PipeWire, y `FfmpegDecoder` + resampling SoXR.
- `.github/workflows/release.yml`: en cada push a `main` o tag `v*` compila y publica:
  - **Linux (`x86_64` AppImage)**: Qt 6.8.3 + motor nativo Linux (PipeWire, ALSA, FFmpeg).
  - **Windows (`x64` Portable ZIP)**: MSYS2 UCRT64 + motor nativo WASAPI + FFmpeg/SoXR + `Qt6Multimedia`.
  - **Android 7.0+ (`arm64-v8a` APK)**: Qt 6.4.3 + NDK r23b + API 24/31 (`QT_ANDROID_VERSION_CODE = 7` en `v1.6.0`).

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
- **ALSA Directo Exclusivo**: usar `AlsaCardReservation` (`org.freedesktop.ReserveDevice1.Audio<card>` en D-Bus con prioridad `20` + respaldo `pactl suspend-sink`) y siempre liberar la reserva / restaurar el sink de PipeWire al pausar, detener, cambiar de backend/tarjeta, ocurrir error o cerrar la aplicación; mantener la reserva viva al reabrir la misma tarjeta entre pistas o cambios de frecuencia para evitar que sonidos del escritorio (`libcanberra`/PipeWire) roben el DAC.
- **Base de datos portable (`.music-player-qt.db`)**: usar `PRAGMA journal_mode = DELETE` y cerrar siempre la conexión temporal (`QSqlDatabase::removeDatabase`) tras cada operación para no dejar archivos `-wal`/`-shm` ni bloqueos en unidades extraíbles (FAT32/exFAT/NTFS); nunca ejecutar `removeTracksNotInSet` sobre carpetas offline o escaneos cancelados.
- **Qt 6.4 en Android (`Main.qml`)**: evitar `StackLayout` con `Repeater` dinámico (usar `Item` con `visible:`) y **no** pasar `-DQT_ANDROID_SDK_BUILD_TOOLS_REVISION` a CMake en CI (rompe la autodetección de `Qt6AndroidMacros.cmake`).
- **SQLite en bucles**: usar `bindValue(i, ...)` con `QString` no nulo en lugar de `addBindValue()`.
- **Diálogos Qt con `QLabel` multilínea**: configurar `QFormLayout::AllNonFixedFieldsGrow`, `setWordWrap(true)`, `setSizePolicy(Expanding, Minimum)` y `adjustSize()` para evitar recortes verticales.
- **Tema KDE**: respetar la paleta nativa del sistema (`QPalette`), sin colores fijos que choquen con temas oscuros/púrpura.
