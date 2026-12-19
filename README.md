# Music Player Qt

Reproductor de música nativo en **C++20 y Qt 6 Widgets**, para Linux (integrado con KDE Plasma / MPRIS2) y Windows.

## Descarga (Releases)

Descarga la última versión lista para usar desde la sección [Releases](https://github.com/Fimbrostilk/music-player-qt/releases):

- **Linux (`x86_64`)**: `music-player-qt-vX.Y.Z-linux-x86_64.AppImage` (`chmod +x` y ejecutar).
- **Windows (`x64`)**: `music-player-qt-vX.Y.Z-windows-x64.zip` (descomprimir y ejecutar `music-player-qt.exe`).

## Funcionalidades

- **Biblioteca musical en SQLite** con escaneo recursivo en segundo plano (solo reindexa archivos nuevos o modificados).
- **Lectura rápida de metadatos y carátulas con TagLib 2**: soporte para MP3, FLAC, Opus, OGG, M4A/AAC, WAV, WavPack, WMA, APE y AIFF, incluyendo extracción y caché de carátulas incrustadas (con respaldo en `cover.jpg` / `folder.jpg`).
- **Navegación cómoda**: vistas por *Todas las canciones*, *Artistas*, *Álbumes* (con carátulas), *Favoritos* y buscador instantáneo (`Ctrl+F`).
- **Playlists y cola de reproducción**: crear/renombrar/eliminar playlists, importar y exportar `.m3u` / `.m3u8`, reordenar cola, guardar cola como playlist y arrastrar y soltar archivos o carpetas.
- **Integración KDE / MPRIS2 (`Qt6DBus`, Linux)**: control desde el widget multimedia de Plasma, teclas multimedia y pantalla de bloqueo con metadatos y carátula.
- **Letras sincronizadas (`.lrc`)**: desplazamiento automático siguiendo la canción, clic en cualquier línea para saltar a ese instante, soporte para letras incrustadas o `.txt` y carga manual.
- **Visualizador FFT en vivo**: analizador de espectro de 32 bandas con picos, forma de onda (osciloscopio) y modo combinado (clic sobre el visualizador para alternar).

## Compilación desde código fuente

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
./build/music-player-qt
```

### Instalar en Linux (opcional)

```bash
sudo cmake --install build --prefix /usr/local
```
