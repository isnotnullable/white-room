#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Describe the upscalers' and repair models' networks as ONNX files that hold no weights.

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
Transformer" (Chen et al., 2023; code Apache-2.0); "Towards Flexible Blind JPEG
Artifacts Removal" (FBCNN, Jiang et al., 2021; code Apache-2.0); "Simple
Baselines for Image Restoration" (NAFNet, Chen et al., 2022; code MIT);
"Practical Blind Denoising via Swin-Conv-UNet and Data Synthesis" (SCUNet,
Zhang et al., 2022; code Apache-2.0); "DDColor: Towards Photo-Realistic Image
Colorization via Dual Decoders" (Kang et al., 2023; code Apache-2.0); "Swift Parameter-free Attention Network"
(SPAN, Wan et al., 2023; code Apache-2.0), as trained by Kim2091 for PBRify
(CC0).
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
    """name -> (type, shape, offset in the file, length, order)
    `order` turns the tensor as stored into the weight, or is None."""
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
        def dense(axes):
            step = 1
            for i in reversed(axes):
                if size[i] != 1 and stride[i] != step:
                    return None
                step *= size[i]
            return step

        # Most weights are stored as they are used, some with their axes turned.
        order = list(range(len(size)))
        if dense(order) is None:
            order.sort(key=lambda i: -stride[i])
        count = dense(order)
        if count is None:
            raise ValueError(f"{path}: a weight is not stored in one piece")
        back = None if order == sorted(order) else tuple(int(i) for i in np.argsort(order))
        (kind, item), name = storage
        return kind, tuple(size), start(name) + offset * item, count * item, back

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
        self.nodes, self.init, self.known = [], [], {}
        self.folder = os.path.dirname(path)
        self.read(os.path.basename(path), "")

    def read(self, file, prefix):
        """Takes the weights from this checkpoint from here on. `prefix` keeps
        apart checkpoints that use the same names."""
        self.file, self.prefix = file, prefix
        self.w = read_places(os.path.join(self.folder, file))

    def op(self, kind, *inputs, n=1, **attr):
        out = [f"t{len(self.nodes)}_{i}" for i in range(n)]
        self.nodes.append(helper.make_node(kind, list(inputs), out, **attr))
        return out[0] if n == 1 else out

    def weight(self, name):
        """A tensor inside the checkpoint."""
        key = self.prefix + name
        if key not in self.known:
            kind, shape, offset, length, order = self.w[name]
            if order:  # the file holds it turned
                shape = tuple(shape[order.index(i)] for i in range(len(order)))
            t = TensorProto(name=key, data_type=kind, dims=shape, data_location=TensorProto.EXTERNAL)
            for k, v in (("location", self.file), ("offset", offset), ("length", length)):
                t.external_data.add(key=k, value=str(v))
            self.init.append(t)
            self.known[key] = self.op("Transpose", key, perm=order) if order else key
        return self.known[key]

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

    def norm_at(self, x, name, eps):
        return self.op("LayerNormalization", x, self.weight(name + ".weight"), self.weight(name + ".bias"),
                       axis=-1, epsilon=eps)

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

    def save(self, out, dst, channels=3):
        self.nodes.append(helper.make_node("Identity", [out], ["upscaled"]))
        io_in = helper.make_tensor_value_info("image", TensorProto.FLOAT, [1, 3, "height", "width"])
        io_out = helper.make_tensor_value_info("upscaled", TensorProto.FLOAT, [1, channels, "out_height", "out_width"])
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


def fbcnn(g):
    """FBCNN: a U-shaped network that first guesses how hard the JPEG file was
    compressed, and lets that guess steer the way back up."""
    def block(x, name):
        return g.op("Add", x, g.conv(g.op("Relu", g.conv(x, name + ".0")), name + ".2"))

    def up(x, name):
        return g.op("ConvTranspose", x, g.weight(name + ".weight"), g.weight(name + ".bias"),
                    kernel_shape=[2, 2], strides=[2, 2])

    def down(x, name):
        return g.op("Conv", x, g.weight(name + ".weight"), g.weight(name + ".bias"), kernel_shape=[2, 2], strides=[2, 2])

    def dense(x, name):
        return g.op("Gemm", x, g.weight(name + ".weight"), g.weight(name + ".bias"), transB=1)

    saved = [g.conv("image", "m_head")]
    x = saved[0]
    for level in (1, 2, 3):
        for i in range(4):
            x = block(x, f"m_down{level}.{i}.res")
        x = down(x, f"m_down{level}.4")
        saved.append(x)
    for i in range(4):
        x = block(x, f"m_body_encoder.{i}.res")
    q = x
    for i in range(4):
        q = block(q, f"qf_pred.{i}.res")
    q = g.op("Flatten", g.op("GlobalAveragePool", q))
    q = g.op("Relu", dense(q, "qf_pred.6"))
    q = g.op("Relu", dense(q, "qf_pred.8"))
    q = g.op("Sigmoid", dense(q, "qf_pred.10"))
    for i in (0, 2, 4):
        q = g.op("Relu", dense(q, f"qf_embed.{i}"))
    for i in range(4):
        x = block(x, f"m_body_decoder.{i}.res")
    for level in (3, 2, 1):
        gamma = g.reshape(g.op("Sigmoid", dense(q, f"to_gamma_{level}.0")), 1, -1, 1, 1)
        beta = g.reshape(g.op("Tanh", dense(q, f"to_beta_{level}.0")), 1, -1, 1, 1)
        x = up(g.op("Add", x, saved[level]), f"m_up{level}.0")
        for i in range(1, 5):
            name = f"m_up{level}.{i}.res"
            y = g.conv(g.op("Relu", g.conv(x, name + ".0")), name + ".2")
            x = g.op("Add", x, g.op("Add", g.op("Mul", gamma, y), beta))
    return g.conv(g.op("Add", x, saved[0]), "m_tail")


def nafnet(g):
    """NAFNet: a U-shaped network without activation functions. Halves of the
    channels are multiplied with each other instead."""
    def count(prefix, at):
        return 1 + max((int(k.split(".")[at]) for k in g.w if k.startswith(prefix)), default=-1)

    def conv(x, name, groups=1, stride=1):
        k = g.w[name + ".weight"][1][2]
        inputs = [x, g.weight(name + ".weight")]
        if name + ".bias" in g.w:
            inputs.append(g.weight(name + ".bias"))
        return g.op("Conv", *inputs, kernel_shape=[k, k], pads=[(k - stride) // 2] * 4, group=groups,
                    strides=[stride, stride])

    def norm(x, name):                  # over the channels of each pixel
        y = g.op("LayerNormalization", g.turn(x, 0, 2, 3, 1), g.weight(name + ".weight"), g.weight(name + ".bias"),
                 axis=-1, epsilon=1e-6)
        return g.turn(y, 0, 3, 1, 2)

    def gate(x):
        a, b = g.op("Split", x, n=2, axis=1)
        return g.op("Mul", a, b)

    def block(x, name):
        y = conv(norm(x, name + ".norm1"), name + ".conv1")
        y = gate(conv(y, name + ".conv2", groups=g.w[name + ".conv2.weight"][1][0]))
        y = g.op("Mul", y, conv(g.op("GlobalAveragePool", y), name + ".sca.1"))
        x = g.op("Add", x, g.op("Mul", conv(y, name + ".conv3"), g.weight(name + ".beta")))
        y = gate(conv(norm(x, name + ".norm2"), name + ".conv4"))
        return g.op("Add", x, g.op("Mul", conv(y, name + ".conv5"), g.weight(name + ".gamma")))

    x = conv("image", "intro")
    saved = []
    levels = count("downs.", 1)
    for level in range(levels):
        for i in range(count(f"encoders.{level}.", 2)):
            x = block(x, f"encoders.{level}.{i}")
        saved.append(x)
        x = conv(x, f"downs.{level}", stride=2)
    for i in range(count("middle_blks.", 1)):
        x = block(x, f"middle_blks.{i}")
    for level in range(levels):
        x = g.op("DepthToSpace", conv(x, f"ups.{level}.0"), blocksize=2, mode="CRD")
        x = g.op("Add", x, saved[-1 - level])
        for i in range(count(f"decoders.{level}.", 2)):
            x = block(x, f"decoders.{level}.{i}")
    return g.op("Add", conv(x, "ending"), "image")


def scunet(g):
    """SCUNet: in every block, half of the channels go through convolutions and
    half through attention in windows of 8, every other time shifted by 4.
    The sides of the picture must be multiples of 64."""
    WIN, SHIFT, HEAD = 8, 4, 32
    at = np.arange(WIN)
    cord = np.stack(np.meshgrid(at, at, indexing="ij"), -1).reshape(-1, 2)
    apart_by = cord[:, None] - cord[None] + WIN - 1
    distance = apart_by[..., 0] * (2 * WIN - 1) + apart_by[..., 1]
    size = g.op("Shape", "image")
    height, width = (g.op("Slice", size, g.const([a]), g.const([a + 1])) for a in (2, 3))

    def conv(x, name, stride=1, kind="Conv"):
        k = g.w[name + ".weight"][1][2]
        inputs = [x, g.weight(name + ".weight")]
        if name + ".bias" in g.w:
            inputs.append(g.weight(name + ".bias"))
        return g.op(kind, *inputs, kernel_shape=[k, k], strides=[stride, stride],
                    pads=[0 if stride > 1 else k // 2] * 4)

    def roll(x, by):
        for axis in (1, 2):
            a = g.op("Slice", x, g.const([by]), g.const([END]), g.const([axis]))
            b = g.op("Slice", x, g.const([0]), g.const([by]), g.const([axis]))
            x = g.op("Concat", a, b, axis=axis)
        return x

    def attention(x, name, rows, cols, h, w, dim, mask):
        heads = dim // HEAD
        x = g.turn(g.reshape(x, rows, WIN, cols, WIN, dim), 0, 2, 1, 3, 4)
        x = g.reshape(x, -1, WIN * WIN, dim)
        q, k, v = g.op("Split", g.linear(x, name + ".embedding_layer"), n=3, axis=-1)

        def split(t):
            return g.turn(g.reshape(t, 0, -1, heads, HEAD), 0, 2, 1, 3)
        a = g.op("MatMul", g.op("Mul", split(q), g.real(HEAD ** -0.5)), g.turn(split(k), 0, 1, 3, 2))
        table = g.reshape(g.weight(name + ".relative_position_params"), heads, -1)
        a = g.op("Add", a, g.op("Gather", table, g.const(distance), axis=1))
        if mask:
            a = g.op("Add", a, mask)
        x = g.op("MatMul", g.op("Softmax", a, axis=-1), split(v))
        x = g.linear(g.reshape(g.turn(x, 0, 2, 1, 3), 0, -1, dim), name + ".linear")
        x = g.turn(g.reshape(x, rows, cols, WIN, WIN, dim), 0, 2, 1, 3, 4)
        return g.reshape(x, 1, h, w, dim)

    # For each depth: the size, the number of windows and the shifted windows' mask.
    depth = {}
    for level in range(4):
        h, w = (g.op("Div", s, g.const([1 << level])) for s in (height, width))
        rows, cols = (g.op("Div", s, g.const([WIN])) for s in (h, w))

        def piece(length):
            at = g.op("Range", g.const(0), g.op("Squeeze", length), g.const(1))
            far = [g.op("Cast", g.op("GreaterOrEqual", at, g.op("Sub", length, g.const([d]))), to=TensorProto.INT64)
                   for d in (WIN, SHIFT)]
            return g.op("Add", *far)
        number = g.op("Add", g.op("Mul", g.reshape(piece(h), -1, 1), g.const([3])), g.reshape(piece(w), 1, -1))
        number = g.turn(g.reshape(number, rows, WIN, cols, WIN), 0, 2, 1, 3)
        number = g.reshape(number, -1, WIN * WIN, 1)
        same = g.op("Equal", number, g.turn(number, 0, 2, 1))
        mask = g.op("Unsqueeze", g.op("Where", same, g.real(0), g.real(-1e9)), g.const([1]))
        depth[level] = h, w, rows, cols, mask

    def block(x, name, level, shift):
        h, w, rows, cols, mask = depth[level]
        channels = g.w[name + ".conv1_1.weight"][1][0]
        half = channels // 2
        a, b = g.op("Split", conv(x, name + ".conv1_1"), n=2, axis=1)
        a = g.op("Add", conv(g.op("Relu", conv(a, name + ".conv_block.0")), name + ".conv_block.2"), a)
        b = g.turn(b, 0, 2, 3, 1)
        t = name + ".trans_block"
        y = g.norm(b, t + ".ln1")
        if shift:
            y = roll(y, SHIFT)
        y = attention(y, t + ".msa", rows, cols, h, w, half, mask if shift else None)
        if shift:
            y = roll(y, -SHIFT)
        b = g.op("Add", b, y)
        y = g.linear(g.gelu(g.linear(g.norm(b, t + ".ln2"), t + ".mlp.0")), t + ".mlp.2")
        b = g.turn(g.op("Add", b, y), 0, 3, 1, 2)
        return g.op("Add", x, conv(g.op("Concat", a, b, axis=1), name + ".conv1_2"))

    def blocks(x, name, level, first):
        numbers = sorted({int(k.split(".")[1]) for k in g.w if k.startswith(name + ".") and ".trans_block." in k})
        assert numbers[0] == first
        for i in numbers:
            x = block(x, f"{name}.{i}", level, (i - first) % 2 == 1)
        return x, numbers[-1] + 1

    x1 = conv("image", "m_head.0")
    saved = [x1]
    x = x1
    for level in (0, 1, 2):
        x, after = blocks(x, f"m_down{level + 1}", level, 0)
        x = conv(x, f"m_down{level + 1}.{after}", stride=2)
        saved.append(x)
    x, _ = blocks(x, "m_body", 3, 0)
    for level in (2, 1, 0):
        name = f"m_up{level + 1}"
        x = conv(g.op("Add", x, saved[level + 1]), name + ".0", stride=2, kind="ConvTranspose")
        x, _ = blocks(x, name, level, 1)
    return conv(g.op("Add", x, saved[0]), "m_tail.0")


def pbrify(g):
    """Three small SPAN networks, one each for the normal, roughness and height
    map of a texture. Their nine channels come out together, in that order."""
    def merged(name):
        """Each of these layers was trained as three convolutions beside a
        fourth. They are the same as one 3 x 3 convolution, worked out here
        from the trained weights, once, when the model is loaded."""
        first, b1 = g.weight(name + ".conv.0.weight"), g.weight(name + ".conv.0.bias")
        middle, b2 = g.weight(name + ".conv.1.weight"), g.weight(name + ".conv.1.bias")
        last, b3 = g.weight(name + ".conv.2.weight"), g.weight(name + ".conv.2.bias")
        k = g.op("Conv", g.turn(first, 1, 0, 2, 3), middle, pads=[2] * 4)
        k = g.op("Slice", k, g.const([-1, -1]), g.const([-END, -END]), g.const([2, 3]), g.const([-1, -1]))
        k = g.op("Conv", k, last)
        side = g.op("Pad", g.weight(name + ".sk.weight"), g.const([0, 0, 1, 1, 0, 0, 1, 1]))
        kernel = g.op("Add", g.turn(k, 1, 0, 2, 3), side)
        flat = g.op("ReduceSum", middle, g.const([2, 3]), keepdims=0)
        b = g.op("Add", g.op("MatMul", flat, b1), b2)
        flat = g.op("ReduceSum", last, g.const([2, 3]), keepdims=0)
        b = g.op("Add", g.op("Add", g.op("MatMul", flat, b), b3), g.weight(name + ".sk.bias"))
        return kernel, b

    def layer(x, name):
        kernel, b = merged(name)
        return g.op("Conv", x, kernel, b, kernel_shape=[3, 3], pads=[1] * 4)

    def silu(x):
        return g.op("Mul", x, g.op("Sigmoid", x))

    out = []
    for i, file in enumerate(("1x-PBRify_NormalV3.pth", "1x-PBRify_RoughnessV2.pth", "1x-PBRify_Height.pth")):
        g.read(file, f"m{i}.")
        first = x = layer("image", "conv_1")
        for b in range(1, 7):
            name = f"block_{b}"
            early = silu(layer(x, name + ".c1_r"))
            deep = layer(silu(layer(early, name + ".c2_r")), name + ".c3_r")
            x = g.op("Mul", g.op("Add", deep, x), g.op("Sub", g.op("Sigmoid", deep), g.real(0.5)))
            if b == 1:
                first_block = x
        joined = g.op("Concat", first, layer(x, "conv_2"), first_block, early, axis=1)
        out.append(g.conv(g.conv(joined, "conv_cat"), "upsampler.0"))
    return g.op("Concat", *out, axis=1)


def ddcolor(g):
    """DDColor: a ConvNeXt that reads a grey picture, a way back up to full
    size, and 100 learned "colour queries" that decide the two colour channels
    of CIE Lab. It works on squares of 512 pixels."""
    SIDE, WIDE, HEADS = 512, 256, 8

    def count(prefix, at):
        return 1 + max(int(k.split(".")[at]) for k in g.w if k.startswith(prefix))

    def conv(x, name, weight=None, stride=1, pad=None, groups=1):
        k = g.w[name + (".weight_orig" if weight else ".weight")][1][2]
        inputs = [x, weight or g.weight(name + ".weight")]
        if name + ".bias" in g.w:
            inputs.append(g.weight(name + ".bias"))
        return g.op("Conv", *inputs, kernel_shape=[k, k], strides=[stride, stride], group=groups,
                    pads=[k // 2 if pad is None else pad] * 4)

    def spectral(name):
        """The trained weight over its largest singular value, worked out from
        the two vectors stored with it, once, when the model is loaded."""
        weight = g.weight(name + ".weight_orig")
        flat = g.reshape(weight, g.w[name + ".weight_orig"][1][0], -1)
        along = g.op("MatMul", flat, g.weight(name + ".weight_v"))
        sigma = g.op("ReduceSum", g.op("Mul", g.weight(name + ".weight_u"), along), keepdims=0)
        return g.op("Div", weight, sigma)

    def layer_norm(x, name, eps):       # over the channels of each pixel
        y = g.op("LayerNormalization", g.turn(x, 0, 2, 3, 1), g.weight(name + ".weight"), g.weight(name + ".bias"),
                 axis=-1, epsilon=eps)
        return g.turn(y, 0, 3, 1, 2)

    def batch_norm(x, name):
        return g.op("BatchNormalization", x, g.weight(name + ".weight"), g.weight(name + ".bias"),
                    g.weight(name + ".running_mean"), g.weight(name + ".running_var"), epsilon=1e-5)

    def upwards(x, name, scale):
        """Pixel shuffle, then a small blur against chequered patterns."""
        x = g.op("DepthToSpace", g.op("Relu", x), blocksize=scale, mode="CRD")
        x = g.op("Pad", x, g.const([0, 0, 1, 1, 0, 0, 0, 0]), mode="edge")
        return g.op("AveragePool", x, kernel_shape=[2, 2], strides=[1, 1])

    x0 = g.op("Div", g.op("Sub", "image", g.weight("mean")), g.weight("std"))
    x, features = x0, []
    for level in range(4):
        name = f"encoder.arch.downsample_layers.{level}"
        if level == 0:
            x = layer_norm(conv(x, name + ".0", stride=4, pad=0), name + ".1", 1e-6)
        else:
            x = conv(layer_norm(x, name + ".0", 1e-6), name + ".1", stride=2, pad=0)
        for i in range(count(f"encoder.arch.stages.{level}.", 4)):
            b = f"encoder.arch.stages.{level}.{i}"
            y = conv(x, b + ".dwconv", groups=g.w[b + ".dwconv.weight"][1][0])
            y = g.norm_at(g.turn(y, 0, 2, 3, 1), b + ".norm", 1e-6)
            y = g.linear(g.gelu(g.linear(y, b + ".pwconv1")), b + ".pwconv2")
            y = g.op("Mul", y, g.weight(b + ".gamma"))
            x = g.op("Add", x, g.turn(y, 0, 3, 1, 2))
        features.append(layer_norm(x, f"encoder.arch.norm{level}", 1e-6))

    x, scales = features[3], []
    for i in range(3):
        n = f"decoder.layers.{i}"
        up = upwards(batch_norm(conv(x, n + ".shuf.conv.0", spectral(n + ".shuf.conv.0")), n + ".shuf.conv.1"),
                     n + ".shuf", 2)
        joined = g.op("Relu", g.op("Concat", up, batch_norm(features[2 - i], n + ".bn"), axis=1))
        x = batch_norm(g.op("Relu", conv(joined, n + ".conv.0", spectral(n + ".conv.0"))), n + ".conv.2")
        scales.append(x)
    n = "decoder.last_shuf.conv.0"
    pixels = upwards(conv(x, n, spectral(n)), n, 4)

    # What the queries look at: three sizes, each with where its pixels are.
    d = "decoder.color_decoder"

    def places(side):
        line = (np.arange(1, side + 1) / (side + 1e-6) * 2 * math.pi)[:, None]
        wave = line / 10000 ** (2 * (np.arange(128) // 2) / 128)
        wave = np.stack((np.sin(wave[:, 0::2]), np.cos(wave[:, 1::2])), 2).reshape(side, 128)
        # Only the line is stored; the square is filled when the model loads.
        full = g.const([side, side, 128])
        down = g.op("Expand", g.const(wave[:, None], np.float32), full)
        along = g.op("Expand", g.const(wave[None], np.float32), full)
        return g.reshape(g.op("Concat", down, along, axis=2), 1, side * side, WIDE)

    sources = []
    for i, side in enumerate((SIDE // 16, SIDE // 8, SIDE // 4)):
        y = g.turn(g.reshape(conv(scales[i], f"{d}.input_proj.{i}"), 1, WIDE, -1), 0, 2, 1)
        y = g.op("Add", y, g.op("Gather", g.weight(f"{d}.level_embed.weight"), g.const([i]), axis=0))
        sources.append((y, places(side)))

    def rows(name, part):               # one third of a weight that holds three
        a, b = part * WIDE, (part + 1) * WIDE
        weight = g.op("Slice", g.weight(name + ".in_proj_weight"), g.const([a]), g.const([b]), g.const([0]))
        bias = g.op("Slice", g.weight(name + ".in_proj_bias"), g.const([a]), g.const([b]), g.const([0]))
        return weight, bias

    def attend(q, k, v, name):
        def project(t, part):
            weight, bias = rows(name, part)
            t = g.op("Add", g.op("MatMul", t, g.turn(weight, 1, 0)), bias)
            return g.turn(g.reshape(t, 1, -1, HEADS, WIDE // HEADS), 0, 2, 1, 3)
        q, k, v = project(q, 0), project(k, 1), project(v, 2)
        a = g.op("MatMul", g.op("Mul", q, g.real((WIDE // HEADS) ** -0.5)), g.turn(k, 0, 1, 3, 2))
        x = g.op("MatMul", g.op("Softmax", a, axis=-1), v)
        return g.linear(g.reshape(g.turn(x, 0, 2, 1, 3), 1, -1, WIDE), name + ".out_proj")

    where = g.op("Unsqueeze", g.weight(f"{d}.query_embed.weight"), g.const([0]))
    out = g.op("Unsqueeze", g.weight(f"{d}.query_feat.weight"), g.const([0]))
    for i in range(count(d + ".transformer_ffn_layers.", 3)):
        memory, at = sources[i % 3]
        n = f"{d}.transformer_cross_attention_layers.{i}"
        y = attend(g.op("Add", out, where), g.op("Add", memory, at), memory, n + ".multihead_attn")
        out = g.norm_at(g.op("Add", out, y), n + ".norm", 1e-5)
        n = f"{d}.transformer_self_attention_layers.{i}"
        both = g.op("Add", out, where)
        out = g.norm_at(g.op("Add", out, attend(both, both, out, n + ".self_attn")), n + ".norm", 1e-5)
        n = f"{d}.transformer_ffn_layers.{i}"
        y = g.linear(g.op("Relu", g.linear(out, n + ".linear1")), n + ".linear2")
        out = g.norm_at(g.op("Add", out, y), n + ".norm", 1e-5)
    out = g.norm_at(out, d + ".decoder_norm", 1e-5)
    for i in range(3):
        out = g.linear(out, f"{d}.color_embed.layers.{i}")
        if i < 2:
            out = g.op("Relu", out)
    maps = g.reshape(g.op("MatMul", out, g.reshape(pixels, 1, WIDE, -1)), 1, -1, SIDE, SIDE)
    n = "refine_net.0.0"
    return conv(g.op("Concat", maps, x0, axis=1), n, spectral(n))


FILES = {
    "realesr-general-x4v3.pth": compact,
    "RealESRGAN_x4plus.pth": rrdb,
    "Real_HAT_GAN_SRx4.pth": hat,
    "Real_HAT_GAN_sharper.pth": hat,
    "fbcnn_color.pth": fbcnn,
    "NAFNet-GoPro-width64.pth": nafnet,
    "scunet_color_real_psnr.pth": scunet,
    "1x-PBRify_NormalV3.pth": pbrify,
    "ddcolor_modelscope.pth": ddcolor,
    "ddcolor_paper_tiny.pth": ddcolor,
}

if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    os.makedirs(sys.argv[2], exist_ok=True)
    for file, build in FILES.items():
        source = os.path.join(sys.argv[1], file)
        if not os.path.exists(source):
            print(f"{source}: not there, so it was left out")
            continue
        graph = Graph(source)
        name = "PBRify" if build is pbrify else file[:-4]
        graph.save(build(graph), os.path.join(sys.argv[2], name + ".graph.onnx"), {pbrify: 9, ddcolor: 2}.get(build, 3))
