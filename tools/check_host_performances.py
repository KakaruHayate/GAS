# SPDX-License-Identifier: MPL-2.0
"""Check CVVCEX+ performance conflicts on intact dumps and isolated phone groups."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import tempfile
import wave

from check_host_cvvc import fixture, load, require


def sample(ms):
    return int(ms * 44100 / 1000)


def excerpt(req, first, last):
    """Rebase a contiguous range of whole notes. Preserve the phone ms, OTO and all edits."""
    q = copy.deepcopy(req)
    for key in ("notes", "phones"):
        q[key] = [x for x in q[key] if first <= x["noteIndex"] <= last]
    a, b = q["phones"][0], q["phones"][-1]
    offset = a["positionTick"]
    q.update(positionTick=req["positionTick"] + offset, endTick=req["positionTick"] + b["endTick"],
             durationTick=b["endTick"]-offset, positionMs=a["positionMs"], endMs=b["endMs"],
             durationMs=b["endMs"]-a["positionMs"], leadingTick=a["leadingTick"], leadingMs=a["leadingMs"])
    for x in q["notes"] + q["phones"]:
        for k in ("positionTick", "endTick", "rawPositionTick"):
            if k in x:
                x[k] -= offset
    # Keep the original absolute control grid surrounding the excerpt.
    indices = [i for i, t in enumerate(q["pitchTimesMs"])
               if q["positionMs"] - q["leadingMs"] <= t < q["endMs"]]
    for k in ("pitchTimesMs", "pitchesByTick", "dynamicsByTick"):
        if q[k]:
            q[k] = q[k][max(0, indices[0]-1):indices[-1]+2]
    return q


def audit(args, tmp):
    sources = {}

    def read(name, folder="hints"):
        p = fixture(args.dump / folder, name)
        sources[p] = p.read_bytes()
        return load(p)

    def reject(q, first, *messages):
        path = tmp / "excerpt.json"
        path.write_text(json.dumps(q, ensure_ascii=False), encoding="utf-8")
        proc = subprocess.run([args.gas, "host-prepare", "cpu", args.models, args.bank, path, tmp / "out"],
                              encoding="utf-8", capture_output=True, timeout=60)
        err = proc.stderr.strip()
        require(proc.returncode == 1 and err.startswith("gas: " + first) and
                all(m in err for m in messages) and not (tmp / "out/plan.json").exists(), (first, messages, err))
        return err

    current = read("022","project").get("recordingSequence", False)
    folder = "project" if current else "hints"
    a, b = read("022",folder), read("029",folder)
    for q, index, length, space, overlap, reason in (
        (a, 157, 20635, 6431, 4099, "Recorded breath conflicts with overridden rest 'o HLA4'"),
        (a, 175, 20163, 6012, 4212, "Recorded breath conflicts with overridden rest '{n RG4'"),
        (b, 241, 20917, 5513, 3039, "Host Score note 240: Ambiguous pronunciation override 'o HD5'"),
    ):
        if current:
            pid = "022" if q is a else "029"
            plan = load(args.dump/"project"/pid/"prepared/plan.json")
            event, = [e for e in plan["recordedEvents"] if e["noteIndex"] == index]
            require(event["endSample"]-event["startSample"] == space, event)
            altered = copy.deepcopy(q)
            next(p for p in altered["phones"] if p["noteIndex"] == index+1)["leadingMs"] = 0
            reject(altered, "Invalid recorded sequence", f"at note {index}")
        q = excerpt(q, index-1, index+1)
        prev, p, nxt = q["phones"]
        require(prev["isOverridden"] and nxt["isOverridden"] and not p["isOverridden"] and
                q["notes"][1]["recordingKind"] == "cvvcex-breath", p)
        with wave.open(str(args.bank / p["otoFile"])) as wav:
            require(wav.getframerate() == 44100 and wav.getnchannels() == 1, wav.getparams())
            offset = round(p["otoOffsetMs"] * 44.1)
            end = round(wav.getnframes() - p["otoCutoffMs"] * 44.1)
            require(p["otoCutoffMs"] > 0 and end-offset == length, "source OTO changed")
        left, right = sample(p["positionMs"]-p["leadingMs"]), sample(p["endMs"])
        lead = sample(nxt["positionMs"]-nxt["leadingMs"])
        require(sample(prev["positionMs"]) <= left < sample(prev["endMs"]) and
                right == sample(nxt["positionMs"]) and right-left < length and
                lead-left == space and right-lead == overlap, "unexpected breath layout")
        label = f"'{p['phoneme']}' at note {index} (tick {q['positionTick']+p['positionTick']})"
        if current:
            require(event["startSample"] == left and event["endSample"] == lead, label)
            reject(q, "Invalid recorded sequence", label, f"overlap {overlap} samples")
            reject(excerpt(q, index, index+1), "Invalid recorded sequence", label)
            print(index, "verified handoff and rejected missing predecessor")
            continue
        reject(q, reason, label, f"after overridden '{prev['phoneme']}'", f"Window [{left}, {right})",
               f"next preutterance '{nxt['phoneme']}'", f"starts at {lead}, overlap {overlap} samples")
        # Even if the next leading is removed the prior edit still blocks rendering.
        nxt.update(leadingMs=0, leadingTick=0, preutterMs=0)
        reject(q, reason, label, "overlap 0 samples")
        # Isolate the unsupported interior placement from the preceding edit.
        reject(excerpt(q, index, index+1), "Recorded breath must be standalone", label)
        print(index, p["phoneme"], "source", length, "window", right-left, "available", space,
              "overlap", overlap, "PASS")

    for folder, index in (() if current else (("project", 120), ("hints", 122))):
        err = reject(read("022", folder), f"Host Score note {index}: Ambiguous pronunciation override",
                     "brongA4", "brirA4", "overlap 4099 samples", "overlap 4212 samples")
        require(err.count("Unsupported internal recorded breath") == 2, err)
    if current:
        b = read("029")
    else:
        reject(read("007"), "Unsupported CVVCEX+ long ending 'ou RLC4' at note 30", "following 'fengF4'",
               "RL leading [4270838, 4287240)", "overlap 16402 samples")
    reject(b, "Unsupported CVVCEX+ glide 'UoG4' at note 230", "bruoA4", "long ending 'e RLF4' at note 271")
    print("glide, internal breath and RL details PASS")

    for name, index in (("022", 113), ("022", 167), ("023", 183), ("025", 209),
                        ("028", 223), ("029", 230), ("030", 273), ("033", 298)):
        q = excerpt(read(name, "project" if current else "hints"), index, index)
        q.pop("recordingSequence", None)
        p, = q["phones"]
        expected = f"Unsupported CVVCEX+ glide '{p['phoneme']}' at note {index}"
        reject(q, expected)
        # A fabricated syllable token must not turn a confirmed glide into an attack.
        q["notes"][0].update(scoreToken="zh_an1", scoreTokenError="")
        reject(q, expected)
        # A different subbank with the same spelling does not prove a glide.
        p["otoFile"] = "Regular/" + Path(p["otoFile"]).name
        q["notes"][0].update(scoreToken="", scoreTokenSource="", scoreTokenError="control ambiguity")
        reject(q, f"Host Score note {index}: control ambiguity")
        print(index, p["phoneme"], "glide and negative control PASS")
    require(all(path.read_bytes() == data for path, data in sources.items()), "source dump changed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "dump"):
        parser.add_argument(key, type=Path)
    with tempfile.TemporaryDirectory() as root:
        audit(parser.parse_args(), Path(root))
