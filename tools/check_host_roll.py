# SPDX-License-Identifier: MPL-2.0
"""Audit a headless piano-roll edit, save, reopen and export run."""
import argparse
import copy
from pathlib import Path

from PIL import Image
import numpy as np
import yaml

from check_host_gui_rests import track
from check_host_render import load, pitch_at, require
from check_host_rests import verify


def project(path):
    """Load USTX as strings so YAML scalar formatting does not hide changes."""
    return yaml.load(path.read_bytes(), Loader=yaml.BaseLoader)


def audit_projects(source, run, drag):
    old = project(source)
    edit_path = run / "edit" / "roll.ustx"
    reopened_path = run / "reopened" / "roll.ustx"
    edit = project(edit_path)
    reopened = project(reopened_path)

    require(len(old["tracks"]) == 1 and not old["wave_parts"],
            "unexpected source track layout")
    settings = old["tracks"][0]["renderer_settings"]
    require(settings == dict(renderer="CLASSIC", resampler="GAS", wavtool="simple") and
            old["tracks"][0]["singer"] == "Zhizi" and
            old["tracks"][0]["phonemizer"].endswith(".ChineseCVVCPhonemizer"),
            "unexpected source track settings")
    source_part = old["voice_parts"][0]
    source_notes = [(note["lyric"], int(note["tone"]), int(note["position"]),
                     int(note["duration"])) for note in source_part["notes"]]
    require(source_part["position"] == "960" and source_part["duration"] == "0" and
            source_notes == [(lyric, tone, 960 + 480 * index, 480)
                             for index, (lyric, tone) in enumerate(
                                 zip("你+好R你+好R", [65, 68, 60, 60, 65, 67, 60, 60],
                                     strict=True))] and
            source_part["curves"] == [{"xs": ["960", "1200", "1440", "1920"],
                                       "ys": ["0", "100", "0", "0"], "abbr": "pitd"}],
            "unexpected source notes or PITD")

    expected = copy.deepcopy(old)
    expected["voice_parts"][0]["duration"] = "5280"
    expected["voice_parts"][0]["notes"][1]["tone"] = "69"
    if drag:
        curve = expected["voice_parts"][0]["curves"][0]
        # The host simplifies collinear points at 1920 and 3120 and
        # preserves a zero sample immediately after the stroke.
        curve["xs"] = ["960", "1200", "1440", "3000", "3060", "3180", "3240", "3245"]
        curve["ys"] = ["0", "100", "0", "0", "60", "-60", "0", "0"]
    require(edit == expected, ("unexpected USTX changes", _request_diffs(expected, edit)[:10]))
    require(edit == reopened and edit_path.read_bytes() == reopened_path.read_bytes(),
            "reopened USTX differs from the saved copy")
    require(len(edit["tracks"]) == 1 and len(edit["voice_parts"]) == 1 and
            edit["tracks"][0]["renderer_settings"] ==
            dict(renderer="CLASSIC", resampler="GAS", wavtool="simple"),
            "unexpected saved track settings")
    print("USTX save/reopen PASS")


def audit_bindings(run):
    for directory in (run / "edit", run / "reopened"):
        lines = (directory / "roll.bindings.log").read_text(encoding="utf-8").splitlines()
        require(len(lines) == 13, (directory, len(lines)))
        require(all(line.startswith("Avalonia Binding on ") and
                    ("PlaybackViewModel" in line or "SearchNoteViewModel" in line)
                    for line in lines),
                "unexpected headless binding warning")
    print("known piano-roll binding warnings only PASS")


def _request_diffs(before, after, path=""):
    """Return changed JSON paths for a compact diagnostic."""
    if type(before) is not type(after):
        return [path]
    if isinstance(before, dict):
        result = []
        for key in sorted(set(before) | set(after)):
            if key not in before or key not in after:
                result.append(f"{path}/{key}")
            else:
                result.extend(_request_diffs(before[key], after[key], f"{path}/{key}"))
        return result
    if isinstance(before, list):
        result = []
        if len(before) != len(after):
            result.append(f"{path}/length")
        for index, (left, right) in enumerate(zip(before, after)):
            result.extend(_request_diffs(left, right, f"{path}/{index}"))
        return result
    return [] if before == after else [path]


def audit_requests(run, drag):
    edit_dir = run / "edit"
    reopened_dir = run / "reopened"
    initial = load(edit_dir / "initial.json")
    edited = load(edit_dir / "edited.json")
    reopened_initial = load(reopened_dir / "initial.json")
    edit_requests = sorted((edit_dir / "requests").glob("phrase-*.json"))
    reopened_requests = sorted((reopened_dir / "requests").glob("phrase-*.json"))

    require(len(edit_requests) == (3 if drag else 2) and len(reopened_requests) == 1,
            "unexpected request count")
    for path in edit_requests + reopened_requests:
        request = load(path)
        require(path.stem == "phrase-" + request["phraseHash"], ("request name", path))

    by_hash = {load(path)["phraseHash"]: load(path) for path in edit_requests}
    require(by_hash.get(initial["phraseHash"]) == initial and
            by_hash.get(edited["phraseHash"]) == edited, "edit request snapshots differ")
    reopened_request = load(reopened_requests[0])
    require(reopened_initial == edited and
            (edit_dir / "edited.json").read_bytes() == (reopened_dir / "initial.json").read_bytes(),
            "reopened request differs from edited request")
    require(reopened_request == dict(reopened_initial, isPreRender=False),
            "export request changed fields other than isPreRender")
    require(all(request["isPreRender"] is True for request in (initial, edited, reopened_initial)) and
            reopened_request["isPreRender"] is False, "wrong pre-render request flags")

    before = initial
    after = load(edit_dir / "note.json") if drag else edited
    require(by_hash.get(after["phraseHash"]) == after, "missing note-only request")
    require(len(before["pitchesByTick"]) == len(after["pitchesByTick"]) == 852,
            "unexpected pitch array length")
    require(before["notes"][1]["tone"] == 68 and after["notes"][1]["tone"] == 69 and
            before["notes"][1]["adjustedTone"] == 68 and
            after["notes"][1]["adjustedTone"] == 69, "unexpected edited note")
    changed_pitch_indices = range(179, 275)
    for index in changed_pitch_indices:
        require(after["pitchesByTick"][index] == before["pitchesByTick"][index] + 100,
                ("pitch edit", index))
    expected_before = copy.deepcopy(before)
    expected_before["phraseHash"] = after["phraseHash"]
    expected_before["notes"][1]["tone"] = after["notes"][1]["tone"]
    expected_before["notes"][1]["adjustedTone"] = after["notes"][1]["adjustedTone"]
    for index in changed_pitch_indices:
        expected_before["pitchesByTick"][index] = after["pitchesByTick"][index]
    require(expected_before == after,
            ("unexpected request fields", _request_diffs(expected_before, after)))
    if drag:
        require(len({request["phraseHash"] for request in (initial, after, edited)}) == 3,
                "different edits reused a phrase hash")
        # Second 你 starts at part tick 2880. The request grid begins at
        # part tick 960 - 415, and samples every five ticks.
        drawn = copy.deepcopy(after)
        drawn["phraseHash"] = edited["phraseHash"]
        require((after["pitchIntervalTicks"], after["leadingTick"]) == (5, 415), "pitch grid")
        for index, cents in enumerate(after["pitchesByTick"]):
            tick = 960 - 415 + 5 * index
            if 3000 <= tick <= 3240:
                require(cents == 6500, ("unexpected second 你 pitch", tick))
                up = max(0, 60 - abs(tick - 3060))
                down = max(0, 60 - abs(tick - 3180))
                drawn["pitchesByTick"][index] += up - down
        require(drawn == edited, ("unexpected PITD edit", _request_diffs(drawn, edited)[:10]))
        print("PITD stroke, request timing and OTO PASS")
    print("GAS request identity and edit delta PASS")


def expected_wave_mask(layout, meta, pcm):
    x = int(layout["x"])
    y = int(layout["y"])
    width = int(layout["width"])
    height = int(layout["height"])
    origin = float(layout["origin"])
    offset = float(layout["offset"])
    scale = float(layout["scale"])
    require((x, y, width, height) == (60, 792, 1116, 60), "unexpected waveform layout")
    require(origin == 960 and offset == 0 and scale == 0.24, "unexpected waveform axis")
    start = int(meta["startSample"])
    end = int(meta["endSample"])
    require(len(pcm) == end - start, "native float PCM length does not match host metadata")
    boundaries = np.asarray([
        int((origin + (i + offset) / scale) * 500 / 480 * 44100 / 1000)
        for i in range(width + 1)
    ], dtype=np.int64)
    expected = np.zeros((height, width), dtype=bool)
    for column, (left, right) in enumerate(zip(boundaries[:-1], boundaries[1:], strict=True)):
        first = max(int(left), start)
        last = min(int(right), end)
        if first >= last:
            continue
        values = pcm[first - start:last - start]
        top = int(np.rint((0.5 - float(values.max()) * 0.5) * height))
        bottom = int(np.rint((0.5 - float(values.min()) * 0.5) * height))
        top = max(0, min(height - 1, top))
        bottom = max(top + 1, min(height, bottom))
        expected[top:bottom, column] = True
    return expected, (x, y, width, height)


def compare_wave_mask(actual, expected):
    require(np.array_equal(actual, expected),
            ("waveform mask mismatch", int(np.logical_xor(actual, expected).sum())))


def read_wave_pair(directory, expected, box):
    with Image.open(directory / "wave-on.png") as on_image, \
            Image.open(directory / "wave-off.png") as off_image:
        on = np.asarray(on_image.convert("RGB"))
        off = np.asarray(off_image.convert("RGB"))
    x, y, width, height = box
    require(on.shape == off.shape == (1100, 1600, 3), "unexpected headless frame size")
    actual = np.any(on[y:y + height, x:x + width] != off[y:y + height, x:x + width], axis=2)
    compare_wave_mask(actual, expected)
    return actual


def audit_waveform(run, native, meta):
    layout = load(run / "edit" / "wave.json")
    reopened_layout = load(run / "reopened" / "wave.json")
    require(layout == reopened_layout, "waveform layout changed after reopen")
    pcm = np.fromfile(native / "render.f32", dtype="<f4")
    expected, box = expected_wave_mask(layout, meta, pcm)
    edit_mask = read_wave_pair(run / "edit", expected, box)
    reopened_mask = read_wave_pair(run / "reopened", expected, box)
    require(np.array_equal(edit_mask, reopened_mask), "waveform mask changed after reopen")
    # Compare every pixel with the current PCM. The previous fixture's count
    # changed when the VC boundary began following the host's position.
    require(expected.any() and not expected.all(), "empty or saturated waveform mask")

    # A one-pixel mutation must be rejected, proving that the positive comparison
    # is sensitive to a stale or incorrectly mapped waveform.
    tampered = edit_mask.copy()
    row, column = np.argwhere(tampered)[0]
    tampered[row, column] = False
    try:
        compare_wave_mask(tampered, expected)
    except ValueError:
        print("waveform negative mask rejected PASS")
    else:
        raise ValueError("negative waveform fixture was not rejected")
    print("waveform pixel mask PASS", int(expected.sum()))


def audit_track(request_path, native, reopened):
    meta = verify(request_path, native, [2, 3, 2, 1] * 2, 0, 2)
    compare_export(reopened, native, meta)
    return meta


def compare_export(reopened, native, meta):
    print("GAS", end=" ")
    exported = track(reopened / "Export" / "roll_Track1.wav")
    pcm = np.fromfile(native / "render.f32", dtype="<f4")
    require((meta["startSample"], meta["endSample"]) == (69141, 264600),
            "unexpected rendered layout")
    require(len(exported) == meta["endSample"] and
            not exported[:meta["startSample"]].any(), "wrong leading silence")
    quantized = (np.clip(pcm, -1, 1) * 32767).astype("<i2")
    require(np.array_equal(exported[meta["startSample"]:], quantized),
            "exported GAS PCM16 differs from native render")
    require(not any(exported[left:right].any() for left, right in meta["silentWindows"]),
            "nonzero samples in native silent windows")
    print("exported track and native render PASS")


def audit_drag(run, native, meta):
    edit = run / "edit"
    # The gesture changes only pitch, so the final plan also defines the
    # voicing mask and phone times for the interrupted note-only render.
    request = load(edit / "note.json")
    segments = load(native / "prepared" / "plan.json")["segments"]
    note = np.fromfile(edit / "note-f0.f32", dtype="<f4")
    final = np.fromfile(native / "align" / "f0.f32", dtype="<f4")
    require(note.shape == final.shape == (382,), "wrong F0 lengths")
    origin = request["positionMs"] - request["leadingMs"]
    expected = [pitch_at(request, segments, origin + (i + 0.5) * 512000 / 44100)
                for i in range(len(note))]
    require(np.allclose(note, expected, rtol=1e-6, atol=0), "interrupted request F0 mismatch")
    changed = np.flatnonzero(note != final)
    require(changed.size and np.any(note < final) and np.any(note > final),
            "drawn pitch did not reach both sides of the target")
    print("Interrupted and final F0 PASS", len(changed), "changed frames", changed[0], "to", changed[-1])

    # One unmuted track at 0 dB, center pan, no effects. The playback fader
    # applies equal-power pan while track export keeps the mono samples.
    stereo = np.fromfile(edit / "playback.f32", dtype="<f4")
    require(stereo.shape == (2 * meta["endSample"],), "wrong stereo playback length")
    stereo = stereo.reshape(-1, 2)
    error = check_playback(stereo, native, meta)
    print("Stereo playback PASS", len(stereo), "max error", error)


def center_pan(native, meta):
    mono = np.zeros(meta["endSample"], dtype="<f4")
    mono[meta["startSample"]:] = np.fromfile(native / "render.f32", dtype="<f4")
    return mono[:, None] * np.float32(2 ** -0.5)


def check_playback(stereo, native, meta):
    error = float(np.max(np.abs(stereo - center_pan(native, meta))))
    require(error < 3e-7, ("stale or incorrect playback mix", error))
    require(not any(stereo[a:b].any() for a, b in meta["silentWindows"]), "nonzero rests in playback")
    return error


def audit_control(source, control, run, meta):
    """Contrast the final result with a complete run of the interrupted phrase."""
    audit_projects(source, control, False)
    audit_requests(control, False)
    require(load(control / "edit" / "edited.json") == load(run / "edit" / "note.json"),
            "control is not the interrupted request")
    require((control / "native" / "align" / "f0.f32").read_bytes() ==
            (run / "edit" / "note-f0.f32").read_bytes(), "control F0 differs before cancellation")
    control_meta = audit_track(control / "reopened" / "initial.json", control / "native", control / "reopened")
    audit_waveform(control, control / "native", control_meta)
    require((control_meta["startSample"], control_meta["endSample"]) ==
            (meta["startSample"], meta["endSample"]), "control changed phrase geometry")
    native = run / "native"
    stale = np.repeat(center_pan(control / "native", control_meta), 2, axis=1)
    # Exercise the same positive comparators on known-good but superseded data.
    for message, compare in (
        ("stale or incorrect playback mix", lambda: check_playback(stale, native, meta)),
        ("exported GAS PCM16 differs", lambda: compare_export(control / "reopened", native, meta)),
        ("waveform mask mismatch", lambda: audit_waveform(control, native, meta)),
    ):
        try:
            compare()
        except ValueError as error:
            if message not in str(error):
                raise
            print("Stale control rejected PASS", error)
        else:
            raise ValueError(f"stale control accepted ({message})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="saved source USTX before the headless edit")
    parser.add_argument("run", type=Path, help="a completed host_roll run directory")
    parser.add_argument("--drag", action="store_true", help="expect a note drag and a PITD stroke during rendering")
    parser.add_argument("--note-control", type=Path, help="completed note-only run for stale playback, WAV and waveform tests")
    args = parser.parse_args()
    if args.note_control and not args.drag:
        parser.error("--note-control requires --drag")
    audit_projects(args.source, args.run, args.drag)
    audit_bindings(args.run)
    audit_requests(args.run, args.drag)
    native = args.run / "native"
    request_path = args.run / "reopened" / "initial.json"
    meta = audit_track(request_path, native, args.run / "reopened")
    if args.drag:
        audit_drag(args.run, native, meta)
    audit_waveform(args.run, native, meta)
    if args.note_control:
        audit_control(args.source, args.note_control, args.run, meta)
    print("HostRoll edit, reopen and waveform audit PASS")


if __name__ == "__main__":
    main()
