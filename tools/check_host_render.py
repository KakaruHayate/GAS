# SPDX-License-Identifier: MPL-2.0
"""Check a host-render directory against its original GAS request, without inference."""
import argparse
from bisect import bisect_right
import csv
import json
import math
import numpy as np
from operator import mul
from pathlib import Path
import struct
import wave


def require(ok, message):
    if not ok:
        raise ValueError(message)


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def rows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream, delimiter="\t"))


def f32(data):
    return [v for (v,) in struct.iter_unpack("<f", data)]


def wave_data(path):
    data = path.read_bytes()
    require(data[:4] == b"RIFF" and data[8:12] == b"WAVE", "bad RIFF header")
    require(len(data) == 8 + struct.unpack_from("<I", data, 4)[0], "truncated RIFF")
    chunks = {}
    pos = 12
    while pos + 8 <= len(data):
        name, length = struct.unpack_from("<4sI", data, pos)
        pos += 8
        require(pos + length <= len(data), "truncated WAV chunk")
        chunks[name] = data[pos:pos + length]
        pos += length + length % 2
    require(struct.unpack_from("<HHIIHH", chunks[b"fmt "]) ==
            (3, 1, 44100, 176400, 4, 32), "expected mono float32 44100 Hz")
    return chunks[b"data"]


def check_breath(req, plan, prepared, bank=None):
    """Match the host's single recorded tail. Optionally recompute from mono PCM16 OTO."""
    if req.get("recordingSequence"):
        return b""
    recorded = [n for n in req["notes"] if n.get("recordingKind") == "cvvcex-breath"]
    if not recorded:
        require("recordedBreath" not in plan, "unexpected recorded breath")
        return b""
    phone = req["phones"][-1]
    require(len(recorded) == 1 and recorded[0]["recordingKind"] == "cvvcex-breath" and
            phone["noteIndex"] == recorded[0]["noteIndex"], "wrong recording owner")
    start = int((phone["positionMs"] - phone["leadingMs"]) * 44100 / 1000)
    end = int(req["endMs"] * 44100 / 1000)
    event = dict(phoneIndex=len(req["phones"]) - 1, noteIndex=phone["noteIndex"],
                 startSample=start, endSample=end)
    require(plan.get("recordedBreath") == event and phone["endMs"] == req["endMs"], event)
    tail = plan["segments"][-1]
    require(tail["noteIndex"] == phone["noteIndex"] and tail["hostPhoneme"] == phone["phoneme"]
            and tail["type"] == 1 and tail["pitch"] == 0 and tail["phoneme"] == "<SP>"
            and tail["scoreTokenSource"] == "cvvcex-breath", tail)
    data = wave_data(prepared / "breath.wav")
    samples = f32(data)
    require(3 <= len(samples) <= end - start and samples[0] == samples[-1] == 0
            and all(map(math.isfinite, samples)), "breath window")
    if phone["volume"] > 0:
        require(any(samples), "silent recorded breath")
    if bank is not None:
        path = (bank / phone["otoFile"]).resolve()
        require(path.is_relative_to(bank.resolve()), "recording outside bank")
        with wave.open(str(path), "rb") as source:
            require((source.getnchannels(), source.getsampwidth(), source.getframerate()) == (1, 2, 44100),
                    "independent breath check requires mono PCM16 at 44.1 kHz")
            offset = phone["otoOffsetMs"] * 44100 / 1000
            cut = phone["otoCutoffMs"] * 44100 / 1000
            limit = offset - cut if cut < 0 else source.getnframes() - cut
            first = math.floor(offset + 0.5)
            count = min(math.floor(limit + 0.5) - first, end - start)
            source.setpos(first)
            raw = struct.unpack(f"<{count}h", source.readframes(count))
        fade = min(221, count // 2)
        require(count == len(samples), "wrong OTO truncation")
        for i, (actual, v) in enumerate(zip(samples, raw, strict=True)):
            expected = v / 32768 * phone["volume"] * min(i, count - 1 - i, fade) / fade
            require(math.isclose(actual, expected, rel_tol=2e-7), ("OTO sample", i, actual, expected))
    return data


def unvoiced_cut(values, marker):
    """Find the first pair of usable 20 ms frames directly in integer PCM."""
    previous = False
    for at in range(marker, min(marker + 17*441, len(values) - 881), 441):
        frame = values[at:at + 882]
        mean = sum(frame) / len(frame)
        x = [v - mean for v in frame]
        acc = [0.]
        for v in x:
            acc.append(acc[-1] + v*v)
        noisy = acc[-1] > 882 * 32768**2 * 4e-8
        if noisy:
            for lag in range(66, 442):
                norm = math.sqrt(acc[882 - lag] * (acc[-1] - acc[lag]))
                if norm and sum(map(mul, x, x[lag:])) >= .6 * norm:
                    noisy = False
                    break
        if noisy and previous:
            return at - 441
        previous = noisy
    raise ValueError("no usable noise at OTO marker")


def short_release(source, length):
    """Rebuild H from grain positions, retaining the first and last endpoints."""
    if length == len(source):
        return source
    steps = (length - 882) // 441
    require(steps > 0 and len(source) / 4 <= length <= 3 * len(source), "H stretch ratio")
    result = list(source[:882])
    for k in range(1, steps + 1):
        left = k * (len(source) - 882) // steps
        start = k * (length - 882) // steps
        overlap = len(result) - start
        require(0 < overlap <= 441, "grain overlap")
        for j in range(overlap):
            result[start+j] += (source[left+j] - result[start+j]) * j / overlap
        result.extend(source[left+overlap:left+882])
    return result


def check_release(req, plan, prepared, bank=None):
    if req.get("recordingSequence"):
        return b""
    recorded = [n for n in req["notes"] if n.get("recordingKind")]
    if not recorded or recorded[0]["recordingKind"] == "cvvcex-breath":
        require(len(recorded) <= 1 and "recordedRelease" not in plan, "unexpected release")
        return b""
    phone = req["phones"][-1]
    kind = recorded[0]["recordingKind"]
    require(len(recorded) == 1 and kind in ("cvvcex-h", "cvvcex-hl") and
            phone["noteIndex"] == recorded[0]["noteIndex"], "wrong release owner")
    start = int(phone["positionMs"] * 44100 / 1000)
    end = int(req["endMs"] * 44100 / 1000)
    event = dict(phoneIndex=len(req["phones"])-1, noteIndex=phone["noteIndex"],
                 startSample=start, endSample=end, kind=kind)
    require(plan.get("recordedRelease") == event and phone["endMs"] == req["endMs"], event)
    prev, tail = plan["segments"][-2:]
    require(prev["type"] != 1 and prev["endMs"] == tail["positionMs"] == phone["positionMs"] and
            tail["type"] == 1 and tail["pitch"] == 0 and tail["phoneme"] == "<SP>" and
            tail["scoreTokenSource"] == kind and tail["noteIndex"] == phone["noteIndex"] and
            tail["hostPhoneme"] == phone["otoAlias"] == phone["phoneme"], tail)
    data = wave_data(prepared / "release.wav")
    samples = f32(data)
    info = load(prepared / "release.json")
    skip = info["releaseSkipSamples"]
    marker = math.floor(phone["otoPreutterMs"] * 44100 / 1000 + .5)
    require(0 < marker <= skip <= marker + 15*441 and (skip-marker) % 441 == 0, info)
    require(3 <= len(samples) == info["recordedSamples"] <= end-start and
            samples[0] == samples[-1] == 0 and all(map(math.isfinite, samples)), info)
    require(any(samples) == (phone["volume"] > 0), "release volume")
    if bank is not None:
        path = (bank / phone["otoFile"]).resolve()
        require(path.is_relative_to(bank.resolve()), "recording outside bank")
        with wave.open(str(path), "rb") as wav:
            require(wav.getparams()[:3] == (1, 2, 44100), "expected mono PCM16 at 44.1 kHz")
            offset = phone["otoOffsetMs"] * 44100 / 1000
            cut = phone["otoCutoffMs"] * 44100 / 1000
            first = math.floor(offset + .5)
            limit = math.floor((offset - cut if cut < 0 else wav.getnframes() - cut) + .5)
            wav.setpos(first)
            clip = struct.unpack(f"<{limit-first}h", wav.readframes(limit-first))
        require(unvoiced_cut(clip, marker) == skip, "release cut mismatch")
        noise = clip[skip:]
        expected = short_release(noise, end-start) if kind == "cvvcex-h" else noise[:end-start]
        fade = min(221, len(expected) // 2)
        for i, (actual, v) in enumerate(zip(samples, expected, strict=True)):
            gain = min(i, len(expected)-1-i, fade) / fade * phone["volume"]
            require(math.isclose(actual, v / 32768 * gain, rel_tol=3e-7, abs_tol=1e-11),
                    ("release sample", i, actual, v / 32768 * gain))
    return data


def ending_cut(pcm, marker):
    def periodic(at):
        w = pcm[at:at+882].astype(float) / 32768
        w -= w.mean()
        power = np.r_[0, np.cumsum(w*w)]
        if power[-1] <= 882 * 6.31e-6:
            return False
        lag = np.arange(66, 442)
        scale = np.sqrt(power[882-lag] * (power[-1]-power[lag]))
        return np.any(np.correlate(w, w, "full")[881+lag] > .88 * scale)
    before = list(range(marker-882, -1, -441))
    require(before and sum(map(periodic, before))*2 >= len(before), "missing pitched ending")
    cut = max((k+882 for k in range(marker, len(pcm)-881, 441) if periodic(k)), default=marker)
    require(cut <= marker+16*441 and cut+882 <= len(pcm), "unsafe ending cut")
    return cut


def check_events(req, plan, prepared, bank=None, meta=None, raw=None, crop=None):
    """Recompute absolute ownership, the source cuts, fades and every output sample."""
    if not req.get("recordingSequence"):
        require("recordedEvents" not in plan and "recordedEvents" not in (meta or {}), "extra recording")
        return 0
    phones = req["phones"]
    kinds = {n["noteIndex"]: n["recordingKind"] for n in req["notes"] if n["recordingKind"]}
    events, clips = [], []
    total = 0
    sample = lambda ms: int(ms*44100/1000)
    for idx, phone in enumerate(phones):
        key = phone["noteIndex"]
        if key not in kinds:
            continue
        kind = kinds[key]
        breath = kind == "cvvcex-breath"
        left = sample(phone["positionMs"] - (phone["leadingMs"] if breath else 0))
        nxt = phones[idx+1] if idx+1 < len(phones) else None
        right = sample(nxt["positionMs"] - nxt["leadingMs"] if nxt else req["endMs"])
        record = dict(phoneIndex=idx, noteIndex=key, startSample=left, endSample=right)
        if not breath:
            record.update(kind=kind)
        require(right > left and (not events or left >= events[-1]["endSample"]), record)
        j = len(events)
        events.append(record)
        s, = [s for s in plan["segments"] if s["noteIndex"] == key]
        require(s["type"] == 1 and s["scoreTokenSource"] == kind and s["pitch"] == 0 and
                s["hostPhoneme"] == phone["otoAlias"] == phone["phoneme"] and
                s["positionMs"] == phone["positionMs"] and s["endMs"] == phone["endMs"], record)
        clip = np.frombuffer(wave_data(prepared / f"recording-{j}.wav"), dtype="<f4")
        info = load(prepared / f"recording-{j}.json")
        require(3 <= len(clip) == info["samples"] <= right-left and np.isfinite(clip).all() and
                clip[0] == clip[-1] == 0., info)
        if bank:
            source = (bank / phone["otoFile"]).resolve()
            require(source.is_relative_to(bank.resolve()), "invalid source path")
            with wave.open(str(source), "rb") as wav:
                require(wav.getparams()[:3] == (1, 2, 44100), "expected PCM16")
                source_pcm = np.frombuffer(wav.readframes(wav.getnframes()), dtype="<i2")
            offset, cutoff = (phone[k]*44.1 for k in ("otoOffsetMs", "otoCutoffMs"))
            limit = offset-cutoff if cutoff < 0 else len(source_pcm)-cutoff
            pcm = source_pcm[math.floor(offset+.5):math.floor(limit+.5)]
            marker = math.floor(phone["otoPreutterMs"]*44.1+.5)
            if breath:
                skip = 0
            elif kind == "cvvcex-h" or (kind == "cvvcex-hl" and right == sample(phone["endMs"])):
                skip = unvoiced_cut(pcm.tolist(), marker)
            else:
                skip = ending_cut(pcm, marker)
            require(info["skip"] == skip, ("wrong cut", info, skip))
            ref = (np.array(short_release(pcm[skip:].tolist(), right-left)) if kind == "cvvcex-h"
                   else pcm[skip:skip+right-left])
            fade = min(221, len(ref)//2)
            k = np.arange(len(ref))
            gain = np.minimum(np.minimum(k, len(ref)-1-k), fade) / fade * phone["volume"]
            require(len(ref) == len(clip) and np.allclose(clip, ref/32768*gain, atol=1e-8, rtol=4e-7),
                    ("recording does not match OTO", key))
        if meta:
            require(meta["recordedEvents"][j] == dict(record, kind=kind, **info), "event meta")
        clips.append(clip)
        total += len(clip)
    require(events == plan["recordedEvents"] and len(events) == len(kinds) > 0 and
            "recordedRelease" not in plan and "recordedBreath" not in plan, "recording plan")
    if meta:
        require(total == meta["recordedSamples"] and len(meta["recordedEvents"]) == len(events), meta)
        x = np.frombuffer(crop, dtype="<f4").copy()
        if load(prepared.parent / "align/warp.json")["groups"][0]["startsAtLayoutEdge"]:
            x[:44] *= np.arange(44, dtype="f") / 44
        for event, clip in zip(events, clips, strict=True):
            a, b = (event[k]-meta["startSample"] for k in ("startSample","endSample"))
            require(0 <= a < b <= len(x), event)
            if "kind" in event:
                fade = min(len(clip)//2, 221)
                x[a:a+fade] = x[a:a+fade] * np.arange(fade,0,-1,dtype="f") / fade + clip[:fade]
                x[a+fade:a+len(clip)] = clip[fade:]
            else:
                x[a:a+len(clip)] = clip
                up = min(44, len(x)-b)
                if up:
                    x[b:b+up] *= np.arange(up,dtype="f") / up
            x[a+len(clip):b] = 0
        require(np.allclose(x, np.frombuffer(raw,dtype="<f4"), atol=1e-8, rtol=4e-7), "sequence PCM")
    return total


def pitch_at(request, segments, t):
    if not any(s["type"] != 1 and s["positionMs"] <= t < s["endMs"] for s in segments):
        return 0.0
    times, cents = request["pitchTimesMs"], request["pitchesByTick"]
    i = bisect_right(times, t)
    if i == 0 or i == len(times):
        value = cents[0 if i == 0 else -1]
    else:
        w = (t - times[i - 1]) / (times[i] - times[i - 1])
        a, b = cents[i - 1:i + 1]
        value = (a * (1 - w) + b * w) if a and b else (a if w < 0.5 else b)
    return 440 * 2 ** ((value - 6900) / 1200) if value else 0.0


def check_rest_windows(raw, crop, segments, warp, origin, start, limit):
    """Verify exact PCM outside the windows and recompute fades independently."""
    require(len(crop) == len(raw), "wrong host crop length")
    i = cursor = group = 0
    windows = []
    if warp["groups"][0].get("startsAtLayoutEdge"):
        g = warp["groups"][0]
        beat = g["targetBeat"]
        span = g["sourceV"] - g["sourceC"]
        prefix = g.get("quietPrefixSeconds", 0)
        if prefix:
            require(.010 < prefix <= .040 and math.isclose(span-beat, prefix, abs_tol=1e-9)
                    and "shortenedOtoMs" not in g and "targetC" not in g, "unsafe prefix")
        elif "shortenedOtoMs" in g:
            require(512/44100 <= beat < span <= g["shortenedOtoMs"]/1000 + .010001 and
                    g["shortenedOtoMs"]/1000 > beat and "targetC" not in g, "invalid OTO fit")
        else:
            require(-.000001 <= span-beat <= .010001, "invalid padding tolerance")
        require(g["outputConsonant"] == 0 and g["consonantAnchor"] and g["vowelAnchor"] and
                math.isclose(beat, g["sourceC"], abs_tol=1e-6) and beat >= .01 and
                warp["alpha"] == 1 and warp["anchors"][0] == dict(output=0, source=g["sourceC"]+prefix),
                "invalid padded onset")
        for j in range(44):
            x = struct.unpack_from("<f", crop, 4*j)[0]
            y = struct.unpack_from("<f", raw, 4*j)[0]
            require(math.isclose(y, x*j/44, rel_tol=2e-7), ("onset fade", j))
        cursor = 44
    while i < len(segments):
        first = i
        s = segments[i]
        i += 1
        if s["scoreTokenSource"] != "rest-lyric":
            group += s["type"] == 2
            continue
        while (i < len(segments) and segments[i]["scoreTokenSource"] == "rest-lyric"
               and abs(segments[i]["positionMs"] - segments[i-1]["endMs"]) < 1e-6):
            i += 1
        if i < len(segments) and segments[i]["scoreTokenSource"] == "cvvcex-breath":
            continue
        left = int((s["positionMs"] if first else origin) * 44100 / 1000) - start
        end_ms = segments[i-1]["endMs"]
        if group < len(warp["groups"]):
            g = warp["groups"][group]
            onset = g["outputConsonant"] if g["consonantAnchor"] else g["targetBeat"]
            end_ms = min(end_ms, origin + 1000 * (onset - .02))
        right = int(end_ms * 44100 / 1000) - start
        if right <= left:
            continue
        require(cursor <= left < right <= limit, "rest out of bounds")
        require(raw[4*cursor:4*left] == crop[4*cursor:4*left], "changed PCM before rest")
        fade = min(221, (right - left) // (2 if first and i < len(segments) else 1))
        down = fade if first else 0
        up = fade if i < len(segments) else 0
        require(not any(raw[4*(left+down):4*(right-up)]), "synthesis leaked into a rest")
        for at, width, rising in ((left, down, False), (right-up, up, True)):
            for k in range(width):
                x = struct.unpack_from("<f", crop, 4*(at+k))[0]
                y = struct.unpack_from("<f", raw, 4*(at+k))[0]
                require(math.isclose(y, x * (k if rising else width-k) / width, rel_tol=2e-7),
                        ("rest fade", at+k))
        if left + down < right - up:
            windows.append([start+left+down, start+right-up])
        cursor = right
    require(raw[4*cursor:4*limit] == crop[4*cursor:4*limit], "changed PCM after rest")
    return windows


def check(request_path, root, recheck=False, bank=None):
    req = load(request_path)
    meta = load(root / "host-render.json")
    align = root / "align"
    plan = load(root / "prepared" / "plan.json")
    require(meta["kind"] == "gas.host.render" and meta["schemaVersion"] == 1, "render protocol")
    require(meta.get("timingVersion") == 2, "renderer lacks independent C/V boundaries")
    require(meta["phraseHash"] == req["phraseHash"] == plan["phraseHash"], "stale phrase")
    origin = req["positionMs"] - req["leadingMs"]
    start, pos, end = (int(t * 44100 / 1000) for t in (origin, req["positionMs"], req["endMs"]))
    for name, value in dict(startSample=start, endSample=end, leadingSamples=pos-start,
                            phraseSamples=end-pos, outputSamples=end-start).items():
        require(meta[name] == value, (name, meta[name], value))
    raw = wave_data(root / "render.wav")
    require(len(raw) == (end - start) * 4 and raw == (root / "render.f32").read_bytes(), "PCM WAV mismatch")
    breath = check_breath(req, plan, root / "prepared", bank)
    release = check_release(req, plan, root / "prepared", bank)
    require(meta.get("recordedBreath") == plan.get("recordedBreath"), "wrong recorded breath metadata")
    require(meta.get("recordedRelease") == plan.get("recordedRelease"), "wrong release metadata")
    standalone = bool(breath) and len(req["phones"]) == 1
    segments = plan["segments"]
    silence = bool(segments) and all(s["type"] == 1 and s["phoneme"] == "<SP>" and
                                    s["scoreTokenSource"] == "rest-lyric" for s in segments)
    no_singing = standalone or silence
    warp = dict(groups=[], warnings=[], anchors=[]) if no_singing else load(align / "warp.json")
    windows = []
    crop = root / "render44" / "waveform-crop.f32"
    event_samples = check_events(req, plan, root / "prepared", bank, meta, raw,
                                 crop.read_bytes() if req.get("recordingSequence") else None)
    if event_samples:
        require(not silence and not breath and not release, "mixed recording protocols")
    elif silence:
        require(not any(raw) and not breath and not release and meta["restWindowVersion"] == 1 and
                meta["draftSamples"] == meta["tifaGroups"] == meta["warpWarnings"] == 0,
                "unexpected audio for rest-only request")
        windows.append([start, end])
    elif release:
        at = plan["recordedRelease"]["startSample"] - start
        original = crop.read_bytes()
        info = load(root / "prepared" / "release.json")
        require(all(meta[k] == v for k, v in info.items()) and 0 < at, "release metadata")
        windows = check_rest_windows(raw, original, segments, warp, origin, start, at)
        fade = min(221, len(release)//8)
        for i in range(fade):
            y = struct.unpack_from("<f", raw, 4*(at+i))[0]
            x = struct.unpack_from("<f", original, 4*(at+i))[0]
            v = struct.unpack_from("<f", release, 4*i)[0]
            require(math.isclose(y, x*(fade-i)/fade + v, rel_tol=3e-7, abs_tol=1e-8),
                    ("release fade", i))
        require(raw[4*(at+fade):] == release[4*fade:].ljust(len(raw)-4*(at+fade), b"\0"),
                "release placement or padding")
    elif not breath and (meta.get("restWindowVersion") == 1 or warp["groups"][0].get("startsAtLayoutEdge")):
        windows = check_rest_windows(raw, crop.read_bytes(), segments, warp, origin, start, end-start)
    elif not breath:
        require(raw == crop.read_bytes(), "PCM crop mismatch")
    else:
        at = plan["recordedBreath"]["startSample"] - start
        require(meta["recordedSamples"] * 4 == len(breath) and at >= 0
                and raw[4*at:] == breath.ljust(len(raw) - 4*at, b"\0"), "wrong recording placement")
        if standalone:
            require(at == 0 and meta["draftSamples"] == meta["tifaGroups"] == meta["warpWarnings"] == 0,
                    "unexpected singing for recorded breath")
        else:
            original = crop.read_bytes()
            idx = len(segments)-2
            while (idx and meta.get("restWindowVersion") == 1 and
                   segments[idx-1]["scoreTokenSource"] == "rest-lyric" and
                   abs(segments[idx-1]["endMs"] - segments[idx]["positionMs"]) < 1e-6):
                idx -= 1
            rest = segments[idx]
            cut = int(rest["positionMs"] * 44100 / 1000) - start
            require(rest["type"] == 1 and 0 < cut <= at and any(raw[:4*cut]), "singing before rest")
            windows = check_rest_windows(raw, original, segments, warp, origin, start, cut)
            fade = min(221, at - cut)
            for i in range(fade):
                x = struct.unpack_from("<f", original, 4*(cut+i))[0]
                y = struct.unpack_from("<f", raw, 4*(cut+i))[0]
                require(math.isclose(y, x*(fade-i)/fade, rel_tol=2e-7), ("rest fade", i))
            require(not any(raw[4*(cut+fade):4*at]), "generated audio leaked into breath gap")
    if "silentWindows" in meta:
        require(meta["restWindowVersion"] == 1 and meta["silentWindows"] == windows,
                ("incorrect silent intervals", windows, meta["silentWindows"]))
    samples = f32(raw)
    muted = silence or (standalone and req["phones"][0]["volume"] == 0)
    require(all(map(math.isfinite, samples)) and (any(samples) or muted), "silent or non-finite audio")
    f0 = f32((align / "f0.f32").read_bytes())
    require(len(f0) == (len(samples) + 511) // 512, "wrong F0 frame count")
    errors = []
    for i, hz in enumerate(f0):
        expected = pitch_at(req, plan["segments"], origin + (i + 0.5) * 512000 / 44100)
        require(math.isclose(hz, expected, rel_tol=1e-6), ("final F0", i, hz, expected))
        errors.append(abs(hz - expected))

    mapping = [] if no_singing else rows(align / "score-map.tsv")
    references = rows(root / "prepared" / "reference.tsv")
    rl = [s["noteIndex"] for s in segments if s["scoreTokenSource"] == "cvvcex-rl"]
    for key in rl:
        ref, = [row for row in references if int(row["noteIndex"]) == key]
        phone = req["phones"][int(ref["phoneIndex"])]
        require(phone["noteIndex"] == key and phone["otoFile"] == ref["file"] and
                phone["otoAlias"] == ref["alias"] and int(ref["endFrame"])-int(ref["startFrame"]) ==
                math.floor(phone["otoPreutterMs"]*24+.5)//480, ref)
        references.remove(ref)
    glides = {s["noteIndex"]: s for s in segments if s["scoreTokenSource"] == "cvvcex-glide"}
    if glides:
        glide_refs = [r for r in references if int(r["noteIndex"]) in glides]
        require([int(r["noteIndex"]) for r in glide_refs] == list(glides), "missing glide OTO")
        for ref in glide_refs:
            glide = glides[int(ref["noteIndex"])]
            phone = req["phones"][int(ref["phoneIndex"])]
            idx = segments.index(glide)
            require(idx and glide["type"] == 3 and glide["phoneCount"] == 1 and
                    segments[idx-1]["phoneme"] == glide["phoneme"] and
                    glide["beatMs"] == glide["positionMs"] == phone["positionMs"] and
                    glide["noteIndex"] == phone["noteIndex"] and phone["isNucleus"] and
                    ref["alias"] == phone["otoAlias"] == phone["phoneme"] and
                    ref["file"] == phone["otoFile"] and int(ref["pitch"]) == phone["otoPitch"] and
                    float(ref["offsetMs"]) == phone["otoOffsetMs"] and
                    float(ref["cutoffMs"]) == phone["otoCutoffMs"], ("invalid glide", ref))
        references = [r for r in references if int(r["noteIndex"]) not in glides]
    heads = [s for s in plan["segments"] if s["type"] == 2]
    require(all("consonantMs" not in s for s in segments if s["type"] != 2), "extra onset on rest/slur")
    slurs = [s["noteIndex"] for s in plan["segments"] if s["type"] == 3]
    require(slurs == [int(v) for row in mapping for v in row["continuationNotes"].split(",") if v],
            "missing or repeated slur")
    require(len(mapping) == len(heads) == meta["tifaGroups"], "one onset per sung syllable")
    for k in ("source", "output"):
        times = [a[k] for a in warp["anchors"]]
        require(all(b > a for a, b in zip(times, times[1:])), "nonmonotone " + k)
    require(len(warp["warnings"]) == meta["warpWarnings"], "warning count")
    def anchor(target, source):
        return any(abs(a["output"] - target) < 1e-9 and abs(a["source"] - source) < 1e-9
                   for a in warp["anchors"])

    pairs = 0
    for row, head, ref, group in zip(mapping, heads, references, warp["groups"], strict=True):
        require(row["noteIndex"] == ref["noteIndex"] == str(head["noteIndex"]), "note mismatch")
        phone = req["phones"][int(ref["phoneIndex"])]
        require(phone["isNucleus"] and row["referenceFile"] == ref["file"] == phone["otoFile"]
                and row["referenceAlias"] == ref["alias"] == (phone.get("otoAlias") or phone["phoneme"])
                and float(row["referenceOffsetMs"]) == float(ref["offsetMs"]) == phone["otoOffsetMs"]
                and float(row["referenceCutoffMs"]) == float(ref["cutoffMs"]) == phone["otoCutoffMs"]
                and int(row["referencePitch"]) == int(ref["pitch"]) ==
                (phone["otoPitch"] if phone.get("otoPitch") is not None else head["pitch"])
                and row["referencePhoneIndex"] == ref["phoneIndex"], "wrong OTO nucleus")
        require(row["scoreToken"] == head["phoneme"] and row["phones"] == group["phones"],
                "wrong TIFA group")
        require(group["vowelAnchor"] and not group["skipped"], "missing beat anchor")
        beat = (phone["positionMs"] - origin) / 1000
        require(head["beatTick"] == phone["positionTick"] and head["beatMs"] == phone["positionMs"]
                and abs(float(row["targetBeatAbsMs"]) - phone["positionMs"]) < 1e-8
                and abs(float(row["outputV_s"]) - beat) < 1e-8 and abs(group["targetBeat"] - beat) < 1e-8
                and anchor(beat, group["sourceV"]), "beat mismatch")
        index = int(ref["phoneIndex"])
        if not index and head.get("extraDraftFrames") and group["phones"].startswith("q "):
            require(phone["isOverridden"] and phone["otoPhonetic"].startswith("- q") and
                    phone["otoAlias"] == phone["otoPhonetic"] + phone["otoSuffix"] and
                    head["extraDraftFrames"] == round(req["leadingMs"]/20) and
                    group["consonantAnchor"] and "targetC" not in group, "invalid aspirated onset")
            # A phoneme label alone cannot rule out an elided initial. Check
            # for at least 20 ms of audible frication followed by a vowel.
            for signal, rate, at in ((np.fromfile(root/"draft/pcm.f32", "<f4"), 24000,
                                      float(row["sourceV_raw_s"])),
                                     (np.frombuffer(raw, "<f4"), 44100, beat)):
                burst = 0
                for i in range(2, 9):
                    left = round(rate * (at - i * .01))
                    if left < 0:
                        continue
                    frame = signal[left:left + rate//100].astype(float)
                    spectrum = np.abs(np.fft.rfft(frame * np.hanning(len(frame))))**2
                    if np.mean(frame**2) > 1e-5 and spectrum[35:].sum() > .5 * spectrum.sum():
                        burst += 1
                vowel = signal[round(rate*(at+.01)):round(rate*(at+.05))]
                require(burst >= 2 and np.mean(vowel**2) > 1e-4, ("missing q or vowel", rate))
        if "quietPrefixSeconds" in group:
            cut = round(group["quietPrefixSeconds"] * 24000)
            v = round(float(row["sourceV_raw_s"]) * 24000)
            draft = np.fromfile(root/"draft/pcm.f32", "<f4").astype(float)
            require(not index and phone["isOverridden"] and phone["otoAlias"] == phone["phoneme"]
                    and phone["otoPhonetic"].endswith("_L") and group["phones"].startswith("zh ")
                    and phone["rawPhoneme"] == "- " + phone["otoPhonetic"][:-2] + phone["otoSuffix"]
                    and phone["leadingMs"] == phone["preutterMs"] == phone["otoPreutterMs"] == req["leadingMs"]
                    and group["startsAtLayoutEdge"] and float(row["sourceC_raw_s"]) == 0
                    and 240 < cut <= 960 and anchor(0, group["sourceV"]-beat), "initial long CV")
            require(np.abs(draft[:cut]).max() < .032 and np.mean(draft[:cut]**2) < 1e-4
                    and np.mean(draft[cut-120:cut+240]**2) < 1e-5
                    and np.mean(draft[v:v+480]**2) > 1e-3, "unverified initial closure")
            # Check for a separate retained high-frequency burst by FFT.
            burst = draft[cut+240:v]
            power = np.abs(np.fft.rfft(burst * np.hanning(len(burst))))**2
            require(np.mean(burst**2) > 1e-4 and power[np.fft.rfftfreq(len(burst),1/24000)>3000].sum()
                    > .5 * power.sum(), "no retained burst")
        if "vowelAttackSeconds" in group:
            lead = group["vowelAttackSeconds"]
            require(group["phones"] == "a" and phone["otoPhonetic"] in ("a a","a_L")
                    and .020 <= lead <= .080 and not group["repeatRisk"] and "targetC" not in group
                    and float(row["sourceC_raw_s"]) == float(row["sourceV_raw_s"])
                    and math.isclose(group["sourceV"]-group["sourceC"], lead, abs_tol=1e-9)
                    and anchor(group["outputConsonant"], group["sourceC"]), "invalid vowel attack")
            # Independent RMS checks on the untouched draft and final PCM.
            for audio, rate, marker in [(np.fromfile(root/"draft/pcm.f32", "<f4"), 24000,
                                         float(row["sourceV_raw_s"])),
                                        (np.frombuffer(raw, "<f4"), 44100, beat)]:
                def db(offset):
                    center = (marker+offset/1000)*rate
                    x = audio[round(center-rate*.01):round(center+rate*.01)].astype(float)
                    return 10*math.log10(1e-12+np.mean(x*x))
                low, t = min((db(j), j) for j in range(-100, 1, 5))
                before = max(db(j) for j in range(t-80,t,5))
                after = max(db(j) for j in range(0,81,5))
                expected = -lead*1000 if rate == 24000 else (group["outputConsonant"]-beat)*1000
                require(abs(t-expected) <= (1e-5 if rate == 24000 else 15)
                        and before-low >= (3 if rate == 24000 else 1)
                        and after-low >= (6 if rate == 24000 else 3), ("missing vowel rise", rate, t, low, before, after))
        if "shortenedOtoMs" in group:
            require(index == 0 and phone["leadingMs"] == phone["preutterMs"] == req["leadingMs"]
                    and phone["positionTick"] == 0 and phone["positionMs"] == req["positionMs"]
                    and phone["otoPreutterMs"] == group["shortenedOtoMs"] and group["startsAtLayoutEdge"]
                    and phone["otoAlias"] == phone["phoneme"] and float(row["sourceC_raw_s"]) == 0
                    and anchor(0, group["sourceC"]), "unverified first OTO")
        prev = req["phones"][index - 1] if index else None
        split = "consonantNoteIndex" in head
        if split:
            owner = next(n for n in req["notes"] if n["noteIndex"] == head["consonantNoteIndex"])
            require(prev and prev["noteIndex"] == owner["noteIndex"] != phone["noteIndex"] and
                    owner["scoreTokenSource"] == "cvvcex-vc" and not owner["scoreToken"] and
                    prev["isNucleus"] and prev["phoneme"] == prev["otoAlias"] == head["hostPhoneme"] and
                    prev["rawPositionTick"] == owner["positionTick"] and head["phoneCount"] == 2 and
                    prev["endMs"] == phone["positionMs"], "invalid separate VC")
        first = prev if prev and (split or prev["noteIndex"] == phone["noteIndex"]) else phone
        if first is not phone:
            onset = (first["positionMs"] - origin) / 1000
            require(first["rawPositionTick"] < phone["rawPositionTick"] and
                    first["endTick"] == phone["positionTick"] and first["isNucleus"] == split and
                    head["positionTick"] == first["positionTick"] and
                    head["consonantMs"] == head["positionMs"] == first["positionMs"] and
                    abs(float(row["targetOnsetAbsMs"]) - first["positionMs"]) < 1e-8 and
                    group["consonantAnchor"] and abs(group["targetC"] - onset) < 1e-9 and
                    abs(group["outputConsonant"] - onset) < 1e-9 and
                    abs(float(row["outputC_s"]) - onset) < 1e-8 and
                    anchor(onset, group["sourceC"]), ("VC line mismatch", head["noteIndex"]))
            pairs += 1
        else:
            require("consonantMs" not in head and "targetC" not in group, "invented C line")
        delta = phone.get("appliedPreutterDeltaMs", 0) if phone is not first else 0
        paired = bool(delta and first.get("appliedPreutterDeltaMs", 0))
        require(paired == head.get("pairedPreutter", False) == group.get("pairedPreutter", False),
                "paired VC/CV control")
        require(delta == head.get("internalPreutterDeltaMs", 0) == group.get("internalPreutterDeltaMs", 0)
                and abs(float(row.get("internalPreutterDeltaMs", 0)) - delta) < 1e-8, "manual timing")
    result = dict(phrase=req["phraseHash"], samples=len(samples), steps=meta["steps"],
                  alpha=meta["warpAlpha"], groups=len(heads), pairs=pairs, slurs=slurs,
                  f0Frames=len(f0), maxF0ErrorHz=max(errors), peak=max(map(abs, samples)))
    if windows:
        result["silentWindows"] = windows
    if event_samples:
        result.update(recordedSamples=event_samples, recordedEvents=meta["recordedEvents"],
                      checkedSource=bank is not None)
    if breath:
        result.update(recordedSamples=len(breath)//4, recordedStart=at, checkedSource=bank is not None)
    if release:
        result.update(recordedSamples=len(release)//4, recordedStart=at, checkedSource=bank is not None,
                      releaseSkipSamples=meta["releaseSkipSamples"], releaseKind=plan["recordedRelease"]["kind"])
    if recheck:
        require(not no_singing, "nonsinging phrases have no TIFA groups")
        aligned = load(align / "render-tifa.json")
        require(aligned["jump_diagnostics"]["span_order_monotone"], "nonmonotone recheck")
        tokens = aligned["tokens"]
        require([t["label"] for t in tokens] == [p for r in mapping for p in r["phones"].split()],
                "unexpected recheck labels")
        result["zeroWidth"] = aligned["jump_diagnostics"]["zero_width_tokens"]
        result["consonantErrorMs"] = [
            round(1000 * (min(t["onset"] for t in tokens if t["source_group"] == int(r["group"]))
                          - group["targetC"]), 3) if "targetC" in group else None
            for r, group in zip(mapping, warp["groups"], strict=True)]
        result["vowelErrorMs"] = [
            round(1000 * (max(t["onset"] for t in tokens if t["source_group"] == int(r["group"]))
                          - float(r["targetBeatLayout_s"])), 3) for r in mapping]
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("request", type=Path)
    parser.add_argument("render_dir", type=Path)
    parser.add_argument("--recheck", action="store_true", help="read align/render-tifa.json")
    parser.add_argument("--bank", type=Path, help="also compare the recorded breath with its mono PCM16 source")
    args = parser.parse_args()
    print(json.dumps(check(args.request, args.render_dir, args.recheck, args.bank)))
