# SPDX-License-Identifier: MPL-2.0
"""Check independently rendered layers from the private named Zhizi fixture."""
import argparse
from pathlib import Path

from check_host_cvvc import fixture
from check_host_render import check, load, require, rows


def audit(dump, renders, bank):
    for i, colors in ((1, ("Bright", "Partial")), (2, ("Partial", "Bright"))):
        layers = []
        for layer, color in zip("ab", colors, strict=True):
            name = f"colors-{i}-{layer}"
            q = fixture(dump, name)
            req = load(q)
            dest = renders / name
            report = check(q, dest, recheck=True, bank=bank)
            require(report["groups"] == 2 and report["slurs"] == [1] and not report["zeroWidth"]
                    and max(map(abs, report["vowelErrorMs"])) <= 40, report)
            require([n["tone"] for n in req["notes"]] == [65, 67, 60], "changed target MIDI")
            reasons = []
            for p in req["phones"]:
                for key, asked in zip(("clr", "clry"), colors, strict=True):
                    choice = p[key]
                    require(choice["name"] == asked, (name, choice))
                    if choice["fallbackReason"]:
                        reasons.append((req["positionTick"] + p["positionTick"], asked,
                                        choice["alias"], choice["fallbackReason"]))
                selected = p["clr" if layer == "a" else "clry"]
                require(selected["alias"] == p["otoAlias"], (name, selected))
            require(reasons == [(1920, "Partial", "hao_D#4", "other-subbank")], reasons)
            refs = rows(dest / "prepared/reference.tsv")
            pitches = [int(row["pitch"]) for row in refs]
            require(pitches == ([68, 68] if color == "Bright" else [59, 63]), pitches)
            layers.append((req, (dest / "align/f0.f32").read_bytes(),
                           (dest / "prepared/prompt_mel.f32").read_bytes()))
            print(name, color, pitches, report)
        (a, fa, ma), (b, fb, mb) = layers
        require(fa == fb and ma != mb, "expected identical F0 and different references within a pair")
        for field in ("notes", "pitchesByTick", "pitchTimesMs", "dynamicsByTick", "leadingMs", "endMs"):
            require(a[field] == b[field], field)

    for name, alias, reasons in (("colors-range", "- ni_D#4", ("no-matching-range", "no-matching-range")),
                                 ("colors-manual", "hao_G#4", ("phoneme-override", "xsy-inactive"))):
        q = fixture(dump, name)
        phone, = [p for p in load(q)["phones"] if p.get("clr")]
        require(phone["otoAlias"] == alias and all(phone[key]["alias"] == alias
                and phone[key]["fallbackReason"] == reason
                for key, reason in zip(("clr", "clry"), reasons, strict=True)), name)
        report = check(q, renders / name, recheck=True, bank=bank)
        require(report["groups"] == 2 and not report["zeroWidth"] and
                max(map(abs, report["vowelErrorMs"])) <= 40, report)
        print(name, alias, reasons, report)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("dump", "renders", "bank"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    audit(args.dump, args.renders, args.bank)
