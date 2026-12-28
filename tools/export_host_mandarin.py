# SPDX-License-Identifier: MPL-2.0
"""Build a separate experimental Mandarin bundle from a trusted local G2pM and GAS Score bundle.

The stock text IDs and their embeddings are unchanged. A token ending in '~'
denotes a GAS-only mean over the available tones of exactly one syllable.
These rows encode missing lexical tone, never a pronunciation prediction.
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
import shutil

import numpy as np
import onnx
from onnx import TensorProto as T, helper as h, numpy_helper as nh


def g2pm_graph(model):
    # G2pM stores PyTorch i/f/g/o gates, ONNX expects i/o/f/c.
    def gates(data):
        i, f, g, o = np.split(data, 4)
        return np.concatenate((i, o, f, g))

    def directions(key):
        return np.stack([gates(getattr(model, key + suffix)) for suffix in ("", "_reverse")])

    weights = {
        "emb": model.embeddings,
        "w": directions("weight_ih"), "r": directions("weight_hh"),
        "b": np.concatenate([directions("bias_ih"), directions("bias_hh")], axis=1),
        "w0": model.hidden_weight_l0.T, "b0": model.hidden_bias_l0,
        "w1": model.hidden_weight_l1.T, "b1": model.hidden_bias_l1,
        "shape": np.array([-1, 64], dtype=np.int64),
    }
    graph = h.make_graph([
        h.make_node("Gather", ["emb", "text"], ["x"]),
        h.make_node("LSTM", ["x", "w", "r", "b"], ["y"], hidden_size=32, direction="bidirectional"),
        h.make_node("Reshape", ["y", "shape"], ["both"]),
        h.make_node("Gemm", ["both", "w0", "b0"], ["hidden"]),
        h.make_node("Relu", ["hidden"], ["activated"]),
        h.make_node("Gemm", ["activated", "w1", "b1"], ["logits"]),
        h.make_node("ArgMax", ["logits"], ["reading"], axis=1, keepdims=0),
    ], "gas-mandarin-v1", [h.make_tensor_value_info("text", T.INT64, ["length", 1])],
        [h.make_tensor_value_info("reading", T.INT64, ["length"])],
        [nh.from_array(v, k) for k, v in weights.items()])
    result = h.make_model(graph, opset_imports=[h.make_opsetid("", 14)], ir_version=8)
    tables = dict(ids=model.char2idx, dictionary=model.cedict,
                  labels=[model.idx2class[i] for i in range(len(model.idx2class))])
    h.set_model_props(result, {"gas.g2pm.v1": json.dumps(tables, ensure_ascii=False, separators=(",", ":"))})
    onnx.checker.check_model(result)
    return result


def extend_condition(source):
    graph = onnx.load(source / "condition.onnx")
    phones = json.loads((source / "phone_set.json").read_bytes())
    if len(phones) != 2820 or len(set(phones)) != len(phones):
        raise ValueError("Expected the stock SoulX-Singer vocabulary")
    text, = [v for v in graph.graph.initializer if v.name == "note_text.weight"]
    weights = nh.to_array(text)
    if weights.shape != (3000, 512) or weights.dtype != np.float32:
        raise ValueError("Unexpected Score text embedding")
    families = defaultdict(list)
    for idx, token in enumerate(phones):
        if re.fullmatch(r"zh_[a-z:]+[1-5]", token):
            families[token[:-1]].append(idx)
    if len(families) != 402 or sum(map(len, families.values())) != 1201:
        raise ValueError("Unexpected Mandarin inventory")
    # 2820..2999 in the original matrix are padding outside the vocabulary.
    means = []
    for stem, indices in sorted(families.items()):
        phones.append(stem + "~")
        means.append(weights[indices].mean(axis=0, dtype=np.float64).astype(np.float32))
    extended = np.concatenate((weights[:2820], np.stack(means)))
    if not np.isfinite(extended).all():
        raise ValueError("Non-finite Score weights")
    text.CopyFrom(nh.from_array(extended, text.name))
    manifest = json.dumps(phones, ensure_ascii=False, indent=2) + "\n"
    prop = graph.metadata_props.add()
    prop.key, prop.value = "gas.mandarin.v1", manifest
    onnx.checker.check_model(graph)
    return graph, manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    from g2pM import G2pM
    predictor = g2pm_graph(G2pM())
    condition, vocab = extend_condition(args.source)
    dest = args.destination
    dest.mkdir(exist_ok=False, parents=True)
    for name in ("dit-f16.gguf", "dit-f32.gguf", "hann_window.f32", "mel_basis.f32", "vocos.onnx"):
        shutil.copy2(args.source / name, dest / name)
    (dest / "phone_set.json").write_bytes(vocab.encode("utf-8"))
    onnx.save(condition, dest / "condition.onnx")
    onnx.save(predictor, dest / "gas-mandarin.onnx")
    print("Exported G2pM and 2820 original + 402 untoned Score entries to", dest)


if __name__ == "__main__":
    main()
