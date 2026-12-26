#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Stand-in for the hosted model services, for tests only.

Checks that each request has the fields the service documents, and answers
with the picture's colours inverted, so the test can tell that the pixels went
there and back in the right place. Also talks to the model host process the
way the editor does. Usage: fake_ai_server.py <ie_ai_tests> <plugins folder> --hosted
"""
import base64
import json
import re
import struct
import subprocess
import sys
import threading
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

KEY = "test-key-123"
problems = []


def png_read(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    pos, idat = 8, b""
    while pos < len(data):
        n, tag = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if tag == b"IHDR":
            w, h, depth, kind = struct.unpack(">IIBB", body[:10])
        elif tag == b"IDAT":
            idat += body
        pos += 12 + n
    assert depth == 8
    ch = {0: 1, 2: 3, 6: 4}[kind]
    raw, row, rows = zlib.decompress(idat), bytearray(w * ch), []
    for y in range(h):
        line = bytearray(raw[y * (w * ch + 1) + 1:(y + 1) * (w * ch + 1)])
        f = raw[y * (w * ch + 1)]
        for i in range(len(line)):
            a = line[i - ch] if i >= ch else 0
            b, c = row[i], row[i - ch] if i >= ch else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                line[i] = (line[i] + min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]) & 255
        rows.append(bytes(line))
        row = line
    return w, h, ch, rows


def png_write(w, h, ch, rows):
    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    raw = b"".join(b"\0" + bytes(r) for r in rows)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, {1: 0, 3: 2, 4: 6}[ch], 0, 0, 0)) + \
        chunk(b"IDAT", zlib.compress(raw, 1)) + chunk(b"IEND", b"")


INVERT = bytes(255 - i for i in range(256))


def invert(png, scale=1):
    w, h, ch, rows = png_read(png)
    out = []
    for r in rows:
        r = r.translate(INVERT) if ch != 4 else b"".join(r[i:i + 3].translate(INVERT) + r[i + 3:i + 4] for i in range(0, len(r), 4))
        if scale > 1:
            r = b"".join(r[i:i + ch] * scale for i in range(0, len(r), ch))
        out += [r] * scale
    return png_write(w * scale, h * scale, ch, out)


def flat(w, h, rgb=(10, 200, 30)):
    return png_write(w, h, 3, [bytes(rgb) * w] * h)


def same_size(a, b):
    assert struct.unpack(">II", a[16:24]) == struct.unpack(">II", b[16:24]), "image and mask differ in size"


def b64(data):
    return base64.b64encode(data).decode()


class Handler(BaseHTTPRequestHandler):
    jobs = {}

    def log_message(self, *args):
        pass

    def answer(self, status, body, kind="application/json"):
        body = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def form(self, body):
        mark = re.search("boundary=(.+)", self.headers["Content-Type"]).group(1).encode()
        out = {}
        parts = body.split(b"--" + mark)
        assert parts[0] == b"" and parts[-1] == b"--\r\n", "form is not closed properly"
        for p in parts[1:-1]:
            head, content = p.split(b"\r\n\r\n", 1)
            out[re.search(rb'name="([^"]+)"', head).group(1).decode()] = content[:-2]
        return out

    def bearer(self):
        assert self.headers["Authorization"] == "Bearer " + KEY, "key missing"

    def handle_one(self, body):
        path = self.path
        if path == "/refuse/images/edits":
            return self.answer(401, {"error": {"message": "Incorrect API key provided"}})
        if path in ("/openai/images/edits", "/compat/images/edits"):
            self.bearer()
            f = self.form(body)
            official = path.startswith("/openai")
            image = f["image[]" if official else "image"]
            w, h = map(int, f["size"].split(b"x"))
            assert struct.unpack(">II", image[16:24]) == (w, h) and w % 16 == 0 and h % 16 == 0, "size does not match"
            assert f["prompt"]
            if official:
                assert f["model"].startswith(b"gpt-image-") and "response_format" not in f and "seed" not in f
                assert 655360 <= w * h <= 8294400 and max(w, h) <= 3840 and max(w, h) <= 3 * min(w, h)
                assert f["quality"] in (b"low", b"medium", b"high")
            else:
                assert f["response_format"] == b"b64_json"
            if "mask" in f:
                same_size(image, f["mask"])
                mw, mh, ch, rows = png_read(f["mask"])
                assert ch == 4 and any(0 in r[3::4] for r in rows), "mask has no transparent part"
            return self.answer(200, {"created": 1, "data": [{"b64_json": b64(invert(image))}]})
        if path == "/openai/images/generations":
            self.bearer()
            q = json.loads(body)
            w, h = map(int, q["size"].split("x"))
            assert q["prompt"] and q["n"] == 1
            return self.answer(200, {"data": [{"b64_json": b64(flat(w, h))}]})
        if path.startswith("/google/models/") and path.endswith(":generateContent"):
            assert self.headers["x-goog-api-key"] == KEY
            q = json.loads(body)
            parts = q["contents"][0]["parts"]
            shape = q["generationConfig"]["responseFormat"]["image"]
            assert shape["imageSize"] in ("1K", "2K") and parts[0]["text"]
            images = [base64.b64decode(p["inline_data"]["data"]) for p in parts[1:]]
            if len(images) == 2:
                same_size(*images)
            if images:
                w, h = struct.unpack(">II", images[0][16:24])
                a, b = map(int, shape["aspectRatio"].split(":"))
                assert abs(w * b - h * a) <= a * b, "shape does not match"
                out = invert(images[0])
            else:
                out = flat(64, 64)
            return self.answer(200, {"candidates": [{"content": {"parts": [
                {"text": "thinking", "thought": True}, {"text": "Here it is"},
                {"inlineData": {"mimeType": "image/png", "data": b64(out)}}]}}]})
        if path.startswith("/stability/v2beta/stable-image/"):
            self.bearer()
            assert self.headers["Accept"] == "image/*"
            f = self.form(body)
            op = path.rsplit("/", 1)[1]
            assert f["output_format"] == b"png"
            if op == "inpaint":
                same_size(f["image"], f["mask"])
                assert f["prompt"] and int(f["seed"]) < 4294967295
                return self.answer(200, invert(f["image"]), "image/png")
            if op == "fast":
                w, h = struct.unpack(">II", f["image"][16:24])
                assert w * h <= 1048576 and max(w, h) <= 1536 and min(w, h) >= 32
                return self.answer(200, invert(f["image"], 4), "image/png")
            if op == "remove-background":
                w, h, ch, rows = png_read(f["image"])
                rows = [bytes(v for x in range(w) for v in (*r[x * ch:x * ch + 3], 255 if x < w // 2 else 0)) for r in rows]
                return self.answer(200, png_write(w, h, 4, rows), "image/png")
            assert op == "core" and f["aspect_ratio"]
            return self.answer(200, flat(64, 64), "image/png")
        if path == "/sd/sdapi/v1/img2img":
            q = json.loads(body)
            image = base64.b64decode(q["init_images"][0])
            assert struct.unpack(">II", image[16:24]) == (q["width"], q["height"]) and q["width"] % 8 == 0
            assert 0 < q["denoising_strength"] <= 1 and q["steps"] > 0
            if "mask" in q:
                same_size(image, base64.b64decode(q["mask"]))
            return self.answer(200, {"images": [b64(invert(image))], "info": ""})
        if path == "/sd/sdapi/v1/txt2img":
            q = json.loads(body)
            assert q["prompt"]
            return self.answer(200, {"images": [b64(flat(q["width"], q["height"]))]})
        if path == "/sd/sdapi/v1/extra-single-image":
            q = json.loads(body)
            assert q["upscaler_1"]
            return self.answer(200, {"image": b64(invert(base64.b64decode(q["image"]), q["upscaling_resize"]))})
        if path == "/own/ie/v1/models":
            self.bearer()
            return self.answer(200, {"models": [
                {"id": "paint", "name": "Test painter", "license": "MIT", "tasks": ["inpaint"], "prompt": True, "max_size": 256},
                {"id": "maps", "name": "Test maps", "tasks": ["pbr_maps"], "wrap": True}]})
        if path == "/own/ie/v1/jobs":
            f = self.form(body)
            if f["model"] == b"paint":              # a slow job
                assert f["task"] == b"inpaint" and f["param.detail"] == b"7"
                same_size(f["image"], f["mask"])
                self.jobs["j-1"] = [2, invert(f["image"])]
                return self.answer(202, {"id": "j-1"})
            return self.answer(200, {"outputs": [{"channel": "normal", "png": b64(invert(f["image"]))}, {"channel": "roughness", "png": b64(f["image"])}]})
        if path == "/own/ie/v1/jobs/j-1":
            job = self.jobs["j-1"]
            job[0] -= 1
            return self.answer(200, {"id": "j-1"} if job[0] > 0 else {"outputs": [{"png": b64(job[1])}]})
        if path.startswith("/comfy"):
            self.bearer()
            route = path.split("/api", 1)[1]
            seed = "sub\\seedvr2_3b_int8_convrot.safetensors"
            empty = path.startswith("/comfy-empty")
            if route == "/models/diffusion_models":
                return self.answer(200, ["flux.safetensors"] + ([] if empty else [seed]))
            if route == "/models/vae":
                return self.answer(200, ["ae.safetensors", "seedvr2_ema_vae_fp16.safetensors"])
            if route == "/upload/image":
                f = self.form(body)
                assert f["type"] == b"temp" and f["overwrite"] == b"true"
                self.jobs["comfy"] = f["image"]
                return self.answer(200, {"name": "x.png", "subfolder": "", "type": "temp"})
            if route == "/prompt":
                p = json.loads(body)["prompt"]
                by = {s["class_type"]: s["inputs"] for s in p.values()}
                for s in p.values():
                    for v in s["inputs"].values():
                        assert not isinstance(v, list) or v[0] in p, "a wire leads nowhere"
                assert by["LoadImage"]["image"].endswith(".png [temp]") and by["UNETLoader"]["unet_name"] == seed
                assert by["VAELoader"]["vae_name"].startswith("seedvr2") and by["KSampler"]["seed"] == 5000000000
                self.jobs["scale"], self.jobs["asked"] = int(by["ResizeImageMaskNode"]["resize_type.multiplier"]), 0
                return self.answer(200, {"prompt_id": "ab-1", "number": 1, "node_errors": {}})
            if route == "/queue":
                return self.answer(200, {"queue_running": [[1, "ab-1", {}]], "queue_pending": []})
            if route == "/history/ab-1":
                self.jobs["asked"] += 1
                if self.jobs["asked"] < 3:
                    return self.answer(200, {})
                if self.jobs["scale"] == 8:
                    return self.answer(200, {"ab-1": {"outputs": {}, "status": {"status_str": "error", "completed": False, "messages": [
                        ["execution_start", {}], ["execution_error", {"exception_message": "Allocation on device"}]]}}})
                return self.answer(200, {"ab-1": {"outputs": {"11": {"images": [{"filename": "a b_1.png", "subfolder": "", "type": "temp"}]}}}})
            assert route == "/view?filename=a%20b_1.png&subfolder=&type=temp", route
            return self.answer(200, invert(self.jobs["comfy"], self.jobs["scale"]), "image/png")
        return self.answer(404, {"detail": "Not Found"})

    def do_GET(self):
        self.do_POST()

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        try:
            self.handle_one(body)
        except Exception as e:                      # noqa: BLE001, a test server reports everything
            problems.append(f"{self.path}: {type(e).__name__}: {e}")
            self.answer(400, {"error": {"message": f"{type(e).__name__}: {e}"}})


# ---- the host process, spoken to like the editor does ----

def talk(exe, messages):
    p = subprocess.Popen([exe, "--ai-host"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    for tag, body in messages:
        p.stdin.write(tag + struct.pack("<Q", len(body)) + body)
    p.stdin.flush()
    while True:
        head = p.stdout.read(12)
        if len(head) < 12:
            p.stdin.close()
            p.wait()
            return
        body = p.stdout.read(struct.unpack("<Q", head[4:])[0])
        yield head[:4], body
        if head[:4] == b"PLAN":
            p.stdin.write(b"GO  " + struct.pack("<Q", 0))
            p.stdin.flush()


def check_host(exe, plugins, port):
    suffix = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
    job = {"plugin": f"{plugins}/ie_builtin{suffix}", "settings": {}, "local_only": True}
    got = dict(talk(exe, [(b"LIST", json.dumps(job).encode())]))
    assert len(json.loads(got[b"MODL"])["models"]) == 4
    job.update(model="classic-fill", task=1, w=40, h=30, prompt="", seed=1, scale=0, wrap=False, params={})
    image = bytes((200, 100, 50, 255)) * 1200
    mask = bytearray(1200)
    mask[600:610] = b"\xff" * 10
    got = dict(talk(exe, [(b"JOB ", json.dumps(job).encode()), (b"IMG ", image), (b"MASK", bytes(mask)), (b"END ", b"")]))
    out = json.loads(got[b"OUT "])
    assert b"DONE" in got and (out["w"], out["h"], out["x"], out["y"]) == (10, 1, 0, 15) and got[b"PIX "][:3] == b"\xc8\x64\x32", got
    job["settings"] = {"endpoint": "https://example.invalid", "api_key": KEY}
    job["plugin"] = f"{plugins}/ie_stability_images{suffix}"
    job["model"] = "inpaint"
    got = dict(talk(exe, [(b"JOB ", json.dumps(job).encode()), (b"IMG ", image), (b"MASK", bytes(mask)), (b"END ", b"")]))
    assert b"Local only" in got[b"FAIL"] and b"PLAN" not in got, got
    got = dict(talk(exe, [(b"JOB ", json.dumps(job).encode()), (b"IMG ", image[:-4]), (b"END ", b"")]))
    assert b"damaged" in got[b"FAIL"], got


def main():
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    port = server.server_address[1]
    check_host(sys.argv[1], sys.argv[2], port)
    code = subprocess.call(sys.argv[1:] + [str(port)])
    for p in problems:
        print("server:", p, file=sys.stderr)
    sys.exit(code or bool(problems))


if __name__ == "__main__":
    main()
