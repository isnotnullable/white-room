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

Local models are ONNX files. They need the ONNX Runtime library
(`onnxruntime.dll`, `libonnxruntime.so` or `libonnxruntime.dylib`) next to the
editor or in the models folder. "Open models folder" shows where that is.
Get the library from <https://github.com/microsoft/onnxruntime/releases>.
A build for DirectML, CUDA or Core ML makes the editor use the graphics card.
That part has not been tried on real hardware yet.

The list in `ai_models.json` holds the models that were chosen for the
editor. One of them, Real-ESRGAN, is published as a PyTorch file. This makes
the ONNX file from it, without needing PyTorch itself:

    pip install numpy onnx
    python tools/srvgg_to_onnx.py realesr-general-x4v3.pth realesr-general-x4v3.onnx

### Adding your own

Put the ONNX file in the models folder, with a `models.json` beside it:

    { "models": [ {
        "id": "my-upscaler", "name": "My upscaler", "task": "upscale",
        "file": "my-upscaler.onnx", "scale": 4, "max_size": 512,
        "license": "MIT"
    } ] }

| Field | Meaning |
| --- | --- |
| `task` | `inpaint`, `upscale`, `background_removal`, `depth` or `edit` |
| `size` | the model takes only squares of this many pixels |
| `max_size` | larger pictures are cut into overlapping parts of this size |
| `multiple` | sides must be a multiple of this |
| `scale` | how much an upscaler enlarges |
| `input_range`, `output_range` | 255 when values run from 0 to 255; otherwise 0 to 1 |
| `mean`, `std` | three numbers each: input = (value - mean) / std |
| `stretch_output` | stretch the result to the full range from black to white |
| `license`, `version` | shown to the user and written into the recipe |

The model must take one RGB image as a 1 x 3 x height x width float tensor.
`inpaint` models take a second 1 x 1 x height x width input, 1 where the
picture is to be replaced.

## Adding a kind of provider

Providers are shared libraries in the `plugins` folder with the interface of
`include/ie/ie_plugin_api.h`. They run in a separate process, so a crash there
never takes the editor down. `plugins/builtin` is the simplest example. To
connect a model that runs elsewhere, a small server is usually easier: see
[AI_SERVER.md](AI_SERVER.md).
