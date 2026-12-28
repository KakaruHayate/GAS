# SPDX-License-Identifier: MPL-2.0
"""Replay the eight final-axis curves through render44 and check strict CLI failures.

Run after tools/audit_m12.py --absolute --render. No source or previous output
is changed. This tests supplied F0 on the final grid, not the origin of a curve.
"""
import argparse
import csv
import json
from pathlib import Path
import subprocess

import numpy as np

from m12_alignment import read_json, require


def check(args):
    run = args.batch / "absolute"
    report = read_json(run / "report.json")
    require(report["grouping"] == "attacks-v1" and report["assembly_verified"]
            and not report["rejected"] and [p["id"] for p in report["phrases"]] == list(range(1, 9)),
            "complete attack-based batch required")
    root = args.output
    root.mkdir(parents=True, exist_ok=False)

    def gas(*cmd, error=None):
        child = subprocess.run([args.gas, *cmd], capture_output=True, encoding="utf-8", errors="replace",
                               timeout=300)
        require(child.returncode == int(error is not None) and (not error or error in child.stderr),
                (cmd[0], child.returncode, child.stderr[-800:]))
        return child.stderr.strip()

    manifest = root / "direct.tsv"
    lines = []
    draft_dir = Path(".local/m1/warp/all8/raw24")
    sources = run / "render-astraf0"
    for p in report["phrases"]:
        name = f"phrase{p['id']}"
        draft = draft_dir / (name + ".f32")
        lines.append([name, draft, run / "groups" / (name + ".tsv"), draft.stat().st_size / 96000,
                      (p["end"] - p["start"]) / 44100, sources / name / "f0.f32", root / name,
                      "warp_alpha=1"])
    manifest.write_text("".join("\t".join(map(str, row)) + "\n" for row in lines), encoding="utf-8")
    gas("render44-batch", args.pcnsf, manifest)
    with Path(str(manifest) + ".report.csv").open(encoding="utf-8-sig") as stream:
        rows = list(csv.DictReader(stream))
    for row, (name, *_) in zip(rows, lines, strict=True):
        require(row["id"] == name and int(row["warnings"]) == 0, row)
        require(not read_json(root / name / "metadata.json")["allow_degraded"], name)
        for leaf in ("metadata.json", "warped_mel.f32", "waveform.f32", "waveform-crop.f32", "render44.wav"):
            require((root / name / leaf).read_bytes() == (sources / name / leaf).read_bytes(),
                    f"{name}: {leaf} differs from supplied-F0 replay")

    # The two previously rejected phrases must still fail with the OLD anchors.
    # The native policy is also tested using independent malformed boundaries.
    failures = {}
    for label, n, text, error in (
        ("legacy5", 5, None, "group 6: unreliable_consonant_anchor"),
        ("legacy6", 6, None, "group 2: short_consonant_conflict"),
        ("negative", 2, "-0.05 0.03 0.10", "unreliable_consonant_anchor"),
        ("short", 2, "0.02 0.27 0.10", "short_consonant_conflict"),
        ("missing", 2, "0.1 0.2", "Expected C V B"),
        ("duplicate-beat", 2, "0.1 0.1 0.2\n0.3 0.3 0.2", "beat_anchor_nonmonotone"),
        ("crossed-lines", 2, "0.1 0.2 0.3\th ao\ttargetC=0.31", "Invalid independent C/V anchors"),
        ("collapsed-draft", 2, "0.1 0.1 0.3\th ao\ttargetC=0.2", "Invalid independent C/V anchors"),
        ("bad-line-time", 2, "0.1 0.2 0.3\th ao\ttargetC=0.2ms", "Invalid timing in groups TSV"),
    ):
        name, draft, _, src, target, f0, _, alpha = lines[n-1]
        groups = draft_dir.parent / "plans" / (name + ".groups.labeled.tsv")
        if text is not None:
            groups = root / (label + ".tsv")
            groups.write_text(text + "\n", encoding="ascii")
        dest = root / label
        failures[label] = gas("render44", draft, groups, str(src), str(target), f0, args.pcnsf, dest,
                              alpha, error=error)
        require(not (dest / "render44.wav").exists(), f"{label}: audio for rejected input")

    # Vary only an existing final-axis curve on one sustained note. Mel, time map
    # and crop must remain identical; the vocoder output must respond to the edit.
    name, draft, groups, src, target, f0, control, alpha = lines[5]
    sustain = read_json(groups.with_suffix(".json"))["groups"][0]["continuations"][0]
    hz = np.fromfile(f0, "<f4")
    centers = (np.arange(len(hz)) + .5) * 512000 / 44100
    phase = (centers - sustain["beat_ms"]) / sustain["duration_ms"]
    inside = (0 < phase) & (phase < 1) & (hz > 0)
    require(inside.sum() > 5, "insufficient voiced continuation frames")
    edited = hz.copy()
    edited[inside] *= 2 ** (np.sin(phase[inside] * np.pi) / 12)
    pitch = root / "edited.f32"
    edited.tofile(pitch)
    out = root / "edited"
    gas("render44", draft, groups, str(src), str(target), pitch, args.pcnsf, out, alpha)
    for leaf in ("warped_mel.f32", "metadata.json"):
        require((control / leaf).read_bytes() == (out / leaf).read_bytes(), f"pitch edited {leaf}")
    u, v = [np.fromfile(folder / "waveform-crop.f32", "<f4") for folder in (control, out)]
    start, stop = np.flatnonzero(inside)[[0, -1]]
    require(len(u) == len(v) and np.isfinite(v).all() and
            np.max(np.abs(u[start*512:(stop+1)*512] - v[start*512:(stop+1)*512])) > 1e-4,
            "pitch edit had no effect on sustained vowel")
    result = dict(replayed=len(rows), frames=sum(int(r["out_frames"]) for r in rows),
                  crop_samples=sum(int(r["crop_samples"]) for r in rows),
                  changed_frames=int(np.count_nonzero(hz != edited)), rejected=failures)
    (root / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print("Direct F0 replay, strict rejection and sustain edit PASS", result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("batch", "pcnsf", "output"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--gas", type=Path, default=Path(".local/build/Release/gas.exe"))
    check(parser.parse_args())
