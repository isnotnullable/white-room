#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Describe the image from text networks as ONNX files that hold no weights.

    pip install numpy onnx
    python tools/diffusion_graphs.py <models folder> data/graphs

The folder holds the authors' safetensors files under the names in FILES.
Such a file is a short JSON table followed by every weight as raw numbers, so
the files written here only say how each network computes and point into the
author's file. Nothing is converted on the person's computer.

The networks are those of SDXL, which SSD-1B makes smaller: two CLIP text
encoders, a UNet and an image decoder. How many blocks each part of the UNet
has is read from the names of the weights.

Sources: "SDXL" (Podell et al., 2023), "High-Resolution Image Synthesis with
Latent Diffusion Models" (Rombach et al., 2022), "CLIP" (Radford et al.,
2021), and the diffusers and transformers libraries (both Apache-2.0).
"""
import json
import math
import os
import struct
import sys

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

FLOAT, HALF, INT64 = TensorProto.FLOAT, TensorProto.FLOAT16, TensorProto.INT64
TYPES = {"F32": FLOAT, "F16": HALF, "I64": INT64}

# What each graph is called, and the file its weights are in.
FILES = {
    "unet": "ssd-1b-unet.safetensors",
    "text": "ssd-1b-text-encoder.safetensors",
    "text2": "ssd-1b-text-encoder-2.safetensors",
    "vae": "ssd-1b-vae.safetensors",
}


def read_places(path):
    """name -> (type, shape, offset in the file, length)"""
    with open(path, "rb") as f:
        size = struct.unpack("<Q", f.read(8))[0]
        table = json.loads(f.read(size))
    start = 8 + size
    return {name: (TYPES[t["dtype"]], tuple(t["shape"]), start + t["data_offsets"][0],
                   t["data_offsets"][1] - t["data_offsets"][0])
            for name, t in table.items() if name != "__metadata__"}


class Graph:
    """`kind` is what the network computes in. Weights of another kind are
    cast, which ONNX Runtime does once, when it loads the model."""

    def __init__(self, path, kind):
        self.file = os.path.basename(path)
        self.w = read_places(path)
        self.kind = kind
        self.nodes, self.init, self.known = [], [], {}
        self.inputs, self.outputs = [], []

    def op(self, op, *inputs, n=1, **attr):
        out = [f"t{len(self.nodes)}_{i}" for i in range(n)]
        self.nodes.append(helper.make_node(op, list(inputs), out, **attr))
        return out[0] if n == 1 else out

    def weight(self, name):
        if name not in self.known:
            kind, shape, offset, length = self.w[name]
            t = TensorProto(name=name, data_type=kind, dims=shape, data_location=TensorProto.EXTERNAL)
            for k, v in (("location", self.file), ("offset", offset), ("length", length)):
                t.external_data.add(key=k, value=str(v))
            self.init.append(t)
            same = kind == self.kind or kind == INT64
            self.known[name] = name if same else self.op("Cast", name, to=self.kind)
        return self.known[name]

    def const(self, value, kind=np.int64):
        a = np.asarray(value, kind)
        key = (a.dtype.str, a.shape, a.tobytes())
        if key not in self.known:
            self.known[key] = f"c{len(self.known)}"
            self.init.append(numpy_helper.from_array(a, self.known[key]))
        return self.known[key]

    def real(self, value):
        """A number in the kind the network computes in."""
        return self.const(value, np.float16 if self.kind == HALF else np.float32)

    def cast(self, x, kind):
        return self.op("Cast", x, to=kind)

    def input(self, name, kind, shape):
        self.inputs.append(helper.make_tensor_value_info(name, kind, shape))
        return name

    def output(self, x, name, kind, shape):
        self.nodes.append(helper.make_node("Identity", [x], [name]))
        self.outputs.append(helper.make_tensor_value_info(name, kind, shape))

    # ---- layers ----

    def linear(self, x, name):
        """The weights are stored turned, and turning them once costs nothing."""
        y = self.op("MatMul", x, self.op("Transpose", self.weight(name + ".weight"), perm=[1, 0]))
        return self.op("Add", y, self.weight(name + ".bias")) if name + ".bias" in self.w else y

    def conv(self, x, name, stride=1):
        k = self.w[name + ".weight"][1][2]
        return self.op("Conv", x, self.weight(name + ".weight"), self.weight(name + ".bias"),
                       kernel_shape=[k, k], pads=[k // 2] * 4, strides=[stride] * 2)

    def layer_norm(self, x, name):
        return self.op("LayerNormalization", x, self.weight(name + ".weight"), self.weight(name + ".bias"),
                       axis=-1, epsilon=1e-5)

    def group_norm(self, x, name, eps):
        """32 groups, as the usual exporters write it for this opset."""
        channels = self.w[name + ".weight"][1][0]
        shape = self.op("Shape", x)
        grouped = self.op("Reshape", x, self.const([0, 32, -1]))
        ones = self.real(np.ones(32))
        zeros = self.real(np.zeros(32))
        y = self.op("InstanceNormalization", grouped, ones, zeros, epsilon=eps)
        y = self.op("Reshape", y, shape)
        by = self.const([channels, 1, 1])
        scale = self.op("Reshape", self.weight(name + ".weight"), by)
        add = self.op("Reshape", self.weight(name + ".bias"), by)
        return self.op("Add", self.op("Mul", y, scale), add)

    def silu(self, x):
        return self.op("Mul", x, self.op("Sigmoid", x))

    def gelu(self, x):
        erf = self.op("Erf", self.op("Mul", x, self.real(math.sqrt(0.5))))
        return self.op("Mul", self.op("Mul", x, self.op("Add", erf, self.real(1))), self.real(0.5))

    def double(self, x):
        return self.op("Resize", x, "", self.const([1, 1, 2, 2], np.float32), mode="nearest",
                       coordinate_transformation_mode="asymmetric", nearest_mode="floor")

    def attend(self, q, k, v, heads, width, mask=None):
        """q, k, v: batch, tokens, heads * width."""
        def split(x, order):
            return self.op("Transpose", self.op("Reshape", x, self.const([0, -1, heads, width])), perm=order)
        a = self.op("MatMul", self.op("Mul", split(q, [0, 2, 1, 3]), self.real(width ** -0.5)),
                    split(k, [0, 2, 3, 1]))
        if mask:
            a = self.op("Add", a, mask)
        x = self.op("MatMul", self.op("Softmax", a, axis=-1), split(v, [0, 2, 1, 3]))
        return self.op("Reshape", self.op("Transpose", x, perm=[0, 2, 1, 3]), self.const([0, -1, heads * width]))

    def save(self, dst, title):
        graph = helper.make_graph(self.nodes, title, self.inputs, self.outputs, self.init)
        model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)], ir_version=8,
                                  producer_name="White Room")
        with open(dst, "wb") as f:
            f.write(model.SerializeToString(deterministic=True))
        print(f"{dst}: {len(self.nodes)} steps, {os.path.getsize(dst)} bytes")


def count(g, prefix):
    """How many numbered parts there are below `prefix`."""
    n = len(prefix.split("."))
    found = {int(k.split(".")[n]) for k in g.w if k.startswith(prefix + ".")}
    return 1 + max(found) if found else 0


def clip(g, second):
    """A CLIP text encoder. SDXL takes the output of the last layer but one of
    both, and of the second also a summary of the whole text."""
    ids = g.input("input_ids", INT64, [1, 77])
    # Newer versions of transformers leave the first part of the names out.
    text = "text_model." if "text_model.final_layer_norm.weight" in g.w else ""
    x = g.op("Gather", g.weight(text + "embeddings.token_embedding.weight"), ids, axis=0)
    x = g.op("Add", x, g.weight(text + "embeddings.position_embedding.weight"))
    width = g.w[text + "embeddings.token_embedding.weight"][1][1]
    heads = width // 64
    # A word sees only itself and the words before it.
    mask = g.const(np.triu(np.full((77, 77), -1e9), 1), np.float32)
    layers = count(g, text + "encoder.layers")
    # The first encoder's file holds all its layers; the last is not needed.
    for i in range(layers):
        if i == layers - 1:
            g.output(x, "hidden", FLOAT, [1, 77, width])
            if not second:
                return
        name = f"{text}encoder.layers.{i}."
        y = g.layer_norm(x, name + "layer_norm1")
        q, k, v = (g.linear(y, f"{name}self_attn.{p}_proj") for p in "qkv")
        x = g.op("Add", x, g.linear(g.attend(q, k, v, heads, 64, mask), name + "self_attn.out_proj"))
        y = g.linear(g.layer_norm(x, name + "layer_norm2"), name + "mlp.fc1")
        if second:
            y = g.gelu(y)
        else:  # x * sigmoid(1.702 x)
            y = g.op("Mul", y, g.op("Sigmoid", g.op("Mul", y, g.real(1.702))))
        x = g.op("Add", x, g.linear(y, name + "mlp.fc2"))
    x = g.layer_norm(x, text + "final_layer_norm")
    # The summary is taken where the text ends, at the first end mark.
    end = g.op("Equal", ids, g.const(49407))
    at = g.op("ArgMax", g.cast(end, INT64), axis=1, keepdims=0)
    x = g.op("Gather", x, g.op("Squeeze", at), axis=1)
    g.output(g.linear(x, "text_projection"), "pooled", FLOAT, [1, width])


def unet(g):
    g.input("sample", FLOAT, [1, 4, "height", "width"])
    g.input("timestep", FLOAT, [1])
    g.input("context", FLOAT, [1, 77, 2048])
    g.input("pooled", FLOAT, [1, 1280])
    g.input("time_ids", FLOAT, [6])
    context = g.cast("context", g.kind)

    def waves(values, width):
        """values: n numbers -> n, width; cosines first, then sines."""
        half = width // 2
        freqs = g.const(np.exp(-math.log(10000) * np.arange(half) / half), np.float32)
        a = g.op("Mul", g.op("Unsqueeze", values, g.const([1])), freqs)
        return g.op("Concat", g.op("Cos", a), g.op("Sin", a), axis=1)

    def embed(x, name):
        return g.linear(g.silu(g.linear(x, name + ".linear_1")), name + ".linear_2")

    width = g.w["conv_in.weight"][1][0]
    time = embed(g.cast(waves("timestep", width), g.kind), "time_embedding")
    sizes = g.op("Reshape", waves("time_ids", 256), g.const([1, -1]))
    extra = g.cast(g.op("Concat", "pooled", sizes, axis=1), g.kind)
    time = g.silu(g.op("Add", time, embed(extra, "add_embedding")))

    def resnet(x, name):
        h = g.conv(g.silu(g.group_norm(x, name + ".norm1", 1e-5)), name + ".conv1")
        t = g.linear(time, name + ".time_emb_proj")
        h = g.op("Add", h, g.op("Unsqueeze", t, g.const([2, 3])))
        h = g.conv(g.silu(g.group_norm(h, name + ".norm2", 1e-5)), name + ".conv2")
        if name + ".conv_shortcut.weight" in g.w:
            x = g.conv(x, name + ".conv_shortcut")
        return g.op("Add", x, h)

    def attention(x, source, name):
        q = g.linear(x, name + ".to_q")
        k, v = (g.linear(source, f"{name}.to_{p}") for p in "kv")
        channels = g.w[name + ".to_q.weight"][1][0]
        return g.linear(g.attend(q, k, v, channels // 64, 64), name + ".to_out.0")

    def transformer(x, name):
        shape = g.op("Shape", x)
        channels = g.w[name + ".proj_in.weight"][1][0]
        y = g.group_norm(x, name + ".norm", 1e-6)
        y = g.op("Reshape", g.op("Transpose", y, perm=[0, 2, 3, 1]), g.const([0, -1, channels]))
        y = g.linear(y, name + ".proj_in")
        for i in range(count(g, name + ".transformer_blocks")):
            block = f"{name}.transformer_blocks.{i}"
            z = g.layer_norm(y, block + ".norm1")
            y = g.op("Add", y, attention(z, z, block + ".attn1"))
            y = g.op("Add", y, attention(g.layer_norm(y, block + ".norm2"), context, block + ".attn2"))
            z = g.linear(g.layer_norm(y, block + ".norm3"), block + ".ff.net.0.proj")
            value, gate = g.op("Split", z, n=2, axis=-1)
            y = g.op("Add", y, g.linear(g.op("Mul", value, g.gelu(gate)), block + ".ff.net.2"))
        y = g.linear(y, name + ".proj_out")
        height_width = g.op("Slice", shape, g.const([2]), g.const([4]))
        back = g.op("Concat", g.const([0]), height_width, g.const([channels]), axis=0)
        y = g.op("Transpose", g.op("Reshape", y, back), perm=[0, 3, 1, 2])
        return g.op("Add", y, x)

    def level(x, name, i):
        x = resnet(x, f"{name}.resnets.{i}")
        if count(g, f"{name}.attentions.{i}.transformer_blocks"):
            x = transformer(x, f"{name}.attentions.{i}")
        return x

    x = g.conv(g.cast("sample", g.kind), "conv_in")
    kept = [x]
    for b in range(count(g, "down_blocks")):
        name = f"down_blocks.{b}"
        for i in range(count(g, name + ".resnets")):
            x = level(x, name, i)
            kept.append(x)
        if count(g, name + ".downsamplers"):
            x = g.conv(x, name + ".downsamplers.0.conv", stride=2)
            kept.append(x)
    # The smaller model leaves parts of the middle out.
    x = resnet(x, "mid_block.resnets.0")
    if count(g, "mid_block.attentions.0.transformer_blocks"):
        x = transformer(x, "mid_block.attentions.0")
    elif count(g, "mid_block.attentions"):
        raise ValueError("a middle attention without blocks is not expected")
    if count(g, "mid_block.resnets") > 1:
        x = resnet(x, "mid_block.resnets.1")
    for b in range(count(g, "up_blocks")):
        name = f"up_blocks.{b}"
        for i in range(count(g, name + ".resnets")):
            x = level(g.op("Concat", x, kept.pop(), axis=1), name, i)
        if count(g, name + ".upsamplers"):
            x = g.conv(g.double(x), name + ".upsamplers.0.conv")
    x = g.conv(g.silu(g.group_norm(x, "conv_norm_out", 1e-5)), "conv_out")
    g.output(g.cast(x, FLOAT), "noise", FLOAT, [1, 4, "out_height", "out_width"])


def decoder(g):
    """The image decoder. It overflows with 16-bit numbers, so it computes in 32."""
    g.input("latent", FLOAT, [1, 4, "height", "width"])

    def resnet(x, name):
        h = g.conv(g.silu(g.group_norm(x, name + ".norm1", 1e-6)), name + ".conv1")
        h = g.conv(g.silu(g.group_norm(h, name + ".norm2", 1e-6)), name + ".conv2")
        if name + ".conv_shortcut.weight" in g.w:
            x = g.conv(x, name + ".conv_shortcut")
        return g.op("Add", x, h)

    x = g.conv(g.conv("latent", "post_quant_conv"), "decoder.conv_in")
    x = resnet(x, "decoder.mid_block.resnets.0")
    at = "decoder.mid_block.attentions.0"
    channels = g.w[at + ".group_norm.weight"][1][0]
    shape = g.op("Shape", x)
    y = g.group_norm(x, at + ".group_norm", 1e-6)
    y = g.op("Reshape", g.op("Transpose", y, perm=[0, 2, 3, 1]), g.const([0, -1, channels]))
    q, k, v = (g.linear(y, f"{at}.to_{p}") for p in "qkv")
    y = g.linear(g.attend(q, k, v, 1, channels), at + ".to_out.0")
    y = g.op("Reshape", g.op("Transpose", y, perm=[0, 2, 1]), shape)
    x = resnet(g.op("Add", x, y), "decoder.mid_block.resnets.1")
    for b in range(count(g, "decoder.up_blocks")):
        name = f"decoder.up_blocks.{b}"
        for i in range(count(g, name + ".resnets")):
            x = resnet(x, f"{name}.resnets.{i}")
        if count(g, name + ".upsamplers"):
            x = g.conv(g.double(x), name + ".upsamplers.0.conv")
    x = g.conv(g.silu(g.group_norm(x, "decoder.conv_norm_out", 1e-6)), "decoder.conv_out")
    g.output(x, "image", FLOAT, [1, 3, "out_height", "out_width"])


# name: (how to build it, what it computes in)
PARTS = {
    "text": (lambda g: clip(g, False), FLOAT),
    "text2": (lambda g: clip(g, True), FLOAT),
    "unet": (unet, HALF),
    "vae": (decoder, FLOAT),
}


def build(part, weights, dst, kind=None):
    make, own = PARTS[part]
    g = Graph(weights, kind or own)
    make(g)
    g.save(dst, part)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    os.makedirs(sys.argv[2], exist_ok=True)
    for part, file in FILES.items():
        build(part, os.path.join(sys.argv[1], file), os.path.join(sys.argv[2], f"ssd-1b-{part}.graph.onnx"))
