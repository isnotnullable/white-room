#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Describe the upscalers' networks as ONNX files that hold no weights.

    pip install numpy onnx
    python tools/pth_graphs.py <folder with the .pth files> data/graphs

The authors publish PyTorch checkpoints. Those are plain, uncompressed zip
files, so every weight sits in them as raw numbers at a known place. The files
written here say how the network computes, and point into the author's
checkpoint for the weights. The editor ships these small files; the person
downloads the checkpoint, unchanged, from its author. Nothing is converted on
their computer, and no code stored in a checkpoint is ever run.

Sources: "Real-ESRGAN" (Wang et al., 2021; code BSD-3-Clause), "ESRGAN" (Wang
et al., 2018), and "Activating More Pixels in Image Super-Resolution
Transformer" (Chen et al., 2023; code Apache-2.0).
"""
import math
import os
import pickle
import struct
import sys
import zipfile

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

TYPES = {"FloatStorage": (TensorProto.FLOAT, 4), "LongStorage": (TensorProto.INT64, 8)}
END = 2 ** 62


class Dict(dict):
    """Stands in for OrderedDict, which checkpoints give extra attributes."""


def read_places(path):
    """name -> (type, shape, offset in the file, length)"""
    z = zipfile.ZipFile(path)
    root = next(n for n in z.namelist() if n.endswith("data.pkl"))[: -len("data.pkl")]

    def start(name):
        info = z.getinfo(name)
        if info.compress_type != zipfile.ZIP_STORED:
            raise ValueError(f"{path}: {name} is compressed")
        with open(path, "rb") as f:
            f.seek(info.header_offset)
            head = f.read(30)
        return info.header_offset + 30 + sum(struct.unpack("<HH", head[26:30]))

    def rebuild(storage, offset, size, stride, *_):
        dense = 1
        for n, s in zip(reversed(size), reversed(stride)):
            if n != 1 and s != dense:
                raise ValueError(f"{path}: a weight is not stored in one piece")
            dense *= n
        (kind, item), name = storage
        return kind, tuple(size), start(name) + offset * item, dense * item

    class Reader(pickle.Unpickler):
        def find_class(self, module, name):
            if (module, name) == ("torch._utils", "_rebuild_tensor_v2"):
                return rebuild
            if module == "torch" and name in TYPES:
                return name
            if (module, name) == ("collections", "OrderedDict"):
                return Dict
            raise pickle.UnpicklingError(f"unexpected {module}.{name}")

        def persistent_load(self, pid):
            return TYPES[pid[1]], f"{root}data/{pid[2]}"

    data = Reader(z.open(root + "data.pkl")).load()
    return data.get("params_ema", data.get("params", data))


class Graph:
    def __init__(self, path):
        self.file = os.path.basename(path)
        self.w = read_places(path)
        self.nodes, self.init, self.known = [], [], {}

    def op(self, kind, *inputs, n=1, **attr):
        out = [f"t{len(self.nodes)}_{i}" for i in range(n)]
        self.nodes.append(helper.make_node(kind, list(inputs), out, **attr))
        return out[0] if n == 1 else out

    def weight(self, name):
        """A tensor inside the checkpoint."""
        if name not in self.known:
            kind, shape, offset, length = self.w[name]
            t = TensorProto(name=name, data_type=kind, dims=shape, data_location=TensorProto.EXTERNAL)
            for k, v in (("location", self.file), ("offset", offset), ("length", length)):
                t.external_data.add(key=k, value=str(v))
            self.init.append(t)
            self.known[name] = name
        return name

    def const(self, value, kind=np.int64):
        a = np.array(value, kind)
        key = (a.dtype.str, a.shape, a.tobytes())
        if key not in self.known:
            self.known[key] = f"c{len(self.known)}"
            self.init.append(numpy_helper.from_array(a, self.known[key]))
        return self.known[key]

    def real(self, value):
        return self.const(value, np.float32)

    def conv(self, x, name):
        k = self.w[name + ".weight"][1][2]
        return self.op("Conv", x, self.weight(name + ".weight"), self.weight(name + ".bias"),
                       kernel_shape=[k, k], pads=[k // 2] * 4)

    def linear(self, x, name):
        """The weights are stored turned, and turning them once costs nothing."""
        turned = self.op("Transpose", self.weight(name + ".weight"), perm=[1, 0])
        return self.op("Add", self.op("MatMul", x, turned), self.weight(name + ".bias"))

    def norm(self, x, name):
        return self.op("LayerNormalization", x, self.weight(name + ".weight"), self.weight(name + ".bias"), axis=-1, epsilon=1e-5)

    def leaky(self, x, slope):
        return self.op("LeakyRelu", x, alpha=slope)

    def gelu(self, x):
        erf = self.op("Erf", self.op("Mul", x, self.real(math.sqrt(0.5))))
        return self.op("Mul", self.op("Mul", x, self.op("Add", erf, self.real(1))), self.real(0.5))

    def reshape(self, x, *dims):
        if all(isinstance(d, int) for d in dims):
            return self.op("Reshape", x, self.const(dims))
        shape = self.op("Concat", *[self.const([d]) if isinstance(d, int) else d for d in dims], axis=0)
        return self.op("Reshape", x, shape)

    def turn(self, x, *perm):
        return self.op("Transpose", x, perm=perm)

    def double(self, x):
        return self.op("Resize", x, "", self.real([1, 1, 2, 2]), mode="nearest",
                       coordinate_transformation_mode="asymmetric", nearest_mode="floor")

    def save(self, out, dst):
        self.nodes.append(helper.make_node("Identity", [out], ["upscaled"]))
        io_in = helper.make_tensor_value_info("image", TensorProto.FLOAT, [1, 3, "height", "width"])
        io_out = helper.make_tensor_value_info("upscaled", TensorProto.FLOAT, [1, 3, "out_height", "out_width"])
        graph = helper.make_graph(self.nodes, "upscaler", [io_in], [io_out], self.init)
        model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)], ir_version=8,
                                  producer_name="White Room")
        with open(dst, "wb") as f:
            f.write(model.SerializeToString(deterministic=True))
        print(f"{dst}: {len(self.nodes)} steps, {os.path.getsize(dst)} bytes")


def compact(g):
    """Real-ESRGAN's small network: convolutions, then the input added."""
    last = max(int(k.split(".")[1]) for k in g.w)
    x = "image"
    for i in range(last + 1):
        if len(g.w[f"body.{i}.weight"][1]) == 4:
            x = g.conv(x, f"body.{i}")
        else:
            x = g.op("PRelu", x, g.op("Unsqueeze", g.weight(f"body.{i}.weight"), g.const([1, 2])))
    detail = g.op("DepthToSpace", x, blocksize=4, mode="CRD")
    return g.op("Add", detail, g.double(g.double("image")))


def rrdb(g):
    """Real-ESRGAN's large network: residual-in-residual dense blocks."""
    def dense(x, name):
        seen = [x]
        for i in range(1, 5):
            y = seen[0] if i == 1 else g.op("Concat", *seen, axis=1)
            seen.append(g.leaky(g.conv(y, f"{name}.conv{i}"), 0.2))
        y = g.conv(g.op("Concat", *seen, axis=1), f"{name}.conv5")
        return g.op("Add", g.op("Mul", y, g.real(0.2)), x)

    first = x = g.conv("image", "conv_first")
    for b in range(1 + max(int(k.split(".")[1]) for k in g.w if k.startswith("body."))):
        y = x
        for r in (1, 2, 3):
            y = dense(y, f"body.{b}.rdb{r}")
        x = g.op("Add", g.op("Mul", y, g.real(0.2)), x)
    x = g.op("Add", g.conv(x, "conv_body"), first)
    for name in ("conv_up1", "conv_up2"):
        x = g.leaky(g.conv(g.double(x), name), 0.2)
    return g.conv(g.leaky(g.conv(x, "conv_hr"), 0.2), "conv_last")


def hat(g):
    """HAT: attention in windows of 16, every other time shifted by 8, with a
    channel attention branch, and windows that look 4 pixels past their edge.
    The sides of the picture must be multiples of 16."""
    WIN, SHIFT, EDGE, HEADS = 16, 8, 4, 6
    WIDE = WIN + 2 * EDGE
    dim = g.w["conv_first.weight"][1][0]
    head = dim // HEADS
    scale = g.real(head ** -0.5)
    size = g.op("Shape", "image")
    h, w = (g.op("Slice", size, g.const([a]), g.const([a + 1])) for a in (2, 3))
    rows, cols = (g.op("Div", s, g.const([WIN])) for s in (h, w))

    def windows(x, channels):           # 1,h,w,c -> n,256,c
        x = g.turn(g.reshape(x, rows, WIN, cols, WIN, channels), 0, 2, 1, 3, 4)
        return g.reshape(x, -1, WIN * WIN, channels)

    def together(x):                    # and back
        x = g.turn(g.reshape(x, rows, cols, WIN, WIN, dim), 0, 2, 1, 3, 4)
        return g.reshape(x, 1, h, w, dim)

    def roll(x, by):                    # what leaves at one side enters at the other
        for axis in (1, 2):
            a = g.op("Slice", x, g.const([by]), g.const([END]), g.const([axis]))
            b = g.op("Slice", x, g.const([0]), g.const([by]), g.const([axis]))
            x = g.op("Concat", a, b, axis=axis)
        return x

    def bias(name, index, across):      # one number per head for each distance
        table = g.op("Gather", g.weight(name), g.weight(index), axis=0)
        return g.turn(table, 2, 0, 1)

    def attend(q, k, v, add, mask=None):
        def heads(x, last):
            return g.turn(g.reshape(x, 0, -1, HEADS, head), *((0, 2, 3, 1) if last else (0, 2, 1, 3)))
        a = g.op("Add", g.op("MatMul", g.op("Mul", heads(q, False), scale), heads(k, True)), add)
        if mask:
            a = g.op("Add", a, mask)
        x = g.op("MatMul", g.op("Softmax", a, axis=-1), heads(v, False))
        return g.reshape(g.turn(x, 0, 2, 1, 3), 0, -1, dim)

    def mlp(x, name):
        y = g.linear(g.gelu(g.linear(g.norm(x, name + ".norm2"), name + ".mlp.fc1")), name + ".mlp.fc2")
        return g.op("Add", x, y)

    # After a shift, windows at the border hold pieces from opposite sides,
    # which must not look at each other: number the pieces and compare.
    def piece(length):
        at = g.op("Range", g.const(0), g.op("Squeeze", length), g.const(1))
        far = [g.op("Cast", g.op("GreaterOrEqual", at, g.op("Sub", length, g.const([d]))), to=TensorProto.INT64) for d in (WIN, SHIFT)]
        return g.op("Add", *far)
    number = g.op("Add", g.op("Mul", g.reshape(piece(h), -1, 1), g.const([3])), g.reshape(piece(w), 1, -1))
    number = windows(number, 1)
    apart = g.op("Equal", number, g.turn(number, 0, 2, 1))
    mask = g.op("Unsqueeze", g.op("Where", apart, g.real(0), g.real(-100)), g.const([1]))

    def hybrid(x, name, shift):
        y = g.norm(x, name + ".norm1")
        c = g.conv(g.gelu(g.conv(g.turn(y, 0, 3, 1, 2), name + ".conv_block.cab.0")), name + ".conv_block.cab.2")
        a = g.op("Relu", g.conv(g.op("GlobalAveragePool", c), name + ".conv_block.cab.3.attention.1"))
        c = g.op("Mul", c, g.op("Sigmoid", g.conv(a, name + ".conv_block.cab.3.attention.3")))
        q, k, v = g.op("Split", g.linear(windows(roll(y, SHIFT) if shift else y, dim), name + ".attn.qkv"), n=3, axis=-1)
        add = bias(name + ".attn.relative_position_bias_table", "relative_position_index_SA", WIN)
        y = together(g.linear(attend(q, k, v, add, mask if shift else None), name + ".attn.proj"))
        if shift:
            y = roll(y, -SHIFT)
        return mlp(g.op("Add", g.op("Add", x, y), g.op("Mul", g.turn(c, 0, 2, 3, 1), g.real(0.01))), name)

    # Where the wide windows take their pixels, in a picture with a border.
    def places(count):
        start = g.op("Mul", g.op("Range", g.const(0), g.op("Squeeze", count), g.const(1)), g.const([WIN]))
        return g.reshape(g.op("Add", g.reshape(start, -1, 1), g.const([list(range(WIDE))])), -1)
    wide_rows, wide_cols = places(rows), places(cols)

    def overlapping(x, name):
        q, k, v = g.op("Split", g.linear(g.norm(x, name + ".norm1"), name + ".qkv"), n=3, axis=-1)

        def wide(t):
            t = g.op("Pad", t, g.const([0, EDGE, EDGE, 0, 0, EDGE, EDGE, 0]))
            t = g.op("Gather", g.op("Gather", t, wide_rows, axis=1), wide_cols, axis=2)
            t = g.turn(g.reshape(t, rows, WIDE, cols, WIDE, dim), 0, 2, 1, 3, 4)
            return g.reshape(t, -1, WIDE * WIDE, dim)
        add = bias(name + ".relative_position_bias_table", "relative_position_index_OCA", WIDE)
        y = together(attend(windows(q, dim), wide(k), wide(v), add))
        return mlp(g.op("Add", g.linear(y, name + ".proj"), x), name)

    mean = g.real(np.array([0.4488, 0.4371, 0.4040]).reshape(1, 3, 1, 1))
    first = g.conv(g.op("Sub", "image", mean), "conv_first")
    x = g.norm(g.turn(first, 0, 2, 3, 1), "patch_embed.norm")
    for i in range(1 + max(int(k.split(".")[1]) for k in g.w if k.startswith("layers."))):
        name, y = f"layers.{i}", x
        blocks = {int(k.split(".")[4]) for k in g.w if k.startswith(name + ".residual_group.blocks.")}
        for b in sorted(blocks):
            y = hybrid(y, f"{name}.residual_group.blocks.{b}", b % 2 == 1)
        y = overlapping(y, name + ".residual_group.overlap_attn")
        x = g.op("Add", x, g.turn(g.conv(g.turn(y, 0, 3, 1, 2), name + ".conv"), 0, 2, 3, 1))
    x = g.op("Add", g.conv(g.turn(g.norm(x, "norm"), 0, 3, 1, 2), "conv_after_body"), first)
    x = g.leaky(g.conv(x, "conv_before_upsample.0"), 0.01)
    for name in ("upsample.0", "upsample.2"):
        x = g.op("DepthToSpace", g.conv(x, name), blocksize=2, mode="CRD")
    return g.op("Add", g.conv(x, "conv_last"), mean)


FILES = {
    "realesr-general-x4v3.pth": compact,
    "RealESRGAN_x4plus.pth": rrdb,
    "Real_HAT_GAN_SRx4.pth": hat,
    "Real_HAT_GAN_sharper.pth": hat,
}

if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    os.makedirs(sys.argv[2], exist_ok=True)
    for file, build in FILES.items():
        graph = Graph(os.path.join(sys.argv[1], file))
        graph.save(build(graph), os.path.join(sys.argv[2], file[:-4] + ".graph.onnx"))
