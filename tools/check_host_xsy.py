# SPDX-License-Identifier: MPL-2.0
"""Audit the two Zhizi XSY references and independently reproduce the host mix."""
import argparse
import json
from pathlib import Path

import numpy as np

from check_host_cvvc import fixture
from check_host_edits import check_warped_mel
from check_host_render import check, load, require, rows


def blend(a, b, req, curve):
    """Centered real FFT, with zero padding only outside the SampleSlot."""
    hop, size = 512, 2048
    win = np.hanning(size + 1)[:-1]
    pad = size // 2
    streams = [np.pad(x, pad) for x in (a, b)]
    y, norm = (np.zeros_like(streams[0], dtype=float) for _ in range(2))
    times = req["pitchTimesMs"]
    origin = req["positionMs"] - req["leadingMs"]
    step = times[1] - times[0]
    require(len(times) == len(curve) and step > 0 and req["pitchIntervalTicks"] == 5
            and np.allclose(np.diff(times), step), "fixture needs constant tempo")
    for pos in range(0, len(a), hop):
        tick = round((origin + pos * 1000 / 44100 - times[0]) * 5 / step)
        index = tick // 5
        ratio = curve[max(0, min(index, len(curve) - 1))] / 100
        region = slice(pos, pos + size)
        x, z = (data[region] * win for data in streams)
        if ratio > 0:
            u, v = np.fft.rfft(x), np.fft.rfft(z)
            ma, mb = np.abs(u), np.abs(v)
            weight = np.minimum(1, np.minimum(ma, mb) / 0.01)
            linear = ma * (1 - ratio) + mb * ratio
            geometric = (ma + 1e-8)**(1 - ratio) * (mb + 1e-8)**ratio
            magnitude = ((1 - weight) * linear + weight * geometric) * np.minimum(1, ma / 0.001)
            x = np.fft.irfft(magnitude * np.exp(1j * np.angle(u)))
        y[region] += x * win
        norm[region] += win**2
    require(np.all(norm[pad:-pad] > 0), "missing partial windows")
    return y[pad:-pad] / norm[pad:-pad]


def audit(dump, renders, bank):
    requests, audio, controls, prompts = [], [], [], []
    for variant, pitches in (("a", [63, 63]), ("b", [68, 68]), ("shift", [68, 59])):
        name = "zhizi-xsy-" + variant
        q = fixture(dump, name)
        req = load(q)
        d = renders / name
        report = check(q, d, recheck=True, bank=bank)
        check_warped_mel(d)
        require(report["groups"] == 2 and report["slurs"] == [1] and not report["zeroWidth"]
                and max(map(abs, report["vowelErrorMs"])) <= 40, report)
        refs = rows(d / "prepared" / "reference.tsv")
        require([int(r["pitch"]) for r in refs] == pitches, refs)
        plan = load(d / "prepared" / "plan.json")
        require([s["pitch"] for s in plan["segments"]] == [65, 67, 60], "shift changed target")
        if requests:
            for key in ("notes", "pitchesByTick", "pitchTimesMs", "dynamicsByTick", "leadingMs", "endMs"):
                require(req[key] == requests[0][key], (name, key))
        requests.append(req)
        audio.append(np.fromfile(d / "render.f32", "<f4"))
        prompts.append((d / "prepared" / "prompt_mel.f32").read_bytes())
        controls.append((d / "align" / "f0.f32").read_bytes())
        print(name, report)
    require(len(set(prompts)) == 3 and len(set(controls)) == 1, "reference or F0 mismatch")
    require(len({r["phraseHash"] for r in requests}) == 3, "layer cache collision")
    a, b, _ = requests
    for x, y in zip(a["phones"], b["phones"], strict=True):
        for key in ("phoneme", "rawPhoneme", "positionMs", "endMs", "preutterMs", "isNucleus"):
            require(x[key] == y[key], key)
        require(x["otoAlias"] != y["otoAlias"] and x["otoFile"] == y["otoFile"]
                and x["otoOffsetMs"] != y["otoOffsetMs"], "expected distinct real OTO slices")
    mix = dump / "zhizi-mix"
    require(not (mix / "cache").exists(), "live replay launched another render")
    curve = np.fromfile(mix / "xsy.f32", "<f4")
    expected = np.full(len(a["pitchTimesMs"]), 55.0)
    for p in a["phones"]:
        end = p["positionTick"] + a["leadingTick"]
        expected[max(0, (end - p["leadingTick"]) // 5):end // 5] = 0
    require(np.array_equal(curve, expected), "XSY attack mask misaligned")
    dyn = a["dynamicsByTick"]
    require(np.allclose(dyn, 10**(-6/20)), "expected constant -6 dB")
    ref = blend(audio[0], audio[1], a, curve) * dyn[0]
    require(np.mean(np.abs(ref - audio[0] * dyn[0])) > 1e-4, "ineffective mix")
    for stage in ("play", "export"):
        for req in (a, b):
            path = mix / stage / f"phrase-{req['phraseHash']}.json"
            require(load(path) == req, f"{stage} did not render both selected layers")
        pcm = np.fromfile(mix / (stage + ".f32"), "<f4")
        require(pcm.shape == ref.shape and np.all(np.isfinite(pcm)), stage)
        err = np.abs(pcm - ref)
        print(stage, json.dumps(dict(samples=len(pcm), mean=float(err.mean()), peak=float(err.max()))))
        require(err.mean() < 1e-5 and err.max() < 0.001, f"{stage} XSY or dynamics mismatch")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("dump", "renders", "bank"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    audit(args.dump, args.renders, args.bank)
