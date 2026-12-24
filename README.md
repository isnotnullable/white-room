# Imageeditor (working name)

A clean-room, MIT-licensed raster image editor for Windows, Linux and macOS.

- C11 core with a stable C API; the app layer may use C-style C++ only where a
  dependency requires it.
- Tile-based document: bounded W×H canvases, wrap-around (seamless texture)
  canvases, and infinite canvases with unbounded zoom levels.
- Inference providers (local ONNX Runtime or remote HTTP) behind a C plugin
  ABI, for inpainting, upscaling, seamless textures and PBR map generation.

See `CLEANROOM.md` before contributing.

## Layout

| Path | What |
| --- | --- |
| `include/ie/` | Public C headers: core types, tiles, undo, compositing, coordinates, plugin ABI |
| `src/core/` | Tile store (copy-on-write, `(level, tx, ty)` keys), LOD downsampling, compositor, undo |
| `src/platform/` | OS wrappers (dynamic library loading so far) |
| `src/app/` | SDL3 window + GPU device stub (built when SDL3 is found or fetched) |
| `plugins/classic_maps/` | Example provider plugin: normal map from height, no model needed |
| `tests/` | Unit tests for the core and the plugin ABI |

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Options:

- `-DIE_BUILD_APP=OFF` skips the SDL3 app (core, plugin and tests only).
- `-DIE_FETCH_DEPS=OFF` uses only installed dependencies (`find_package(SDL3)`).

## Status

Phase 0 scaffold. See the architecture doc for the roadmap.
