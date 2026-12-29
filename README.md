# Music Player Qt

[![Release](https://img.shields.io/github/v/release/Fimbrostilk/music-player-qt?style=flat-square&color=8e5ce6)](https://github.com/Fimbrostilk/music-player-qt/releases)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square)](https://en.cppreference.com/w/cpp/20)
[![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?style=flat-square)](https://www.qt.io/)
[![Platforms](https://img.shields.io/badge/Platforms-Linux%20%7C%20Windows-3daee9?style=flat-square)](https://github.com/Fimbrostilk/music-player-qt/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow?style=flat-square)](LICENSE)

A fast, lightweight, native **C++20 & Qt 6 Widgets** audiophile music player for **Linux** (KDE Plasma native) and **Windows** (portable).

Built with zero Electron overhead, a unified native **Bit-Perfect** audio engine (**PipeWire / ALSA Direct** on Linux, **WASAPI Shared & Exclusive** on Windows), a **portable self-contained library database** that travels with your drives, a **Dolphin-style folder browser**, a built-in **TagLib 2 batch metadata editor**, synced `.lrc` lyrics, live FFT visualizer, and popular **KDE Plasma themes**.

![Music Player Qt — Albums view, Now Playing & live FFT Spectrum + Wave visualizer](screenshots/windows-main-2.png)

---

## What Makes Music Player Qt Special

- **True Cross-Platform Audiophile Engine (Linux & Windows)** — Native **PipeWire**, **ALSA Direct (`hw:X,Y`)**, **WASAPI Shared**, and **WASAPI Exclusive** backends powered by **FFmpeg + SoXR VHQ (28-bit)** and a **64-bit double-precision DSP** (10-band IIR biquad EQ, ReplayGain, soft limiter, and sample-accurate Gapless playback).
- **Verified Bit-Perfect & Live Signal Path** — Inspect every stage of your audio chain in real time, from source codec and bit depth to resampling/DSP state and actual hardware DAC parameters (`/proc/asound` on Linux, live WASAPI endpoint probing on Windows).
- **Portable Library Database (`.music-player-qt.db`)** — Every library folder keeps its own portable SQLite database with relative paths, favorites, play counts, playlists, and deduplicated cover art. Plug your external drive or USB stick into another PC (even across **Linux ↔ Windows**) and your library loads instantly—no re-scanning required.
- **Dolphin-Style Folder Browser & TagLib 2 Metadata Editor** — Browse by *All Songs*, *Artists*, *Albums*, *Favorites*, or an integrated **Dolphin-inspired Folder Browser** (clickable breadcrumbs, *Icons / Compact / Detailed* views, cover-art folder thumbnails, and DB-synced renaming), plus single & batch tag/cover art editing.
- **Popular KDE Plasma Themes & Native Integration** — Keeps native Qt/KDE styling and icons untouched on Linux by default, while offering built-in **Breeze Dark/Light**, **Catppuccin Mocha/Latte**, **Nordic**, **Dracula**, **Sweet**, **Gruvbox Dark**, and **Tokyo Night** themes, WCAG-contrasting custom accent colors, bundled Open Source fonts on Windows (**0xProto Nerd Font**, *JetBrains Mono*, *Fira Code*, *IBM Plex Mono*), and full **English / Español** support.

---

## Screenshots

### All Songs & Synced `.lrc` Lyrics
![All Songs view with real-time synced .lrc lyrics](screenshots/windows-main-1.png)

### Audiophile Audio Engine, DAC Probing & Live Signal Path
| Live Signal Path & DAC Capabilities | 10-Band 64-bit Equalizer & ReplayGain |
| :---: | :---: |
| ![Live Signal Path & WASAPI DAC capabilities](screenshots/windows-signal-path.png) | ![10-Band 64-bit Graphic Equalizer & ReplayGain](screenshots/equalizer.png) |

### Dolphin-Style Folder Browser & Batch Metadata Editor
![Dolphin-style Library Folder Browser](screenshots/folder-browser.png)

| Built-in TagLib 2 Batch Metadata Editor | Appearance, KDE Plasma Themes & Fonts |
| :---: | :---: |
| ![Built-in TagLib 2 Batch Metadata & Cover Art Editor](screenshots/metadata-editor.png) | ![Appearance, KDE Plasma themes, accent color & font settings](screenshots/appearance-themes.png) |

---

## Platform Feature Matrix

| Feature | Linux (`x86_64`) | Windows (`x64`) |
| :--- | :---: | :---: |
| Native UI | Qt 6 Widgets (KDE Plasma native) | Qt 6 Widgets (portable, bundled Open Source fonts) |
| Native Audiophile Engine | PipeWire + ALSA Direct (`hw:X,Y`) | WASAPI Shared + WASAPI Exclusive |
| Bit-Perfect Integer PCM | `S32_LE` / `S24_3LE` / `S24_LE` / `S16_LE` | `S32_LE` / `S24_IN_32` / `S24_3LE` / `S16_LE` |
| Live Signal Path & DAC Probing | `/proc/asound` + `pw-metadata` | `IsFormatSupported` (44.1–384 kHz) |
| Hardware DAC Volume | ALSA Mixer (`snd_mixer`) | Endpoint (`IAudioEndpointVolume`) |
| 64-bit 10-Band EQ, ReplayGain & SoXR VHQ | Yes | Yes |
| Sample-Accurate Gapless Playback | Yes | Yes |
| Portable Library DB (`.music-player-qt.db`) | Yes (async) | Yes (async + hidden attribute) |
| Dolphin-Style Folder Browser & TagLib 2 Editor | Yes | Yes |
| Synced `.lrc` Lyrics & Live FFT Visualizer | Yes | Yes |
| KDE Plasma Themes, Custom Accent & EN/ES UI | Yes (native by default) | Yes |

---

## Downloads (Releases)

Grab the latest prebuilt binaries from the [Releases](https://github.com/Fimbrostilk/music-player-qt/releases) page:

- **Linux (`x86_64` AppImage)**: `music-player-qt-vX.Y.Z-linux-x86_64.AppImage` — run `chmod +x` and launch.
- **Windows (`x64` Portable ZIP)**: `music-player-qt-vX.Y.Z-windows-x64.zip` — extract anywhere and run `music-player-qt.exe` (self-contained, no installer required).

---

## Features in Detail

### Audiophile Audio Engine & Signal Path
Accessible via *Playback → Audio Engine, DAC & Equalizer...*, the status bar badge, or the *Output* button in *Now Playing*:

- **Linux Backends**:
  - **Native PipeWire (`libpipewire-0.3`)**: dynamic native sample-rate switching (`44.1–384 kHz`) and direct sink targeting (`PW_KEY_TARGET_OBJECT`) to bypass post-processing chains such as EasyEffects.
  - **ALSA Direct Exclusive (`hw:X,Y`)**: exclusive DAC access coordinated cleanly with PipeWire/WirePlumber via FreeDesktop D-Bus `org.freedesktop.ReserveDevice1` (with `pactl` fallback), automatically releasing the DAC on pause/stop.
- **Windows Backends**:
  - **WASAPI Shared**: full 64-bit EQ, ReplayGain, SoXR resampling, and Gapless playback while sharing audio with the desktop.
  - **WASAPI Exclusive (Bit-Perfect)**: bypasses the Windows audio mixer completely using event-driven I/O on a *Pro Audio* MMCSS thread (with automatic push fallback), automatic DAC format/rate probing (`44.1–384 kHz`, 16/24/32-bit), live USB DAC hotplug handling (`IMMNotificationClient`), and clean DAC release on pause/stop.
- **DSP & Playback Quality**:
  - **Bit-Perfect Mode**: bit-exact integer PCM pipeline with automatic bypass of EQ, ReplayGain, and software volume.
  - **Gapless Playback**: sample-accurate preloading and transition between consecutive tracks.
  - **10-Band Graphic Equalizer (64-bit IIR Biquad)**: `31 Hz–16 kHz`, 9 presets, preamp, soft limiter, and **ReplayGain** (Track / Album + Opus R128 + peak protection).
  - **High-Precision Resampling**: selectable **SoXR Very High Quality (28-bit)**, FFmpeg SWR High, or Fast.

### Smart Library, Portable DB & Metadata Editor
- **SQLite Library + Background Scanner**: fast recursive scanning (`QtConcurrent`) that only re-indexes new or modified files and safely preserves metadata/playlists when external drives are disconnected.
- **Async Portable Database (`.music-player-qt.db`)**: non-blocking background synchronization keeps the UI responsive even on slow USB or WSL/network drives, and lets your library travel seamlessly between Linux and Windows.
- **Wide Format Support (TagLib 2)**: FLAC, MP3, Opus, OGG, M4A/AAC, WAV, WavPack, WMA, APE, and AIFF, with embedded cover art extraction/caching and `cover.jpg` / `folder.jpg` fallback.
- **Smart Album Grouping**: groups albums by `ALBUMARTIST` (case-insensitive) so featured collaborations never fragment albums.
- **Built-in Tag & Cover Art Editor**: edit single tracks or whole albums in batch (per-field checkboxes, sequential `1..N` auto-numbering, embed/replace/remove cover art), synced immediately to disk, the local DB, `.music-player-qt.db`, and the live queue.
- **Playlists & Queue**: create/rename/delete playlists, import/export `.m3u` / `.m3u8`, drag-and-drop reordering, shuffle/repeat, and save queue as playlist.

### Appearance, Themes & Internationalization
Open *View → Appearance...* (live preview with instant rollback on cancel):
- **Themes**: *System (native — recommended on Linux/KDE)*, **Breeze Dark (KDE Plasma)**, **Breeze Light (KDE Plasma)**, **Catppuccin Mocha**, **Catppuccin Latte**, **Nordic (Nord)**, **Dracula**, **Sweet (KDE Plasma)**, **Gruvbox Dark**, **Tokyo Night**, *Dark (Fusion)*, and *Light (Fusion)*.
- **Accent Color**: keep the system/theme default, pick from 7 presets, or choose any custom color with automatic WCAG contrast calculation.
- **Typography & Icons**: on Linux, system fonts and icon themes stay untouched by default; on Windows, the app bundles SIL OFL 1.1 Open Source fonts (**0xProto Nerd Font** default, *JetBrains Mono*, *Fira Code*, *IBM Plex Mono*) and renders crisp HiDPI palette-adaptive icons from `0xProto Nerd Font`.
- **Languages**: **English** and **Español** (automatic OS locale detection or manual switch from *View → Language*).

### Lyrics & Live FFT Visualizer
- **Synced Lyrics (`.lrc`)**: smooth auto-scrolling, `[offset:]` support, embedded or sidecar `.lrc`/`.txt` loading, and click-to-seek on any line.
- **Live FFT Visualizer**: Spectrum analyzer with peak hold, Oscilloscope waveform, and Combined mode.

---

## Building from Source

### Linux
Install CMake, Ninja/Make, Qt 6 (`Core`, `Gui`, `Widgets`, `Multimedia`, `Sql`, `Concurrent`, optional `DBus` & `LinguistTools`), TagLib 2, and (for the native audiophile engine) `libpipewire-0.3-dev`, `libasound2-dev`, and FFmpeg dev packages (`libavformat`, `libavcodec`, `libavutil`, `libswresample`):

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
./build/music-player-qt
```

### Windows (MSYS2 UCRT64)
Install [MSYS2](https://www.msys2.org/) and run the following inside an **MSYS2 UCRT64** shell:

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

---

## License

This project is licensed under the **MIT License** — see [LICENSE](LICENSE) for details.  
Bundled Windows fonts (*0xProto Nerd Font*, *JetBrains Mono*, *Fira Code*, and *IBM Plex Mono*) are distributed under the **SIL Open Font License 1.1** — see [resources/fonts/LICENSES.txt](resources/fonts/LICENSES.txt).
