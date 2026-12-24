# img_edit_modern

A clean-room, MIT-licensed raster image editor for Windows, Linux and macOS.

**Status: 0.4.0-alpha.** You can open an image, paint, select, move and
transform, crop and resize, write text, work with layers, groups, masks and
adjustment layers, undo, and save. Canvases can have a fixed size, repeat
without seams, or be infinite. AI models fill, extend and upscale pictures,
remove backgrounds and make textures and texture maps. See
[docs/ALPHA_TESTING.md](docs/ALPHA_TESTING.md) for what to try and the known
limits.

- AI models run in a separate process: open models on this computer, open
  models on a server you choose, or a vendor's service with your own key. See
  [docs/AI_MODELS.md](docs/AI_MODELS.md).
- C11 core with a stable C API. The app layer uses C-style C++, only for the
  Dear ImGui panels.
- Tile-based documents with copy-on-write undo.
- Three canvas types: fixed size, seamless (wrap-around) textures, and an
  infinite canvas with unlimited zoom (`include/ie/ie_canvas.h`).
- Planned: a shader workspace.

See [CLEANROOM.md](CLEANROOM.md) and [CONTRIBUTING.md](CONTRIBUTING.md) before
contributing.

## Layout

| Path | What |
| --- | --- |
| `include/ie/` | Public C headers |
| `src/core/` | Tiles, undo, compositing, documents, painting, file formats. No window or GPU calls |
| `src/infer/` | Runs AI jobs: cropping, tiling, seamless textures, and the separate model process |
| `src/platform/` | OS wrappers (dynamic libraries, HTTP) |
| `src/app/` | The application: SDL3 window, canvas drawing, Dear ImGui panels |
| `plugins/` | Model connections. `classic_maps` is an example and not used by the app |
| `data/ai_models.json` | Open models the editor offers to download |
| `tools/` | Converts one model that is not published as ONNX |
| `tests/` | Unit tests for the core, file formats and the plugin interface |
| `third_party/` | Vendored Dear ImGui, stb, yyjson and the ONNX Runtime headers, see [THIRD_PARTY.md](THIRD_PARTY.md) |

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
