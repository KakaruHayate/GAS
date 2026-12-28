# SPDX-License-Identifier: MPL-2.0
"""Replay a saved MeanFlow first step or entire host renders with byte-exact checks."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np

from check_host_cvvc import fixture, load, require


def freeze(source, dest):
    """Make a gas first fixture from actual host inputs without running ONNX."""
    dest.mkdir()
    for name in ("prompt_mel.f32", "condition.f32", "noise.f32"):
        (dest/name).write_bytes((source/name).read_bytes())
    p, t = ((dest/f).stat().st_size // (4 * 128) for f in ("prompt_mel.f32", "noise.f32"))
    require(p > 0 and t > 0 and (dest/"condition.f32").stat().st_size == 4*1024*(p+t), source)
    for branch, length in (("positive", p+t), ("negative", t)):
        np.ones(length, "<f4").tofile(dest/(branch+"_mask.f32"))
        np.asarray([.125], "<f4").tofile(dest/(branch+"_time.f32"))


def compare(path, reference):
    data, baseline = path.read_bytes(), reference.read_bytes()
    info = {"sha256": hashlib.sha256(data).hexdigest(), "equal": data == baseline}
    require(len(data) == len(baseline) and len(data) % 4 == 0, ("length", path))
    a, b = (np.frombuffer(x, "<f4") for x in (data, baseline))
    require(np.isfinite(a).all() and np.isfinite(b).all(), ("nonfinite", path))
    if data != baseline:
        delta = np.abs(a.astype(float) - b)
        info.update(different=int(np.count_nonzero(a.view("<u4") != b.view("<u4"))),
                    peak=float(delta.max()), mean=float(delta.mean()))
    return info


def run(args):
    args.output.mkdir(parents=True, exist_ok=False)
    results, differences = [], []
    for pid in args.ids:
        base = args.renders / pid
        meta = load(base/"host-render.json")
        require(meta["steps"] == 4 and meta["draftSamples"] > 0, pid)
        if args.first:
            inputs = args.output/("input-"+pid)
            freeze(base/"draft", inputs)
            cmd = [args.gas, "first", "gpu", args.models, inputs]
            files = {"positive_flow.f32": "draft/positive_flow.f32"}
        else:
            request = fixture(args.project, pid)
            require(load(request)["phraseHash"] == meta["phraseHash"], ("request changed", pid))
            cmd = [args.gas, "host-render", "auto", args.models, args.bank, args.tifa, args.pcnsf, request]
            files = {f: f for f in ("draft/prompt_mel.f32", "draft/noise.f32", "draft/condition.f32",
                                    "draft/positive_flow.f32", "draft/mel.f32", "draft/pcm.f32",
                                    "align/f0.f32", "render.f32")}
        for index in range(args.repeats):
            dest = args.output/f"{pid}-{index+1}"
            with dest.with_suffix(".log").open("xb") as log:
                subprocess.run([*cmd, dest], stdout=log, stderr=subprocess.STDOUT, timeout=600, check=True)
            record = {f: compare(dest/f, base/ref) for f, ref in files.items()}
            changed = [f for f in files if not record[f]["equal"]]
            if changed:
                differences.append((dest.name, changed))
            results.append({"id": pid, "run": index+1, "files": record})
            print(dest.name, "different", changed, flush=True)
    (args.output/"report.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    require(not differences, differences)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("gas", "models", "bank", "tifa", "pcnsf", "project", "renders", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--ids", nargs="+", default=["029", "030"])
    parser.add_argument("--repeats", type=int, default=2)
    parser.add_argument("--first", action="store_true", help="isolate the Vulkan first step")
    args = parser.parse_args()
    if args.repeats < 1 or len(set(args.ids)) != len(args.ids) or any(
            len(pid) != 3 or not pid.isascii() or not pid.isdigit() for pid in args.ids):
        parser.error("expected positive repeats and distinct three-digit IDs")
    run(args)
