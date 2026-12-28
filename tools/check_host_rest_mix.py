# SPDX-License-Identifier: MPL-2.0
"""Re-render the two Zhizi rest layers and independently check playback and export."""
import argparse
import json
from pathlib import Path

import numpy as np

from check_host_edits import check_warped_mel
from check_host_render import check, load, require, rows
from check_host_rests import render
from check_host_xsy import blend


def audit(args):
    root = args.dump / "zhizi-rest-mix"
    require(not (root / "cache").exists(), "cached playback re-rendered a layer")
    inputs = sorted((root / "play").glob("phrase-*.json"),
                    key=lambda p: load(p)["phones"][0]["otoPitch"])
    require(len(inputs) == len(list((root / "export").glob("phrase-*.json"))) == 2, "layer count")
    if not args.verify_only:
        args.output.mkdir(parents=True, exist_ok=False)
    signals, intervals, controls = [], [], []
    primary = load(inputs[0])
    for path, label, pitch in zip(inputs, ("a", "b"), (63, 68), strict=True):
        req = load(path)
        require(req == load(root / "export" / path.name), "export request changed")
        require(req["phraseHash"] == path.stem[7:], "wrong layer identity")
        for k in ("positionMs", "endMs", "leadingMs", "notes", "pitchesByTick", "pitchTimesMs", "dynamicsByTick"):
            require(req[k] == primary[k], (label, k))
        out = args.output / label
        if not args.verify_only:
            render(args, path, out, False)
        result = check(path, out, recheck=True, bank=args.bank)
        check_warped_mel(out)
        meta = load(out / "host-render.json")
        require(result["steps"] == 4 and result["alpha"] == 1 and result["groups"] == 4 and
                result["slurs"] == [1, 5] and not result["zeroWidth"] and not meta["warpWarnings"] and
                max(map(abs, result["vowelErrorMs"])) <= 40, result)
        require(result["silentWindows"] == meta["silentWindows"] and len(meta["silentWindows"]) == 2,
                "native windows disagree with recomputed warp and fades")
        refs = rows(out / "prepared/reference.tsv")
        require([int(x["pitch"]) for x in refs] == [pitch]*4, "wrong subbank")
        signals.append(np.fromfile(out / "render.f32", "<f4"))
        controls.append((out / "align/f0.f32").read_bytes())
        intervals.append(meta["silentWindows"])
        print(label, result, flush=True)
    require(controls[0] == controls[1], "layer change moved final F0")
    a, b = signals
    origin = primary["positionMs"] - primary["leadingMs"]
    start = int(origin * 44100 / 1000)
    curve = np.fromfile(root / "xsy.f32", "<f4")
    expected = np.full(len(primary["pitchTimesMs"]), 55.)
    for p in primary["phones"]:
        k = p["positionTick"] + primary["leadingTick"]
        expected[max(0, (k-p["leadingTick"])//5):k//5] = 0
    require(np.array_equal(curve, expected), "XSY attack mask")
    gain = np.asarray(primary["dynamicsByTick"])
    require(np.allclose(gain, 10**(-6/20)), "expected constant -6 dB")
    spectrum = blend(a, b, primary, curve)
    times = primary["pitchTimesMs"]
    tick = np.rint((origin + np.arange(len(a))*1000/44100 - times[0]) * 5 / (times[1]-times[0]))
    ratios = curve[np.clip(tick.astype(int)//5, 0, len(curve)-1)] / 100
    direct = a*(1-ratios) + b*ratios
    samples = np.arange(start, start+len(a))
    distance = np.full(len(a), 221)
    common = []
    for (u, v), (x, y) in zip(*intervals, strict=True):
        left, right = max(u, x), min(v, y)
        require(left < right, "fixture must have shared silence")
        common.append([left, right])
        distance = np.minimum(distance, np.maximum(left-samples, samples-right+1))
    weight = np.clip(distance/221, 0, 1)
    target = (weight*spectrum + (1-weight)*direct) * gain[0]
    require(np.abs(target - a*gain[0]).mean() > 1e-4, "missing XSY")
    for stage in ("play", "export"):
        pcm = np.fromfile(root / (stage+".f32"), "<f4")
        require(pcm.shape == target.shape and np.isfinite(pcm).all(), "invalid mixed PCM")
        error = np.abs(pcm-target)
        leakage = [int(np.count_nonzero(pcm[l-start:r-start])) for l, r in common]
        print(stage, json.dumps(dict(samples=len(pcm), common=common, nonzero=leakage,
              mean=float(error.mean()), peak=float(error.max()))), flush=True)
        require(not any(leakage), "spectral leakage inside common rests")
        require(error.mean() < 1e-6 and error.max() < 1e-5, "incorrect fade, XSY or DYN")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "tifa", "pcnsf", "dump", "output"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--verify-only", action="store_true")
    audit(parser.parse_args())
