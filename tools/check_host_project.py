# SPDX-License-Identifier: MPL-2.0
"""Audit local project exports. Never rewrite the original requests or voicebank."""
import argparse
import csv
import json
import math
from pathlib import Path
import struct
import subprocess
import sys

from check_host_cvvc import fixture, load, require
from check_host_render import check_breath, check_release, check_events


def values(path, code):
    data = path.read_bytes()
    return struct.unpack(f"<{len(data) // struct.calcsize(code)}{code}", data)


def finite(path, length):
    data = values(path, "f")
    require(len(data) == length and all(map(math.isfinite, data)), path)
    return data


def check_prompt(request, prepared, target, bank):
    plan = load(prepared / "plan.json")
    require(plan["phraseHash"] == request["phraseHash"], prepared)
    with (prepared / "reference.tsv").open(encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t"))
    sung = [s for s in plan["segments"] if s["type"] == 2 or s["scoreTokenSource"] in ("cvvcex-glide","cvvcex-rl")]
    cursor = 0
    for row, s in zip(rows, sung, strict=True):
        phone = request["phones"][int(row["phoneIndex"])]
        rl = s["scoreTokenSource"] == "cvvcex-rl"
        require((phone["isNucleus"] or rl) and phone["noteIndex"] == s["noteIndex"] == int(row["noteIndex"])
                and phone["positionTick"] == s["beatTick"] and phone["otoFile"] == row["file"]
                and (phone.get("otoAlias") or phone["phoneme"]) == row["alias"]
                and (bank / row["file"]).is_file(), row)
        require(int(row["pitch"]) == (phone["otoPitch"] if phone["otoPitch"] is not None else s["pitch"]), row)
        require(float(row["offsetMs"]) == phone["otoOffsetMs"] and float(row["cutoffMs"]) == phone["otoCutoffMs"]
                and (rl or s["nucleusPreutterMs"] == phone["preutterMs"]), row)
        require(cursor == int(row["startFrame"]) and int(row["endFrame"]) >= cursor + 2, row)
        cursor = int(row["endFrame"])
    breath = check_breath(request, plan, prepared, bank)
    release = check_release(request, plan, prepared, bank)
    require(cursor > 0 or (breath and len(request["phones"]) == 1), prepared)
    finite(prepared / "prompt_mel.f32", cursor * 128)
    offset = 1 + 3 * len(rows) if rows else 0
    for key in ("phoneme", "note_pitch", "note_type", "mel2note"):
        merged = values(prepared / f"{key}.i64", "q")
        expected = values(target / f"{key}.i64", "q")
        if key == "mel2note":
            require(merged[cursor:] == tuple(i + offset for i in expected), prepared)
            require(all(0 <= i < offset for i in merged[:cursor]), prepared)
        else:
            require(merged[offset:] == expected, prepared)
    glides = sum(s["type"] == 3 for s in sung)
    events = check_events(request, plan, prepared, bank)
    return dict(prompt_frames=cursor, target_frames=plan["targetFrames"], clips=sum(s["type"]==2 for s in sung),
                recorded_samples=events+(len(breath)+len(release))//4, **({"glides": glides} if glides else {}))


def audit(args, path):
    d = path.parent
    request = load(path)
    result = dict(id=d.name, hash=request["phraseHash"], phones=len(request["phones"]))
    for command, params in [
        ("host-score-encode", [path, args.models, d / "encoded"]),
        ("host-prepare", ["cpu", args.models, args.bank, path, d / "prepared"]),
    ]:
        child = subprocess.run([args.gas, command, *params], capture_output=True,
                               encoding="utf-8", errors="replace", timeout=90)
        if child.returncode:
            require(child.returncode == 1 and "gas: " in child.stderr, child.stderr)
            return dict(result, failed=command, error=child.stderr.strip())
    result.update(check_prompt(request, d / "prepared", d / "encoded", args.bank))
    if d.name in args.draft:
        draft = d / "draft"
        for filename in ("reference.tsv", "prompt_mel.f32", "phoneme.i64", "note_pitch.i64",
                         "note_type.i64", "mel2note.i64", "plan.json"):
            require((draft / filename).read_bytes() == (d / "prepared" / filename).read_bytes(), filename)
        t = result["target_frames"]
        finite(draft / "condition.f32", (result["prompt_frames"] + t) * 1024)
        finite(draft / "mel.f32", t * 128)
        data = finite(draft / "pcm.f32", t * 480)
        rms = math.sqrt(sum(x * x for x in data) / len(data))
        require(rms > 1e-6, "silent draft")
        result.update(samples=len(data), peak=max(map(abs, data)), rms=rms)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "project"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--draft", action="append", default=[], help="also verify this existing draft, e.g. 010")
    args = parser.parse_args()
    paths = [fixture(args.project, d.name) for d in sorted(args.project.iterdir()) if d.is_dir() and d.name.isdigit()]
    require(paths, "no project exports")
    report = [audit(args, p) for p in paths]
    (args.project / "audit.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    passed = [r for r in report if "failed" not in r]
    for row in passed:
        print(row)
    print(f"Prepared {len(passed)}/{len(report)}. See audit.json for per-phrase errors.")
    require(set(args.draft) <= {r["id"] for r in passed}, "requested draft not verified")
    return int(len(passed) != len(report))


if __name__ == "__main__":
    sys.exit(main())
