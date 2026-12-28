# SPDX-License-Identifier: MPL-2.0
"""Check CVVCEX+ releases without changing the source project or bank."""
import argparse
import copy
import json
import math
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import wave

from check_host_cvvc import fixture, load, require, run
from check_host_render import check_release, f32


def resize_end(q, extra_ticks):
    """Change only the final note in these constant-tempo preparation fixtures."""
    p = q["phones"][-1]
    delta = extra_ticks * 60000 / (480 * p["tempo"])
    for obj in (q, q["notes"][-1], p):
        for key in ("end", "duration"):
            obj[key + "Ms"] += delta
            obj[key + "Tick"] += extra_ticks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "dump"):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    paths = [fixture(args.dump / folder, name) for folder, name in
             (("project", "024"), ("project", "010"), ("project", "006"),
              ("hints", "007"), ("hints", "008"), ("hints", "021"))]
    original = [path.read_bytes() for path in paths]
    short, long, edited, rl, mixed, unrelated = map(load, paths)
    # Retain the old failure probes by removing the explicit sequence
    # role from a private copy. Intact sequences must prepare successfully.
    if rl.get("recordingSequence"):
        for req, key in ((rl,30), (mixed,37), (unrelated,110)):
            require(req.pop("recordingSequence"), "missing sequence")
            n, = [n for n in req["notes"] if n["noteIndex"] == key]
            require(n["recordingKind"] and n["lyric"] == "R", n)
            n.update(recordingKind="", scoreTokenSource="rest-lyric", scoreToken="<SP>")
    require(short["notes"][-1]["recordingKind"] == "cvvcex-h" and
            long["notes"][-1]["recordingKind"] == "cvvcex-hl", "need current requests")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        path = root / "request.json"

        def save(q):
            path.write_text(json.dumps(q, ensure_ascii=False), encoding="utf-8")

        def reject(name, source, note=None, phone=None, msg="invalid recorded release", **changes):
            q = copy.deepcopy(source)
            q["notes"][-1].update(note or {})
            q["phones"][-1].update(phone or {})
            q.update(changes)
            save(q)
            run(args.gas, "host-score-encode", path, args.models, error=msg)
            print(name, "rejected PASS")

        reject("unmarked H", short, dict(recordingKind=""), msg="not in model vocabulary: a HF4")
        reject("unmarked HL", long, dict(recordingKind="", scoreToken="<SP>"), msg="Unsupported overridden rest")
        reject("RL", rl, msg="Unsupported CVVCEX+ long ending 'ou RLC4' at note 30")
        reject("tail before br", mixed, msg="Recorded breath conflicts with overridden rest 'ou HC4' at note 37")
        reject("other edit before br", unrelated, msg="Recorded breath conflicts with overridden rest 'ang h-EF4'")
        reject("wrong role", long, dict(recordingKind="cvvcex-h"))
        reject("mixed token", long, dict(scoreToken="zh_ai4"), msg="invalid recording role")
        reject("non-ZH", long, scoreLanguage="JA")
        reject("changed lyric", short, dict(lyric="HL"))
        reject("wrong raw final", long, phone=dict(rawPhoneme="ang RF4"))
        reject("missing override", long, phone=dict(isOverridden=False))
        reject("changed alias", short, phone=dict(phoneme="a HC4"))
        reject("changed spelling", short, phone=dict(otoPhonetic="a R"))
        reject("wrong tone", short, phone=dict(otoSuffix="C4"))
        reject("wrong subbank", short, phone=dict(otoFile=r"F4 Breath\_za_za_za_za_H.wav"))
        reject("wrong file", short, phone=dict(otoFile=r"F4 Regular\_za_za_za_H.wav"))
        reject("missing marker", short, phone=dict(otoPreutterMs=0))
        reject("negative gain", short, phone=dict(volume=-1))
        reject("wrong layout", short, endMs=short["endMs"]+1, msg="must follow singing")
        reject("DIR", short, phone=dict(direct=True), msg="Host request conflict")
        reject("ENG", short, phone=dict(resampler="worldline"), msg="Host request conflict")

        def prepare(name, source, extra, volume):
            q = copy.deepcopy(source)
            resize_end(q, extra)
            q["phones"][-1]["volume"] = volume
            save(q)
            d = root / name
            subprocess.run([args.gas, "host-prepare", "cpu", args.models, args.bank, path, d],
                           timeout=60, check=True, capture_output=True)
            plan = load(d / "plan.json")
            samples = f32(check_release(q, plan, d, args.bank))
            event = plan["recordedRelease"]
            info = load(d / "release.json")
            print(name, "skip", info["releaseSkipSamples"], "used", len(samples), "PASS")
            return samples, event["endSample"] - event["startSample"], info["releaseSkipSamples"]

        a, na, skip = prepare("short", short, 0, 1.)
        b, nb, extended_skip = prepare("longer-H", short, 42, .5)
        require(len(a) == na < nb == len(b) and extended_skip == skip, "H did not fit the window")
        require(all(math.isclose(x*.5, y, abs_tol=1e-9) for x, y in zip(a[:441], b[:441])),
                "H volume or attack changed")
        c, nc, skip = prepare("fixed", long, 0, 1.)
        d, nd, extended_skip = prepare("longer-HL", long, 300, 1.)
        require(len(c) == nc < len(d) < nd and c[:-221] == d[:nc-221] and extended_skip == skip,
                "HL was stretched or looped")
        prepare("muted", short, 0, 0.)
        e, _, skip = prepare("edited-leading", edited, 0, 1.)
        p = edited["phones"][-1]
        require(p["preutterMs"] != p["otoPreutterMs"] and skip > round(p["otoPreutterMs"]*44.1),
                "source cut must use raw OTO marker")
        changed = copy.deepcopy(edited)
        changed["phones"][-1].update(leadingMs=100, preutterMs=100)
        other, _, other_skip = prepare("different-leading", changed, 0, 1.)
        require(e == other and skip == other_skip, "preutterance reapplied to recorded vowel")

        # Construct throwaway sources at the same relative location. Detection
        # must fail before trying to read any unrelated reference in this bank.
        q = copy.deepcopy(short)
        p = q["phones"][-1]
        p.update(otoOffsetMs=0, otoCutoffMs=-300, otoPreutterMs=60)
        source = root / p["otoFile"]
        source.parent.mkdir()
        tone = [round(5000 * math.sin(2*math.pi*i/126)) for i in range(13230)]
        rng = random.Random(801)
        noise = [rng.randrange(-200, 201) for _ in tone]
        for name, frames, message in (
                ("pure-voiced", tone, "No reliable unvoiced release"),
                ("pure-silence", [0]*len(tone), "No reliable unvoiced release"),
                ("revoiced", noise[:6615] + tone[6615:], "Voiced audio after release cut"),
                ("beyond-end", noise, "Invalid OTO preutterance for release")):
            if name == "beyond-end":
                p["otoPreutterMs"] = 301
            with wave.open(str(source), "wb") as wav:
                wav.setparams((1, 2, 44100, 0, "NONE", ""))
                wav.writeframes(struct.pack(f"<{len(frames)}h", *frames))
            save(q)
            run(args.gas, "host-prepare", "cpu", args.models, root, path, root / name, error=message)
            print(name, "rejected PASS")
    require(original == [path.read_bytes() for path in paths], "request modified")


if __name__ == "__main__":
    main()
