# SPDX-License-Identifier: MPL-2.0
"""Exercise unmodified GasPhraseRequestTest dumps with the native Score frontend."""
import argparse
import json
import math
from pathlib import Path
import struct
import subprocess
import tempfile


def require(condition, message):
    if not condition:
        raise ValueError(message)


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def run(*args, error=None):
    result = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", timeout=60)
    if error is None:
        require(result.returncode == 0, (args, result.stderr))
        return json.loads(result.stdout)
    require(result.returncode == 1 and error in result.stderr, (args, error, result.stderr))


def fixture(root, case):
    matches = list((root / case).glob("phrase-*.json"))
    require(len(matches) == 1, f"{case}: expected one dump, use a fresh dump directory")
    return matches[0]


def check(gas, models, root, case, expected, points):
    path = fixture(root, case)
    content = path.read_bytes()
    request = load(path)
    plan_path = path.parent / "plan.json"
    encoded = path.parent / "encoded"
    preflight = run(gas, "host-request", path)
    summary = run(gas, "host-score", path, plan_path)
    tokens = run(gas, "host-score-encode", path, models, encoded)
    require(path.read_bytes() == content, f"{case}: request mutated")
    plan = load(plan_path)
    for obj in (preflight, summary, plan):
        require(obj["phraseHash"] == request["phraseHash"], case)
    for key in ("positionTick", "endTick", "leadingTick", "positionMs", "leadingMs", "pitchTimesMs"):
        require(plan[key] == request[key], (case, key))
    for key in ("pitchesByTick", "dynamicsByTick"):
        require(len(plan[key]) == points and all(
            math.isclose(a, b, rel_tol=1e-7, abs_tol=1e-7)
            for a, b in zip(plan[key], request[key], strict=True)), (case, key))
    require(plan["leadingTick"] == 71 and math.isclose(plan["leadingMs"], 74.065), case)
    require(len(plan["pitchTimesMs"]) == points and
            math.isclose(plan["pitchTimesMs"][0], (1920 - 71) * 500 / 480), case)
    vocab = load(models / "phone_set.json")
    arrays = {"phoneme": [vocab.index("<PAD>")], "note_pitch": [0], "note_type": [1], "mel2note": []}
    fields = "noteIndex phoneme type pitch phoneCount positionTick beatTick startFrame endFrame".split()
    for s, row in zip(plan["segments"], expected, strict=True):
        actual = tuple(s[k] for k in fields)
        require(actual == row, (case, actual, row))
        require(math.isclose(s["beatMs"], 2000 + s["beatTick"] * 500 / 480), case)
        i = len(arrays["phoneme"])
        frames = s["endFrame"] - s["startFrame"]
        arrays["phoneme"].extend(vocab.index(t) for t in ("<BOW>", s["phoneme"], "<EOW>"))
        arrays["note_pitch"].extend([s["pitch"]] * 3)
        arrays["note_type"].extend([s["type"]] * 3)
        arrays["mel2note"].extend([i] + [i + 1] * (frames - 2) + [i + 2])
    for key, values in arrays.items():
        require((encoded / f"{key}.i64").read_bytes() == struct.pack(f"<{len(values)}q", *values), (case, key))
    require(tokens["tokens"] == len(arrays["phoneme"]) and
            tokens["frames"] == plan["targetFrames"] == len(arrays["mel2note"]), case)
    print(case, request["phraseHash"], tokens["tokens"], "tokens", tokens["frames"], "frames PASS")


def check_short_slur(gas, models, root):
    """Synthetic boundaries derived from a copy of the ordinary CVVC slur."""
    request = load(fixture(root, "slur-rest"))
    head, slur = request["notes"][:2]
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        path = folder / "short.json"
        for tick, allowed in ((878, True), (889, False), (900, False)):
            ms = request["positionMs"] + tick * 500 / 480
            head.update(endTick=tick, durationTick=tick, endMs=ms, durationMs=ms-head["positionMs"])
            slur.update(positionTick=tick, durationTick=slur["endTick"]-tick,
                        positionMs=ms, durationMs=slur["endMs"]-ms)
            path.write_text(json.dumps(request), encoding="utf-8")
            run(gas, "host-score", path, folder / "plan.json")
            plan = load(folder / "plan.json")
            a, b, c, rest = plan["segments"]
            require(plan["targetFrames"] == rest["endFrame"] == 100 and
                    plan["pitchTimesMs"] == request["pitchTimesMs"], tick)
            require(a["endMs"] == b["positionMs"] == b["beatMs"] == ms and
                    b["positionTick"] == b["beatTick"] == tick and
                    b["endFrame"] == c["startFrame"] == 47 and c["beatTick"] == 960, tick)
            encode = (gas, "host-score-encode", path, models, folder / "encoded")
            if allowed:
                require(a["endFrame"] == b["startFrame"] == 45 and b["startFrameAdjustment"] == -1
                        and b["type"] == 3 and b["pitch"] == 67, b)
                run(*encode)
                mapping = struct.unpack("<100q", (folder / "encoded" / "mel2note.i64").read_bytes())
                require(mapping[44:48] == (3, 4, 6, 7), mapping[44:48])
            else:
                require(b["startFrameAdjustment"] == 0, b)
                run(*encode, error="at least two mel frames: zh_ni3 at note 2")
            print("short slur", tick, "adjusted" if allowed else "rejected", "PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("gas", type=Path)
    parser.add_argument("models", type=Path)
    parser.add_argument("root", type=Path)
    a = parser.parse_args()
    first = (1, "zh_ni3", 2, 65, 1, 0, 0, 0, 22)
    check(a.gas, a.models, a.root, "ni-hao", [first, (2, "zh_hao3", 2, 60, 3, 424, 480, 22, 50)], 207)
    check(a.gas, a.models, a.root, "override", [first, (2, "zh_mei3", 2, 60, 3, 424, 504, 22, 50)], 207)
    check(a.gas, a.models, a.root, "slur-rest", [
        (1, "zh_ni3", 2, 65, 1, 0, 0, 0, 25),
        (2, "zh_ni3", 3, 67, 0, 480, 480, 25, 47),
        (3, "zh_hao3", 2, 60, 2, 904, 960, 47, 75),
        (4, "<SP>", 1, 0, 1, 1440, 1440, 75, 100),
    ], 399)
    family = load(fixture(a.root, "ambiguous"))["notes"][1]["scoreToken"] == "zh_mei~"
    if family:
        check(a.gas, a.models, a.root, "ambiguous", [first, (2, "zh_mei~", 2, 60, 3, 424, 480, 22, 50)], 207)
    for case, message in (
        ("legacy", "not in model vocabulary: A"),
        ("ambiguous", "note 2: Ambiguous pronunciation override 'meiC#4'"),
        ("conflict-dir", "haoC#4, direct) at phone 2, note 2"),
        ("conflict-eng", "haoC#4, worldline) at phone 2, note 2"),
    ):
        if case == "ambiguous" and family:
            continue
        run(a.gas, "host-score-encode", fixture(a.root, case), a.models, error=message)
        print(case, "rejected as expected PASS")
    check_short_slur(a.gas, a.models, a.root)


if __name__ == "__main__":
    main()
