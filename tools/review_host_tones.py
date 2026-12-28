# SPDX-License-Identifier: MPL-2.0
"""Report possible tone hints for Lianyu CVVCEX+ requests without editing the project.

The list is deliberately narrow. A recording can be a performance, not a
syllable. Only ordinary Regular nuclei with model tokens are reviewable here.
The native audit remains authoritative for whether the phrase can be prepared.
"""
import argparse
import copy
import json
from pathlib import Path, PureWindowsPath
import re

from check_host_cvvc import fixture, load, require


def choices(note, phone, vocab):
    family = note["scoreTokenSource"] in ("oto+tone-mean","phoneme-override+tone-mean")
    if (note["scoreLanguage"] != "ZH" or note["extends"] >= 0 or (note["scoreToken"] and not family)
            or note["recordingKind"] or not phone["isNucleus"] or phone["direct"]
            or phone["resampler"] != "GAS" or phone["otoPrefix"]
            or phone["otoAlias"] != phone["phoneme"]
            or phone["otoAlias"] != phone["otoPhonetic"] + phone["otoSuffix"]):
        return []
    file = PureWindowsPath(phone["otoFile"])
    if len(file.parts) != 2 or file.suffix != ".wav":
        return []
    bank = re.fullmatch(r"([A-G]#?[0-9])(?: Regular|_Regular_new|Soft Regular|Falsetto Regular)",
                        file.parent.name)
    if not bank or phone["otoSuffix"] not in ("", bank[1]):
        return []
    # Some subbanks include the pitch inside the phonetic string. Strip it
    # exactly once, preserving case so a glide can never become plain pinyin.
    match = re.fullmatch(r"(?:- )?([a-z]+)(?:_L)?" + re.escape(bank[1]), phone["otoAlias"])
    if not match:
        return []
    stem = match[1]
    if family and note["scoreToken"] != "zh_" + stem + "~":
        return []
    if phone["isOverridden"]:
        if not family and not note["scoreTokenError"]:
            return []
    elif note["lyric"] != stem or phone["rawPhoneme"] != phone["phoneme"]:
        return []
    return [stem + tone for tone in "12345" if "zh_" + stem + tone in vocab]


def read_batch(folder):
    audit = load(folder / "audit.json")
    ids = sorted(d.name for d in folder.iterdir() if d.is_dir() and d.name.isdigit())
    require(ids and ids == [row["id"] for row in audit], ("incomplete audit", folder))
    batch = {}
    for row in audit:
        req = load(fixture(folder, row["id"]))
        require(req["phraseHash"] == row["hash"] and len(req["phones"]) == row["phones"]
                and req["scoreLanguage"] == "ZH", ("stale or non-ZH request", row["id"]))
        batch[row["id"]] = row, req
    return batch


def review_notes(req, vocab):
    result = []
    for note in req["notes"]:
        phones = [p for p in req["phones"] if p["noteIndex"] == note["noteIndex"] and p["isNucleus"]]
        if len(phones) != 1:
            continue
        p = phones[0]
        options = choices(note, p, vocab)
        if options:
            result.append(dict(noteIndex=note["noteIndex"], lyric=note["lyric"], alias=p["otoAlias"],
                               absoluteTick=req["positionTick"] + p["positionTick"], options=options))
    return result


def check_edits(original, changed, rows):
    """An explicit-hint copy must differ only in hint fields and phrase identity."""
    expected = copy.deepcopy(original)
    expected["phraseHash"] = changed["phraseHash"]
    require(original["phraseHash"] != changed["phraseHash"], "hint edit reused the original hash")
    by_index = {r["noteIndex"]: r for r in rows}
    count = 0
    for old, new in zip(expected["notes"], changed["notes"], strict=True):
        if old == new:
            continue
        index = old["noteIndex"]
        require(index in by_index, ("unverified nucleus", index))
        row = by_index[index]
        hint = new["scoreToken"].removeprefix("zh_")
        require(hint in row["options"], ("unsupported hint", index, hint))
        phone = next(p for p in original["phones"] if p["noteIndex"] == index and p["isNucleus"])
        source = "phoneme-override+phonetic-hint" if phone["isOverridden"] else "phonetic-hint"
        old.update(lyric=old["lyric"] + "[" + hint + "]", scoreToken="zh_" + hint,
                   scoreTokenSource=source, scoreTokenError="")
        row["testHint"] = hint
        count += 1
    require(count and expected == changed, "unexpected edits to lyrics, phones, timing, F0 or metadata")


def review(models, project, explicit=None):
    vocab = set(load(models / "phone_set.json"))
    originals = read_batch(project)
    copies = read_batch(explicit) if explicit else {}
    require(copies.keys() <= originals.keys(), "unknown explicit phrase")
    results = []
    for key, (audit, req) in originals.items():
        rows = review_notes(req, vocab)
        item = dict(id=key, hash=req["phraseHash"], prepared="failed" not in audit, notes=rows)
        if "error" in audit:
            item["firstError"] = audit["error"].splitlines()[0]
        if key in copies:
            other, edited = copies[key]
            check_edits(req, edited, rows)
            item.update(testHash=other["hash"], testPrepared="failed" not in other)
        results.append(item)
    return dict(originals=len(results), prepared=sum(r["prepared"] for r in results),
                testCopies=len(copies), testPrepared=sum(r.get("testPrepared", False) for r in results),
                candidates=sum(len(r["notes"]) for r in results), phrases=results)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("models", "project", "report"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--explicit", type=Path, help="separate audited test copies with explicit tones")
    args = parser.parse_args()
    report = review(args.models, args.project, args.explicit)
    with args.report.open("x", encoding="utf-8") as out:
        json.dump(report, out, ensure_ascii=False, indent=2)
        out.write("\n")
    print({k: v for k, v in report.items() if k != "phrases"})
