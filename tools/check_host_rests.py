# SPDX-License-Identifier: MPL-2.0
"""Render and verify Zhizi's real rest boundaries plus derived explicit SP cases."""
import argparse
import json
from pathlib import Path
import subprocess

from check_host_cvvc import fixture
from check_host_render import check, f32, load, require, rows


def explicit_rests(source, only=False):
    """Derive a parser/render test. No recording is claimed for the added SPs."""
    req = load(source)
    notes, phones = [], []
    require(req["positionTick"] == 1920 and abs(req["positionMs"] - 2000) < 1e-6 and
            req["leadingTick"] == 415 and req["pitchIntervalTicks"] == 5, "unexpected source axis")

    def pause(left, right):
        timing = dict(positionTick=left, endTick=right, durationTick=right-left, noteIndex=len(notes),
                      positionMs=1500 + left * 500/480, endMs=1500 + right * 500/480,
                      durationMs=(right-left) * 500/480)
        notes.append(dict(req["notes"][-1], **timing))
        phones.append(dict(req["phones"][-1], **timing, phoneme="SP", rawPhoneme="SP",
                           rawPositionTick=left, otoAlias="", otoPhonetic="", otoFile="",
                           otoPrefix="", otoSuffix="", otoOffsetMs=0, otoCutoffMs=0, otoPreutterMs=0,
                           otoPitch=None, leadingTick=0, leadingMs=0, preutterMs=0, overlapMs=0,
                           durCorrectionMs=0))

    # Deliberately put the internal boundaries off the 20 ms Score grid.
    pause(0, 241)
    pause(241, 480)
    if not only:
        indices = {}
        for n in req["notes"]:
            old = n["noteIndex"]
            if n["lyric"] == "R":
                start = n["positionTick"] + 480
                pause(start, start+233)
                pause(start+233, start+480)
                continue
            indices[old] = len(notes)
            notes.append(dict(n, positionTick=n["positionTick"]+480, endTick=n["endTick"]+480,
                              noteIndex=len(notes), extends=indices.get(n["extends"], -1)))
            for p in req["phones"]:
                if p["noteIndex"] == old:
                    phones.append(dict(p, positionTick=p["positionTick"]+480, endTick=p["endTick"]+480,
                                       rawPositionTick=p["rawPositionTick"]+480, noteIndex=indices[old]))
    duration = notes[-1]["endTick"]
    n = duration // 5 + 1
    for key in ("pitchesByTick", "dynamicsByTick"):
        if req[key]:
            req[key] = ([req[key][0]] * 13 + req[key])[:n]
    req.update(phraseHash="0000000000000001" if only else "0000000000000002",
               notes=notes, phones=phones, positionTick=1440, endTick=1440+duration,
               durationTick=duration, positionMs=1500, endMs=notes[-1]["endMs"],
               durationMs=duration * 500/480, leadingTick=0, leadingMs=0,
               pitchTimesMs=[1500 + i*5*500/480 for i in range(n)])
    return req


def render(args, path, out, only):
    def run(*cmd):
        r = subprocess.run([args.gas, *cmd], capture_output=True, timeout=300)
        require(r.returncode == 0, (out.name, r.stderr.decode("utf-8", "replace")[-1200:]))
    run("host-render", "auto", args.models, args.bank, args.tifa, args.pcnsf, path, out)
    if not only:
        a = out / "align"
        run("align", "gpu", out / "render.wav", a / "phones.txt", args.tifa,
            a / "render-alignment.tsv", a / "render-tifa.json", a / "groups.txt")


def verify(path, out, types, first, window_count):
    req, meta = load(path), load(out / "host-render.json")
    align = out / "align"
    segments = load(out / "prepared" / "plan.json")["segments"]
    heads = [s for s in segments if s["type"] == 2]
    require([s["type"] for s in segments] == types and
            [s["noteIndex"] for s in segments] == list(range(first, first+len(types))), "wrong owners")
    require(meta.get("restWindowVersion") == 1 and meta["warpWarnings"] == 0 and
            meta["steps"] == 4 and meta["warpAlpha"] == 1, "unexpected render settings or warnings")
    result = check(path, out, recheck=bool(heads))
    require(meta.get("silentWindows") == result.get("silentWindows") and
            len(result.get("silentWindows", [])) == window_count and
            all(b > a for a, b in result["silentWindows"]),
            "missing or incorrect native silent intervals")
    # Check the frame mask against the original phone intervals, independent of the native plan.
    rests = [n["noteIndex"] for n in req["notes"] if n["scoreToken"] == "<SP>"]
    audible = [p for p in req["phones"] if p["noteIndex"] not in rests]
    origin = req["positionMs"] - req["leadingMs"]
    hz = f32((align / "f0.f32").read_bytes())
    for i, value in enumerate(hz):
        t = origin + (i+.5)*512000/44100
        require((value > 0) == any(p["positionMs"] <= t < p["endMs"] for p in audible), ("mask", i))
    result["zeroF0"] = hz.count(0)
    if heads:
        labels = (align / "phones.txt").read_text().split()
        groups = [int(x) for x in (align / "groups.txt").read_text().split()]
        active = [(i, p, g) for i, (p, g) in enumerate(zip(labels, groups, strict=True)) if g]
        stops = [dict(index=i, label=p) for i, p in enumerate(labels) if p == "SP"]
        require(len(stops) == types.count(1) and len(active) == len(heads)*2, "SP/group count")
        result["spIndices"] = [x["index"] for x in stops]
        for prefix in ("", "render-"):
            tifa = load(align / (prefix+"tifa.json"))
            diag = tifa["jump_diagnostics"]
            require(diag["stop_symbols_filtered"] == stops and not diag["zero_width_tokens"] and
                    diag["span_order_monotone"] and tifa["num_groups"] == len(heads), diag)
            require([(t["index"], t["label"], t["source_group"]) for t in tifa["tokens"]] == active,
                    "TIFA changed source phone indices")
            lines = (align / (prefix+"alignment.tsv")).read_text().splitlines()
            require([int(line.split()[0]) for line in lines] == [i for i, _, _ in active], "TSV indices")
        require(max(map(abs, result["vowelErrorMs"])) <= 40, result)
        crop = (out / "render44" / "waveform-crop.f32").read_bytes()
        final = (out / "render.f32").read_bytes()
        for row in rows(align / "score-map.tsv"):
            at = int(float(row["outputC_s"]) * 44100)
            beat = int(float(row["outputV_s"]) * 44100)
            require(0 <= at < beat and final[4*at:4*beat] == crop[4*at:4*beat] and
                    any(final[4*at:4*beat]), "clipped onset")
    else:
        require(not (out / "draft").exists() and not (out / "render44").exists(), "unneeded synthesis")
    print(out.name, meta["startSample"], meta["endSample"], json.dumps(result), "PASS", flush=True)
    return meta


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("gas", "models", "bank", "tifa", "pcnsf", "dump", "output"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--verify-only", action="store_true")
    a = parser.parse_args()
    if not a.verify_only:
        a.output.mkdir(parents=True, exist_ok=False)
    joined = fixture(a.dump, "zhizi-rest-joined")
    block = [2, 3, 2, 1]
    split = []
    for name, types, first, windows in (
        ("joined", block*2, 0, 2), ("split-0", block, 1, 1), ("split-1", block, 6, 1),
        ("explicit", [1, 1]+(block+[1])*2, 0, 3), ("only", [1, 1], 0, 1),
    ):
        out = a.output / name
        if name in ("explicit", "only"):
            path = a.output / (name+".json")
            derived = explicit_rests(joined, name == "only")
            if not a.verify_only:
                path.write_text(json.dumps(derived, ensure_ascii=False), encoding="utf-8")
            require(load(path) == derived, "stale derived request")
        else:
            path = fixture(a.dump, "zhizi-rest-"+name)
        if not a.verify_only:
            render(a, path, out, name == "only")
        meta = verify(path, out, types, first, windows)
        if name.startswith("split"):
            split.append(meta)
    require(split[1]["startSample"] - split[0]["endSample"] == 22050 - split[1]["leadingSamples"],
            "gap must use absolute boundaries including second preutterance")


if __name__ == "__main__":
    main()
