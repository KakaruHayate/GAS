# SPDX-License-Identifier: MPL-2.0
"""Independently replay and audit HostRoll lines / lines-reopen on the Zhizi fixture."""
import argparse
import json
from pathlib import Path

import numpy as np

from check_host_edits import check_warped_mel
from check_host_render import check, load, require
from check_host_rests import render
from check_host_roll import (audit_bindings, audit_waveform, check_playback, compare_export,
                             expected_wave_mask, project, read_wave_pair)


CASES = {"initial": (0, 0), "c-only": (-25, 0), "v-only": (0, 19),
         "pending": (-12, 19), "edited": (-25, 19)}


def audit_source(source, run):
    saved = run / "edit/roll.ustx"
    require(saved.read_bytes() == (run / "reopened/roll.ustx").read_bytes(), "reopened project differs")
    old, new = project(source), project(saved)
    part = new["voice_parts"][0]
    overrides = part["notes"][2]["phoneme_overrides"]
    require(sorted((int(o["index"]), int(o["offset"])) for o in overrides) == [(0, -25), (1, 19)],
            ("saved VC/CV offsets", overrides))
    require(all(set(o) == {"index", "offset"} for o in overrides), "unrequested envelope or alias edit")
    part["notes"][2]["phoneme_overrides"] = []
    require(part["duration"] == "5280", "unexpected part duration")
    part["duration"] = old["voice_parts"][0]["duration"]
    require(old == new, "unexpected change outside the two overrides")
    edit = run / "edit"
    expected = load(edit / "initial.json")
    hashes = set()
    for name, (dc, dv) in CASES.items():
        r = load(edit / (name + ".json"))
        hashes.add(r["phraseHash"])
        require(r == load(edit / "requests" / ("phrase-" + r["phraseHash"] + ".json")), "wrong dump")
        for key in ("notes", "positionMs", "leadingMs", "endMs", "pitchTimesMs", "pitchesByTick"):
            require(r[key] == expected[key], (name, key))
        vc, cv = r["phones"][1:3]
        require(vc["noteIndex"] == cv["noteIndex"] == 2 and not vc["isNucleus"] and cv["isNucleus"],
                (name, "wrong phone ownership"))
        for i, (p, q) in enumerate(zip(r["phones"], expected["phones"], strict=True)):
            tick = q["rawPositionTick"] + {1: dc, 2: dv}.get(i, 0)
            require(p["positionTick"] == tick and
                    abs(p["positionMs"] - (r["positionTick"] + tick) * 500 / 480) < 1e-8,
                    (name, i, "tick or absolute time"))
            for key in ("rawPositionTick", "rawPhoneme", "phoneme", "otoAlias", "otoFile", "isNucleus"):
                require(p[key] == q[key], (name, i, key))
    require(len(hashes) == len(CASES), "stale hash after phoneme edit")
    reopened = run / "reopened"
    require((edit / "edited.json").read_bytes() == (reopened / "initial.json").read_bytes(),
            "reopened pre-render request changed")
    exported, = (reopened / "requests").glob("phrase-*.json")
    require(load(exported) == dict(load(edit / "edited.json"), isPreRender=False), "stale export request")
    return exported


def audit(args):
    run = args.run
    exported = audit_source(args.source, run)
    audit_bindings(run)
    renders = run / "renders"
    if not args.verify_only:
        renders.mkdir(exist_ok=False)
    reports, pcm = {}, {}
    for name in CASES:
        if name == "pending":
            continue
        path = exported if name == "edited" else run / "edit" / (name + ".json")
        out = renders / name
        if not args.verify_only:
            render(args, path, out, False)
        result = check(path, out, recheck=True)
        check_warped_mel(out)
        require(result["pairs"] == 2 and result["groups"] == 4 and result["slurs"] == [1, 5],
                "unexpected syllable segmentation")
        require((out / "align/f0.f32").read_bytes() == (renders / "initial/align/f0.f32").read_bytes(),
                "timing edit moved final F0")
        pcm[name] = np.fromfile(out / "render.f32", dtype="<f4")
        require(all(not np.array_equal(pcm[name], pcm[k]) for k in reports), "unchanged audio")
        g = load(out / "align/warp.json")["groups"][1]
        req = load(path)
        origin = req["positionMs"] - req["leadingMs"]
        result.update(cMs=origin + 1000 * g["outputConsonant"], vMs=origin + 1000 * g["targetBeat"])
        reports[name] = result
        print(name, result["cMs"], result["vMs"], "PASS", flush=True)

    native = renders / "edited"
    meta = load(native / "host-render.json")
    compare_export(run / "reopened", native, meta)
    stereo = np.fromfile(run / "edit/playback.f32", dtype="<f4").reshape(-1, 2)
    error = check_playback(stereo, native, meta)
    audit_waveform(run, native, meta)
    layout = load(run / "edit/wave.json")
    for name in ("initial", "c-only", "v-only"):
        stale = renders / name
        mask, box = expected_wave_mask(layout, meta, pcm[name])
        for reason, probe in (
            ("stale or incorrect playback mix", lambda: check_playback(stereo, stale, meta)),
            ("exported GAS PCM16 differs", lambda: compare_export(run / "reopened", stale, meta)),
            ("waveform mask mismatch", lambda: read_wave_pair(run / "edit", mask, box)),
        ):
            try:
                probe()
            except ValueError as exc:
                require(reason in str(exc), (name, reason, str(exc)))
            else:
                raise ValueError((name, "stale output accepted", reason))
        print(name, "stale playback, export and waveform rejected")
    data = json.dumps(dict(maxPlaybackError=error, renders=reports), indent=2) + "\n"
    report = renders / "report.json"
    if args.verify_only:
        require(report.read_text(encoding="utf-8") == data, "stale report")
    else:
        report.write_text(data, encoding="utf-8")
    print("VC/CV edit, save, reopen, playback, export, waveform and final F0 PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "tifa", "pcnsf", "source", "run"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--verify-only", action="store_true")
    audit(parser.parse_args())
