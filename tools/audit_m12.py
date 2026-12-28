# SPDX-License-Identifier: MPL-2.0
"""Recheck the eight local M1.2 renders without changing the original run.

Run from the project root. --measure measures the frozen WAVs with AstraF0.
--absolute --render re-aligns frozen drafts with one TIFA group per attack,
then creates strict AstraF0 renders in a new directory. Score type 3 sustains
the preceding syllable, including across a change of note pitch.
An incomplete run verifies successful phrases, returns 1 and never assembles
a track. Omit --measure and --render to check an existing run offline.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import numpy as np
from scipy.io import wavfile

from m12_alignment import align, check_spans, draft_groups, read_json, require


RATE = 44100
HOP = 512
M1 = Path(".local/m1")
RUN = M1 / "warp/all8"
OUT = Path(".local/audit/m12-astraf0")


def measure_output(crop, folder, args):
    trace = folder / "input.sha256"
    digest = hashlib.sha256(crop.read_bytes() + args.astraf0.read_bytes() + b"astraf0-0.06").hexdigest()
    if args.measure:
        folder.mkdir(parents=True, exist_ok=True)
        trace.unlink(missing_ok=True)
        wave16 = folder / "wave16.f32"
        subprocess.run([args.gas, "resample", crop, str(RATE), "16000", wave16], check=True)
        subprocess.run([args.gas, "astraf0", args.astraf0, wave16, "0.06", folder], check=True)
        trace.write_text(digest, encoding="ascii")
    require(trace.exists() and trace.read_text(encoding="ascii") == digest,
            f"{crop}: missing or stale measurement, use --measure")
    hz = np.fromfile(folder / "f0.f32", "<f4")
    confidence = np.fromfile(folder / "confidence.f32", "<f4")
    uv = np.fromfile(folder / "uv.u8", "u1")
    require(np.isfinite(hz).all() and (hz >= 0).all() and np.array_equal(uv, hz == 0)
            and ((0 <= confidence) & (confidence <= 1)).all() and np.array_equal(uv, confidence <= .06),
            f"{folder}: inconsistent AstraF0 trace")
    return hz


def timing_summary(errors):
    if not errors:
        return dict(n=0, mean_ms=None, median_ms=None, max_ms=None, within20=0, within40=0)
    a = np.abs(errors)
    return dict(n=len(a), mean_ms=float(a.mean()), median_ms=float(np.median(a)),
                max_ms=int(a.max()), within20=int(sum(a <= 20)), within40=int(sum(a <= 40)))


def pitch_summary(cents, voiced):
    require(voiced > 0 and len(cents) > 0, "no measurable voiced frames")
    a = np.abs(cents)
    return dict(voiced=voiced, both=len(a), missing=voiced - len(a),
                coverage_pct=100 * len(a) / voiced, median_cents=float(np.median(a)),
                within20=int(sum(a <= 20)), within50=int(sum(a <= 50)),
                above600=int(sum(a > 600)), near_octave=int(sum(abs(a - 1200) <= 50)))


def check_attacks(phrase, samples, run, layout):
    name = f"phrase{phrase['id']}"
    diag = read_json(run / "align/rendered" / (name + ".json"))
    spans = check_spans(diag, layout, RATE, samples, name)
    return [dict(group=i, type=2, beat_ms=beat, delta_ms=round(v * 1000) - beat,
                 score_index=g["index"], token=g["token"], continuations=g["continuations"])
            for i, ((_, v, beat, _), g) in enumerate(zip(spans, layout["groups"], strict=True), 1)]


def check_legacy_timing(phrase, samples, run):
    """Read old per-note artifacts without using their labels to plan new renders."""
    name = f"phrase{phrase['id']}"
    score = read_json(M1 / "in" / str(phrase["id"]) / "target.json")[0]
    types = [int(t) for t in score["note_type"].split()]
    durations = [round(float(t) * 1000) for t in score["duration"].split()]
    require(len(types) == len(durations) and set(types) <= {1, 2, 3}, f"{name}: score")
    events = [(t, int(b)) for t, b in zip(types, np.cumsum([0] + durations)) if t != 1]
    require([b for t, b in events if t == 2] == [round(x * 1000) for x in phrase["beats_s"]],
            f"{name}: note onsets disagree with project")
    diag = read_json(run / "align/rendered" / (name + ".json"))
    require(diag["audio"]["samples"] == samples and diag["audio"]["input_sample_rate"] == RATE
            and diag["audio"]["analysis_sample_rate"] == 48000, f"{name}: alignment audio")
    rows = np.loadtxt(RUN / "plans" / (name + ".groups.tsv"), ndmin=2)
    require(len(events) == len(rows) == len(diag["groups"]), f"{name}: group count")
    labels = (RUN / "plans" / (name + ".groups.labeled.tsv")).read_text(encoding="utf-8")
    expected = [line.split(maxsplit=3)[-1] for line in labels.splitlines() if line and not line.startswith("#")]
    require([g["phones"] for g in diag["groups"]] == expected, f"{name}: mismatched groups")
    result = []
    for i, ((kind, beat), row, group) in enumerate(zip(events, rows, diag["groups"]), 1):
        phones = [x for x in diag["tokens"] if x["group"] == i]
        require(group["group"] == i and group["source_group"] == i
                and round(row[2] * 1000) == beat and len(phones) in (1, 2)
                and not phones[-1]["zero_width"], f"{name}: missing or ambiguous group {i}")
        # TIFA boundaries are on a 10 ms grid. Avoid float32 noise at +/-20 and +/-40.
        delta = round(phones[-1]["onset"] * 1000) - beat
        result.append(dict(group=i, type=kind, beat_ms=beat, delta_ms=delta))
    return result


def render_slots(args, project, run):
    manifest = run / "render-astraf0-manifest.tsv"
    lines = []
    for n, phrase in enumerate(project["phrases"], 1):
        name = f"phrase{n}"
        require(n == phrase["id"], "unexpected phrase order")
        draft = RUN / "raw24" / (name + ".f32")
        draft_groups(args, run, RUN, phrase, create=True)
        groups = run / "groups" / (name + ".tsv")
        target = round(phrase["end_s"] * RATE) - round(phrase["start_s"] * RATE)
        lines.append("\t".join([f"p{n}", str(draft), str(groups), str(draft.stat().st_size / 4 / 24000),
                                str(target / RATE), str(run / "render-astraf0" / name),
                                "warp_alpha=1", "astraf0_threshold=0.06"]))
    manifest.write_text("\n".join(lines) + "\n", encoding="utf-8")
    # The CLI stops at the first failure. Keep each completed row and start
    # a fresh manifest after a rejected anchor, without relaxing warp policy.
    accepted, rejected = [], {}
    start = 0
    while start < len(lines):
        part = manifest if not start else run / f"resume-p{start+1}.tsv"
        if start:
            part.write_text("\n".join(lines[start:]) + "\n", encoding="utf-8")
        child = subprocess.run([args.gas, "render44-astraf0-batch", args.astraf0, args.pcnsf, part],
                               stderr=subprocess.PIPE, encoding="utf-8", errors="replace")
        with Path(str(part) + ".report.csv").open(encoding="utf-8-sig") as stream:
            rows = list(csv.DictReader(stream))
        require([r["id"] for r in rows] == [f"p{i+1}" for i in range(start, start+len(rows))],
                "batch report order")
        accepted.extend(rows)
        start += len(rows)
        if not child.returncode:
            require(start == len(lines), "incomplete batch")
            break
        if (child.returncode != 1 or start >= len(lines) or
                not child.stderr.strip().startswith("gas: Render44 rejected degraded input:")):
            raise RuntimeError(child.stderr)
        rejected[f"p{start+1}"] = child.stderr.strip()
        start += 1
    for row in accepted:
        n = int(row["id"][1:])
        name = f"phrase{n}"
        align(args, run, name, "rendered", run / "render-astraf0" / name / "render44.wav")
    (run / "batch.json").write_text(json.dumps(dict(grouping="attacks-v1", accepted=accepted,
                                                    rejected=rejected), indent=2),
                                    encoding="utf-8")


def probe_windows(wave, target, measured, legacy):
    old = np.load(legacy).reshape(-1)
    require(len(old) == len(target), "phrase2: legacy frame grid")
    centers = (np.arange(len(target)) + 0.5) * HOP / RATE
    windows = []
    for lo, hi in [(2840, 2880), (3580, 3620)]:
        idx = (centers >= lo / 1000) & (centers < hi / 1000)
        detected = measured[lo // 10:hi // 10]
        samples = wave[round(lo * RATE / 1000):round(hi * RATE / 1000)]
        correlations = []
        for i in np.flatnonzero(idx & (target > 0)):
            mid = int(centers[i] * RATE)
            segment = wave[mid-882:mid+882].astype(float)
            segment -= segment.mean()
            lag = round(RATE / float(target[i]))
            if 0 < lag < len(segment):
                left, right = segment[:-lag], segment[lag:]
                norm = np.linalg.norm(left) * np.linalg.norm(right)
                correlations.append(float(left @ right / norm) if norm else 0.0)
        windows.append(dict(start_ms=lo, end_ms=hi, input_frames=int(sum(idx)),
                            old_uv=int(sum(old[idx] == 0)), current_uv=int(sum(target[idx] == 0)),
                            old_min_hz=float(old[idx].min()), current_min_hz=float(target[idx].min()),
                            periodicity=correlations,
                            output_frames=len(detected), output_uv=int(sum(detected == 0)),
                            rms=float(np.sqrt(np.mean(samples.astype(float) ** 2)))))
    return windows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("timeline", type=Path, help="M0 song_phrases/phrases.json")
    parser.add_argument("--legacy-f0", type=Path, required=True, help="M0 unwarped phrase2 input")
    parser.add_argument("--gas", type=Path, default=Path(".local/build/Release/gas.exe"))
    parser.add_argument("--astraf0", type=Path, default=Path(".local/deps/libastraf0/models/astraf0.onnx"))
    parser.add_argument("--measure", action="store_true")
    parser.add_argument("--absolute", action="store_true")
    parser.add_argument("--output", type=Path, default=OUT, help="private measurement/output root")
    parser.add_argument("--render", action="store_true")
    parser.add_argument("--pcnsf", type=Path)
    parser.add_argument("--tifa", type=Path, default=Path(".local/deps/tifa-1.0-st-q4_0.gguf"))
    parser.add_argument("--backend", choices=("cpu", "gpu"), default="gpu")
    args = parser.parse_args()
    if args.render and (not args.absolute or not args.pcnsf):
        parser.error("--render requires --absolute and --pcnsf")
    project = read_json(args.timeline)
    total = round(project["total_s"] * RATE)
    tail = round(project["tail_start"] * RATE)
    require(tail + round(project["tail_s"] * RATE) == total, "project tail")
    require(len(project["phrases"]) == 8, "expected eight project slots")
    output = args.output / "absolute" if args.absolute else args.output
    run = output if args.absolute else RUN
    if args.render:
        output.mkdir(parents=True, exist_ok=False)
        render_slots(args, project, run)
        args.measure = True
    attacks = False
    if args.absolute:
        batch = read_json(run / "batch.json")
        require(batch.get("grouping") in (None, "attacks-v1"), "unknown grouping version")
        attacks = "grouping" in batch
        require(attacks == (run / "groups").exists(), "missing or stale grouping")
        rows, rejected = batch["accepted"], batch["rejected"]
        renders = run / "render-astraf0"
    else:
        # The archived folder names identify the original renders. No legacy
        # model or executable is needed to measure these immutable artifacts.
        renders = run / "render-rmvpe"
        with (run / "render-rmvpe-manifest.tsv.report.csv").open(encoding="utf-8-sig") as f:
            rows = list(csv.DictReader(f))
        rejected = {}
    by_id = {r["id"]: r for r in rows}
    require(len(rows)+len(rejected) == 8 and set(by_id) | set(rejected) == {f"p{i}" for i in range(1, 9)},
            "expected exactly eight batch outcomes")
    require(rows and all(v.startswith("gas: Render44 rejected degraded input:") for v in rejected.values()),
            "no usable renders or invalid rejection")
    # Track sample ownership only. Unfilled samples remain visible as gaps.
    owner = np.zeros(total, dtype=np.uint8)
    track = np.zeros(total, dtype=np.float32)
    report = dict(project_samples=total, tail_samples=total - tail, phrases=[], rejected=rejected,
                  render_source="AstraF0" if args.absolute else "frozen original", measurement="AstraF0",
                  assembly_verified=False)
    if attacks:
        report.update(grouping=batch["grouping"], score_continuations=0, tone_variants=[])
    all_cents, events = [], []
    cursor = voiced_total = previous_end = 0
    for n, phrase in enumerate(project["phrases"], 1):
        name = f"phrase{n}"
        start, end = [round(phrase[k] * RATE) for k in ("start_s", "end_s")]
        require(phrase["id"] == n and previous_end == start < end <= tail, f"{name}: project slots")
        previous_end = end
        if attacks:
            layout = draft_groups(args, run, RUN, phrase, create=False)
            report["score_continuations"] += sum(len(g["continuations"]) for g in layout["groups"])
            report["tone_variants"].extend(dict(phrase=n, **item) for item in layout["variants"])
        if f"p{n}" in rejected:
            require(not (renders / name / "render44.wav").exists(), f"{name}: stale rejected WAV")
            continue
        row = by_id[f"p{n}"]
        folder = renders / name
        rate, wav = wavfile.read(folder / "render44.wav")
        crop = folder / "waveform-crop.f32"
        raw = np.fromfile(folder / "waveform.f32", "<f4")
        hz = np.fromfile(folder / "f0.f32", "<f4")
        mask = np.fromfile(folder / "warped_voiced.u8", "u1")
        require(rate == RATE and wav.dtype == np.float32 and wav.ndim == 1 and np.isfinite(wav).all()
                and len(wav) == int(row["crop_samples"]) and wav.tobytes() == crop.read_bytes()
                and np.array_equal(wav, raw[:len(wav)]) and len(raw) == int(row["raw_samples"])
                and len(raw) == len(hz) * HOP and 0 <= len(raw) - len(wav) < HOP,
                f"{name}: WAV, raw or crop mismatch")
        require(np.isfinite(hz).all() and (hz >= 0).all() and np.array_equal(hz > 0, mask),
                f"{name}: invalid vocoder pitch or mask")
        stop = start + len(wav)
        require(start < stop <= end, f"{name}: project slots")
        if args.absolute:
            meta = read_json(folder / "metadata.json")
            pitch = read_json(folder / "astraf0_meta.json")
            require(not meta["allow_degraded"] and meta["warp_alpha"] == 1 and pitch["threshold"] == .06
                    and pitch["out_frames"] == len(hz) == (len(wav)+HOP-1)//HOP
                    and pitch["astraf0_frames"] == (int(row["draft_samples"])*2+2)//3//160+1,
                    f"{name}: unexpected render settings or frame grid")
            require(stop == end, f"{name}: render does not fill absolute project slot")
            track[start:end] = wav
        owner[start:stop] = n
        if attacks:
            require(meta["groups"] == len(layout["groups"]) and not meta["warnings"]
                    and int(row["warnings"]) == 0, f"{name}: unexpected anchor count or warnings")
            aligned = check_attacks(phrase, len(wav), run, layout)
        else:
            aligned = check_legacy_timing(phrase, len(wav), run)
        events.extend(aligned)
        measured = measure_output(crop, output / name, args)
        require(len(measured) == ((len(wav) * 16000 + RATE - 1) // RATE) // 160 + 1,
                f"{name}: AstraF0 frame count")
        # Compare on the vocoder grid. Use the nearest 10 ms output estimate, never
        # interpolate across unvoiced frames or count a center past the crop.
        centers = (np.arange(len(hz)) + 0.5) * HOP
        index = np.floor(centers * 100 / RATE + 0.5).astype(int)
        observed = measured[np.minimum(index, len(measured) - 1)]
        voiced = (centers < len(wav)) & (hz > 0)
        both = voiced & (observed > 0)
        cents = 1200 * np.log2(observed[both].astype(float) / hz[both])
        count = int(sum(voiced))
        voiced_total += count
        all_cents.extend(cents)
        stats = dict(id=n, start=start, end=end, crop=len(wav), uncovered=end - stop,
                     wall_s=float(row["wall_s"]), warnings=int(row["warnings"]),
                     sequential_offset=cursor - start, timing=timing_summary([x["delta_ms"] for x in aligned]),
                     pitch=pitch_summary(cents, count), events=aligned)
        if n == 2:
            report["phrase2_windows"] = probe_windows(wav, hz, measured, args.legacy_f0)
        report["phrases"].append(stats)
        cursor += len(wav)
    require(previous_end == tail and np.count_nonzero(owner) == cursor, "sample ownership")
    report.update(crop_samples=cursor, uncovered_samples=int(sum(owner[:tail] == 0)),
                  timing=timing_summary([x["delta_ms"] for x in events]),
                  onsets=timing_summary([x["delta_ms"] for x in events if x["type"] == 2]),
                  continuations=timing_summary([x["delta_ms"] for x in events if x["type"] == 3]),
                  pitch=pitch_summary(all_cents, voiced_total))
    if attacks:
        # Sustains have timing/pitch metadata but no measured second onset.
        del report["continuations"]
        require(report["score_continuations"] == 13 and (rejected or report["onsets"]["n"] == 64),
                "M1.2 attack/continuation count")
        if rejected:
            require(not (run / "assembled.wav").exists(), "partial batch has a stale assembly")
        else:
            require(all(w["current_uv"] == w["output_uv"] == 0 and w["rms"] > 0
                        for w in report["phrase2_windows"]), "phrase2: voiced window has a gap")
    if args.absolute and not rejected:
        path = output / "assembled.wav"
        if args.render:
            wavfile.write(path, RATE, track)
        rate, check = wavfile.read(path)
        require(rate == RATE and check.dtype == np.float32 and check.shape == (total,)
                and not check[tail:].any() and report["uncovered_samples"] == 0, "assembly length or tail")
        for stat in report["phrases"]:
            path = run / "render-astraf0" / f"phrase{stat['id']}" / "waveform-crop.f32"
            require(check[stat["start"]:stat["end"]].tobytes() == path.read_bytes(), "assembly mismatch")
            i = stat["end"]
            stat["seam_delta"] = float(abs(check[i] - check[i - 1]))
        report["assembly_verified"] = True
    if args.measure:
        (output / "report.json").write_text(json.dumps(report, indent=2, allow_nan=False), encoding="utf-8")
    else:
        require(read_json(output / "report.json") == report, "report disagrees with measured evidence")
    print(json.dumps({k: v for k, v in report.items() if k != "phrases"}, indent=2))
    return int(bool(rejected))


if __name__ == "__main__":
    sys.exit(main())
