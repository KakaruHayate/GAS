# SPDX-License-Identifier: MPL-2.0
"""Build a private, self-contained listening page from a verified HostRoll lines run."""
import argparse
import base64
import io
from pathlib import Path
import wave

import numpy as np
from PIL import Image

from check_host_render import load, require


RATE = 44100
LEFT, RIGHT = 2600, 3400  # project milliseconds, same interval in every clip


def encode(buffer):
    return base64.b64encode(buffer.getvalue()).decode("ascii")


def clip(pcm, start):
    first, last = (round(t * RATE / 1000) - start for t in (LEFT, RIGHT))
    require(0 < first < last < len(pcm), "selected window lies outside render")
    out = io.BytesIO()
    with wave.open(out, "wb") as wav:
        wav.setparams((1, 2, RATE, 0, "NONE", ""))
        wav.writeframes(np.rint(np.clip(pcm[first:last], -1, 1) * 32767).astype("<i2").tobytes())
    return encode(out)


def spectrum(pcm, start):
    # All panels use the same absolute dB scale and the same sample centers.
    centers = np.rint((np.arange(LEFT, RIGHT) + .5) * RATE / 1000).astype(int) - start
    frames = pcm[centers[:, None] + np.arange(-512, 512)]
    window = np.hanning(1024)
    mag = np.abs(np.fft.rfft(frames * window, 2048)) * (2 / window.sum())
    db = 20 * np.log10(np.maximum(mag[:, :373], 1e-8))
    colors = np.array([[8, 15, 34], [22, 52, 97], [22, 116, 153], [70, 194, 185],
                       [238, 217, 128], [255, 248, 215]])
    rgb = np.stack([np.interp(db, np.linspace(-96, -20, len(colors)), c) for c in colors.T], -1)
    out = io.BytesIO()
    Image.fromarray(rgb.transpose(1, 0, 2)[::-1].astype("uint8")).save(out, format="PNG")
    return encode(out)


def panel(root, name, label, result):
    base = root / name
    meta = load(base / "host-render.json")
    require(meta["phraseHash"] == result["phrase"] and meta["timingVersion"] == 2, "stale render")
    start = meta["startSample"]
    pcm = np.fromfile(base / "render.f32", dtype="<f4")
    require(len(pcm) == result["samples"] and np.isfinite(pcm).all(), "invalid PCM")
    lines = []
    values = []
    for letter, key, error in (("C", "cMs", "consonantErrorMs"), ("V", "vMs", "vowelErrorMs")):
        t, delta = result[key], result[error][1]
        values.append(f"<b>{letter}</b> {t:.3f} ms <small>复测 {delta:+.1f} ms</small>")
        x = 100 * (t - LEFT) / (RIGHT - LEFT)
        measured = 100 * (t + delta - LEFT) / (RIGHT - LEFT)
        require(0 < x < 100 and 0 < measured < 100, "boundary outside plot")
        lines.append(f'<i style="left:{x}%"><em>{letter}</em></i>'
                     f'<i class="measured" style="left:{measured}%"></i>')
    ticks = "".join(f"<span>{v}</span>" for v in range(LEFT, RIGHT + 1, 100))
    return f"""<article>
      <header><h2>{label}</h2><audio controls preload="none" src="data:audio/wav;base64,{clip(pcm, start)}"></audio></header>
      <div class="values">{"".join(f'<span>{v}</span>' for v in values)}</div>
      <div class="plot"><img alt="{label}，0 至 8 kHz 频谱" src="data:image/png;base64,{spectrum(pcm, start)}">
        {''.join(lines)}<div class="axis">{ticks}</div></div>
    </article>"""


def build(run, path):
    root = run / "renders"
    results = load(root / "report.json")["renders"]
    cases = [("initial", "原始位置"), ("c-only", "只拖辅音"), ("v-only", "只拖元音"), ("edited", "两条都拖")]
    cards = "".join(panel(root, key, title, results[key]) for key, title in cases)
    page = """<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>音素红线试听 · 栀子「好」</title>
<style>
*{box-sizing:border-box}body{background:#f4f6fa;color:#192642;font:15px/1.6 system-ui,sans-serif;margin:0}
main{max-width:1400px;margin:auto;padding:24px}h1,h2,p{margin:0 0 8px}h1{font-size:27px}h2{font-size:18px}
section{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,540px),1fr));gap:16px;margin:16px 0}
article{background:white;padding:18px 20px 30px;border:1px solid #dbe2eb;border-radius:14px;min-width:0}
header,.values,.axis{display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:6px}
audio{height:34px;width:min(100%,295px)}.values{margin:12px 0;font-variant-numeric:tabular-nums}
small,footer{color:#51647c}b{color:#aa223c;margin-right:4px}.plot{position:relative}
img{width:100%;height:190px;display:block}.axis{position:absolute;top:100%;width:100%;font:11px monospace}
i{position:absolute;top:0;height:100%;border-left:2px solid #ff425d}
em{position:absolute;left:2px;top:4px;background:#b5193a;color:white;font:700 13px sans-serif;padding:1px 4px}
i.measured{border-left:1px dashed white}#toggle:not(:checked)~section .measured{display:none}
label,input{cursor:pointer}footer{font-size:13px}@media(max-width:560px){main{padding:12px}.axis span:nth-child(even){display:none}}
</style><main><h1>「好」的辅音和元音能否分开移动？</h1>
<p>栀子 · 第一处「你好」 · 工程时间 2600–3400 ms。红实线标记编辑后的目标。C 是辅音起点，V 是元音起点。</p>
<input type="checkbox" id="toggle"><label for="toggle">叠加成品 TIFA 复测位置（白色虚线）</label>
<section>""" + cards + """</section>
<footer>纵轴从下至上为 0–8 kHz，四幅图使用同一色阶。复测偏差为成品 TIFA 时间减去目标时间，正值表示偏晚。
TIFA 受上下文影响，仅供定位。音频截取自同一工程区间，统一转换为 44.1 kHz 单声道 PCM16，未调整增益。人工听感单独记录。</footer>
</main><script>document.querySelectorAll("audio").forEach(a=>a.onplay=()=>{
document.querySelectorAll("audio").forEach(b=>{if(a!==b)b.pause()})})</script></html>"""
    with path.open("x", encoding="utf-8") as f:
        f.write(page)
    print(path, "4 spectrograms and 4 audio clips")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.run, args.output)
