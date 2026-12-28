# SPDX-License-Identifier: MPL-2.0
"""Audit Lianyu RL selection, pitch and timing without writing to the bank or host dumps."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import tempfile
import wave

import numpy as np

from check_host_cvvc import fixture, load, require
from check_host_performances import sample


def measure(bank, phone):
    path = (bank / phone["otoFile"]).resolve()
    require(path.is_relative_to(bank.resolve()), "recording outside bank")
    match = (path.name + "=" + phone["otoAlias"] + ",").encode("ascii")
    row, = (r for r in path.with_name("oto.ini").read_bytes().splitlines() if r.startswith(match))
    offset, _, cutoff, pre, _ = map(float, row[len(match):].split(b","))
    require((offset, cutoff, pre) == tuple(phone[k] for k in ("otoOffsetMs", "otoCutoffMs", "otoPreutterMs"))
            and cutoff < 0, "selected OTO changed")
    a, b, marker = [int(v * 44.1 + .5) for v in (offset, offset - cutoff, pre)]
    with wave.open(str(path)) as src:
        require(src.getparams()[:3] == (1, 2, 44100), "expected mono PCM16 at 44.1 kHz")
        src.setpos(a)
        x = np.frombuffer(src.readframes(b-a), "<i2").astype(float) / 32768
    require(len(x) == b-a and 0 < marker < len(x), "bad raw marker")
    lag = np.arange(66, 442)

    def stats(starts):
        periodic = noisy = 0
        for i in starts:
            y = x[i:i+882]
            y = y - y.mean()
            e = np.r_[0., np.cumsum(y*y)]
            norm = np.sqrt(e[882-lag] * (e[-1] - e[lag]))
            rho = np.max(np.correlate(y, y, "full")[881+lag] / np.maximum(norm, 1.e-15))
            periodic += int(e[-1]/882 > 6.31e-6 and rho > .88)
            noisy += int(e[-1]/882 > 4.e-8 and rho < .60)
        return [len(starts), periodic, noisy]

    return dict(samples=len(x), marker=marker, before=stats(range(marker-882, -1, -441)),
                after=stats(range(marker, len(x)-881, 441)))


def check(args, tmp):
    path = tmp / "probe.json"

    def reject(q, expected):
        path.write_text(json.dumps(q), encoding="utf-8")
        r = subprocess.run([args.gas, "host-score", path], capture_output=True, encoding="utf-8", timeout=20)
        require(r.returncode == 1 and r.stderr.startswith("gas: " + expected), r.stderr or r.stdout)
        require(r.stderr.count("Unsupported CVVCEX+ long ending") == int(expected.endswith("long ending")), r.stderr)

    for group, alias, gap, overlap, remaining in (
        ("007", "ou RLC4", 5012, 16402, 12510), ("029", "e RLF4", 9, 17871, 7563)
    ):
        q = load(fixture(args.dump / "hints", group))
        original = load(fixture(args.dump / "project", group))
        prev, p = q["phones"][-2:]
        require(q["phones"] == original["phones"] and prev["isNucleus"] and prev["isOverridden"] and
                p["isOverridden"] and p["otoAlias"] == alias and p["positionMs"] == prev["endMs"], alias)
        left, mark, end = map(sample, [p["positionMs"] - p["leadingMs"], p["positionMs"], p["endMs"]])
        require((left-sample(prev["positionMs"]), mark-left, end-mark) == (gap, overlap, remaining), alias)
        result = measure(args.bank, p)
        require(result["before"][1] > result["before"][0] // 2 and result["after"][1] == 0, result)
        print(alias, result, "gap/overlap/post", gap, overlap, remaining)
    for group in ("003", "024"):
        p = load(fixture(args.dump / "project", group))["phones"][-1]
        result = measure(args.bank, p)
        require(result["after"][2] >= 2, result)
        print(p["otoAlias"], result)

    base = load(fixture(args.dump / "hints", "007"))
    if base.pop("recordingSequence", False):
        for pid in ("007","029"):
            d = args.dump/"project"/pid/"prepared"
            q = load(fixture(args.dump/"project",pid))
            p = q["phones"][-1]
            events = load(d/"plan.json")["recordedEvents"]
            last = events[-1]
            cut = load(d/f"recording-{len(events)-1}.json")
            require(last["kind"] == "cvvcex-rl" and last["noteIndex"] == p["noteIndex"]
                    and last["startSample"] == sample(p["positionMs"])
                    and cut["skip"] == round(p["otoPreutterMs"]*44.1), "unverified RL cut")
        base["notes"][-1].update(recordingKind="", scoreTokenSource="rest-lyric", scoreToken="<SP>")
        print("Both selected RL markers verified. Testing unmarked cases.")
    expected = "Unsupported CVVCEX+ long ending"
    reject(base, expected)
    for token, lyric in (("<SP>", "R"), ("", "RL"), ("zh_ou3", "RL[ou3]")):
        q = copy.deepcopy(base)
        p = q["phones"][-1]
        p.update(isOverridden=False, rawPhoneme=p["phoneme"], isNucleus=lyric != "R")
        q["notes"][-1].update(lyric=lyric, scoreToken=token)
        reject(q, expected)
    for changes in (dict(otoFile="C4 Breath/_cou_cou_cou.wav"), dict(otoFile="C4 Regular/_cou_cou_cou_H.wav"),
                    dict(otoFile="F4 Regular/_cou_cou_cou.wav"), dict(otoPhonetic="ou R"),
                    dict(otoAlias="ou RLF4"), dict(otoSuffix="F4")):
        q = copy.deepcopy(base)
        q["phones"][-1].update(changes)
        reject(q, "Unsupported overridden rest")
    q = copy.deepcopy(base)
    q["notes"][-1]["scoreLanguage"] = "JA"
    reject(q, "Unsupported overridden rest")
    print("RL selection, rest, direct lyric, false token and negative controls PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "bank", "dump"):
        parser.add_argument(key, type=Path)
    with tempfile.TemporaryDirectory() as tmp:
        check(parser.parse_args(), Path(tmp))
