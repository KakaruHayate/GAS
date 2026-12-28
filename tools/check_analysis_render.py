# SPDX-License-Identifier: MPL-2.0
"""Verify the two render44 pitch paths on exact and fractional frame boundaries."""
import argparse
import csv
import json
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np


def check(args, root):
    def run(*cmd, reject=None):
        child = subprocess.run([args.gas, *map(str, cmd)], capture_output=True, encoding="utf-8",
                               env=dict(os.environ, GAS_SETTINGS_FILE=str(root/"none.ini")), timeout=120)
        if child.returncode != int(reject is not None) or (reject and reject not in child.stderr):
            raise ValueError((cmd, child.returncode, child.stderr))

    draft, groups = root/"draft.f32", root/"groups.tsv"
    t = np.arange(23999)/24000
    (.12*np.sin(2*np.pi*260*t)).astype("<f4").tofile(draft)
    groups.write_text("0.12 0.20 0.23\n", encoding="ascii")
    source = len(t)/24000
    # 91 * 512 / 44100 divided by (512 / 44100) rounds slightly above 91.
    samples = 91*512
    duration = samples/44100
    single = root/"single"
    run("render44-astraf0", draft, groups, source, duration, args.astra, args.pcnsf, single)
    manifest = root/"jobs.tsv"
    lines = []
    for delta in (-1, 0, 1):
        job = [f"case{delta}", draft, groups, source, (samples+delta)/44100, root/f"out{delta}"]
        if delta == 1:
            job.append("astraf0_threshold=1")
        lines.append("\t".join(map(str, job)))
    manifest.write_text("\n".join(lines)+"\n", encoding="utf-8")
    run("render44-astraf0-batch", args.astra, args.pcnsf, manifest)
    with (root/"jobs.tsv.report.csv").open(encoding="utf-8-sig") as f:
        rows = list(csv.DictReader(f))
    for delta, row in zip((-1, 0, 1), rows, strict=True):
        out = root/f"out{delta}"
        frames = (samples+delta+511)//512
        meta = json.loads((out/"astraf0_meta.json").read_text())
        assert row["id"] == f"case{delta}" and int(row["crop_samples"]) == samples+delta
        assert int(row["out_frames"]) == meta["out_frames"] == frames
        assert int(row["raw_samples"]) == frames*512 and int(row["warnings"]) == 0
        assert meta["threshold"] == (1 if delta == 1 else .06) and meta["astraf0_frames"] == 101
        hz = np.fromfile(out/"f0.f32", "<f4")
        assert len(hz) == frames and hz.any() == (delta != 1)
        assert (out/"waveform-crop.f32").stat().st_size == (samples+delta)*4
    for path in single.iterdir():
        assert path.read_bytes() == (root/"out0"/path.name).read_bytes(), path.name

    def direct(hz, reject=None):
        hz.astype("<f4").tofile(root/"pitch.f32")
        run("render44", draft, groups, source, duration, root/"pitch.f32", args.pcnsf,
            root/"direct", reject=reject)

    for length in (90, 92):
        direct(np.zeros(length), "Unexpected sample count")
    for value in (-1, np.nan, np.inf):
        bad = np.zeros(91)
        bad[35] = value
        direct(bad, "Invalid pc-nsf f0 at frame 35")
    direct(np.fromfile(single/"f0.f32", "<f4"))
    assert (single/"render44.wav").read_bytes() == (root/"direct/render44.wav").read_bytes()
    print("AstraF0 single/batch and direct F0 agree, 91-hop +/-1 sample, invalid pitch rejection PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("gas", "astra", "pcnsf"):
        parser.add_argument(arg, type=Path)
    with tempfile.TemporaryDirectory() as tmp:
        check(parser.parse_args(), Path(tmp))
