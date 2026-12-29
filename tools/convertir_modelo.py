#!/usr/bin/env python3
"""Convierte un modelo de ONNX, de ncnn o de Open Image Denoise al formato de Fracture Fusion (.ffia).

    python3 tools/convertir_modelo.py modelo.onnx salida.ffia
    python3 tools/convertir_modelo.py modelo.param salida.ffia     (con su .bin al lado)
    python3 tools/convertir_modelo.py modelo.tza salida.ffia

El resultado es una lista de operaciones en texto, una por línea, y detrás los
pesos en 16 bits, en el orden en que se usan; los de los filtros muy grandes van
en 8 bits, con una escala por canal. Hace falta numpy y, para ONNX, onnx.
"""
import sys
from pathlib import Path

import numpy as np


class Out:
    def __init__(self, shrink=False):
        self.shrink = shrink  # filtros grandes en 8 bits
        self.lines, self.blobs, self.names = [], [], {}

    def name(self, tensor):
        return self.names.setdefault(tensor, f"t{len(self.names)}")

    def op(self, kind, out, inputs, *numbers):
        inputs = [self.name(i) for i in inputs]
        self.lines.append(" ".join([kind, self.name(out), *inputs, *map(str, numbers)]))

    def weights(self, *arrays):
        self.blobs += [np.asarray(a, "<f2").tobytes() for a in arrays]

    def conv(self, out, source, weight, bias, gap=1, stride=1, alone=False):
        """«alone»: cada canal se filtra por separado."""
        eight = weight.size >= 60000 and self.shrink
        n, k = weight.shape[0], weight.shape[2]
        self.op("conv", out, [source], n, k, gap, stride, int(alone), 8 if eight else 16)
        if eight:
            flat = weight.reshape(n, -1)
            scale = np.maximum(abs(flat).max(1) / 127, 1e-6).astype(np.float16)
            self.weights(scale)
            self.blobs.append(np.clip(np.round(flat / scale[:, None].astype(np.float32)), -127, 127).astype(np.int8).tobytes())
        else:
            self.weights(weight)
        self.weights(bias)

    def save(self, path):
        data = b"".join(self.blobs)
        text = "FFIA 1\n" + "\n".join(self.lines) + f"\nweights {len(data)}\n"
        Path(path).write_bytes(text.encode() + data)
        print(f"{path}: {len(self.lines)} operaciones, {len(data) / 1e6:.1f} MB")


def from_onnx(path):
    import onnx
    from onnx import numpy_helper

    graph = onnx.load(path).graph
    known = {i.name: numpy_helper.to_array(i) for i in graph.initializer}
    maker = {o: n for n in graph.node for o in n.output}
    out = Out(shrink=sum(v.nbytes for v in known.values()) > 20e6)
    data = [i for i in graph.input if i.name not in known]
    out.op("input", data[0].name, [], data[0].type.tensor_type.shape.dim[1].dim_value)

    def attributes(node):
        return {a.name: onnx.helper.get_attribute_value(a) for a in node.attribute}

    def source_of_size(tensor):
        """Imagen de la que sale el tamaño de un «Resize»."""
        node = maker[tensor]
        while node.op_type != "Shape":
            node = maker[node.input[1 if node.op_type == "Concat" else 0]]
        return node.input[0]

    def alias(new, old):
        out.names[new] = out.name(old)

    used, waiting = set(), [graph.output[0].name]
    while waiting:  # solo lo que hace falta para la primera salida
        tensor = waiting.pop()
        if tensor in maker and tensor not in used:
            used.add(tensor)
            node = maker[tensor]
            waiting += [node.input[0], source_of_size(node.input[3])] if node.op_type == "Resize" and len(node.input) > 3 and node.input[3] else node.input
    for node in graph.node:
        if node.output[0] not in used or node.op_type in ("Shape", "Gather", "Unsqueeze", "Slice", "Cast", "Constant"):
            continue
        a, result, inputs = attributes(node), node.output[0], node.input
        if node.op_type == "Concat" and a["axis"] == 0:
            continue
        if node.op_type == "Conv":
            weight = known[inputs[1]]
            bias = known[inputs[2]] if len(inputs) > 2 else np.zeros(weight.shape[0], np.float32)
            k, d, stride, group = weight.shape[2], a.get("dilations", [1])[0], a.get("strides", [1])[0], a.get("group", 1)
            source, pads = inputs[0], a.get("pads", [0] * 4)
            if source in maker and maker[source].op_type == "Pad":  # el relleno de TensorFlow
                pads, source = [attributes(maker[source])["pads"][i] for i in (2, 3, 6, 7)], maker[source].input[0]
            wanted = [d * (k // 2)] * 4 if stride == 1 else [k // 2 - 1] * 2 + [k // 2] * 2
            assert weight.shape[3] == k and stride in (1, 2) and group in (1, len(weight)) and list(pads) == wanted, node
            after = [n for n in graph.node if result in n.input]
            if len(after) == 1 and after[0].op_type == "BatchNormalization":  # se funde con el filtro
                gain, shift, mean, spread = (known[i] for i in after[0].input[1:5])
                gain = gain / np.sqrt(spread + attributes(after[0])["epsilon"])
                weight, bias = weight * gain.reshape(-1, 1, 1, 1), shift + (bias - mean) * gain
                result = after[0].output[0]
            out.conv(result, source, weight, bias, d, stride, group > 1)
        elif node.op_type in ("BatchNormalization", "Pad"):
            pass
        elif node.op_type in ("Sub", "Div"):  # los valores medios de las fotos los quita el programa
            assert inputs[0] == data[0].name or maker[inputs[0]].op_type == "Sub"
            alias(result, inputs[0])
        elif node.op_type == "Squeeze":
            alias(result, inputs[0])
        elif node.op_type == "Clip":
            assert (a["min"], a["max"]) == (0, 6)
            out.op("relu6", result, inputs[:1])
        elif node.op_type == "Resize" and len(inputs) == 2:  # hasta la versión 10: siempre al doble
            out.op("double", result, inputs[:1])
        elif node.op_type == "MaxPool":
            assert a["kernel_shape"] == [2, 2] and a["strides"] == [2, 2] and a.get("ceil_mode"), node
            out.op("halve", result, inputs[:1])
        elif node.op_type == "Resize":
            assert a["mode"] == b"linear" and b"half_pixel" in a["coordinate_transformation_mode"], node
            out.op("like", result, [inputs[0], source_of_size(inputs[3])])
        elif node.op_type in ("Relu", "Sigmoid"):
            out.op(node.op_type.lower(), result, inputs[:1])
        elif node.op_type == "Add":
            out.op("add", result, inputs)
        elif node.op_type == "Concat":
            assert a["axis"] == 1
            out.op("join", result, inputs)
        else:
            raise SystemExit(f"Operación no prevista: {node.op_type}")
    out.op("output", graph.output[0].name + ".final", [graph.output[0].name])
    return out


def from_ncnn(path):
    lines = [l.split() for l in Path(path).read_text().splitlines()[2:]]
    raw, at = Path(path).with_suffix(".bin").read_bytes(), 0
    out, channels = Out(), {}

    def take(count, tagged):
        nonlocal at
        half = False
        if tagged:
            half = int.from_bytes(raw[at:at + 4], "little") == 0x01306B47
            at += 4
        size = 2 if half else 4
        values = np.frombuffer(raw, "<f2" if half else "<f4", count, at)
        at += (count * size + 3) // 4 * 4
        return values

    for kind, _, n_in, n_out, *rest in lines:
        n_in, n_out = int(n_in), int(n_out)
        inputs, results = rest[:n_in], rest[n_in:n_in + n_out]
        p = dict(kv.split("=") for kv in rest[n_in + n_out:] if "=" in kv)
        if kind == "Input":
            out.op("input", results[0], [], 3)
            channels[results[0]] = 3
        elif kind == "Split":
            for r in results:
                out.names[r], channels[r] = out.name(inputs[0]), channels[inputs[0]]
        elif kind == "Convolution":
            n, k = int(p["0"]), int(p["1"])
            weight = take(int(p["6"]), True)
            assert int(p["4"]) == k // 2 and len(weight) == n * k * k * channels[inputs[0]]
            out.conv(results[0], inputs[0], weight.reshape(n, -1, k, k), take(n, False))
            channels[results[0]] = n
        elif kind == "PReLU":
            out.op("prelu", results[0], inputs)
            out.weights(take(int(p["0"]), False))
            channels[results[0]] = channels[inputs[0]]
        elif kind == "PixelShuffle":
            out.op("shuffle", results[0], inputs, p["0"])
        elif kind == "Interp":
            assert p["0"] == "1", "solo se prevé repetir píxeles"
            out.op("repeat", results[0], inputs, int(float(p["1"])))
        elif kind == "BinaryOp":
            out.op("add", results[0], inputs)
        else:
            raise SystemExit(f"Operación no prevista: {kind}")
    assert at == len(raw), "sobran pesos"
    out.op("output", "final", [lines[-1][5 + int(lines[-1][2]) - 1]])
    return out


def from_tza(path):
    """La red de siempre de Open Image Denoise: baja cuatro veces a la mitad y vuelve a subir."""
    import struct

    raw = Path(path).read_bytes()
    assert raw[:2] == b"\xd7\x41" and raw[2] == 2, "no es un archivo de pesos"
    at = struct.unpack_from("<Q", raw, 4)[0]
    known, count = {}, struct.unpack_from("<I", raw, at)[0]
    at += 4
    for _ in range(count):
        size = struct.unpack_from("<H", raw, at)[0]
        name = raw[at + 2:at + 2 + size].decode()
        at += 2 + size
        dims = struct.unpack_from(f"<{raw[at]}I", raw, at + 1)
        at += 1 + 5 * len(dims)
        kind, offset = struct.unpack_from("<cQ", raw, at)
        at += 9
        known[name] = np.frombuffer(raw, {b"h": "<f2", b"f": "<f4"}[kind], int(np.prod(dims)), offset).reshape(dims)
    out = Out()
    channels = known["enc_conv0.weight"].shape[1]
    out.op("input", "in", [], channels)

    def conv(name, source):
        out.conv(name, source, known[name + ".weight"], known[name + ".bias"])
        out.op("relu", name + "+", [name])
        return name + "+"

    x, levels = conv("enc_conv0", "in"), ["in"]
    for k in range(1, 5):
        out.op("halve", f"pool{k}", [conv(f"enc_conv{k}", x)])
        x = f"pool{k}"
        levels.append(x)
    x = conv("enc_conv5b", conv("enc_conv5a", x))
    for k in (4, 3, 2, 1):
        out.op("repeat", f"up{k}", [x], 2)
        out.op("join", f"both{k}", [f"up{k}", levels[k - 1]])
        x = conv(f"dec_conv{k}b", conv(f"dec_conv{k}a", f"both{k}"))
    out.op("output", "final", [conv("dec_conv0", x)])
    return out


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    reader = {".param": from_ncnn, ".tza": from_tza}.get(Path(sys.argv[1]).suffix, from_onnx)
    reader(sys.argv[1]).save(sys.argv[2])
