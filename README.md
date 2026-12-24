# img_edit_modern

A clean-room, MIT-licensed raster image editor for Windows, Linux and macOS.

**Status: 0.10.0-alpha.** You can open an image, paint, select, move and
transform, crop and resize, write text, work with layers, groups, masks and
adjustment layers, undo, and save. Canvases can have a fixed size, repeat
without seams, or be infinite. AI models fill, extend and upscale pictures,
remove backgrounds and make textures and texture maps. A workspace for game
materials shows them on a 3D model, with shaders you write yourself. See
[docs/ALPHA_TESTING.md](docs/ALPHA_TESTING.md) for what to try and the known
limits.

- AI models run in a separate process: open models on this computer, open
  models on a server you choose, or a vendor's service with your own key. See
  [docs/AI_MODELS.md](docs/AI_MODELS.md).
- C11 core with a stable C API. The app layer uses C-style C++, only for the
  Dear ImGui panels.
- Tile-based documents with copy-on-write undo.
- Opens and saves PNG, JPEG, PSD, TIFF, WebP, GIF, BMP and TGA, and opens SVG
  and raw photos. See [docs/FILE_FORMATS.md](docs/FILE_FORMATS.md).
- New images in paper sizes (A0 to A7, B3 to B5, Letter, Legal, Tabloid, photo
  sizes) at 72 to 1200 DPI, and printing with a page preview.
- Three canvas types: fixed size, seamless (wrap-around) textures, and an
  infinite canvas with unlimited zoom (`include/ie/ie_canvas.h`).
- Material and shader workspace (F6): layers belong to texture channels such as
  normal, roughness or height through a tag in their name, `[normal] Scratches`.
  Load a glTF, FBX or OBJ model, paint on it, bake normals, occlusion and
  curvature, write HLSL shaders with live settings, and export textures for
  Unity, Unreal Engine or Godot. The model and the shader are saved in the
  project file.

See [CLEANROOM.md](CLEANROOM.md) and [CONTRIBUTING.md](CONTRIBUTING.md) before
contributing.

## Layout

| Path | What |
| --- | --- |
| `include/ie/` | Public C headers |
| `src/core/` | Tiles, undo, compositing, documents, painting, file formats. No window or GPU calls |
| `src/infer/` | Runs AI jobs: cropping, tiling, seamless textures, and the separate model process |
| `src/platform/` | OS wrappers (dynamic libraries, HTTP) |
| `src/render3d/` | The 3D view and the shader compiler, on SDL's GPU interface (Direct3D 12 or Vulkan) |
| `src/app/` | The application: SDL3 window, canvas drawing, Dear ImGui panels |
| `shaders/` | What every shader can use, and the examples in the app |
| `plugins/` | Model connections. `classic_maps` is an example and not used by the app |
| `data/ai_models.json` | Open models the editor offers to download |
| `tools/` | Converts one model that is not published as ONNX |
| `tests/` | Unit tests for the core, file formats and the plugin interface |
| `third_party/` | Vendored Dear ImGui, stb, libwebp, LunaSVG, yyjson, cgltf, ufbx, MikkTSpace and the ONNX Runtime headers, see [THIRD_PARTY.md](THIRD_PARTY.md) |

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

## Shader compiler

Shaders are compiled while the editor runs. Windows 10 and 11 have what is
needed. On Linux the 3D view needs Vulkan and `libdxcompiler.so`, from your
distribution (package `dxc` on Debian and Ubuntu) or from the
[DirectXShaderCompiler releases](https://github.com/microsoft/DirectXShaderCompiler/releases),
installed or next to the program. It is not part of our packages, because the
terms of Microsoft's prebuilt files do not clearly allow that. macOS has no 3D
view yet. Without a compiler or a suitable graphics driver the rest of the
editor works as usual, and the `render3d` test is skipped.
