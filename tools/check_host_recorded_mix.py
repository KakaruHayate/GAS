# SPDX-License-Identifier: MPL-2.0
"""Re-render real GAS layer requests and check the exported sample slots."""
import argparse
import json
from pathlib import Path
import subprocess

import numpy as np

from check_host_render import check, load, require, rows
from check_host_xsy import blend


def dynamics(req, size):
    """Reconstruct OpenUtau's 5-tick linear amplitude segments on this constant tempo fixture."""
    times = req["pitchTimesMs"]
    values = np.asarray(req["dynamicsByTick"], dtype=np.float32)
    step = times[1] - times[0]
    require(len(values) == len(times) and step > 0 and np.allclose(np.diff(times), step),
            "expected constant-tempo project DYN")
    origin = req["positionMs"] - req["leadingMs"]
    gain = np.ones(size, dtype=np.float32)
    start = 0
    for i, end_ms in enumerate(times[1:] + [times[-1] + step]):
        stop = min(size, int((end_ms - origin) / 1000 * 44100))
        if stop > start:
            a, b = values[i], values[min(i + 1, len(values) - 1)]
            x = np.arange(stop - start, dtype=np.float32)
            gain[start:stop] = a + (b - a) * x / (stop - start)
        start = stop
    require(start == size, "partial DYN coverage")
    return gain


def render(args, path, dest):
    req = load(path)
    singing = len(req["phones"]) > 1
    if not args.verify_only:
        dest.mkdir(parents=True, exist_ok=False)
        with (dest / "native.log").open("wb") as log:
            def run(*cmd):
                subprocess.run([args.gas, *cmd], stdout=log, stderr=subprocess.STDOUT,
                               check=True, timeout=300)
            run("host-render", "auto", args.models, args.bank, args.tifa, args.pcnsf, path, dest)
            if singing:
                align = dest / "align"
                run("align", "gpu", dest / "render.wav", align / "phones.txt", args.tifa,
                    align / "render-alignment.tsv", align / "render-tifa.json", align / "groups.txt")
    report = check(path, dest, recheck=singing, bank=args.bank)
    require(report["steps"] == 4 and report["alpha"] == 1 and report["checkedSource"], report)
    if req.get("recordingSequence"):
        require(not load(dest/"host-render.json")["warpWarnings"], "sequence warp")
        # A failed remeasurement must not hide the independent mix result.
        # Collect it now and fail the command after checking both sequences.
        if report["zeroWidth"]:
            args.alignment_errors.append((dest.name,report["zeroWidth"]))
        for k in ("vowelErrorMs","consonantErrorMs"):
            args.alignment_errors.extend((dest.name,k,i+1,e) for i,e in enumerate(report[k])
                                         if e is not None and abs(e)>40)
        print(dest.name, report["samples"], len(report["recordedEvents"]), "windows", flush=True)
        return np.fromfile(dest / "render.f32", "<f4"), report["recordedEvents"]
    if singing:
        require(not report["zeroWidth"] and max(map(abs, report["vowelErrorMs"])) <= 40, report)
    print(dest.name, report, flush=True)
    return np.fromfile(dest / "render.f32", "<f4"), report["recordedStart"]


def capture(root, req, stage, length):
    path = root / f"{req['phraseHash']}-{stage}.f32"
    data = np.fromfile(path, "<f4")
    require(path.stat().st_size == 4 * length and np.isfinite(data).all(), path)
    return data


def check_exact_mix(raw, primary, ranges, restored, gain, actual):
    """Recompute the host's float32 ramps, clip copies and dynamics sample by sample."""
    expected = raw.copy()
    for left, right, down, up in ranges:
        expected[left:right] = primary[left:right]
        for region, weights in ((slice(left-down, left), range(down, 0, -1)),
                                (slice(right, right+up), range(up))):
            if weights:
                t = np.asarray(weights, dtype=np.float32) / len(weights)
                expected[region] = primary[region] + (raw[region] - primary[region]) * t
    require(np.array_equal(restored, expected), "recording repair or edge fade mismatch")
    require(np.array_equal(actual, expected * gain), "post-restoration DYN mismatch")


def audit_sequences(args):
    args.alignment_errors = []
    differences = []
    root = args.dump / "sequence-mix"
    pairs = {}
    for path in root.glob("phrase-*.json"):
        req = load(path)
        require(req["recordingSequence"] and not req["isPreRender"] and
                path.stem == "phrase-"+req["phraseHash"], "unexpected layer")
        pairs.setdefault(req["phones"][0]["noteIndex"], []).append((path,req))
    require(set(pairs) == {31,228}, "missing sequences")
    for name, key, count in (("008",31,2),("029",228,3)):
        # The primary reference has the original pitch. The alternate
        # request changes actual singing samples to the A4 subbank.
        def a4(layer):
            return sum(p["otoSuffix"] == "A4" for p in layer[1]["phones"] if p["isNucleus"])
        first, second = sorted(pairs[key], key=a4)
        require(a4(second) > a4(first), "missing variant OTO")
        req, variant = first[1], second[1]
        a, events = render(args, first[0], args.output/(name+"-a"))
        b, other = render(args, second[0], args.output/(name+"-b"))
        require(events == other and len(events) == count and len(a) == len(b), "layer ranges")
        for k in ("notes","pitchTimesMs","pitchesByTick","dynamicsByTick","positionMs","leadingMs","endMs"):
            require(req[k] == variant[k], (name,k))
        for f in ["align/f0.f32"] + [f"prepared/recording-{j}.wav" for j in range(count)]:
            require((args.output/(name+"-a")/f).read_bytes() ==
                    (args.output/(name+"-b")/f).read_bytes(), (name,f))
        curve = np.fromfile(root/(name+"-xsy.f32"), "<f4")
        gain = dynamics(req,len(a))
        actual = np.fromfile(root/(name+"-mix.f32"), "<f4")
        require(len(actual) == len(a) and np.isfinite(actual).all() and curve.max() == 55, name)
        if args.captured:
            # Keep cross-run comparisons strict, but never substitute another
            # inference for the samples that actually entered BlendAligned.
            inputs = []
            for layer, request, replay in (("a", req, a), ("b", variant, b)):
                data = capture(root, request, "input", len(a))
                if data.tobytes() != replay.tobytes():
                    differences.append((name, layer, int(np.count_nonzero(data != replay)),
                                        float(np.max(np.abs(data - replay)))))
                inputs.append(data)
            a, b = inputs
            raw = capture(root, req, "blend", len(a))
            restored = capture(root, req, "restored", len(a))
        ref = blend(a,b,req,curve)
        if args.captured:
            fft_error = np.abs(ref - raw)
            print(name, "STFT max", fft_error.max(), "mean", fft_error.mean(), flush=True)
            require(fft_error.mean() < 1e-6 and fft_error.max() < 1e-5, "unrestored STFT mismatch")
        origin = int((req["positionMs"]-req["leadingMs"])*44100/1000)
        previous = 0
        ranges = []
        for i, e in enumerate(events):
            idx = e["phoneIndex"]
            require(req["phones"][idx] == variant["phones"][idx], "replaced recording")
            left, right = e["startSample"]-origin, e["endSample"]-origin
            require(np.array_equal(actual[left:right],a[left:right]*gain[left:right]), "changed clip or fade")
            following = events[i+1]["startSample"]-origin if i+1 < count else len(a)
            down, up = min(221,(left-previous)//2), min(221,(following-right)//2)
            ranges.append((left, right, down, up))
            if left-previous > 4410:
                region = slice(previous+221,left-221)
                require(np.mean(np.abs(actual[region]-a[region]*gain[region])) > 1e-5,
                        (name,"missing XSY before",i))
            if down:
                ref[left-down:left] += (a[left-down:left]-ref[left-down:left])*np.arange(down)/down
            ref[left:right] = a[left:right]
            if up:
                ref[right:right+up] += (a[right:right+up]-ref[right:right+up])*np.arange(up,0,-1)/up
            previous = right
        if args.captured:
            check_exact_mix(raw, a, ranges, restored, gain, actual)
            print(name, "exact restoration and DYN", len(a), "samples", flush=True)
        error = np.abs(actual-ref*gain)
        print(name,"max",error.max(),"mean",error.mean(),"protected",count,flush=True)
        require(error.mean() < 1e-6 and error.max() < 1e-5, "XSY sequence or DYN mismatch")
    require(not differences and not args.alignment_errors,
            ("cross-run PCM differences", differences, "sequence layer alignment", args.alignment_errors))


def audit(args):
    root = args.dump / "recorded-mix"
    requests = {}
    for path in root.glob("phrase-*.json"):
        req = load(path)
        require(not req["isPreRender"] and path.stem == "phrase-" + req["phraseHash"], path)
        owner = req["phones"][-1]["noteIndex"]
        requests.setdefault(owner, []).append((path, req))
    require(set(requests) == {0, 20, 49, 203}, "unexpected recorded phrase set")
    for name, owner, kind in (("001", 0, "breath"), ("005", 20, "breath"),
                              ("010", 49, "hl"), ("024", 203, "h")):
        pair = sorted(requests[owner], key=lambda row: row[1]["phones"][0]["otoSuffix"] == "A4")
        require(len(pair) == (1 if owner == 0 else 2), (name, "wrong layer count"))
        path, req = pair[0]
        recorded = [n for n in req["notes"] if n.get("recordingKind")]
        require(len(recorded) == 1 and recorded[0]["recordingKind"] == "cvvcex-" + kind
                and recorded[0]["noteIndex"] == owner, recorded)
        primary = args.output / (name + "-a")
        a, at = render(args, path, primary)
        gain = dynamics(req, len(a))
        curve = np.fromfile(root / (name + "-xsy.f32"), "<f4")
        expected = np.full(len(req["pitchTimesMs"]), 55.0)
        for phone in req["phones"]:
            end = phone["positionTick"] + req["leadingTick"]
            expected[max(0, (end - phone["leadingTick"]) // 5):end // 5] = 0
        require(np.array_equal(curve, expected) and curve.any(), (name, "XSY mask"))
        lock = at
        ref = a.copy()
        if owner:
            other, variant = pair[1]
            secondary = args.output / (name + "-b")
            b, at_b = render(args, other, secondary)
            require(at == at_b and len(a) == len(b), "layer layout")
            for key in ("notes", "pitchesByTick", "pitchTimesMs", "dynamicsByTick", "leadingMs", "endMs"):
                require(variant[key] == req[key], (name, key))
            require(req["phones"][-1] == variant["phones"][-1], "selected recording replaced")
            refs = rows(secondary / "prepared/reference.tsv")
            require(refs and all(int(r["pitch"]) == 69 for r in refs), "expected real A4 singing")
            for file in ("align/f0.f32", "prepared/" + ("breath.wav" if kind == "breath" else "release.wav")):
                require((primary / file).read_bytes() == (secondary / file).read_bytes(), file)
            if kind == "breath":
                plan = load(primary / "prepared/plan.json")
                rest = plan["segments"][-2]
                require(rest["scoreTokenSource"] == "rest-lyric", rest)
                lock = int(rest["positionMs"] * 44100 / 1000) - int(
                    (req["positionMs"] - req["leadingMs"]) * 44100 / 1000)
                require(0 < lock < at - 221 and not a[lock + 221:at].any(), "breath gap")
            mixed = blend(a, b, req, curve)
            fade = min(221, lock)
            mixed[lock-fade:lock] += (a[lock-fade:lock] - mixed[lock-fade:lock]) * np.arange(fade) / fade
            ref[:lock] = mixed[:lock]
            require(np.mean(np.abs((ref[:lock] - a[:lock]) * gain[:lock])) > 1e-4, "inactive XSY")
        else:
            require(at == 0, "standalone breath")
        actual = np.fromfile(root / (name + "-mix.f32"), "<f4")
        require(actual.shape == a.shape and np.isfinite(actual).all(), "invalid host slot")
        error = np.abs(actual - ref * gain)
        tail_error = np.abs(actual[lock:] - a[lock:] * gain[lock:])
        print(name, json.dumps(dict(samples=len(a), protectedStart=lock, recordedStart=at,
              mean=float(error.mean()), peak=float(error.max()), tailPeak=float(tail_error.max()))), flush=True)
        require(error.mean() < 1e-6 and error.max() < 1e-5, "XSY or DYN mismatch")
        require(np.array_equal(actual[lock:], a[lock:] * gain[lock:]) and actual[-1] == 0,
                "recorded transition, clip or padding changed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("gas", "models", "bank", "tifa", "pcnsf", "dump", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--verify-only", action="store_true")
    parser.add_argument("--sequences", action="store_true")
    parser.add_argument("--captured", action="store_true",
                        help="also check the same-export inputs and intermediate buffers sample by sample")
    args = parser.parse_args()
    if args.captured and not args.sequences:
        parser.error("--captured requires --sequences")
    (audit_sequences if args.sequences else audit)(args)
