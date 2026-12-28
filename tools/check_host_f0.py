# SPDX-License-Identifier: MPL-2.0
"""Offline acoustic F0 diagnostic. Never use the measured pitch as render input."""
import argparse
import json
import math
from pathlib import Path
import statistics
import subprocess
import tempfile

from check_host_render import f32, load, pitch_at, require, rows, wave_data


def measure(gas, model, pcm):
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        (base / "input.f32").write_bytes(pcm)
        audio = base / "16k.f32"
        for command in (("resample", base / "input.f32", 44100, 16000, audio),
                        ("astraf0", model, audio, .06, base)):
            child = subprocess.run([str(gas), *map(str, command)], capture_output=True,
                                   timeout=120, encoding="utf-8", errors="replace")
            require(child.returncode == 0, child.stderr or child.stdout)
        hz = f32((base / "f0.f32").read_bytes())
        uv = (base / "uv.u8").read_bytes()
        confidence = f32((base / "confidence.f32").read_bytes())
        samples = (len(pcm)//4 * 16000 + 44099)//44100
        require(audio.stat().st_size == 4*samples and
                len(hz) == len(uv) == len(confidence) == samples//160 + 1, "unexpected 100 Hz grid")
        require(all(math.isfinite(x) and x >= 0 and 0 <= c <= 1 and unvoiced == (x == 0) == (c <= .06)
                    for x, c, unvoiced in zip(hz, confidence, uv)), "invalid AstraF0 f0, confidence or uv")
        return hz


def audit(gas, model, request_path, output):
    req = load(request_path)
    plan = load(output / "prepared" / "plan.json")
    meta = load(output / "host-render.json")
    pcm = wave_data(output / "render.wav")
    require(meta["phraseHash"] == req["phraseHash"] == plan["phraseHash"] and
            meta["outputSamples"] * 4 == len(pcm) and pcm == (output / "render.f32").read_bytes(),
            "wrong or stale output")
    origin = req["positionMs"] - req["leadingMs"]
    windows = []
    if meta["tifaGroups"]:
        align = output / "align"
        tokens = load(align / "render-tifa.json")["tokens"]
        mapping = rows(align / "score-map.tsv")
        require(len(mapping) == meta["tifaGroups"] and
                [t["label"] for t in tokens] == [p for r in mapping for p in r["phones"].split()],
                "unexpected TIFA labels")
        for row in mapping:
            group = [t for t in tokens if t["source_group"] == int(row["group"])]
            require([t["label"] for t in group] == row["phones"].split(), "wrong TIFA group")
            # Use only the interior of the final, away from C/V boundaries.
            final = group[-1]
            windows.append((final["onset"] + .03, final["offset"] - .03))
    event = meta.get("recordedRelease") or meta.get("recordedBreath")
    hz = measure(gas, model, pcm)
    errors = []
    eligible = recorded = recorded_voiced = 0
    for i, measured in enumerate(hz):
        # Same 10 ms time convention as warp_f0_uv_safe. This is an
        # estimator grid, not the 512-sample grid used for the controls.
        t = i * .01
        if event:
            offset = (event["startSample"] - meta["startSample"]) / 44100
            if offset + .03 <= t < offset + meta["recordedSamples"] / 44100 - .03:
                recorded += 1
                recorded_voiced += int(measured > 0)
        if not any(a <= t < b for a, b in windows):
            continue
        target = pitch_at(req, plan["segments"], origin + t*1000)
        if target <= 0:
            continue
        eligible += 1
        if measured > 0:
            errors.append(1200 * math.log2(measured / target))
    absolute = sorted(map(abs, errors))
    return dict(phrase=req["phraseHash"], frames=len(hz), interior=eligible, voiced=len(errors),
                medianAbsCents=round(statistics.median(absolute), 2) if errors else None,
                p95AbsCents=round(absolute[math.ceil(.95*len(errors))-1], 2) if errors else None,
                within50=sum(e <= 50 for e in absolute), recordedInterior=recorded,
                recordedVoiced=recorded_voiced)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("gas", "model", "request", "output"):
        parser.add_argument(name, type=Path)
    a = parser.parse_args()
    print(json.dumps(audit(a.gas, a.model, a.request, a.output)))
