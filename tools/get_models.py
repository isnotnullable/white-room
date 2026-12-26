#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Get ONNX Runtime and models from data/ai_models.json, as the editor does.

    python tools/get_models.py linux-x64 <folder> realesrgan-x4plus ...
"""
import hashlib
import io
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
import zipfile

CATALOG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "ai_models.json")


def download(url):
    """A server that is busy or limits how often it is asked gets another try."""
    for wait in (15, 30, 60, 120):
        try:
            return urllib.request.urlopen(url, timeout=300).read()
        except urllib.error.HTTPError as e:
            if e.code != 429 and e.code < 500:
                raise
            print(f"{url}: HTTP {e.code}, trying again in {wait} s", flush=True)
            time.sleep(wait)
    return urllib.request.urlopen(url, timeout=300).read()


def fetch(entry):
    data = download(entry["url"])
    if hashlib.sha256(data).hexdigest() != entry["sha256"] or len(data) != entry["bytes"]:
        sys.exit(f"{entry['url']}: not the expected file")
    print(entry["url"], len(data))
    return data


def main(system, folder, names):
    with open(CATALOG, encoding="utf-8") as f:
        catalog = json.loads(re.sub(r"^\s*//.*$", "", f.read(), flags=re.M))
    runtime = next(r for r in catalog["runtime"] if r["system"] == system)
    models = {m["id"]: m for m in catalog["models"]}
    with zipfile.ZipFile(io.BytesIO(fetch(runtime))) as z:
        for name, to in runtime["files"].items():
            with open(os.path.join(folder, to), "wb") as f:
                f.write(z.read(name))
    for name in names:
        for part in [models[name], *models[name].get("more", [])]:
            with open(os.path.join(folder, part["file"]), "wb") as f:
                f.write(fetch(part))


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2], sys.argv[3:])
