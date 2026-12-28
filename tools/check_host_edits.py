# SPDX-License-Identifier: MPL-2.0
"""Check Zhizi CVVC edits, timing across a tempo change and a vowel at project zero."""
import argparse
import bisect
import math
import json
from pathlib import Path
import subprocess
import tempfile

from check_host_cvvc import fixture, load, require, run
from check_host_project import check_prompt, values
from check_host_render import check
from check_host_rests import render


def check_warped_mel(output):
    """Verify that the vocoder features actually used the reported timing."""
    plan = load(output / "align" / "warp.json")
    anchors = plan["anchors"]
    dest = [p["output"] for p in anchors]
    source = [p["source"] for p in anchors]
    fine = values(output / "render44" / "fine_mel.f32", "f")
    actual = values(output / "render44" / "warped_mel.f32", "f")
    count = len(actual) // 128
    require(len(fine) % 128 == len(actual) % 128 == 0 and count > 0, "Mel dimensions")
    for i in range(count):
        t = min(dest[-1], (i + .5)*512/44100)
        b = min(bisect.bisect_right(dest, t), len(dest) - 1)
        a = b - 1
        ts = source[a] + (t-dest[a])/(dest[b]-dest[a])*(source[b]-source[a])
        pos = max(0., min(len(fine)//128 - 1., ts*44100/128 - .5))
        lo = int(pos)*128
        hi = min(lo + 128, len(fine) - 128)
        for j in range(128):
            expected = fine[lo+j] + (pos-int(pos))*(fine[hi+j]-fine[lo+j])
            require(math.isclose(actual[128*i+j], expected, rel_tol=2e-7, abs_tol=1e-6),
                    ("warped Mel", i, j))


def check_line_edges(args):
    for name in ("zhizi-lines-tempo", "zhizi-lines-vowel"):
        path = fixture(args.dump, name)
        req = load(path)
        out = args.renders / name
        if args.synthesize:
            render(args, path, out, False)
        report = check(path, out, recheck=True)
        check_warped_mel(out)
        groups = load(out / "align/warp.json")["groups"]
        meta = load(out / "host-render.json")
        require(not meta["warpWarnings"], "unexpected warp warning")
        if name.endswith("vowel"):
            require(meta["startSample"] < 0 and req["positionMs"] == 0 and report["pairs"] == 0 and
                    len(groups) == 1 and groups[0]["phones"] == "ai" and groups[0]["vowelAnchor"]
                    and not groups[0]["consonantAnchor"], "invented attack at project zero")
        else:
            vc, cv = req["phones"][1:3]
            c = req["positionTick"] + vc["positionTick"]
            v = req["positionTick"] + cv["positionTick"]
            require(c < 1900 < v and v == 1939 and groups[1]["pairedPreutter"] and report["pairs"] == 1
                    and abs(vc["positionMs"] - c * 500 / 480) < 1e-8
                    and abs(cv["positionMs"] - (1900 * 500 + (v - 1900) * 600) / 480) < 1e-8,
                    "lost tempo change between edited VC and CV")
        print(name, report, "PASS")

    # A malformed independent boundary must not silently become a duration rule.
    with tempfile.TemporaryDirectory() as tmp:
        for key, value, error in (("rawPositionTick", 960, "Ambiguous VC/CV boundaries"),
                                  ("endTick", 961, "Ambiguous VC/CV boundaries"),
                                  ("isNucleus", True, "multiple nuclei")):
            request = load(fixture(args.dump, "zhizi-control"))
            request["phones"][1][key] = value
            path = Path(tmp) / (key + ".json")
            path.write_text(json.dumps(request, ensure_ascii=False), encoding="utf-8")
            run(args.gas, "host-score-encode", path, args.models, Path(tmp) / key, error=error)
        print("ambiguous VC/CV ownership, discontinuity and multiple nuclei rejected PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "dump"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--renders", type=Path, help="also verify existing host-render and align outputs")
    parser.add_argument("--synthesize", nargs=2, type=Path, metavar=("TIFA", "PCNSF"),
                        help="create --renders and run all six cases, including tempo and vowel fixtures")
    parser.add_argument("--line-edges", action="store_true", help="verify existing tempo and vowel renders too")
    args = parser.parse_args()
    if args.synthesize or args.line_edges:
        if not args.renders:
            parser.error("--synthesize and --line-edges require --renders")
        if args.synthesize:
            args.tifa, args.pcnsf = args.synthesize
            args.renders.mkdir(parents=True, exist_ok=False)
        check_line_edges(args)
    base = None
    hashes = set()
    for name, alias, pitch, vc_tick, delta in (
            ("control", "hao_D#4", 63, 888, 0),
            ("shift", "hao_G#4", 68, 869, 0),
            ("velocity", "hao_G#4", 68, 896, 0),
            ("preutter", "hao_G#4", 68, 896, 8)):
        case = "zhizi-" + name
        path = fixture(args.dump, case)
        req = load(path)
        content = path.read_bytes()
        hashes.add(req["phraseHash"])
        encoded = path.parent / "encoded"
        prepared = path.parent / "prepared"
        run(args.gas, "host-score-encode", path, args.models, encoded)
        subprocess.run([args.gas, "host-prepare", "cpu", args.models, args.bank, path, prepared],
                       timeout=60, check=True)
        summary = check_prompt(req, prepared, encoded, args.bank)
        require(path.read_bytes() == content, "request changed")
        plan = load(prepared / "plan.json")
        first, slur, last = plan["segments"]
        vc, cv = req["phones"][1:3]
        require((first["type"], slur["type"], last["type"]) == (2, 3, 2), case)
        require(last["pitch"] == cv["tone"] == 60 and last["phoneme"] == "zh_hao3", case)
        require(last["positionTick"] == vc["positionTick"] == vc_tick and
                last["beatTick"] == cv["positionTick"] == 960 and
                last["beatMs"] == cv["positionMs"] and abs(last["beatMs"] - 2000) < 1e-6, case)
        require(cv["otoAlias"] == alias and cv["otoPitch"] == pitch, case)
        require(cv["toneShift"] == (0 if name == "control" else 12) and
                cv["velocity"] == (1.5 if vc_tick == 896 else 1), case)
        require(abs(cv["preutterMs"] - (960-vc_tick)*500/480 - delta) < 1e-6, case)
        require(cv["appliedPreutterDeltaMs"] == last.get("internalPreutterDeltaMs", 0) == delta
                and not last.get("pairedPreutter", False), case)
        require(values(encoded / "note_pitch.i64", "q")[-3:] == (60, 60, 60), case)
        require(values(prepared / "note_pitch.i64", "q")[4:7] == (pitch, pitch, pitch), case)
        if base is None:
            base = req
        for key in ("pitchesByTick", "pitchTimesMs", "positionMs", "endMs", "leadingMs"):
            require(req[key] == base[key], (case, key))
        if name != "control":
            require(cv["otoFile"] == base["phones"][2]["otoFile"] and
                    cv["otoOffsetMs"] != base["phones"][2]["otoOffsetMs"], "wrong pitch slice")
        print(case, summary, alias, vc_tick, round(cv["preutterMs"], 4), "PASS")
        if args.renders:
            output = args.renders / case
            if args.synthesize:
                render(args, path, output, False)
            report = check(path, output, recheck=True)
            check_warped_mel(output)
            require(load(output / "prepared" / "plan.json") == plan, "rendered plan mismatch")
            for key in ("reference.tsv", "prompt_mel.f32", "note_pitch.i64", "mel2note.i64"):
                require((output / "prepared" / key).read_bytes() == (prepared / key).read_bytes(), key)
            require((output / "align" / "f0.f32").read_bytes() ==
                    (args.renders / "zhizi-control" / "align" / "f0.f32").read_bytes(), "F0 changed")
            print(report)
    require(len(hashes) == 4, "missing cache invalidation")
    if args.renders:
        fast, manual = (args.renders / name for name in ("zhizi-velocity", "zhizi-preutter"))
        for key in ("draft/pcm.f32", "render44/fine_mel.f32", "align/alignment.tsv",
                    "align/groups.tsv", "render44/warped_mel.f32", "render.f32"):
            require((fast / key).read_bytes() == (manual / key).read_bytes(), "double-applied preutter " + key)
        a, b = (load(d / "align" / "warp.json")["groups"] for d in (fast, manual))
        require(a[0] == b[0] and a[1]["targetBeat"] == b[1]["targetBeat"] and
                a[1]["outputConsonant"] == b[1]["outputConsonant"] == a[1]["targetC"] == b[1]["targetC"],
                "manual preutterance moved an independent boundary")
        print("manual preutterance +8 ms with fixed red lines preserves C, V, F0, warped Mel and PCM PASS")


if __name__ == "__main__":
    main()
