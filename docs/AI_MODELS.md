# AI models

The AI menu works with three kinds of model. All of them use the same tools
and give the same kind of result: a new layer, added in one undo step, that
remembers how it was made.

| Kind | Where it runs | How to add it |
| --- | --- | --- |
| Open model, local | on this computer | AI > Models and keys, "Get..." |
| Open model, hosted | a server you choose | "Add connection...", then a server type |
| Closed model, hosted | a vendor's service | "Add connection...", then the vendor, then your API key |

Some tools also have a simple built-in method that needs no model.

## What leaves this computer

- Nothing, until you add a connection to a server and run a job on it.
- Before each such job a window shows where the picture goes, which part of it
  is sent, and the estimated cost. You can turn the question off for one
  connection until the editor closes.
- **AI > Local only** blocks every server for one document. The setting is
  saved in .ora projects.
- API keys are kept by Windows Credential Manager, the macOS Keychain or, on
  Linux, the Secret Service through the `secret-tool` program (package
  `libsecret-tools`). Without `secret-tool` a key lasts until the editor closes.
- Costs are estimates from public price lists. Set your own price per request
  if yours differs. A monthly cap stops jobs that would pass it.

## Models on this computer

Local models need the ONNX Runtime library. The first model you get brings it
along, and AI > Models and keys has a button that installs only the library.
It comes from the packages Microsoft publishes on PyPI, is checked against a
known SHA-256, and goes into the models folder. On Windows it is the version
with DirectML, which uses any graphics card with DirectX 12 and falls back to
the processor when that fails. You can also put a library of your own there
(`onnxruntime.dll`, `libonnxruntime.so` or `libonnxruntime.dylib`), such as a
build for CUDA. "Open models folder" shows where that is. Speed on real
graphics cards has not been measured yet.

### Upscalers

AI > Upscale lists them all. The time is for a 256 x 256 picture made four
times larger on a processor with 4 cores, to compare them with each other.

| Model | Download | Time | Good for |
| --- | --- | --- | --- |
| Smooth resize | built in | instant | no added detail |
| Real-ESRGAN fast (general x4 v3) | 5 MB | 0.5 s | quick results, large pictures |
| Real-ESRGAN x4plus | 67 MB | 5 s | clean edges, more detail |
| HAT x4, for photos | 170 MB | 16 s | photos, staying close to them |
| HAT x4, sharper | 170 MB | 16 s | crisper, but it may invent detail |
| SeedVR2 | about 4 GB, in ComfyUI | not measured | rebuilding the most detail |

All of them can invent detail that was not there. HAT needs about 2 GB of
memory while it runs.

SeedVR2 is too large for the editor. [ComfyUI](https://docs.comfy.org/tutorials/utility/seedvr2),
a free program, runs it on a graphics card, and the editor hands it the
picture:

1. Install ComfyUI 0.28 or newer and start it.
2. In its Template Library search for SeedVR2, choose "Image Upscale: SeedVR2
   3B", and let it download the models. 7B is better, larger and slower.
3. In the editor, AI > Upscale, SeedVR2, "Set up...", "Connect".

The editor looks for ComfyUI at port 8188, then at 8000, where the desktop
app listens. Another address can be set in AI > Models and keys. Cancelling in
the editor does not stop a picture that ComfyUI has already begun.

### Repairing photos

AI > Repair photo makes a new layer of the same size. Lower the layer's opacity
to keep some of the original. Each model does one thing, so run two in turn for
a picture with two faults: JPEG blocks first, then noise.

| Model | Download | Licence | For |
| --- | --- | --- | --- |
| SCUNet | 72 MB | Apache-2.0 | grain and sensor noise |
| FBCNN | 288 MB | Apache-2.0 | blocks and halos of small JPEG files |
| NAFNet (GoPro, width 64) | 272 MB | MIT | blur from a moving camera or subject, much less so focus |

Large pictures are cut into overlapping parts. All three can smooth away fine
detail that was really there, or draw detail that was not.

There is no model for restoring faces. The ones we looked at have terms that do
not fit this project: CodeFormer allows only non-commercial use, and GFPGAN
lists non-commercial components beside its Apache-2.0 licence.

### Colourising

AI > Colourise adds colour to a black and white photo, as a new layer. The
model decides the colours from a 512-pixel copy, and they are put on the
lightness of the full picture, so no detail is lost. The colours are a guess
and often not the real ones. An old scan with a brown tint is treated as grey.

| Model | Download | Licence |
| --- | --- | --- |
| DDColor | 912 MB | Apache-2.0 |
| DDColor small | 220 MB | Apache-2.0 |

### Texture maps

AI > Texture maps works without a model. The built-in method guesses from light
and dark and makes five maps. PBRify (27 MB, CC0, by Kim2091, trained on free
textures from ambientCG and Poly Haven) has learned what surfaces look like and
makes normal, roughness and height maps at the full size of the picture. It
makes no metallic or occlusion map. Its height map is gentle, and shadows or
highlights baked into a photo show up in all three.

### Image from text

SSD-1B, a smaller form of SDXL, makes pictures from a description on this
computer. "Get" downloads about 4.5 GB. It is not offered on phones.

- Licences: it was distilled from Stability AI's SDXL, whose licence,
  [CreativeML Open RAIL++-M](https://huggingface.co/stabilityai/stable-diffusion-xl-base-1.0/blob/main/LICENSE.md),
  asks that its rules about use go with every model made from it. Its author,
  Segmind, gives it out under Apache-2.0. The editor names both, and you should
  take the rules about use to apply. They forbid, among other things, breaking
  the law and harming people. The licence claims no rights over your pictures.
  This is not an open-source licence, unlike the editor's own.
- It makes pictures of about a megapixel, in the trained proportions closest to
  the canvas, then scales and crops them to the canvas.
- It runs 25 steps. The bar by the job shows how far it is, and Cancel stops it.
- It cannot make repeating textures. Use AI > Make seamless afterwards.

### Where the files come from

Models are downloaded from their authors and checked against a known SHA-256.
The upscalers, repair, colourising and texture map models are published as PyTorch files, which ONNX Runtime cannot read by
itself. The folder `graphs` holds a small description of each network that
points to the weights inside the author's file, so nothing has to be converted.
`tools/pth_graphs.py` makes those descriptions:

    pip install numpy onnx
    python tools/pth_graphs.py <folder with the .pth files> data/graphs

The image from text networks come as safetensors files, and
`tools/diffusion_graphs.py` describes them the same way.

### Adding your own

Put the ONNX file in the models folder, with a `models.json` beside it:

    { "models": [ {
        "id": "my-upscaler", "name": "My upscaler", "task": "upscale",
        "file": "my-upscaler.onnx", "scale": 4, "max_size": 512,
        "license": "MIT"
    } ] }

| Field | Meaning |
| --- | --- |
| `task` | `inpaint`, `upscale`, `background_removal`, `depth`, `edit`, `restore`, `colourise`, `pbr`, `select` or `text_to_image` |
| `size` | the model takes only squares of this many pixels |
| `max_size` | larger pictures are cut into overlapping parts of this size |
| `multiple` | sides must be a multiple of this |
| `scale` | how much an upscaler enlarges |
| `note` | one line that helps to choose; only in the editor's own list |
| `graph` | an ONNX file beside `file`, when `file` holds only its weights |
| `input_range`, `output_range` | 255 when values run from 0 to 255; otherwise 0 to 1 |
| `mean`, `std` | three numbers each: input = (value - mean) / std |
| `more` | further files the model needs, such as weights the graph reads, each with `file`, `url`, `bytes` and `sha256` |
| `stretch_output` | stretch the result to the full range from black to white |
| `decoder` | `select` only: the ONNX file that answers clicks; `file` reads the picture |
| `license`, `version` | shown to the user and written into the recipe |
| `parts` | `text_to_image` only: what each other file is, by `role` (`text`, `text2`, `vae`, `vocab`, `merges`), with its `file` and, for a network, its `graph` |

A `text_to_image` model has the shape of SDXL: `file` and `graph` are its UNet.

The model must take one RGB image as a 1 x 3 x height x width float tensor.
`inpaint` models take a second 1 x 1 x height x width input, 1 where the
picture is to be replaced.

### Click to select

The AI select tool (A) finds the object you click or draw a box around, and
selects it. It uses [SAM 2.1](https://github.com/facebookresearch/sam2) small
(Apache-2.0), in the [ONNX export of onnx-community](https://huggingface.co/onnx-community/sam2.1-hiera-small-ONNX),
a download of 184 MB. The first click on a picture takes longest, because the
model has to read it; on a processor with 4 cores that is one to two seconds,
and later clicks are much quicker. The model stays loaded until you pick another
tool. Speed on graphics cards has not been measured yet.

## Adding a kind of provider

Providers are shared libraries in the `plugins` folder with the interface of
`include/ie/ie_plugin_api.h`. They run in a separate process, so a crash there
never takes the editor down. `plugins/builtin` is the simplest example. To
connect a model that runs elsewhere, a small server is usually easier: see
[AI_SERVER.md](AI_SERVER.md).
