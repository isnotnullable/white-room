# img_edit_modern

A clean-room, MIT-licensed raster image editor for Windows, Linux and macOS.

**Status: 0.3.0-alpha.** You can open an image, paint, select, move and
transform, crop and resize, write text, work with layers, groups, masks and
adjustment layers, undo, and save. Canvases can have a fixed size, repeat
without seams, or be infinite. See
[docs/ALPHA_TESTING.md](docs/ALPHA_TESTING.md) for what to try and the known
limits.

- C11 core with a stable C API. The app layer uses C-style C++, only for the
  Dear ImGui panels.
- Tile-based documents with copy-on-write undo.
- Three canvas types: fixed size, seamless (wrap-around) textures, and an
  infinite canvas with unlimited zoom (`include/ie/ie_canvas.h`).
- Planned: a shader workspace, and
  inference providers (local or hosted models) behind the C plugin interface.

See [CLEANROOM.md](CLEANROOM.md) and [CONTRIBUTING.md](CONTRIBUTING.md) before
contributing.

## Layout

| Path | What |
| --- | --- |
| `include/ie/` | Public C headers |
| `src/core/` | Tiles, undo, compositing, documents, painting, file formats. No window or GPU calls |
| `src/platform/` | OS wrappers (dynamic library loading) |
| `src/app/` | The application: SDL3 window, canvas drawing, Dear ImGui panels |
| `plugins/classic_maps/` | Example provider plugin: normal map from height, no model needed. Not used by the app yet |
| `tests/` | Unit tests for the core, file formats and the plugin interface |
| `third_party/` | Vendored Dear ImGui and stb, see [THIRD_PARTY.md](THIRD_PARTY.md) |

## Build

You need CMake 3.24 or newer and a C11 / C++17 compiler. On Linux, also the
development packages listed in `.github/workflows/ci.yml`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Options:

- `-DIE_BUILD_APP=OFF` builds only the core, plugin and tests.
- `-DIE_FETCH_DEPS=OFF` uses an installed SDL3 instead of downloading it.
