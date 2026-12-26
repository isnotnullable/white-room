# White Room

A clean-room, MIT-licensed raster image editor for Windows, Linux and macOS,
with versions for Android, iPhone and iPad.

**Status: 0.17.0-alpha.** You can open an image, paint, select, move and
transform (also skew, distort, perspective and warp), crop and resize, heal,
smudge, dodge and burn, write text in mixed styles, in boxes or along paths,
draw editable shapes and paths, work with layers, groups, masks, clipping,
guides, a grid and snapping,
34 blend modes, 16 kinds of adjustment layer, a histogram, undo,
and save. Canvases can have a fixed size, repeat without seams, or be infinite.
AI models fill, extend and upscale pictures, remove backgrounds and make
textures and texture maps. A workspace for game materials shows them on a 3D
model, with shaders you write yourself. See
[docs/ALPHA_TESTING.md](docs/ALPHA_TESTING.md) for what to try and the known
limits.

- AI models run in a separate process: open models on this computer, open
  models on a server you choose, or a vendor's service with your own key. See
  [docs/AI_MODELS.md](docs/AI_MODELS.md).
- C11 core with a stable C API. The app layer uses C-style C++, only for the
  Dear ImGui panels.
- Tile-based documents with copy-on-write undo.
- Several images open at once, each in a tab with its own undo history, view and
  recovery copy.
- Opens and saves PNG, JPEG, PSD, TIFF, OpenEXR, Radiance HDR, WebP, GIF, BMP and
  TGA, opens SVG and raw photos, and exports PDF. See [docs/FILE_FORMATS.md](docs/FILE_FORMATS.md).
- New images in paper sizes (A0 to A7, B3 to B5, Letter, Legal, Tabloid, photo
  sizes) at 72 to 1200 DPI, and printing with a page preview.
- 8, 16 or 32 bits per channel, chosen for each image. 32 bits hold light brighter
  than white (HDR).
- ICC colour profiles, soft proofs with a gamut warning, colours as CMYK or Lab,
  and CMYK or Lab files for print shops.
- Recovery copies of unsaved work, offered after a crash, and optional autosave
  to the file itself (Edit > Settings).
- Recorded actions (Edit > Actions), kept as INI files, and batch processing
  (File > Batch process) that leaves the originals alone unless told otherwise.
- Three canvas types: fixed size, seamless (wrap-around) textures, and an
  infinite canvas with unlimited zoom (`include/ie/ie_canvas.h`).
- Material and shader workspace (F6): layers belong to texture channels such as
  normal, roughness or height through a tag in their name, `[normal] Scratches`.
  Load a glTF, FBX or OBJ model, paint on it, bake normals, occlusion and
  curvature, write HLSL shaders with live settings, and export textures for
  Unity, Unreal Engine or Godot. The model and the shader are saved in the
  project file. Ten example materials (File > Example materials) come with a
  normal map, the other textures and a shader each, to look at and change. Below
  them are example shaders: black hole, star, nebula, planets, aurora, fire,
  rain, lasers, explosions and more.

See [CLEANROOM.md](CLEANROOM.md) and [CONTRIBUTING.md](CONTRIBUTING.md) before
contributing.

## Layout

| Path | What |
| --- | --- |
| `include/ie/` | Public C headers |
| `src/core/` | Tiles, undo, compositing, documents, painting, file formats. No window or GPU calls |
| `src/infer/` | Runs AI jobs: cropping, tiling, seamless textures, and the separate model process |
| `src/platform/` | OS wrappers (dynamic libraries, HTTP) |
| `src/render3d/` | The 3D view and the shader compiler, on SDL's GPU interface (Direct3D 12, Vulkan or Metal) |
| `src/app/` | The application: SDL3 window, canvas drawing, Dear ImGui panels |
| `src/mobile/`, `android/`, `ios/` | What the phone versions need, see [docs/PHONES.md](docs/PHONES.md) |
| `shaders/` | What every shader can use, and the examples in the app |
| `plugins/` | Model connections. `classic_maps` is an example and not used by the app |
| `packaging/` | What the macOS app bundle needs |
| `data/ai_models.json` | Open models the editor offers to download |
| `tools/` | Describes the upscalers that are not published as ONNX, see [AI_MODELS.md](docs/AI_MODELS.md) |
| `tests/` | Unit tests for the core, file formats and the plugin interface |
| `third_party/` | Vendored Dear ImGui, stb, libwebp, LunaSVG, yyjson, cgltf, ufbx, MikkTSpace, Little CMS, TinyEXR, two ICC profiles, glslang, SPIRV-Cross and the ONNX Runtime headers, see [THIRD_PARTY.md](THIRD_PARTY.md) |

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

## Graphics

| System | Window and canvas | 3D view and shaders |
| --- | --- | --- |
| Windows | Direct3D 11, or Vulkan, Direct3D 12, OpenGL | Direct3D 12, or Vulkan |
| Linux | Vulkan, or OpenGL | Vulkan |
| macOS | Metal | Metal |

The first one named is the automatic choice. **View > Graphics** changes it, and
`--renderer vulkan` does so for one start. If a driver is missing or takes the
program down, the next one is used. The choice is made in `src/app/gfx.c`.

Shaders are written in HLSL and compiled while the editor runs. The compiler is
part of the program: glslang makes SPIR-V for Vulkan, and SPIRV-Cross turns that
into Metal's language. For Direct3D 12 it uses `d3dcompiler_47.dll`, a part of
Windows. Without a suitable graphics driver the rest of the editor works as
usual, and the `render3d` test is skipped.

## macOS

The build makes an app bundle for macOS 11 or newer. Add
`-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"` for one that runs on both Apple
silicon and Intel. `cmake --install build --prefix out` puts the finished app
with its plugins into `out` and gives it a local signature. It is not signed with
an Apple developer account, so macOS asks before the first start.
