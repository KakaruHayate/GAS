# SPDX-License-Identifier: MPL-2.0
"""Replay failed local CVVC requests against host-render without updating their audits."""
import argparse
import copy
import json
from collections import Counter
from pathlib import Path
import subprocess
import tempfile

from check_host_cvvc import fixture, load, require
from check_host_performances import excerpt


def check(args, root):
    def reject(request, code, note, message=None):
        path = root / "request.json"
        path.write_text(json.dumps(request, ensure_ascii=False), encoding="utf-8")
        with tempfile.TemporaryDirectory(dir=root) as out:
            run = subprocess.run([args.gas, "host-render", "auto", args.models, args.bank,
                                  args.tifa, args.pcnsf, path, out], capture_output=True,
                                 encoding="utf-8", errors="replace", timeout=90)
            require(run.returncode == 1 and not (Path(out) / "render.f32").exists(), run.stderr)
            if message is not None:
                require(run.stderr.strip() == message, (message, run.stderr))
            if code is None:
                require(not run.stdout.strip(), run.stdout)
                return
            phones = [p for p in request["phones"] if p["noteIndex"] == note
                      and (p["isNucleus"] == (code != "timing") or code in ("rest", "rest-breath", "long-ending"))]
            require(len(phones) == 1, note)
            expected = dict(schemaVersion=1, kind="gas.host.error", phraseHash=request["phraseHash"],
                            trackNo=request["trackNo"], code=code, noteIndex=note,
                            absoluteTick=request["positionTick"] + phones[0]["positionTick"])
            require(run.stdout.strip() and json.loads(run.stdout) == expected, (run.stdout, expected, run.stderr))

    current = (args.models/"gas-mandarin.onnx").is_file()
    batches = (("project", {}), ("hints", {"glide": 5})) if current else (
        ("project", {"pronunciation": 16, "glide": 5, "missing-tone": 1}),
        ("hints", {"pronunciation": 6, "glide": 8, "rest-breath": 2, "long-ending": 1}))
    for folder, counts in batches:
        found = Counter()
        base = args.dump / folder
        for row in load(base / "audit.json"):
            if "error" not in row:
                continue
            first = row["error"].splitlines()[0]
            note = int(first.rsplit("note ", 1)[1].split()[0].rstrip(":"))
            code = next(c for prefix, c in (
                ("Host Score note ", "pronunciation"), ("Unsupported CVVCEX+ glide ", "glide"),
                ("Recorded breath conflicts with overridden rest ", "rest-breath"),
                ("Unsupported CVVCEX+ long ending ", "long-ending"),
                ("Unsupported overridden rest ", "rest"),
                ("Host Score phoneme not in model vocabulary: ", "missing-tone"),
            ) if first.startswith("gas: " + prefix))
            request = load(fixture(base, row["id"]))
            require(request["phraseHash"] == row["hash"], row["id"])
            reject(request, code, note, row["error"])
            found[code] += 1
        require(found == counts, found)
        print(folder, dict(found))

    original = load(fixture(args.dump / "project", "014"))
    if current:
        n = next(n for n in original["notes"] if n["noteIndex"] == 65)
        require(n["scoreToken"] == "zh_huo~", "missing Mandarin family")
        n.update(scoreToken="", scoreTokenSource="")
        reject(original, "missing-tone", 65)
    for lyric in ("H", "brui", "huo2", "unknown", "HUO", "na"):
        q = copy.deepcopy(original)
        next(n for n in q["notes"] if n["noteIndex"] == 65)["lyric"] = lyric
        reject(q, "vocabulary", 65)
    # Isolate the onset. The actual release at 68 is itself only valid in ZH.
    q = excerpt(original, 65, 65)
    q["scoreLanguage"] = "JA"
    reject(q, "vocabulary", 65)
    q = copy.deepcopy(original)
    q["phones"][0]["direct"] = True
    reject(q, None, None)
    q = load(fixture(args.dump / "project", "022"))
    q.update(trackNo=3, phraseHash='hash"\\\n{0}')
    phone = next(p for p in q["phones"] if p["noteIndex"] == 120 and p["isNucleus"])
    phone["positionTick"] += 19
    if current:
        next(n for n in q["notes"] if n["noteIndex"] == 120)["scoreTokenError"] = "ambiguous override"
    # A broken VC/CV pair wins before the note's pronunciation is encoded.
    # Once the common tick is restored the nucleus owns the second error.
    vc, = [p for p in q["phones"] if p["noteIndex"] == 120 and not p["isNucleus"]]
    reject(q, "timing", 120)
    vc["endTick"] = phone["positionTick"]
    vc["durationTick"] += 19
    phone["durationTick"] -= 19
    reject(q, "pronunciation", 120)
    print("Negative cases and edited phone location PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "tifa", "pcnsf", "dump"):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check(args, Path(tmp))


if __name__ == "__main__":
    main()
