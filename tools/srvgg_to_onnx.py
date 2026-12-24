#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Turn a compact Real-ESRGAN checkpoint (.pth) into an ONNX file.

    python tools/srvgg_to_onnx.py realesr-general-x4v3.pth realesr-general-x4v3.onnx

Needs only `numpy` and `onnx`. The network is a plain stack of 3x3
convolutions with PReLU, a pixel shuffle, and the input enlarged and added.
The checkpoint is read without running any code stored in it.
"""
import io
import pickle
import sys
import zipfile

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

DTYPES = {"FloatStorage": np.float32, "HalfStorage": np.float16}


class Dict(dict):
    """Stands in for OrderedDict, which checkpoints give extra attributes."""


def read_checkpoint(path):
    z = zipfile.ZipFile(path)
    root = next(n for n in z.namelist() if n.endswith("data.pkl"))[: -len("data.pkl")]

    def rebuild(storage, offset, size, stride, *_):
        item = storage.itemsize
        view = np.lib.stride_tricks.as_strided(storage[offset:], size, [s * item for s in stride])
        return np.array(view, np.float32)

    class Reader(pickle.Unpickler):
        def find_class(self, module, name):
            if name == "_rebuild_tensor_v2":
                return rebuild
            if name in DTYPES:
                return name
            if (module, name) == ("collections", "OrderedDict"):
                return Dict
            raise pickle.UnpicklingError(f"unexpected {module}.{name}")

        def persistent_load(self, pid):
            return np.frombuffer(z.read(f"{root}data/{pid[2]}"), DTYPES[pid[1]])

    data = Reader(io.BytesIO(z.read(root + "data.pkl"))).load()
    return data.get("params_ema", data.get("params", data))


def convert(src, dst):
    w = read_checkpoint(src)
    last = max(int(k.split(".")[1]) for k in w)
    scale = round((w[f"body.{last}.weight"].shape[0] / 3) ** 0.5)
    nodes, init, x = [], [], "image"
    for i in range(last + 1):
        weight = w[f"body.{i}.weight"]
        if weight.ndim == 4:
            init += [numpy_helper.from_array(weight, f"w{i}"), numpy_helper.from_array(w[f"body.{i}.bias"], f"b{i}")]
            nodes.append(helper.make_node("Conv", [x, f"w{i}", f"b{i}"], [f"x{i}"], kernel_shape=[3, 3], pads=[1, 1, 1, 1]))
        else:
            init.append(numpy_helper.from_array(weight.reshape(-1, 1, 1), f"w{i}"))
            nodes.append(helper.make_node("PRelu", [x, f"w{i}"], [f"x{i}"]))
        x = f"x{i}"
    init.append(numpy_helper.from_array(np.array([1, 1, scale, scale], np.float32), "scales"))
    nodes += [
        helper.make_node("DepthToSpace", [x], ["detail"], blocksize=scale, mode="CRD"),
        helper.make_node("Resize", ["image", "", "scales"], ["base"], mode="nearest",
                         coordinate_transformation_mode="asymmetric", nearest_mode="floor"),
        helper.make_node("Add", ["detail", "base"], ["upscaled"]),
    ]
    io_in = helper.make_tensor_value_info("image", TensorProto.FLOAT, [1, 3, "height", "width"])
    io_out = helper.make_tensor_value_info("upscaled", TensorProto.FLOAT, [1, 3, "out_height", "out_width"])
    model = helper.make_model(helper.make_graph(nodes, "srvgg", [io_in], [io_out], init),
                              opset_imports=[helper.make_opsetid("", 17)], ir_version=8)
    onnx.checker.check_model(model)
    onnx.save(model, dst)
    print(f"{dst}: {len(nodes)} nodes, {scale}x")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    convert(sys.argv[1], sys.argv[2])
