# Music Player Qt

[![Release](https://img.shields.io/github/v/release/Fimbrostilk/music-player-qt?style=flat-square&color=8e5ce6)](https://github.com/Fimbrostilk/music-player-qt/releases)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)](https://en.cppreference.com/w/cpp/20)
[![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?style=flat-square)](https://www.qt.io/)
[![Platforms](https://img.shields.io/badge/Platforms-Linux%20(KDE%20Plasma)-3daee9?style=flat-square)](https://github.com/Fimbrostilk/music-player-qt/releases)
[![Engine](https://img.shields.io/badge/Powered%20by-music--engine-3daee9?style=flat-square)](https://github.com/Fimbrostilk/music-engine)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow?style=flat-square)](LICENSE)

A fast, lightweight, native **C++20 & Qt 6 Widgets** audiophile music player for **Linux (KDE Plasma)**, powered by the shared **[music-engine](https://github.com/Fimbrostilk/music-engine)** C++20 audio core.

> **Looking for Windows 11?** Windows 11 is served by a dedicated native **WinUI 3** companion app (**[music-player-winui](https://github.com/Fimbrostilk/music-player-winui)**) sharing the exact same `music-engine` core and `.music-player-qt.db` portable library database format.

![Music Player Qt — Albums view, Now Playing & live FFT Spectrum + Wave visualizer](screenshots/windows-main-2.png)

---

## What Makes Music Player Qt Special

- **Native Linux Audiophile Engine (`music-engine`)** — Native **PipeWire (`libpipewire-0.3`)** with dynamic sample-rate switching and bidirectional **system volume & mute synchronization**, plus **ALSA Direct Exclusive (`hw:X,Y`)** powered by **FFmpeg + SoXR VHQ (28-bit)** and a **64-bit double-precision DSP** (10-band IIR biquad EQ, ReplayGain, soft limiter, and sample-accurate Gapless playback).
- **Verified Bit-Perfect & Live Signal Path** — Inspect every stage of your audio chain in real time, from source codec and bit depth to resampling/DSP state and actual kernel DAC parameters from `/proc/asound` and `pw-metadata`.
- **Portable Library Database (`.music-player-qt.db`)** — Every library folder keeps its own portable SQLite database with relative paths, favorites, play counts, playlists, and deduplicated cover art. Plug your external drive or USB stick into another PC (even across **Linux ↔ Windows**) and your library loads instantly — no re-scanning required.
- **Dolphin-Style Folder Browser & TagLib 2 Metadata Editor** — Browse by *All Songs*, *Artists*, *Albums*, *Favorites*, or an integrated **Dolphin-inspired Folder Browser** (clickable breadcrumbs, *Icons / Compact / Detailed* views, cover-art folder thumbnails, and DB-synced renaming), plus single & batch tag/cover art editing.
- **Popular KDE Plasma Themes & Native Integration** — Keeps native Qt/KDE styling, fonts, and Breeze icons untouched by default, while offering built-in **Breeze Dark/Light**, **Catppuccin Mocha/Latte**, **Nordic**, **Dracula**, **Sweet**, **Gruvbox Dark**, and **Tokyo Night** themes, WCAG-contrasting custom accent colors, **MPRIS2** integration, and full **English / Español** support.

---

## Screenshots

### All Songs & Synced `.lrc` Lyrics
![All Songs view with real-time synced .lrc lyrics](screenshots/windows-main-1.png)

### Audiophile Audio Engine, DAC Probing & Live Signal Path
| Live Signal Path & DAC Capabilities | 10-Band 64-bit Equalizer & ReplayGain |
| :---: | :---: |
| ![Live Signal Path & DAC capabilities](screenshots/windows-signal-path.png) | ![10-Band 64-bit Graphic Equalizer & ReplayGain](screenshots/equalizer.png) |

### Dolphin-Style Folder Browser & Batch Metadata Editor
![Dolphin-style Library Folder Browser](screenshots/folder-browser.png)

| Built-in TagLib 2 Batch Metadata Editor | Appearance & KDE Plasma Themes |
| :---: | :---: |
| ![Built-in TagLib 2 Batch Metadata & Cover Art Editor](screenshots/metadata-editor.png) | ![Appearance, KDE Plasma themes & accent color settings](screenshots/appearance-themes.png) |

---

## Companion Apps (Shared `music-engine` Ecosystem)

Both desktop apps share **[music-engine](https://github.com/Fimbrostilk/music-engine)** and the exact same `.music-player-qt.db` portable database format:

| Feature | [music-player-qt](https://github.com/Fimbrostilk/music-player-qt) (Linux) | [music-player-winui](https://github.com/Fimbrostilk/music-player-winui) (Windows 11) |
| :--- | :---: | :---: |
| Native UI | Qt 6 Widgets (KDE Plasma native) | WinUI 3 / Fluent 2 (Mica / Acrylic) |
| Native Audiophile Engine | PipeWire + ALSA Direct (`hw:X,Y`) | WASAPI Shared + WASAPI Exclusive |
| Shared-Mode System Volume Sync | Yes (`pactl subscribe` + echo suppression) | Yes (`IAudioEndpointVolumeCallback`) |
| Bit-Perfect Integer PCM | `S32_LE` / `S24_3LE` / `S24_LE` / `S16_LE` | `S32_LE` / `S24_IN_32` / `S24_3LE` / `S16_LE` |
| Live Signal Path & DAC Probing | `/proc/asound` + `pw-metadata` | `IsFormatSupported` (44.1–384 kHz) |
| Hardware DAC Volume | ALSA Mixer (`snd_mixer`) | Endpoint (`IAudioEndpointVolume`) |
| Desktop Media Controls | MPRIS2 | Windows 11 SMTC |
| 64-bit 10-Band EQ, ReplayGain & SoXR VHQ | Yes | Yes |
| Sample-Accurate Gapless Playback | Yes | Yes |
| Portable Library DB (`.music-player-qt.db`) | Yes (async, schema v3) | Yes (async, schema v3) |
| Synced `.lrc` Lyrics & Live FFT Visualizer | Yes | Yes |
| Themes, Custom Accent & EN/ES UI | KDE Plasma themes (native by default) | Light / Dark / System + Mica/Acrylic |

---

## Downloads (Releases)

Grab the latest prebuilt binary from the [Releases](https://github.com/Fimbrostilk/music-player-qt/releases) page:

- **Linux (`x86_64` AppImage)**: `music-player-qt-vX.Y.Z-linux-x86_64.AppImage` — run `chmod +x` and launch.
- **Windows 11**: download the native WinUI 3 app from [music-player-winui Releases](https://github.com/Fimbrostilk/music-player-winui/releases) (Portable ZIP & MSIX).

---

## Features in Detail

### Audiophile Audio Engine & Signal Path
Accessible via *Playback → Audio Engine, DAC & Equalizer...*, the status bar badge, or the *Output* button in *Now Playing*:

- **Native PipeWire (`libpipewire-0.3`)**: dynamic native sample-rate switching (`44.1–384 kHz`), direct sink targeting (`PW_KEY_TARGET_OBJECT`) to bypass post-processing chains such as EasyEffects, and bidirectional **system volume & mute synchronization** (`Sistema (PipeWire)`).
- **ALSA Direct Exclusive (`hw:X,Y`)**: exclusive DAC access coordinated cleanly with PipeWire/WirePlumber via FreeDesktop D-Bus `org.freedesktop.ReserveDevice1` (with `pactl` fallback), hardware mixer control (`snd_mixer`), and automatic DAC release on pause/stop.
- **Bit-Perfect Mode**: bit-exact integer PCM pipeline with automatic bypass of EQ, ReplayGain, and software volume.
- **Gapless Playback**: sample-accurate preloading and transition between consecutive tracks.
- **10-Band Graphic Equalizer (64-bit IIR Biquad)**: `31 Hz–16 kHz`, 9 presets, preamp, soft limiter, and **ReplayGain** (Track / Album + Opus R128 + peak protection).
- **High-Precision Resampling**: selectable **SoXR Very High Quality (28-bit)**, FFmpeg SWR High, or Fast.

### Smart Library, Portable DB & Metadata Editor
- **SQLite Library + Background Scanner**: fast recursive scanning (`QtConcurrent`) that only re-indexes new or modified files and safely preserves metadata/playlists when external drives are disconnected.
- **Async Portable Database (`.music-player-qt.db`)**: non-blocking background synchronization keeps the UI responsive even on slow USB or network drives, and lets your library travel seamlessly between Linux and Windows.
- **Wide Format Support (TagLib 2)**: FLAC, MP3, Opus, OGG, M4A/AAC, WAV, WavPack, WMA, APE, and AIFF, with embedded cover art extraction/caching and `cover.jpg` / `folder.jpg` fallback.
- **Smart Album Grouping**: groups albums by `ALBUMARTIST` (case-insensitive) so featured collaborations never fragment albums.
- **Built-in Tag & Cover Art Editor**: edit single tracks or whole albums in batch (per-field checkboxes, sequential `1..N` auto-numbering, embed/replace/remove cover art), synced immediately to disk, the local DB, `.music-player-qt.db`, and the live queue.
- **Playlists & Queue**: create/rename/delete playlists, import/export `.m3u` / `.m3u8`, drag-and-drop reordering, shuffle/repeat, and save queue as playlist.

### Appearance, Themes & Internationalization
Open *View → Appearance...* (live preview with instant rollback on cancel):
- **Themes**: *System (native — recommended on Linux/KDE)*, **Breeze Dark (KDE Plasma)**, **Breeze Light (KDE Plasma)**, **Catppuccin Mocha**, **Catppuccin Latte**, **Nordic (Nord)**, **Dracula**, **Sweet (KDE Plasma)**, **Gruvbox Dark**, **Tokyo Night**, *Dark (Fusion)*, and *Light (Fusion)*.
- **Accent Color**: keep the system/theme default, pick from 7 presets, or choose any custom color with automatic WCAG contrast calculation.
- **Typography & Icons**: uses your native system fonts and icon theme (e.g., KDE Breeze) by default, with an optional custom font picker.
- **Languages**: **English** and **Español** (automatic OS locale detection or manual switch from *View → Language*).

### Lyrics & Live FFT Visualizer
- **Synced Lyrics (`.lrc`)**: smooth auto-scrolling, `[offset:]` support, embedded or sidecar `.lrc`/`.txt` loading, and click-to-seek on any line.
- **Live FFT Visualizer**: Spectrum analyzer with peak hold, Oscilloscope waveform, and Combined mode.

---

## Building from Source (Linux)

Install CMake, Ninja/Make, Qt 6 (`Core`, `Gui`, `Widgets`, `Multimedia`, `Sql`, `Concurrent`, optional `DBus` & `LinguistTools`), TagLib 2, `libpipewire-0.3-dev`, `libasound2-dev`, and FFmpeg dev packages (`libavformat`, `libavcodec`, `libavutil`, `libswresample`).

CMake automatically uses a sibling `../music-engine` checkout if present, or fetches the pinned **`v1.0.0`** release of **[music-engine](https://github.com/Fimbrostilk/music-engine)** via `FetchContent`:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
./build/music-player-qt
```

> **Note:** On Windows 11, use the native WinUI 3 companion repo ([music-player-winui](https://github.com/Fimbrostilk/music-player-winui)).

---

## License

This project is licensed under the **MIT License** — see [LICENSE](LICENSE) for details.
