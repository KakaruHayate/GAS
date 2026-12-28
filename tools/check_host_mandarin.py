# SPDX-License-Identifier: MPL-2.0
"""Independently check the experimental Score bundle and frozen CVVC project exports."""
import argparse
from collections import Counter
import csv
import json
from pathlib import Path
import re
import tempfile

import numpy as np
import onnx
from onnx import numpy_helper
import onnxruntime as ort
from g2pM import G2pM

from check_host_cvvc import fixture, load, require, run


def weights(directory):
    m = onnx.load(directory / "condition.onnx")
    text, = [x for x in m.graph.initializer if x.name == "note_text.weight"]
    return numpy_helper.to_array(text), m


def bundle(stock, models):
    old, original = weights(stock)
    new, extended = weights(models)
    vocab, expanded = (load(d / "phone_set.json") for d in (stock, models))
    require(expanded[:2820] == vocab and len(expanded) == len(set(expanded)) == 3222, "phone set")
    require(np.array_equal(old[:2820], new[:2820]) and new.shape == (3222, 512), "original embeddings")
    properties = {p.key: p.value for p in extended.metadata_props}
    require(properties["gas.mandarin.v1"].encode() == (models / "phone_set.json").read_bytes(), "pairing")
    for i, name in enumerate(expanded[2820:], 2820):
        require(re.fullmatch(r"zh_[a-z:]+~", name), name)
        variants = [vocab.index(name[:-1] + t) for t in "12345" if name[:-1] + t in vocab]
        require(variants and np.array_equal(new[i], np.average(old[variants].astype(float), axis=0).astype("f")),
                ("tone family", name))
    # Revert only the added metadata and embedding and check the entire graph.
    del extended.metadata_props[-1]
    idx, = [i for i, x in enumerate(extended.graph.initializer) if x.name == "note_text.weight"]
    extended.graph.initializer[idx].CopyFrom(original.graph.initializer[idx])
    require(extended == original, "unexpected change outside text embeddings")
    return expanded


def contexts(notes, g, session):
    chars, indexes = [], []
    for i, n in enumerate(notes):
        lyric = n["lyric"].split("[", 1)[0].strip()
        if n["extends"] >= 0 and i and notes[i-1]["noteIndex"] == n["extends"]:
            lyric = notes[i-1]["lyric"].split("[", 1)[0].strip()
        lyric = re.sub(r"[?.!,]", "", lyric)
        if re.fullmatch(r"[\u4e00-\u9fff]", lyric):
            chars.append(lyric)
            indexes.append(i)
    if not chars:
        return {}, 0
    expected = g("".join(chars), tone=True, char_split=False)
    ids = [g.char2idx[c] for c in ["시", *chars, "끝"]]
    predicted = session.run(None, {"text": np.asarray(ids, dtype=np.int64)[:, None]})[0]
    actual = [g.cedict[k][0] if len(g.cedict[k]) == 1 else g.idx2class[predicted[i + 1]]
              for i, k in enumerate(chars)]
    require(actual == expected, ("G2pM mismatch", actual, expected))
    return dict(zip(indexes, expected, strict=True)), len(expected)


def spelling(phone):
    return re.sub(r"(_L)?[A-G]#?\d$", "", phone["phoneme"].split()[-1]).replace("v", "u:")


def check_project(args, vocab):
    g = G2pM()
    session = ort.InferenceSession(str(args.models / "gas-mandarin.onnx"), providers=["CPUExecutionProvider"])
    fields = {"scoreTokenSource", "scoreTokenError", "scoreToken", "mandarinReading", "recordingKind"}
    stats, rows = Counter(), []
    for item in load(args.project / "audit.json"):
        pid = item["id"]
        old, req = (load(fixture(d, pid)) for d in (args.previous, args.project))
        require(req["phraseHash"] != old["phraseHash"] and item["hash"] == req["phraseHash"], pid)
        require(all(req[k] == old[k] for k in old if k not in ("phraseHash", "notes")), ("host changed", pid))
        expected, count = contexts(req["notes"], g, session)
        stats["contextCharacters"] += count
        for i, (a, n) in enumerate(zip(old["notes"], req["notes"], strict=True)):
            key = n["noteIndex"]
            require(all(a[k] == n[k] for k in a if k not in fields), ("changed note", key))
            phones = [p for p in req["phones"] if p["noteIndex"] == key]
            nuc = next((p for p in phones if p["isNucleus"]), None)
            tok, method = n["scoreToken"], n["scoreTokenSource"]
            if method == "cvvcex-glide":
                require(not tok and len(phones) == 1 and nuc and "Voice" in nuc["otoFile"] and
                        (re.sub(r"[A-G]#?\d$", "", nuc["phoneme"]) == n["lyric"] or
                         (n["lyric"]=="ou" and nuc["otoPhonetic"]=="uO" and nuc["isOverridden"])), key)
                stats["glideCandidates"] += 1
            if method == "cvvcex-vc":
                require(not tok and nuc and nuc["otoPhonetic"] in ("ang y", "en0 bw", "u hw", "ong z"), key)
                stats["separateVC"] += 1
            if i in expected and n["extends"] == -1 and nuc:
                require(n.get("mandarinReading") == expected[i], ("host G2pM", key))
                stats["hostReadings"] += 1
            if method == "cvvcex-vowel-proxy":
                require(nuc and nuc["isOverridden"] and tok in vocab and
                        {"ir v":"zh_yu~","h7_L":"zh_he~","z7":"zh_ze~"}[nuc["otoPhonetic"]] == tok, key)
                stats["proxy"] += 1
            elif tok.startswith("zh_"):
                require(nuc and tok in vocab and tok[3:-1] == spelling(nuc), ("wrong nucleus", key, tok))
                require(not n["scoreTokenError"], ("unexpected error", key))
                if method.endswith("+g2pm"):
                    require(expected[i] == tok[3:], key)
                elif method.endswith("+g2pm-lexicon"):
                    require(expected[i] != tok[3:] and
                            [r for r in g.cedict[n["lyric"]] if r[:-1] == spelling(nuc)] == [tok[3:]], key)
                elif method.endswith("+tone-mean"):
                    require(tok.endswith("~") and (i not in expected or expected[i][:-1] != spelling(nuc)), key)
                else:
                    raise ValueError(("unexpected token source", key, method))
                stats[method] += 1
            rows.append((pid, key, n["lyric"], expected.get(i, ""), " | ".join(p["rawPhoneme"] for p in phones),
                         " | ".join(p["phoneme"] for p in phones), nuc["otoFile"] if nuc else "",
                         tok, method, n["scoreTokenError"], "failed" not in item))
        if "failed" in item:
            continue
        d = args.project / pid / "prepared"
        plan = load(d / "plan.json")
        refs = [s for s in plan["segments"] if s["type"] == 2 or s["scoreTokenSource"] in ("cvvcex-glide","cvvcex-rl")]
        stats["prepared"] += 1
        stats["glideClips"] += item.get("glides", 0)
        if not refs:
            continue
        idx = np.fromfile(d / "phoneme.i64", dtype="<i8")
        types = np.fromfile(d / "note_type.i64", dtype="<i8")
        for j, s in enumerate(refs):
            rl = s["scoreTokenSource"] == "cvvcex-rl"
            require(vocab[idx[2 + j * 3]] == (refs[j-1]["phoneme"] if rl else s["phoneme"]) and
                    types[2 + j * 3] == (3 if rl else s["type"]),
                    ("prompt token", pid, j))
        offset = 1 + 3 * len(refs)
        for j, s in enumerate(plan["segments"]):
            require(vocab[idx[offset + 2 + j * 3]] == s["phoneme"] and
                    types[offset + 2 + j * 3] == s["type"], ("target token", pid, j))
    require(len({r[0] for r in rows}) == 35, "missing exports")
    with args.table.open("x", newline="", encoding="utf-8-sig") as f:
        out = csv.writer(f, delimiter="\t")
        out.writerow("phrase note lyric context raw actual file score source error prepared".split())
        out.writerows(rows)
    print(json.dumps(dict(stats), sort_keys=True))


def negatives(args):
    with tempfile.TemporaryDirectory() as tmp:
        target = Path(tmp) / "request.json"
        for change in ("file", "tick", "token", "tail", "missing"):
            req = load(fixture(args.project, "023"))
            note = next(n for n in req["notes"] if n["noteIndex"] == 183)
            phone = req["phones"][1]
            if change == "file":
                phone["otoFile"] = "C4_Voice_new/wrong.wav"
            elif change == "tick":
                phone["rawPositionTick"] += 1
            elif change == "token":
                note["scoreToken"] = "zh_wu3"
            elif change == "tail":
                req["phones"][2]["phoneme"] = req["phones"][2]["otoAlias"] = "a dyF4"
            else:
                phone["isNucleus"] = False
            target.write_text(json.dumps(req), encoding="utf-8")
            run(args.gas, "host-score-encode", target, args.models, error="Unsupported CVVCEX+ glide")
        req = load(fixture(args.project, "014"))
        req["notes"][0]["scoreTokenSource"] = "lyric-pinyin-tone3"
        target.write_text(json.dumps(req), encoding="utf-8")
        run(args.gas, "host-score-encode", target, args.models, error="Unverified Mandarin tone family")
        run(args.gas, "host-score-encode", fixture(args.project, "014"), args.stock, error="not in model vocabulary")
    print("5 invalid glides, invalid family source, stock vocabulary rejection PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("gas", "stock", "models", "previous", "project", "table"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    check_project(args, bundle(args.stock, args.models))
    negatives(args)
