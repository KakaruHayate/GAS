# SPDX-License-Identifier: MPL-2.0
"""Audit the experimental Mandarin project's edited VC and recording boundaries."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from check_host_cvvc import fixture, load, require
from check_host_edits import check_warped_mel
from check_host_render import check


def verify_project(project):
    audit = load(project / "audit.json")
    require([r["id"] for r in audit] == [f"{j:03}" for j in range(1, 36)], "missing exports")
    counts = {}
    split, extra, windows = [], [], []
    for row in audit:
        pid = row["id"]
        req = load(fixture(project, pid))
        require(req["phraseHash"] == row["hash"], pid)
        if "failed" in row:
            print(pid, row["error"].splitlines()[0])
            continue
        folder = project / pid
        plan = load(folder/"prepared/plan.json")
        notes = {n["noteIndex"]: n for n in req["notes"]}
        phones = req["phones"]
        segments = plan["segments"]
        cumulative = 0
        mapping = np.fromfile(folder/"encoded/mel2note.i64", "<i8")
        pitch = np.fromfile(folder/"encoded/note_pitch.i64", "<i8")
        require(len(mapping) == plan["targetFrames"], pid)
        for j, s in enumerate(segments):
            n = notes[s["noteIndex"]]
            a, b = s["startFrame"], s["endFrame"]
            require(b-a >= 2 and (not j or segments[j-1]["endFrame"] == a), (pid, j))
            if s["type"] != 1:
                require(np.all(pitch[mapping[a:b]] == round(n["adjustedTone"])), ("lost pitch", pid, j))
            if "consonantNoteIndex" in s:
                owner = notes[s["consonantNoteIndex"]]
                vc, = [p for p in phones if p["noteIndex"] == owner["noteIndex"]]
                cv, = [p for p in phones if p["noteIndex"] == s["noteIndex"] and p["isNucleus"]]
                require(owner["scoreTokenSource"] == "cvvcex-vc" and not owner["scoreToken"] and
                        s["consonantMs"] == vc["positionMs"] and s["beatMs"] == cv["positionMs"] and
                        vc["endTick"] == cv["positionTick"] and s["type"] == 2 and
                        not any(t["noteIndex"] == owner["noteIndex"] for t in segments), ("extra VC", pid, j))
                split.append(owner["noteIndex"])
            added = s.get("extraDraftFrames", 0)
            if added:
                if s["scoreTokenSource"] == "cvvcex-glide":
                    slide, = [p for p in phones if p["noteIndex"] == s["noteIndex"]]
                    head, nxt = segments[j-1], segments[j+1]
                    require(slide["otoPhonetic"] == "Aa" and slide["durationMs"] < slide["otoPreutterMs"]
                            <= n["durationMs"] and b-a == round(slide["otoPreutterMs"]/20)
                            and head["pitch"] == s["pitch"] == nxt["pitch"]
                            and head["phoneme"] == s["phoneme"] == nxt["phoneme"] == "zh_a~"
                            and head["endMs"] == s["positionMs"] and s["endMs"] == nxt["beatMs"]
                            and nxt["beatMs"] < n["endMs"], "invalid glide expansion")
                elif s["type"] == 3:
                    head, nxt = segments[j-1], segments[j+1]
                    require(b-a == 2 and 1 <= added <= 2 and n["extends"] == head["noteIndex"] and
                            s["positionMs"] == n["positionMs"] and 0 < s["durationMs"] < 40 and
                            n["durationMs"] >= 40 and head["consonantMs"] < head["beatMs"] and
                            s["endMs"] == nxt["consonantMs"] and abs(nxt["beatMs"]-n["endMs"]) < 1e-6,
                            ("invalid draft-only extension", pid, j))
                else:
                    require(not j and s["type"] == 2 and added == round(req["leadingMs"]/20) and
                            s["endMs"] == segments[1]["consonantMs"], ("initial CV", pid))
                    p = phones[0]
                    if p["otoPhonetic"].startswith("- q"):
                        require(p["isOverridden"] and p["phoneme"] == "- qiangC4" and
                                p["rawPhoneme"] == "- jiangC4" and p["otoAlias"] == p["phoneme"] and
                                p["leadingMs"] == p["preutterMs"] == req["leadingMs"] and
                                0 <= p["durationMs"]-p["leadingMs"] < 20 and
                                p["durationMs"] < p["otoPreutterMs"] <= n["durationMs"] and
                                p["rawPositionTick"] == n["positionTick"] and
                                abs(segments[1]["beatMs"]-n["endMs"]) < 1e-6, "initial affricate")
                    else:
                        require(p["rawPhoneme"] == "- " + p["phoneme"], ("medial CV", pid))
                extra.append((s["noteIndex"], added))
            cumulative += added
        require(plan["targetFrames"] == int(req["durationMs"]/20+.5)+cumulative and
                plan["pitchTimesMs"] == req["pitchTimesMs"] and plan["endMs"] == req["endMs"], pid)
        for event in plan.get("recordedEvents", []):
            k = event["phoneIndex"]
            p = phones[k]
            end = req["endMs"] if k+1 == len(phones) else phones[k+1]["positionMs"]-phones[k+1]["leadingMs"]
            start = p["positionMs"] - (0 if "kind" in event else p["leadingMs"])
            require(event["startSample"] == int(start*44100/1000) and
                    event["endSample"] == int(end*44100/1000), ("window", pid, k))
            windows.append((event["noteIndex"], event["endSample"]-event["startSample"]))
            counts[pid] = counts.get(pid, 0)+1
    print("selected VC owners", split, "draft additions", extra, "recorded ranges", windows)
    return counts


def negatives(gas, models, project, root):
    def bad(pid, key, field, value, message, code=None):
        q = copy.deepcopy(load(fixture(project, pid)))
        p, = [p for p in q["phones"] if p["noteIndex"] == key and
              (p["isNucleus"] or field in ("otoFile", "rawPositionTick", "otoAlias", "leadingMs"))]
        p[field] = value
        path = root/"invalid.json"
        path.write_text(json.dumps(q, ensure_ascii=False), encoding="utf-8")
        proc = subprocess.run([gas, "host-score-encode", path, models], capture_output=True,
                              encoding="utf-8", errors="replace", timeout=60)
        require(proc.returncode == 1 and message in proc.stderr, (key, field, proc.stderr[:220]))
        if code:
            # Only host-render emits the structured error. Verify the
            # selected note and tick before the model or bank can be opened.
            child = subprocess.run([gas, "host-render", "auto", models, root, root/"tifa", root/"pc",
                                    path, root/"invalid"], capture_output=True, encoding="utf-8", timeout=60)
            require(child.returncode == 1 and message in child.stderr and
                    not (root/"invalid/render.f32").exists(), (key, child.stderr[:180]))
            expected = dict(schemaVersion=1, kind="gas.host.error", phraseHash=q["phraseHash"],
                            trackNo=q["trackNo"], code=code, noteIndex=key,
                            absoluteTick=q["positionTick"]+p["positionTick"])
            require(json.loads(child.stdout) == expected, (key, child.stdout[:180]))

    for pid, key in (("034",340), ("030",278), ("022",124), ("022",168)):
        bad(pid, key, "rawPositionTick", -5, "Invalid separate VC", "timing")
        bad(pid, key, "otoFile", "other/wrong.wav", "Invalid separate VC")
    for pid, key in (("007",30), ("008",37), ("021",110), ("022",174), ("033",329), ("029",271)):
        bad(pid, key, "otoFile", "other/wrong.wav", "Invalid recorded sequence",
            "long-ending" if key in (30,271) else "rest")
    for pid, key in (("035",370), ("035",378), ("029",270)):
        bad(pid, key, "otoPhonetic", "unknown", "Unverified vowel proxy")
        for field, value in (("lyric","未知"), ("scoreTokenSource","phoneme-override+tone-mean")):
            q = load(fixture(project, pid))
            next(n for n in q["notes"] if n["noteIndex"] == key)[field] = value
            path = root / "proxy.json"
            path.write_text(json.dumps(q, ensure_ascii=False), encoding="utf-8")
            result = subprocess.run([gas,"host-score-encode",path,models], capture_output=True, timeout=60)
            require(result.returncode == 1 and b"Unverified vowel proxy" in result.stderr, (key, field))
    bad("030",277,"otoOffsetMs",0,"Unsupported CVVCEX+ glide")
    bad("008",38,"leadingMs",1000,"Invalid recorded sequence")
    bad("029",231,"isNucleus",False,"Unsupported CVVCEX+ glide")
    print("26 altered selections, proxy roles and timings rejected")


def initial_controls(gas, project, root):
    """Only an attested short aspirated replacement gets the draft preutterance."""
    original = load(fixture(project, "008"))
    for key, change in (("unchanged", {}), ("not-edited", {"isOverridden": False}),
                        ("same-onset", {"rawPhoneme": "- qiangC4"}),
                        ("different-final", {"rawPhoneme": "- jiongC4"}),
                        ("no-cut", {"otoPreutterMs": original["phones"][0]["durationMs"]}),
                        ("other-take", {"otoAlias": "- jiangC4"}),
                        ("no-source-tick", {"rawPositionTick": 2})):
        request = copy.deepcopy(original)
        request["phones"][0].update(change)
        path, dest = root/(key+".json"), root/(key+"-plan.json")
        path.write_text(json.dumps(request, ensure_ascii=False), encoding="utf-8")
        subprocess.run([gas, "host-score", path, dest], check=True, capture_output=True, timeout=30)
        plan = load(dest)
        head, nxt = plan["segments"][:2]
        extra = 0 if change else round(original["leadingMs"]/20)
        require(head.get("extraDraftFrames", 0) == extra and
                head["endFrame"] == nxt["startFrame"] == round(head["durationMs"]/20)+extra and
                head["beatMs"] == original["positionMs"] and
                nxt["consonantMs"] == original["phones"][1]["positionMs"] and
                nxt["beatMs"] == original["phones"][2]["positionMs"], key)
    print("initial affricate and six no-extension controls passed")


def compare(previous, renders):
    before, after = (load(d/"report.json") for d in (previous, renders))
    old = {p["id"] for p in before["phrases"]}
    current = {p["id"] for p in after["phrases"]}
    require(old <= current, ("missing baseline", old-current))
    differences = {}
    for f in ("render.f32", "align/f0.f32"):
        changed = [pid for pid in sorted(old) if (previous/pid/f).read_bytes() != (renders/pid/f).read_bytes()]
        print(f, len(old)-len(changed), "/", len(old), "unchanged", "different", changed)
        if changed:
            differences[f] = changed
    print("new strict", sorted(current-old), "max F0 error", max(p["maxF0ErrorHz"] for p in after["phrases"]))
    require(not differences, differences)


def recheck(project, bank, renders):
    """Replay accepted outputs from disk while keeping all failed IDs visible."""
    report = load(renders/"report.json")
    accepted = [r["id"] for r in report["phrases"]]
    failed = [r["id"] for r in report.get("failures", [])]
    ready = [r["id"] for r in load(project/"audit.json") if "failed" not in r]
    require(sorted(accepted+failed) == ready and len(set(accepted)) == len(accepted), "missing outcome")
    attacks = []
    for row in report["phrases"]:
        pid = row["id"]
        out = renders/pid
        path = fixture(project,pid)
        q = load(path)
        actual = check(path, out, bool(row["groups"]), bank)
        require(all(row[k] == v for k, v in actual.items()), ("stale render report", pid))
        require(not load(out/"host-render.json")["warpWarnings"], pid)
        if not row["groups"]:
            continue
        check_warped_mel(out)
        warp = load(out/"align/warp.json")
        plan = load(out/"prepared/plan.json")
        require(plan == load(project/pid/"prepared/plan.json"), ("changed plan", pid))
        heads = [s for s in plan["segments"] if s["type"] == 2]
        for event in row.get("recordedEvents", []):
            idx = event["phoneIndex"] + 1
            if event["kind"] != "cvvcex-breath" or idx >= len(q["phones"]):
                continue
            cv = q["phones"][idx]
            group, = [g for g,s in zip(warp["groups"],heads,strict=True) if s["noteIndex"] == cv["noteIndex"]]
            onset = q["positionMs"]-q["leadingMs"]+1000*group["outputConsonant"]
            require(group["consonantAnchor"] and "targetC" not in group and
                    abs(onset - (cv["positionMs"] - cv["preutterMs"])) < 1.e-6 and
                    int(onset*44100/1000) == event["endSample"], ("breath crosses attack", pid, idx))
            attacks.append(cv["noteIndex"])
    print("replayed", len(accepted), "failed (excluded)", failed, "post-breath attacks", attacks)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas","models","project"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--compare", nargs=2, type=Path, metavar=("PREVIOUS","CURRENT"))
    parser.add_argument("--bank", type=Path, help="recheck all accepted renders when comparing")
    args = parser.parse_args()
    verify_project(args.project)
    with tempfile.TemporaryDirectory() as tmp:
        negatives(args.gas, args.models, args.project, Path(tmp))
        initial_controls(args.gas, args.project, Path(tmp))
    if args.compare:
        if args.bank:
            recheck(args.project, args.bank, args.compare[1])
        compare(*args.compare)
