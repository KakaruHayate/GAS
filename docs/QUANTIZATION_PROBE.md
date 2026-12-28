# GAS DiT 精度/量化试验记录

日期：2026-12-25\
范围：MeanFlow `model-mf.pt`（SHA-256 `99a8e26e…`）的短语 2，固定噪声/条件，4 步、`cfg=0`，F32 或量化权重的 `replay gpu` 对 F32 GGUF 的同输入输出。用于决定 M1.1 的首个候选权重；不是听感结论，也不是全 8 句量化验证。

## 结论

- **Q8_0 不进入候选**。即使只量化部分大矩阵，4 步后的 Mel 数值仍接近但 PCM 已明显偏离 F32；整组/仅 FFN/仅 attention 的 PCM 余弦均低于 0.986，最大误差 0.375–0.741。Q8 的 Mel 余弦虽高，不能替代波形对拍。
- **F32 仍是精度基线**（`dit-f32.gguf`，1,774,469,024 B，195 个 F32 tensor）。
- **Loxi 推荐精度是 selective F16**：只把 `cond_mlp` / `mel_mlp` / `mel_out_mlp` 与每层 attention/FFN 投影权重转 F16；`diff_step_mlp`、`interval.weight`、各自适应范数 `to_weight`、所有 bias 保持 F32。实际导出为 **94 个 F16 + 101 个 F32 tensor**（`dit-f16.gguf`，1,000,620,032 B）。GPU 原生结果与“按同一集合 half 权重后再用 F32 激活推理”的 PyTorch 参考吻合，详见下文；这与 F32 的差异更大，属于选定精度后的数值变化，不能把 F16 与 F32 说成逐字节等价。
- Q4_K 在本机 `gguf.quants.quantize` 抛 `NotImplementedError`（该 Python gguf 版本未实现），未作为候选；导出器与模型加载器已不声明支持 Q4_K。

## Q8_0 / 非 Loxi 全矩阵 F16 的初筛数据

文件在 `.local/mf-quant/`；结果汇总在 `.local/mf-quant/q8-f16-all-metrics.json`。每行的 baseline 是 `.local/mf/native/replay-gpu-4`（F32 MeanFlow，同一冻结输入）。

| 候选 | 量化/半精度范围 | GGUF 字节 | Mel maxabs | PCM maxabs | PCM RMSE | PCM 余弦 |
|---|---|---:|---:|---:|---:|---:|
| Q8_0 全部 eligible | 除 `to_weight`/`interval` 外全部矩阵 | 613,236,736 | 0.08412 | 0.74118 | 0.06069 | 0.867729 |
| Q8_0 仅 layers | 22 层的 qkv/o/gate_up/down | 690,241,536 | 0.02762 | 0.42206 | 0.03244 | 0.962332 |
| Q8_0 仅 attention | 22 层的 qkv/o | 1,503,412,224 | 0.18470 | 0.39811 | 0.03203 | 0.963402 |
| Q8_0 仅 FFN | 22 层的 gate_up/down | 961,298,432 | 0.11783 | 0.37531 | 0.02009 | 0.985555 |
| F16 全矩阵（非推荐集合，作废） | 除 `to_weight`/`interval` 外全部矩阵，含 `diff_step_mlp` | 983,842,816 | 0.00557 | 0.01481 | 0.000987 | 0.999965 |

Q8_0 的 Mel cosine 为 0.999978（全量），但同一输出经 Vocos 后 PCM 明显偏离；部分量化也不能救回波形质量。表中所有数值都是有限值；Q8 单句即出现大偏差，故没有继续做低比特 Q4 或 Q8 八句。

## Loxi selective F16

依据（由 MeanFlow 并行会话核对 Loxi Studio engine）：

- `studio/profiles.py` 的 `cuda_profile()` 对 MeanFlow 选 `CUDA · FP16 标准`；
- `engine/soulxsinger/models/weight_only.py::prepare_half` 仅转换三组条件/输入输出投影与每层 attention/FFN 投影；时间/区间块 `diff_step_mlp`、`interval.weight`、自适应范数 `to_weight` 与 bias 保持 F32。
- 导出：`tools/export_score.py --quant f16` 按该集合写入；写后逐 tensor 回读校验类型与字节。模型文件在 `.local/mf-f16/models/dit-f16.gguf`，SHA-256 `a9f99603…`，manifest 在 `.local/mf-f16/manifest.json`。

| 对照 | 输出 | maxabs | MAE | RMSE | cosine |
|---|---|---:|---:|---:|---:|
| selective-F16 GPU 原生 vs F32 原生 GPU（同输入） | Mel | 4.624e-3 | 1.130e-4 | 1.800e-4 | 0.9999999835 |
| 同上 | PCM | 1.865e-2 | 4.502e-4 | 1.049e-3 | 0.99996055 |
| selective-F16 GPU 原生 vs PyTorch selective-half 参考 | Mel | 2.546e-4 | 4.535e-6 | 8.077e-6 | 0.99999999997 |
| 同上 | 首步 velocity | 3.242e-5 | 4.524e-6 | 5.760e-6 | 0.99999999999 |
| selective-F16 CPU 原生 vs 同一 PyTorch 参考 | Mel | 1.225e-2 | 1.879e-4 | 3.827e-4 | 0.9999999260 |

GPU 原生对“selective-half 权重 + F32 激活”的参考接近对拍；CPU 的 F16 权重执行路径与 GPU/参考差异较大，因此在 CPU fallback 上是否发布 F16 权重需单独决策或继续验。该表覆盖短语 2 的 4 步；后续完整 1/2/4/8 步及八句 4 步见 `.local/mf-f16/validation.json`、`.local/mf-f16/all_phrases.json`：八句对 native F32 的 Mel max 最大 4.61e-3、PCM max 最大 3.90e-2、最低 PCM 余弦 0.999947659，仍未有主观听审。

完整 1/2/4/8 步的 `replay` 与 `draft` 在 `.local/mf-f16/validation.json`：GPU `replay` 对 W-only 参考 Mel max 最大 2.55e-4、RMSE 最大 8.08e-6；GPU `draft` PCM max 最大 5.33e-3，4/4 次同进程 GPU 重放的 Mel SHA-256 全部相同（1 个唯一值）。CPU `draft` PCM max 0.0396–0.3515，差异明显，因此 selective-F16 只适合作为 GPU 路径候选，CPU 回退应继续使用 F32 权重；这进一步说明 GGML 的 F16 权重执行不能直接按 Loxi CUDA 的 F16 autocast 等价处理。

### Loxi 实际 `use_fp16=True` 参考的注意事项

另一个参考按 Loxi engine 的 `use_fp16=True`（CUDA autocast）录制，产物在 `.local/mf-f16/golden_loxi_cuda_fp16`。它本身与全 F32 参考差得更大：4 步 full 的 Mel maxabs 7.697e-3、PCM maxabs 0.4607、PCM cosine 0.99113；1 步 PCM cosine 仅 0.92666。GGML selective-F16 GPU 原生对这组 CUDA-FP16 参考的 4 步 full 差异为 Mel maxabs 9.20e-3、PCM maxabs 0.4606、PCM cosine 0.99119。也就是说 **GGML 的“F16 权重 + F32 激活”与权重 half-round 的 W-only 参考接近，但不等于 Loxi CUDA 的 F16 autocast 输出**。是否需要在 GGML 中复现 F16 激活/归约尚未决定；不能把 `--quant f16` 冒充与 Loxi CUDA 数值等价。

## 可复现产物与命令

- 原生侧支持 `--dit FILE` 显式选择权重；`--quant {f32,f16,q8_0}` 导出候选（默认 f32，保持旧路径不变）。
- 单句：`.local\build\Release\gas.exe replay gpu .local\mf-f16\models --steps 4 --cfg 0 --dit .local\mf-f16\models\dit-f16.gguf .local\m1\in\2 OUTPUT`。
- Q8 初筛产物：`.local/mf-quant/{q8_0,q8_layers,q8_attn,q8_ffn}/probe`；全矩阵 F16 初筛：`.local/mf-quant/f16/probe-gpu` 与 `probe-cpu`；selective F16：`.local/mf-f16/native/replay-{gpu,cpu}-4`。
- 所有模型、参考 tensor 与中间文件都在 `.local/`（Git 忽略），不纳入公开仓库。
