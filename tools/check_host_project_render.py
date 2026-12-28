# SPDX-License-Identifier: MPL-2.0
"""Render every prepared phrase in a check_host_project audit and verify the local reports."""
import argparse
import csv
import io
import json
from pathlib import Path
import subprocess

from check_host_cvvc import fixture
from check_host_edits import check_warped_mel
from check_host_render import check, load, require, rows
from check_host_rests import render


def inputs(project):
    audit = load(project / "audit.json")
    names = sorted(d.name for d in project.iterdir() if d.is_dir() and d.name.isdigit())
    require(names and [r["id"] for r in audit] == names, "incomplete or stale project audit")
    ready = []
    for item in audit:
        path = fixture(project, item["id"])
        req = load(path)
        require(item["hash"] == req["phraseHash"] and item["phones"] == len(req["phones"]),
                ("stale project request", path))
        if "failed" not in item:
            ready.append((item, path))
    require(ready, "no prepared phrases")
    return ready, len(audit)


def verify(args, item, path, out):
    singing = item["clips"] > 0
    if not args.verify_only:
        render(args, path, out, not singing)
    result = check(path, out, recheck=singing, bank=args.bank)
    meta = load(out / "host-render.json")
    plan = load(out / "prepared" / "plan.json")
    require(result["groups"] == item["clips"] and result["steps"] == 4 and result["alpha"] == 1
            and not meta["warpWarnings"] and plan["targetFrames"] == item["target_frames"]
            and result.get("recordedSamples", 0) == item["recorded_samples"], (item, result))
    resting = any(s["scoreTokenSource"] == "rest-lyric" for s in plan["segments"])
    require(("silentWindows" in meta) == resting, ("missing or unexpected rest metadata", out))
    if args.baseline:
        for file in ("render.f32", "align/f0.f32"):
            require((out / file).read_bytes() == (args.baseline / item["id"] / file).read_bytes(),
                    ("changed relative to baseline", item["id"], file))
    result.update(id=item["id"], startSample=meta["startSample"], endSample=meta["endSample"])
    mapping = []
    if singing:
        require(not result["zeroWidth"] and
                all(abs(e) <= 40 for key in ("vowelErrorMs", "consonantErrorMs")
                    for e in result[key] if e is not None), ("failed final alignment", item["id"], result))
        check_warped_mel(out)
        aligned = load(out / "align/render-tifa.json")
        require(aligned["audio"]["samples"] == result["samples"] and
                aligned["num_groups"] == result["groups"], ("stale recheck", out))
        for row, c_error, error in zip(rows(out / "align/score-map.tsv"), result["consonantErrorMs"],
                                       result["vowelErrorMs"], strict=True):
            mapping.append(dict(phraseId=item["id"], phraseHash=item["hash"],
                                startSample=meta["startSample"], **row, consonantErrorMs=c_error, vowelErrorMs=error))
    return result, mapping


def audit(args):
    ready, total = inputs(args.project)
    if args.baseline:
        require(args.baseline.is_dir() and args.baseline.resolve() != args.output.resolve(),
                "expected a separate, existing baseline directory")
    if not args.verify_only:
        args.output.mkdir(parents=True, exist_ok=False)
    else:
        rendered = sorted(d.name for d in args.output.iterdir() if d.is_dir() and d.name.isdigit())
        require(rendered == [item["id"] for item, _ in ready], "unexpected render set")
    reports, mapping, failures = [], [], []
    for item, path in ready:
        try:
            result, table = verify(args, item, path, args.output / item["id"])
        except (ValueError, OSError, subprocess.TimeoutExpired) as error:
            if not args.keep_going:
                raise
            failures.append(dict(id=item["id"], error=str(error)))
            print(item["id"], "FAIL", error, flush=True)
            continue
        reports.append(result)
        mapping.extend(table)
        print(item["id"], result["samples"], result.get("vowelErrorMs", []), "PASS", flush=True)
    errors = [abs(r["vowelErrorMs"]) for r in mapping]
    c_errors = [abs(r["consonantErrorMs"]) for r in mapping if r["consonantErrorMs"] is not None]
    summary = dict(audited=total, rendered=len(reports), samples=sum(r["samples"] for r in reports),
                   groups=len(mapping), pairs=len(c_errors), maxAbsVowelErrorMs=max(errors, default=None),
                   maxAbsConsonantErrorMs=max(c_errors, default=None),
                   recheckOver40Ms=dict(C=sum(e > 40 for e in c_errors), V=sum(e > 40 for e in errors)),
                   recheckZeroWidth=[r["id"] for r in reports if r.get("zeroWidth")])
    stream = io.StringIO()
    if mapping:
        writer = csv.DictWriter(stream, fieldnames=list(mapping[0]), delimiter="\t", lineterminator="\n")
        writer.writeheader()
        writer.writerows(mapping)
    report = dict(summary=summary, phrases=reports)
    if failures:
        report["failures"] = failures
    for name, data in (("score-map.tsv", stream.getvalue()),
                       ("report.json", json.dumps(report, indent=2) + "\n")):
        path = args.output / name
        if args.verify_only:
            require(path.read_bytes() == data.encode("utf-8"), ("stale aggregate report", path))
        else:
            path.write_bytes(data.encode("utf-8"))
    print(json.dumps(summary))
    if failures:
        raise SystemExit(1)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "tifa", "pcnsf", "project", "output"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--verify-only", action="store_true")
    parser.add_argument("--keep-going", action="store_true", help="log all failed renders and still exit 1")
    parser.add_argument("--baseline", type=Path, help="compare PCM and F0 bytes with a prior render set")
    args = parser.parse_args()
    if args.keep_going and args.verify_only:
        parser.error("--verify-only requires a complete successful render set")
    audit(args)
