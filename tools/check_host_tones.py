# SPDX-License-Identifier: MPL-2.0
"""Check explicit Mandarin hints against the actual host, model and native diagnostics."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import tempfile

from check_host_cvvc import fixture, load, require
from review_host_tones import check_edits, review, review_notes


def check(args):
    root = args.dump
    report = review(args.models, root / "project", root / "explicit")
    current = (args.models/"gas-mandarin.onnx").is_file()
    require((report["originals"], report["prepared"], report["testCopies"],
             report["testPrepared"]) == (35, 35 if current else 13, 6, 6), "unexpected preparation counts")
    edits = {p["id"]: {n["noteIndex"]: n["testHint"] for n in p["notes"] if "testHint" in n}
             for p in report["phrases"] if p.get("testPrepared")}
    require(edits == {"002": {5: "tou2"}, "004": {15: "ze2"}, "009": {41: "gua4", 43: "na4"},
                      "011": {52: "tou4"}, "014": {65: "huo2"}, "018": {88: "min3"}}, edits)
    vocab = set(load(args.models / "phone_set.json"))
    for key, hints in edits.items():
        plan = load(root / "explicit" / key / "prepared" / "plan.json")
        for index, hint in hints.items():
            target, = [s for s in plan["segments"] if s["noteIndex"] == index]
            require(target["type"] == 2 and target["phoneme"] == "zh_" + hint, target)
    print("Seven explicit test tones, six preserved requests and native Score plans PASS")

    original = load(fixture(root / "project", "009"))
    single = load(fixture(root / "hints", "009"))
    pair = load(fixture(root / "explicit", "009"))
    require(len({q["phraseHash"] for q in (original, single, pair)}) == 3, "stale phrase identity")
    rows = review_notes(original, vocab)
    require([(n["noteIndex"], n["absoluteTick"], n["options"]) for n in rows] == [
        (41, 62760, ["gua1", "gua3", "gua4"]), (43, 63000, ["na2", "na3", "na4", "na5"])], rows)
    require([n["noteIndex"] for n in review_notes(single, vocab)] == [43]
            and not review_notes(pair, vocab), "incomplete second edit")
    check_edits(single, pair, review_notes(single, vocab))
    excluded = {183, 209, 230, 273, 298, 30, 110, 157, 175, 241, 271, 370, 378, 384}
    require(not any(n["noteIndex"] in excluded for p in report["phrases"] for n in p["notes"]),
            "performance or special alias listed as pinyin")

    for field in ("hash", "oto", "pitch", "token", "offset"):
        altered = copy.deepcopy(pair)
        if field == "hash":
            altered["phraseHash"] = original["phraseHash"]
        elif field == "oto":
            altered["phones"][2]["otoFile"] = "wrong.wav"
        elif field == "pitch":
            altered["pitchesByTick"][0] += 1
        elif field == "token":
            next(n for n in altered["notes"] if n["noteIndex"] == 43)["scoreToken"] = "zh_na1"
        else:
            altered["phones"][6]["positionTick"] += 1
        try:
            check_edits(original, altered, copy.deepcopy(rows))
        except ValueError:
            continue
        raise ValueError("accepted altered " + field)
    print("Two edits, model vocabulary, excluded aliases and five mutations PASS")

    for name in ("unmatched", "untoned", "range", "multiple", "override"):
        path = fixture(root, "invalid-hint-" + name)
        req = load(path)
        note = req["notes"][1]
        phone = req["phones"][2]
        require(not note["scoreToken"] and note["scoreTokenError"] and phone["isNucleus"]
                and phone["noteIndex"] == note["noteIndex"] == 2, name)
        tick = 2424 if name == "override" else 2400
        require(req["positionTick"] + phone["positionTick"] == tick, name)
        with tempfile.TemporaryDirectory() as tmp:
            child = subprocess.run([args.gas, "host-render", "auto", args.models, args.bank,
                                    args.tifa, args.pcnsf, path, tmp], capture_output=True,
                                   encoding="utf-8", errors="replace", timeout=90)
            require(child.returncode == 1 and note["scoreTokenError"] in child.stderr
                    and not (Path(tmp) / "render.f32").exists(), (name, child.stderr))
            require(json.loads(child.stdout) == dict(schemaVersion=1, kind="gas.host.error",
                    phraseHash=req["phraseHash"], code="pronunciation", trackNo=req["trackNo"],
                    noteIndex=2, absoluteTick=tick), (name, child.stdout))
        print(name, "rejected at tick", tick, "PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("gas", "models", "bank", "tifa", "pcnsf", "dump"):
        parser.add_argument(arg, type=Path)
    check(parser.parse_args())
