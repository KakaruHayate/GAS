# SPDX-License-Identifier: MPL-2.0
"""Exercise recorded CVVCEX+ tails using private OpenUtau requests and temporary copies."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import tempfile

from check_host_cvvc import fixture, load, require, run
from check_host_render import check


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "project", "tifa", "pcnsf"):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    paths = [fixture(args.project, name) for name in ("001", "005")]
    originals = [p.read_bytes() for p in paths]
    single, mixed = (load(p) for p in paths)
    require(single["notes"][0]["recordingKind"] == "cvvcex-breath" and
            mixed["notes"][-1]["recordingKind"] == "cvvcex-breath", "expected a current host dump")
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        path = base / "case.json"

        def save(q):
            path.write_text(json.dumps(q, ensure_ascii=False), encoding="utf-8")

        def reject(name, original, target, changes, message, index=-1):
            q = copy.deepcopy(original)
            q[target][index].update(changes)
            save(q)
            run(args.gas, "host-score-encode", path, args.models, error=message)
            print(name, "rejected PASS")

        reject("unmarked", single, "notes", dict(recordingKind=""), "not in model vocabulary: briaC4")
        reject("unknown role", single, "notes", dict(recordingKind="other"), "invalid recording role")
        reject("syllable", single, "notes", dict(scoreToken="zh_a1"), "invalid recording role")
        reject("override", single, "phones", dict(isOverridden=True), "invalid recorded breath")
        reject("no slice", single, "phones", dict(otoFile=""), "invalid recorded breath")
        reject("negative volume", single, "phones", dict(volume=-1), "invalid recorded breath")
        reject("inconsistent leading", single, "phones", dict(leadingMs=0), "invalid recorded breath")
        reject("no rest", mixed, "notes", dict(scoreToken="zh_a1"), "after an explicit rest", -2)
        reject("custom release", mixed, "phones", dict(isOverridden=True), "overridden rest", -2)
        reject("overlap", mixed, "phones", dict(leadingMs=300, preutterMs=300), "after an explicit rest")
        reject("conflict", single, "phones", dict(direct=True), "Host request conflict")
        broken = copy.deepcopy(single)
        broken["phones"][0]["otoOffsetMs"] = -1
        save(broken)
        run(args.gas, "host-prepare", "cpu", args.models, args.bank, path, base / "invalid",
            error="Host recorded breath note 0")
        print("invalid OTO rejected PASS")

        for name, volume, cutoff in (("original", 1, None), ("short", 0.5, -90), ("muted", 0, None)):
            q = copy.deepcopy(single)
            q["phones"][0]["volume"] = volume
            if cutoff is not None:
                q["phones"][0]["otoCutoffMs"] = cutoff
            save(q)
            out = base / name
            child = subprocess.run([args.gas, "host-render", "cpu", args.models, args.bank, args.tifa,
                                    args.pcnsf, path, out], timeout=60, capture_output=True)
            require(child.returncode == 0, child.stderr)
            result = check(path, out, bank=args.bank)
            require(not (out / "draft").exists() and not (out / "render44").exists(), "unexpected inference")
            require(result["groups"] == 0 and result["maxF0ErrorHz"] == 0, result)
            if cutoff is not None:
                require(result["recordedSamples"] == 3969 < result["samples"], result)
            print(name, result["recordedSamples"], "samples PASS")
    require([p.read_bytes() for p in paths] == originals, "original request was modified")


if __name__ == "__main__":
    main()
