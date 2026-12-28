# SPDX-License-Identifier: MPL-2.0
"""Export the SoulX-Singer Score conditioner and DiT from the same checkpoint."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import tempfile

import gguf
import numpy as np
import torch
from torch import nn

PREFIX = "cfm_decoder.model.diff_estimator."
ARCH = "gas-dit"
QUANTIZATIONS = {
    "f32": None,
    "f16": gguf.GGMLQuantizationType.F16,
    "q8_0": gguf.GGMLQuantizationType.Q8_0,
}


def weights(state):
    remaining = {k[len(PREFIX):]: v for k, v in state.items() if k.startswith(PREFIX)}

    def tensor(name, shape):
        value = remaining.pop(name)
        if value.shape != shape or value.dtype != torch.float32:
            raise ValueError(f"{name}: expected F32 {shape}, got {value.dtype} {value.shape}")
        return value.contiguous().numpy()

    def linear(name, inputs, outputs):
        yield name + ".weight", tensor(name + ".weight", (outputs, inputs))
        yield name + ".bias", tensor(name + ".bias", (outputs,))

    for block, inputs, outputs in (("diff_step", 1024, 1024), ("cond", 1024, 1024),
                                   ("mel", 128, 1024), ("mel_out", 1024, 128)):
        yield from linear(block + "_mlp.0", inputs, 4096)
        yield from linear(block + "_mlp.2", 4096, outputs)
    yield from linear("norm.to_weight", 1024, 1024)

    for i in range(22):
        p = f"layers.{i}."
        # Concatenating output rows preserves the row-major payload in GGML.
        yield p + "self_attn.qkv_proj.weight", np.concatenate([
            tensor(p + f"self_attn.{q}_proj.weight", (1024, 1024)) for q in "qkv"])
        out = p + "self_attn.o_proj.weight"
        yield out, tensor(out, (1024, 1024))
        yield p + "mlp.gate_up_proj.weight", np.concatenate([
            tensor(p + f"mlp.{part}_proj.weight", (4096, 1024)) for part in ("gate", "up")])
        down = p + "mlp.down_proj.weight"
        yield down, tensor(down, (1024, 4096))
        for norm in ("input_layernorm", "post_attention_layernorm"):
            yield from linear(p + norm + ".to_weight", 1024, 1024)
    # MeanFlow checkpoints add one bias-free 1024x1024 interval projection.
    # Original CFM checkpoints do not contain it.
    if "interval.weight" in remaining:
        yield "interval.weight", tensor("interval.weight", (1024, 1024))
    if remaining:
        raise ValueError(f"Unexpected DiT parameters: {sorted(remaining)}")


def quantizable_weight(name, data, qtype):
    if qtype is None or data.ndim != 2 or not name.endswith(".weight"):
        return False
    # Keep the adaptive norm gates and the interval projection in F32.
    if ".to_weight." in name or name == "interval.weight":
        return False
    # Loxi's "CUDA · FP16 标准" MeanFlow policy (weight_only.prepare_half and
    # the autocast-disabled time/interval block) keeps diff_step_mlp in F32.
    if qtype == gguf.GGMLQuantizationType.F16 and name.startswith("diff_step_mlp."):
        return False
    return True


def export_dit(state, path, digest, quant="f32"):
    meanflow = PREFIX + "interval.weight" in state
    qtype = QUANTIZATIONS[quant]
    writer = gguf.GGUFWriter(path, ARCH)
    writer.add_name("SoulX-Singer MeanFlow DiT" if meanflow else "SoulX-Singer Score DiT")
    writer.add_string(ARCH + ".checkpoint_sha256", digest)
    writer.add_string(ARCH + ".quantization", quant)
    if qtype is not None:
        writer.add_quantization_version(gguf.GGML_QUANT_VERSION)
    for key, value in dict(version=2 if meanflow else 1, layers=22, heads=16, hidden=1024,
                           intermediate=4096, mel_dim=128, cond_dim=1024).items():
        writer.add_uint32(ARCH + "." + key, value)
    for name, data in weights(state):
        if not np.isfinite(data).all():
            raise ValueError(f"Non-finite weight {name}")
        if quantizable_weight(name, data, qtype):
            stored = gguf.quants.quantize(np.ascontiguousarray(data), qtype)
            writer.add_tensor("dit." + name, stored, raw_dtype=qtype)
        else:
            writer.add_tensor("dit." + name, data)
    try:
        writer.write_header_to_file()
        writer.write_kv_data_to_file()
        writer.write_tensors_to_file()
    finally:
        writer.close()

    # Independent re-read, including the two fused projections per layer.
    reader = gguf.GGUFReader(path)
    for t, (name, data) in zip(reader.tensors, weights(state), strict=True):
        quantized = quantizable_weight(name, data, qtype)
        expected_type = qtype if quantized else gguf.GGMLQuantizationType.F32
        expected = gguf.quants.quantize(np.ascontiguousarray(data), qtype) if quantized else data
        if t.name != "dit." + name or t.tensor_type != expected_type or not np.array_equal(t.data, expected):
            raise ValueError(f"GGUF verification failed for {name}")


class Conditioner(nn.Module):
    def __init__(self, state):
        super().__init__()
        from soulxsinger.models.modules.convnext import ConvNeXtV2Block

        for name, size in (("note_text", 3000), ("note_pitch", 256), ("note_type", 256)):
            w = state[name + "_encoder.weight"]
            if w.shape != (size, 512):
                raise ValueError(f"Wrong embedding size for {name}")
            setattr(self, name, nn.Embedding.from_pretrained(w))
        self.preflow = nn.Sequential(*(ConvNeXtV2Block(512, 1024) for _ in range(4)))
        self.preflow.load_state_dict({k[8:]: v for k, v in state.items() if k.startswith("preflow.")})
        self.register_buffer("f0_zero", state["f0_encoder.weight"][0].clone())
        self.cond_emb = nn.Linear(512, 1024)
        self.cond_emb.load_state_dict({k: state["cfm_decoder.model.cond_emb." + k]
                                      for k in ("weight", "bias")})

    def forward(self, phoneme, note_pitch, note_type, mel2note):
        tokens = self.note_pitch(note_pitch) + self.note_type(note_type) + self.note_text(phoneme)
        expanded = torch.index_select(self.preflow(tokens), 1, mel2note[0])
        return self.cond_emb(expanded + self.f0_zero)


def export_condition(state, path, digest):
    import onnx

    model = Conditioner(state).eval()
    token = torch.arange(4, dtype=torch.int64)[None]
    inputs = (token, token + 60, token, torch.tensor([[0, 0, 1, 2, 2, 3]]))
    names = ["phoneme", "note_pitch", "note_type", "mel2note"]
    axes = {name: {1: "tokens" if name in names[:3] else "frames"}
            for name in names + ["condition"]}
    torch.onnx.export(model, inputs, str(path), opset_version=17, dynamo=False,
                      input_names=names, output_names=["condition"], dynamic_axes=axes)
    graph = onnx.load(path)
    onnx.helper.set_model_props(graph, {ARCH + ".checkpoint_sha256": digest})
    onnx.checker.check_model(graph)
    onnx.save(graph, path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkpoint", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--soulx", required=True, type=Path, help="Pinned SoulX-Singer source root")
    parser.add_argument("--quant", choices=QUANTIZATIONS, default="f32",
                        help="DiT matrix-weight precision (norm gates and interval stay F32)")
    args = parser.parse_args()
    sys.path.insert(0, str(args.soulx.resolve(strict=True)))
    torch.set_num_threads(4)
    checksum = hashlib.sha256()
    with args.checkpoint.open("rb") as f:
        for chunk in iter(lambda: f.read(4 << 20), b""):
            checksum.update(chunk)
    digest = checksum.hexdigest()
    state = torch.load(args.checkpoint, map_location="cpu", mmap=True, weights_only=True)["state_dict"]
    args.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out) as temp:
        folder = Path(temp)
        vocab = args.soulx / "soulxsinger/utils/phoneme/phone_set.json"
        phones = json.loads(vocab.read_text(encoding="utf8"))
        if not isinstance(phones, list) or len(set(phones)) != len(phones) or len(phones) > 3000:
            raise ValueError("Invalid SoulX vocabulary")
        (folder / "phone_set.json").write_bytes(vocab.read_bytes())
        for key, shape in (("mel_basis", (128, 961)), ("hann_window", (1920,))):
            value = state["mel.model." + key].numpy()
            if value.dtype != np.float32 or value.shape != shape or not np.isfinite(value).all():
                raise ValueError(f"Invalid reference Mel tensor {key}")
            value.tofile(folder / (key + ".f32"))
        score = Path(temp) / "condition.onnx"
        dit = Path(temp) / f"dit-{args.quant}.gguf"
        export_condition(state, score, digest)
        export_dit(state, dit, digest, args.quant)
        for path in list(folder.iterdir()):
            print(path.name, path.stat().st_size, digest)
            path.replace(args.out / path.name)


if __name__ == "__main__":
    main()
