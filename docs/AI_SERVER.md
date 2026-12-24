# A model server of your own

The connection type "Own model server" lets the editor use any model you can
put behind a few lines of HTTP. The default address is
`http://127.0.0.1:8910`. When an API key is set, every request carries
`Authorization: Bearer <key>`.

`tests/fake_ai_server.py` answers these requests and can serve as an example.

## GET /ie/v1/models

    { "models": [ {
        "id": "my-model",
        "name": "My model",
        "license": "MIT",
        "version": "1.2",
        "tasks": ["inpaint", "text_to_image"],
        "prompt": true,
        "seed": true,
        "wrap": false,
        "max_size": 1024,
        "scale": 0,
        "price_usd": 0
    } ] }

| Field | Meaning |
| --- | --- |
| `tasks` | `inpaint`, `outpaint`, `upscale`, `seamless`, `pbr_maps`, `background_removal`, `depth`, `text_to_image`, `edit` |
| `prompt` | the model reads a text |
| `seed` | the same seed gives the same picture again |
| `wrap` | the model can treat opposite edges as neighbours |
| `max_size` | longest side it takes; larger pictures arrive in parts. 0 = any |
| `scale` | how much an upscaler enlarges; 0 = whatever is asked for |
| `price_usd` | price of one request. Leave it out when it is not known |

Only `id` and `tasks` are required. A model that can inpaint is also offered
for extending pictures and for seamless textures.

## POST /ie/v1/jobs

A `multipart/form-data` form:

| Field | Content |
| --- | --- |
| `model`, `task` | as in the list above |
| `prompt` | text, may be empty |
| `seed`, `scale`, `width`, `height` | whole numbers |
| `wrap` | 1 when the picture is a repeating texture, else 0 |
| `image` | PNG with transparency; missing for `text_to_image` |
| `mask` | grey PNG of the same size, white = replace; only when there is one |
| `param.<name>` | further settings |

The answer holds the finished pictures, as base64 PNG:

    { "outputs": [ { "channel": "normal", "png": "iVBORw0..." } ] }

`channel` is only for `pbr_maps`: `height`, `normal`, `roughness`, `metallic`,
`ambient_occlusion` or `albedo`. Outputs have the size of the input, except
`upscale`, which is `scale` times larger, and `text_to_image`, which may have
any size. `background_removal` puts the cutout in the alpha channel.

A slow server may answer `{ "id": "job-7" }` instead. The editor then asks
`GET /ie/v1/jobs/job-7` until `outputs` arrive. Ids use letters, digits, `-`
and `_`. When something went wrong, answer `{ "error": "what happened" }`; the
text is shown to the user.
