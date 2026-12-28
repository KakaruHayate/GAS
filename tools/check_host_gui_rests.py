# SPDX-License-Identifier: MPL-2.0
"""Verify the two private Zhizi GUI runs in docs/M2_UI_SMOKE.md section 7."""
import argparse
import json
from pathlib import Path
import wave

import numpy as np
import yaml

from check_host_cvvc import fixture
from check_host_render import load, require
from check_host_rests import verify


def track(path):
    with wave.open(str(path), "rb") as wav:
        require(wav.getparams()[:3] == (1, 2, 44100), ("expected mono PCM16 at 44.1 kHz", path))
        samples = np.frombuffer(wav.readframes(wav.getnframes()), "<i2")
        require(len(samples) == wav.getnframes() and samples.any(), ("empty or truncated WAV", path))
    signal = samples / 32768.
    active = np.flatnonzero(samples)
    print(path.name, json.dumps(dict(samples=len(samples), nonzero=len(active),
          first=int(active[0]), last=int(active[-1]), peak=float(abs(signal).max()),
          rms=float(np.sqrt(np.mean(signal**2))))))
    return samples


def projects(source, first, reopened):
    require(first.read_bytes() == reopened.read_bytes(), "reopened USTX differs from the saved copy")
    # Keep lyrics and USTX option labels such as "on" and "off" as strings.
    a, b = (yaml.load(p.read_bytes(), Loader=yaml.BaseLoader) for p in (source, first))
    part, = a["voice_parts"]
    settings = a["tracks"][0]["renderer_settings"]
    require(len(a["tracks"]) == 1 and not a["wave_parts"] and
            settings == dict(renderer="CLASSIC", resampler="GAS", wavtool="convergence") and
            a["tracks"][0]["singer"] == "Zhizi" and
            a["tracks"][0]["phonemizer"].endswith(".ChineseCVVCPhonemizer") and
            part["position"] == "960" and not part["curves"], "unexpected GUI project")
    require([(n["lyric"], int(n["tone"]), int(n["position"]), int(n["duration"])) for n in part["notes"]] ==
            [(ch, tone, 960 + i*480, 480) for i, (ch, tone) in
             enumerate(zip("你+好R你+好R", [65, 67, 60, 60]*2, strict=True))], "unexpected notes")
    settings["resampler"] = "worldline"
    if part["duration"] == "0":
        part["duration"] = "5280"
    require(a == b, "unexpected project edits after saving worldline")


def audit(args):
    name = args.source.name
    projects(args.source, args.first / name, args.reopened / name)
    require(not list(args.reopened.rglob("phrase-*.json")), "unexpected GAS request on the worldline run")
    reference = fixture(args.dump, "zhizi-rest-joined")
    expected = load(reference)
    requests = list((args.first / "requests").glob("phrase-*.json"))
    require(len(requests) == 2, "expected one GAS export and one interrupted pre-render request")
    stages = {}
    for path in requests:
        req = load(path)
        stage = req["isPreRender"]
        require(isinstance(stage, bool) and path.stem == "phrase-" + req["phraseHash"] and stage not in stages and
                req == dict(expected, phraseHash=req["phraseHash"], isPreRender=stage),
                ("unexpected GUI request", path))
        stages[stage] = req["phraseHash"]
    require(set(stages) == {True, False} and stages[True] != stages[False], "request identity")
    if args.pre:
        pre = fixture(args.pre.parent, args.pre.name)
        require(load(pre) == dict(expected, phraseHash=stages[False], isPreRender=True),
                "initial pre-render and export requests differ")

    native = args.rests / "joined"
    meta = verify(reference, native, [2, 3, 2, 1]*2, 0, 2)
    filename = f"{args.source.stem}_Track1.wav"
    print("GAS", end=" ")
    gas = track(args.first / "Export" / filename)
    pcm = np.fromfile(native / "render.f32", "<f4")
    require((meta["startSample"], meta["endSample"]) == (69141, 264600) and
            len(gas) == meta["endSample"] and not gas[:meta["startSample"]].any(), "wrong layout")
    quantized = (np.clip(pcm, -1, 1) * 32767).astype("<i2")
    require(np.array_equal(gas[meta["startSample"]:], quantized), "GAS PCM16 differs from native render")
    require(not any(gas[a:b].any() for a, b in meta["silentWindows"]), "nonzero samples in rests")
    print("worldline", end=" ")
    classic = track(args.reopened / "Export" / filename)
    require(len(classic) >= meta["endSample"] and not np.array_equal(classic[:len(gas)], gas),
            "missing traditional output or reused GAS waveform")
    print("Saved project, host requests and exported tracks PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("source", "first", "reopened", "dump", "rests"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--pre", type=Path, help="snapshot of requests after the first pre-render")
    audit(parser.parse_args())
