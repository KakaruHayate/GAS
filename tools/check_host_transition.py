# SPDX-License-Identifier: MPL-2.0
"""Probe F0 timing independently of TIFA, and compare to an actual slur.

The six isolated sweeps use one stationary vowel spectrum. No results or
corrected pitch values are written back to a host request, render or model.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np

from check_host_f0 import measure
from check_host_render import load, pitch_at, require


RATE = 44100
HOP = 512


def local_pitch(pcm, t, low, high):
    """20 ms normalized waveform autocorrelation near a known pitch range."""
    center = round(t * RATE)
    x = np.array(pcm[center-441:center+441], dtype=float, copy=True)
    require(len(x) == 882 and np.isfinite(x).all(), "bad pitch window")
    x -= x.mean()
    energy = np.cumsum(x*x)
    lo, hi = int(RATE / (high * 1.15)), int(RATE / (low * .85))
    require(1 <= lo < hi < len(x)//2, "probe pitch outside supported range")
    lags = np.arange(lo, hi+1)
    denom = np.sqrt(energy[-1-lags] * (energy[-1]-energy[lags-1]) + 1e-20)
    rho = np.correlate(x, x, "full")[len(x)-1+lags] / denom
    i = int(np.argmax(rho))
    if i == 0 or i == len(rho)-1 or rho[i] < .7:
        return np.nan
    a, b, c = rho[i-1:i+2]
    denom = a - 2*b + c
    if abs(denom) < 1e-12:
        return np.nan
    return RATE / (lags[i] + .5*(a-c)/denom)


def crossing(t, hz, low, high, ref):
    middle = np.sqrt(low * high)
    valid = np.isfinite(hz) & (hz > 0)
    times, values = np.asarray(t)[valid], np.log(hz[valid] / middle)
    sign = 1 if high > low else -1
    candidates = []
    for i in range(1, len(times)):
        if sign * values[i-1] <= 0 < sign * values[i] and times[i] - times[i-1] <= .011:
            candidates.append(times[i-1] - values[i-1] * (times[i]-times[i-1]) / (values[i]-values[i-1]))
    require(candidates, "no reliable transition near the probe")
    return 1000 * (min(candidates, key=lambda t: abs(t-ref)) - ref)


def calibrate(args):
    # Alternate direction and starting grid phase. The nominal transition
    # lies halfway between consecutive 512-sample frame centers.
    frames = 240
    positions = np.arange(20, frames, 40)
    bins = np.arange(frames)
    grid = (bins + .5) * HOP / RATE
    hz = np.where(((bins+20)//40) % 2 == 0, 340., 390.)
    t = np.arange(frames * HOP) / RATE
    freq = np.interp(t, grid, hz)
    phase = np.cumsum(freq) * (2*np.pi / RATE)
    analytic = (.15 * np.sin(phase) + .06 * np.sin(2*phase) + .03 * np.sin(3*phase)).astype("<f4")
    mel = np.fromfile(args.calibration_mel, "<f4").reshape(-1, 128)
    require(0 <= args.frame < len(mel), "invalid stationary vowel frame")
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        np.tile(mel[args.frame], (frames, 1)).tofile(d / "mel.f32")
        hz.astype("<f4").tofile(d / "f0.f32")
        child = subprocess.run([args.gas, "pcnsf", args.pcnsf, d/"mel.f32", d/"f0.f32",
                                str(frames), d], capture_output=True, timeout=120)
        require(child.returncode == 0, child.stderr)
        output = np.fromfile(d/"waveform.f32", "<f4")
    require(len(output) == len(analytic), "unexpected pc-nsf length")
    for name, samples in (("analytic", analytic), ("pcnsf", output)):
        estimated = np.asarray(measure(args.gas, args.astraf0, samples.tobytes()))
        times = np.arange(len(estimated)) * .01
        rows = []
        for i in positions:
            ref = i * HOP / RATE
            near = ref + np.arange(-36, 37) / 1000
            local = np.array([local_pitch(samples, s, 340., 390.) for s in near])
            region = np.abs(times-ref) < .05
            rows.append([crossing(near, local, hz[i-1], hz[i], ref),
                         crossing(times[region], estimated[region], hz[i-1], hz[i], ref)])
        print(json.dumps(dict(signal=name, columns=["autocorrelationMs", "astraf0Ms"],
                              errors=np.round(rows, 3).tolist(), median=np.median(rows, axis=0).round(3).tolist())))


def slur(args):
    req = load(args.request)
    plan = load(args.output / "prepared" / "plan.json")
    meta = load(args.output / "host-render.json")
    pcm = np.fromfile(args.output / "render.f32", "<f4")
    require(plan["phraseHash"] == req["phraseHash"] == meta["phraseHash"]
            and len(pcm) == meta["outputSamples"], "stale output")
    origin = req["positionMs"] - req["leadingMs"]
    measured = measure(args.gas, args.astraf0, pcm.tobytes())
    for n in plan["segments"]:
        if n["type"] != 3:
            continue
        beat = n["positionMs"] - origin
        times = np.arange(len(measured)) * 10
        times = times[np.abs(times-beat) < 40]
        wanted = np.array([pitch_at(req, plan["segments"], origin+t) for t in times])
        require(len(wanted) > 2 and min(wanted) > 100, "requires a voiced transition")
        periodic = np.array([local_pitch(pcm, t/1000, min(wanted), max(wanted)) for t in times])
        astraf0 = np.array(measured)[times//10]
        values = np.stack([times, wanted, periodic, astraf0], axis=1).round(3)
        print(json.dumps(dict(note=n["noteIndex"], beatMs=round(beat, 3),
                              columns=["timeMs", "targetHz", "autocorrelationHz", "astraf0Hz"],
                              values=[[x if np.isfinite(x) else None for x in row] for row in values]),
                         allow_nan=False))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("gas", "astraf0"):
        parser.add_argument(arg, type=Path)
    tasks = parser.add_subparsers(dest="task", required=True)
    probe = tasks.add_parser("calibrate")
    probe.add_argument("pcnsf", type=Path)
    probe.add_argument("calibration_mel", type=Path)
    probe.add_argument("frame", type=int)
    voice = tasks.add_parser("slur")
    voice.add_argument("request", type=Path)
    voice.add_argument("output", type=Path)
    args = parser.parse_args()
    (calibrate if args.task == "calibrate" else slur)(args)
