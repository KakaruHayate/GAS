# SPDX-License-Identifier: MPL-2.0
"""Rebuild M1.2 TIFA inputs from the frozen score. The original draft stays intact."""
import hashlib
import json
import re
import subprocess

import numpy as np
from scipy.io import wavfile


def require(valid, message):
    if not valid:
        raise ValueError(message)


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def score_groups(score, phrase, labels, ids):
    """Use the archived phone spellings, never its per-note alignment timestamps."""
    name = f"phrase{phrase['id']}"
    words = score["text"].split()
    phonemes = score["phoneme"].split()
    types = list(map(int, score["note_type"].split()))
    lengths = [round(float(t) * 1000) for t in score["duration"].split()]
    pitches = list(map(int, score["note_pitch"].split()))
    require(len(labels) == len(ids) and all(n > 0 for n in lengths), f"{name}: malformed inputs")
    require(sum(lengths) == round((phrase["end_s"] - phrase["start_s"]) * 1000),
            f"{name}: score duration disagrees with project")
    groups, phones, owners, variants = [], [], [], []
    time_ms = cursor = sung = 0
    parent = None
    notes = zip(words, phonemes, types, lengths, pitches, strict=True)
    for index, (word, token, kind, length, pitch) in enumerate(notes):
        where = f"{name} score index {index}"
        require(kind in (1, 2, 3), f"{where}: invalid type {kind}")
        if kind == 1:
            require(token == "<SP>" and ids[cursor:cursor+1] == [0] and labels[cursor:cursor+1] == ["SP"],
                    f"{where}: inconsistent rest")
            phones.append("SP")
            owners.append(0)
            cursor += 1
            parent = None
        else:
            require(re.fullmatch(r"zh_[a-z:]+[1-5]", token), f"{where}: invalid Mandarin token")
            sung += 1
            first = cursor
            while cursor < len(ids) and ids[cursor] == sung:
                cursor += 1
            cv = labels[first:cursor]
            require(len(cv) in (1, 2) and "SP" not in cv, f"{where}: missing or invalid group {sung}")
            event = dict(index=index, token=token, beat_ms=time_ms, duration_ms=length, pitch=pitch)
            if kind == 2:
                # Equal syllables with separate attacks must remain separate.
                parent = dict(**event, word=word, phones=cv, continuations=[])
                groups.append(parent)
                phones.extend(cv)
                owners.extend([len(groups)] * len(cv))
            else:
                require(parent is not None and parent["word"] == word and parent["phones"] == cv
                        and parent["token"][:-1] == token[:-1], f"{where}: invalid continuation")
                if token != parent["token"]:
                    # The frozen first phrase spells the same sustained 为 wei4 then wei2.
                    # Keep both Score tokens. This is an offline phone match only.
                    variants.append(dict(index=index, parent=parent["token"], token=token))
                parent["continuations"].append(event)
        time_ms += length
    require(cursor == len(labels) and sung == phrase["note_count"], f"{name}: unmatched notes or phones")
    require(len(groups) == phrase["group_count"] and [g["word"] for g in groups] == phrase["words"]
            and [g["beat_ms"] for g in groups] == [round(x * 1000) for x in phrase["beats_s"]],
            f"{name}: attack count, words or beats disagree with project")
    return dict(groups=groups, phones=phones, owners=owners, variants=variants)


def check_spans(diag, layout, rate, samples, name):
    audio = diag["audio"]
    require(audio["samples"] == samples and audio["input_sample_rate"] == rate
            and audio["analysis_sample_rate"] == 48000 and audio["hop_size"] == 480,
            f"{name}: alignment audio or frame grid")
    expected = [(i, p, g) for i, (p, g) in enumerate(zip(layout["phones"], layout["owners"], strict=True)) if g]
    tokens = diag["tokens"]
    require([(p["index"], p["label"], p["group"]) for p in tokens] == expected
            and len(diag["groups"]) == len(layout["groups"]), f"{name}: missing or reordered TIFA phones")
    last = 0
    for p in tokens:
        require(not p["zero_width"] and last <= p["onset"] < p["offset"] <= samples / rate + .010001
                and p["source_group"] == p["group"], f"{name}: invalid TIFA span at token {p['index']}")
        last = p["offset"]
    result = []
    for idx, (g, actual) in enumerate(zip(layout["groups"], diag["groups"], strict=True), 1):
        require(actual["group"] == actual["source_group"] == idx and actual["phones"] == " ".join(g["phones"])
                and not actual["zero_width"], f"{name}: mismatched group {idx}")
        spans = [p for p in tokens if p["group"] == idx]
        require(spans and [p["label"] for p in spans] == g["phones"], f"{name}: bad group {idx} spans")
        result.append((spans[0]["onset"], spans[-1]["onset"], g["beat_ms"], actual["phones"]))
    return result


def group_tsv(spans):
    return "".join(f"{c:.9f}\t{v:.9f}\t{beat/1000:.9f}\t{phones}\n" for c, v, beat, phones in spans)


def layout_for(phrase, frozen):
    name = f"phrase{phrase['id']}"
    folder = frozen / "groups"
    score = read_json(frozen.parents[1] / "in" / str(phrase["id"]) / "target.json")[0]
    labels = (folder / f"{name}.phones.txt").read_text(encoding="ascii").split()
    ids = list(map(int, (folder / f"{name}.groups.txt").read_text(encoding="ascii").split()))
    return score_groups(score, phrase, labels, ids)


def align(args, run, name, stage, wav):
    dest = run / "align" / stage / name
    dest.parent.mkdir(parents=True, exist_ok=True)
    base = run / "groups" / name
    subprocess.run([args.gas, "align", args.backend, wav, base.with_suffix(".phones.txt"), args.tifa,
                    dest.with_suffix(".tsv"), dest.with_suffix(".json"), base.with_suffix(".groups.txt")],
                   check=True, timeout=120)


def draft_groups(args, run, frozen, phrase, create):
    name = f"phrase{phrase['id']}"
    layout = layout_for(phrase, frozen)
    draft = frozen / "raw24" / (name + ".f32")
    raw = draft.read_bytes()
    data = np.frombuffer(raw, "<f4")
    require(len(data) and np.isfinite(data).all(), f"{name}: invalid draft")
    layout["draft_sha256"] = hashlib.sha256(raw).hexdigest()
    base = run / "groups" / name
    files = {base.with_suffix(".phones.txt"): " ".join(layout["phones"]) + "\n",
             base.with_suffix(".groups.txt"): " ".join(map(str, layout["owners"])) + "\n",
             base.with_suffix(".json"): json.dumps(layout, indent=2, ensure_ascii=False) + "\n"}
    wav = base.with_suffix(".wav")
    if create:
        base.parent.mkdir(parents=True, exist_ok=True)
        for path, content in files.items():
            path.write_text(content, encoding="utf-8")
        wavfile.write(wav, 24000, data)
        align(args, run, name, "draft", wav)
    for path, content in files.items():
        require(path.read_text(encoding="utf-8") == content, f"{path}: stale score or inputs")
    rate, check = wavfile.read(wav)
    require(rate == 24000 and check.dtype == np.float32 and check.shape == data.shape
            and check.tobytes() == raw, f"{name}: draft WAV mismatch")
    spans = check_spans(read_json(run / "align/draft" / f"{name}.json"), layout, 24000, len(data), name)
    tsv = base.with_suffix(".tsv")
    text = group_tsv(spans)
    if create:
        tsv.write_text(text, encoding="utf-8")
    require(tsv.read_text(encoding="utf-8") == text, f"{name}: stale warp anchors")
    return layout
