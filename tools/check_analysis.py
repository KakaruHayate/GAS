# SPDX-License-Identifier: MPL-2.0
"""Independent waveform/front-end comparisons against libastraf0 CLI and AeroSep ONNX."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np
import onnxruntime as ort
from scipy.signal import resample_poly
from scipy.signal.windows import hann


def spectrum(x, size, width, hop):
    window = np.pad(hann(width, sym=False), (size-width)//2)
    padded = np.pad(x, size//2, mode="reflect")
    frames = np.lib.stride_tricks.sliding_window_view(padded, size)[::hop]
    return np.fft.rfft(frames * window).T.astype("<c8")


def inverse(spec, length):
    window = np.pad(hann(1920, sym=False), 64)
    signal = np.zeros(length+2048)
    energy = np.zeros_like(signal)
    for t, row in enumerate(np.fft.irfft(spec.T)):
        span = slice(t*480, t*480+2048)
        signal[span] += row * window
        energy[span] += window**2
    return signal[1024:1024+length]/energy[1024:1024+length]


def mel_filters():
    step = np.log(6.4)/27
    m = np.linspace(.3, 15+np.log(8)/step, 130)
    edges = np.where(m < 15, m*200/3, 1000*np.exp((m-15)*step))
    ramps = np.subtract.outer(edges, np.fft.rfftfreq(1024, 1/16000))
    delta = np.diff(edges)[:, None]
    slopes = np.minimum(-ramps[:-2]/delta[:-1], ramps[2:]/delta[1:])
    return (np.maximum(slopes, 0)*2/(delta[1:]+delta[:-1])).astype("<f4")


def reference_chunk(session, x, f0):
    z = spectrum(x, 2048, 1920, 480)
    frames = z.shape[1]
    pad = -frames % 4
    assert len(f0) == frames
    spec = np.pad(z[:-1], ((0, 0), (0, pad)))[None]
    hz = np.pad(f0, (0, pad))
    re, im = session.run(None, dict(spec_re=spec.real, spec_im=spec.imag, f0_100hz=hz[None]))
    h = np.zeros_like(z)
    h[:-1] = z[:-1] * (re+1j*im)[0, :, :frames]
    return inverse(h, len(x))


def check_chunks(gas, a, d, session):
    # A two-chunk boundary plus one sample forces the smallest final block.
    t = np.arange(372001) / 48000
    f = 190 + 45*np.sin(2*np.pi*1.73*t)
    y = (.15*np.sin(2*np.pi*np.cumsum(f)/48000)).astype("<f4")
    y += np.random.default_rng(71).normal(0, .012, len(y)).astype("<f4")
    y.tofile(d/"long")
    for guided in (False, True):
        hz = f[::480].astype("<f4") if guided else np.zeros(len(y)//480+1, "<f4")
        hz[389:394] = 0
        hz.tofile(d/"guide")
        gas("aerosep", a.aero, d/"long", 48000, d, *([d/"guide"] if guided else []))
        ref = np.zeros(len(y))
        weight = np.zeros_like(ref)
        for start in (0, 180000, 360000):
            sl = slice(start, start+192000)
            count = len(y[sl])
            i = start//480
            local = reference_chunk(session, y[sl], hz[i:i+count//480+1])
            window = np.ones(count)
            if start:
                window[:12000] = np.linspace(0, 1, 12000)
            if start+count < len(y):
                window[-12000:] = np.linspace(1, 0, 12000)
            ref[sl] += local*window
            weight[sl] += window
        np.testing.assert_allclose(weight, 1)
        harm, noise = [np.fromfile(d/f"{name}.f32", "<f4") for name in ("harmonic", "noise")]
        np.testing.assert_allclose(harm, ref, atol=2.e-5, rtol=1.e-4)
        np.testing.assert_allclose(harm+noise, y, atol=3.e-8, rtol=0)
        print("AeroSep 3 chunks", guided, "max harmonic / sum error", abs(harm-ref).max(),
              abs(harm+noise-y).max())


def check_edges(gas, a, d):
    for n in (1, 2, 159, 160, 161, 511, 512, 513):
        x = (.05*np.cos(np.arange(n)*.12)).astype("<f4")
        x.tofile(d/"short")
        gas("astraf0", a.astra, d/"short", ".06", d)
        s = spectrum(x, 1024, 1024, 160)
        mel = np.log(np.maximum(mel_filters() @ np.sqrt(np.abs(s)**2 + 1e-6), 1e-5)).T
        mel.astype("<f4").tofile(d/"mel")
        ref = subprocess.check_output([a.cli, a.astra, d/"mel", "0.06", "1"], timeout=60)
        expected = np.loadtxt(ref.splitlines(), delimiter=",", skiprows=1, ndmin=2)
        f0 = np.fromfile(d/"f0.f32", "<f4")
        conf = np.fromfile(d/"confidence.f32", "<f4")
        assert len(f0) == n//160+1 and np.array_equal(conf <= .06, f0 == 0)
        np.testing.assert_allclose(f0, expected[:, 1], atol=.01, rtol=1.e-5)
        np.testing.assert_allclose(conf, expected[:, 2], atol=1.e-4)
        gas("aerosep", a.aero, d/"short", 16000, d, "--astraf0", d/"f0.f32")
        h, r = [np.fromfile(d/f"{name}.f32", "<f4") for name in ("harmonic", "noise")]
        np.testing.assert_allclose(h+r, x, atol=3.e-8, rtol=0)
    for rate in (24000, 44100, 48000):
        for n in (rate//10-1, rate//10, rate//10+1):
            x = (.2*np.sin(np.arange(n)*2*np.pi*280/rate)).astype("<f4")
            x.tofile(d/"clip")
            gas("resample", d/"clip", rate, 16000, d/"resampled")
            gas("astraf0", a.astra, d/"resampled", ".06", d)
            f0 = np.fromfile(d/"f0.f32", "<f4")
            k = ((n*48000+rate-1)//rate)//480 + 1
            assert len(f0) == k + int(n == rate//10-1)
            gas("aerosep", a.aero, d/"clip", rate, d, "--astraf0", d/"f0.f32")
            harm = (d/"harmonic.f32").read_bytes()
            f0[:k].tofile(d/"grid")
            gas("aerosep", a.aero, d/"clip", rate, d, d/"grid")
            assert harm == (d/"harmonic.f32").read_bytes() and len(harm) == 4*n
            if k != len(f0):
                gas("aerosep", a.aero, d/"clip", rate, d, d/"f0.f32", fail=True)
                gas("aerosep", a.aero, d/"clip", rate, d, "--astraf0", d/"grid", fail=True)
                f0[-1] = np.nan
                f0.tofile(d/"invalid")
                gas("aerosep", a.aero, d/"clip", rate, d, "--astraf0", d/"invalid", fail=True)
    for invalid in ([], [np.nan], [np.inf]):
        np.asarray(invalid, "<f4").tofile(d/"invalid")
        gas("astraf0", a.astra, d/"invalid", ".06", d, fail=True)
        gas("aerosep", a.aero, d/"invalid", 48000, d, fail=True)
    gas("aerosep", a.aero, d/"clip", "48000x", d, fail=True)
    print("short inputs, exact grids, resampling endpoints and malformed guides PASS")


def check(a, d):
    ini = d / "settings.ini"
    ini.write_text("version=1\nsteps=2\nrmvpe_threshold=0.03\n", encoding="ascii")

    def gas(*args, fail=False):
        p = subprocess.run([a.gas, *map(str, args)], capture_output=True, encoding="utf-8",
                           env=dict(os.environ, GAS_SETTINGS_FILE=str(ini)), timeout=120)
        if p.returncode != int(fail):
            raise ValueError((args, p.returncode, p.stderr))
        return p.stdout

    params = json.loads(gas("params"))
    assert params["steps"] == 2 and params["astraf0_threshold"] == .06
    gas("params", "astraf0_threshold=nan", fail=True)
    gas("params", "rmvpe_threshold=0.03", fail=True)
    t = np.arange(16213) / 16000
    x = (.15*np.sin(2*np.pi*220*t) + .03*np.sin(2*np.pi*440*t)).astype("<f4")
    x[:2000] = x[-1450:] = 0
    x.tofile(d/"x")
    s = spectrum(x, 1024, 1024, 160)
    basis = mel_filters()
    mel = np.log(np.maximum(basis @ np.sqrt(np.abs(s)**2 + 1e-6), 1e-5)).T
    mel.astype("<f4").tofile(d/"mel")
    ref = subprocess.check_output([a.cli, a.astra, d/"mel", "0.06", "1"], timeout=60)
    expected = np.loadtxt(ref.splitlines(), delimiter=",", skiprows=1)
    gas("astraf0", a.astra, d/"x", ".06", d)
    f0 = np.fromfile(d/"f0.f32", "<f4")
    confidence = np.fromfile(d/"confidence.f32", "<f4")
    uv = np.fromfile(d/"uv.u8", "u1")
    assert len(f0) == len(x)//160+1 and np.array_equal(f0 == 0, uv)
    assert np.array_equal(confidence <= .06, uv) and uv.any() and not uv.all()
    np.testing.assert_allclose(f0, expected[:, 1], atol=.01, rtol=1.e-5)
    np.testing.assert_allclose(confidence, expected[:, 2], atol=1.e-4)
    print("AstraF0", len(f0), "max Hz / confidence error", abs(f0-expected[:, 1]).max(),
          abs(confidence-expected[:, 2]).max())
    gas("astraf0", a.astra, d/"x", "1", d/"off")
    assert not np.fromfile(d/"off/f0.f32", "<f4").any()
    gas("astraf0", a.astra, d/"x", "1x", d, fail=True)
    gas("astraf0", a.aero, d/"x", ".06", d, fail=True)
    session = ort.InferenceSession(str(a.aero), providers=["CPUExecutionProvider"])
    y = resample_poly(x, 3, 1)
    y += np.random.default_rng(27).normal(0, .005, len(y)).astype("<f4")
    y.tofile(d/"y")
    stems = []
    for guided in (False, True):
        ref = reference_chunk(session, y, f0 if guided else np.zeros_like(f0))
        gas("aerosep", a.aero, d/"y", 48000, d, *([d/"f0.f32"] if guided else []))
        harm, noise = [np.fromfile(d/f"{name}.f32", "<f4") for name in ("harmonic", "noise")]
        np.testing.assert_allclose(harm, ref, atol=2.e-5, rtol=1.e-4)
        np.testing.assert_allclose(harm+noise, y, atol=3.e-8, rtol=0)
        print("AeroSep", guided, "max harmonic / sum error", abs(harm-ref).max(), abs(harm+noise-y).max())
        stems.append(harm)
    assert not np.array_equal(*stems)
    for rate in (24000, 44100):
        gas("aerosep", a.aero, d/"x", rate, d)
        h, n = [np.fromfile(d/f"{name}.f32", "<f4") for name in ("harmonic", "noise")]
        np.testing.assert_allclose(h+n, x, atol=3.e-8, rtol=0)
    gas("aerosep", a.aero, d/"x", 48000, d, d/"f0.f32", fail=True)
    print("config, thresholds, resampled lengths and rejection controls PASS")
    check_edges(gas, a, d)
    check_chunks(gas, a, d, session)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("gas", "astra", "cli", "aero"):
        parser.add_argument(name, type=Path)
    with tempfile.TemporaryDirectory() as tmp:
        check(parser.parse_args(), Path(tmp))
