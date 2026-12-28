# MeanFlow selective FP16：对齐 Loxi Studio 的 GPU 推荐精度

日期：2026-12-25\
权重：`model-mf.pt`（SHA-256 `99a8e26efce24b75bca9dcebe3455841d478643da7da0290a903c3cca5fa5d61`）\
前序：[MeanFlow 原生推理接入报告](MEANFLOW_REPORT.md)

## 1. 结论

- Loxi Studio 对 MeanFlow 的 GPU 默认估算档位是 **`CUDA · FP16 标准`**（`full` 才是 `CUDA · FP32 标准`），`worker` 对 CUDA 传 `use_fp16=True`，`configure_precision` 只在 **meanflow + CUDA** 时启用；CPU/MPS 不启用（MPS 有单独可选的混合精度）。
- 按 Loxi `weight_only.prepare_half` 的 **DiT 权重集合**导出并验证了 GGUF：94 个 F16 权重 + 101 个 F32 tensor（含全部 bias），文件从 1,774,469,024 B 降到 **1,000,620,032 B**（−43.6%）。
- 原生 Vulkan 推理（`--dit ...dit-f16.gguf`）与该精度对应的 PyTorch「F16 权重、F32 计算」参考逐项接近：4 步 replay 终 Mel maxabs 2.55e-4 / RMSE 8.1e-6，完整 draft PCM maxabs 1.09e-3 / RMSE 6.3e-5。GPU 4 次重复 Mel 哈希全部相同。
- 相对 F32，4 步 GPU full draft 的 PCM maxabs 约 0.018 / RMSE 1.0e-3；与同权重的 PyTorch 参考几乎一致（不是实现误差）。
- **本实现只量化 DiT GGUF 的权重，condition.onnx（cond_emb/preflow）与 vocos.onnx（含 backbone）仍为 F32，且 MatMul 仍以 F32 计算**。Loxi 真机 FP16 还会把这两部分及激活 autocast 为 FP16，实测其 PCM 相对 F32 的偏差大得多（4 步 maxabs 0.46）；因此本实现是「Loxi 的 DiT 权重选择集」，不是逐 bit 复现 Loxi CUDA autocast。对质量更安全。
- **F16 只建议 GPU 用**：CPU 的 F16 kernel 结果明显更差（4 步 draft PCM maxabs 0.35），CPU 回退应继续用 F32 权重。

## 2. Loxi 源码里的“推荐精度”是什么

- `Loxi Singer Studio/studio/profiles.py`：`cuda_profile()` 对 MeanFlow 返回 `BY_KEY["standard"]` → `"CUDA · FP16 标准"`（`full` = `"CUDA · FP32 标准"`，只在非 MeanFlow 时选）；`worker` 的 `build_singer` 对 `device == "cuda"` 传 `use_fp16=True`；`measure.py` 在 CUDA MeanFlow 下断言 `diag["fp16"] == (device == "cuda" and diag["meanflow"])`。
- `soulxsinger/models/weight_only.py::prepare_half`：只转下列为 FP16（`nn.Module.half()`，weight 与 bias 一起）：
  - `decoder.cond_emb`（在我们的拆分里属于 `condition.onnx`，本次未转）
  - `dit.cond_mlp`、`dit.mel_mlp`、`dit.mel_out_mlp`
  - `dit.layers[*].self_attn.{q,k,v,o}_proj` 与 `mlp.{gate,up,down}_proj`
  - `vocoder.model.backbone`（在我们的拆分里属于 `vocos.onnx`，本次未转）
- 保持 FP32：`diff_step_mlp`、`interval`、所有 adaptive RMSNorm 的 `to_weight`、`norm.to_weight`、以及 vocoder `head`。`llama.py` 对时间/interval embedding 显式 `torch.autocast(..., enabled=False)`；MeanFlow 的 `xt` 累加在 FP32。
- Linear/Conv 的激活在 Loxi CUDA autocast 下也会变 FP16；本引擎保持 F32 MatMul（`GGML_PREC_F32`，Vulkan F16 compute 关闭），只把权重载荷存为 F16，精度高于 Loxi 真机 autocast。

## 3. GGUF 与导出

- `tools/export_score.py --quant f16`：F16 集合按 Loxi 修正为：
  - **F16（94 个 tensor）**：`cond_mlp.{0,2}.weight`、`mel_mlp.{0,2}.weight`、`mel_out_mlp.{0,2}.weight`（3×2=6）与每层 `self_attn.qkv_proj.weight`、`self_attn.o_proj.weight`、`mlp.gate_up_proj.weight`、`mlp.down_proj.weight`（22×4=88）。
  - **F32（101 个 tensor）**：`diff_step_mlp.{0,2}.weight`（此前的通用 F16 误把它们也转了；Loxi 保留 FP32）、`interval.weight`、`norm.to_weight`、每层 `input_layernorm.to_weight` / `post_attention_layernorm.to_weight`、以及全部 bias。
- 产物：`.local/mf-f16/models/dit-f16.gguf`（1,000,620,032 B，SHA-256 `a9f9960367c56a0378b187baae687d4893d852baa3e323b4abae527d019addea`）。metadata：`gas-dit.version=2`、`gas-dit.quantization=f16`；`condition.onnx`/`vocos.onnx` 未改（与 `.local/mf/models` 相同）。
- `src/model.cpp`：矩阵权重允许 `F32/F16/Q8_0` 类型（F16 由 `GGML_TYPE_F16` 读取；bias、norm gate、interval 仍强制 F32）；`src/cli.cpp` 增加 `--dit FILE` 选择 DiT GGUF（默认仍是 `dit-f32.gguf`）。这些是并行量化会话先写入的加载器改动，本会话合入并对齐 F16 集合；不可用的 Q4_K 声明随后已清理。
- 注意：`--quant f16` 仍保留 `diff_step_mlp` 权重为 F32；`--quant q8_0` 仍按原通用集合（精度实测不可接受，见 §5）。

## 4. 对拍

### 4.1 参考

- **W-only 参考**（`.local/mf/reference_f16.py`）：在 Loxi FP32 模型上，把上述 Loxi DiT 半精度模块的 weight 与 bias 做 `float16→float32` 舍入，其余权重保持 F32，整图 F32 前向（无 autocast）。这是本引擎 F16 GGUF 的精确语义参考。condition/vocos 同为 F32。
- **Loxi CUDA FP16 真机参考**（`.local/mf/reference_loxi_cuda_fp16.py`）：`build_model(..., device="cuda", use_fp16=True)`，CUDA autocast，`prepare_half` 全部生效（含 cond_emb、Vocos backbone），注入冻结 phrase2 噪声。
- 所有对拍用 `.local/m1/in/2` 的冻结 `prompt_mel.f32`、`condition.f32`、`noise.f32`；完整参考同时核对 full pipeline。

### 4.2 GPU：原生 F16 vs W-only 参考（最大绝对误差 / RMSE）

| 步数 | replay 终 Mel | replay 首步 velocity | draft 终 Mel | draft PCM |
|---:|---:|---:|---:|---:|
| 1 | 3.41e-5 / 5.88e-6 | 3.41e-5 / 5.88e-6 | 3.43e-5 / 5.90e-6 | 2.57e-3 / 1.59e-4 |
| 2 | 8.70e-5 / 5.92e-6 | 2.86e-5 / 5.69e-6 | 8.53e-5 / 5.86e-6 | 2.87e-3 / 1.27e-4 |
| 4 | 2.55e-4 / 8.08e-6 | 3.24e-5 / 5.76e-6 | 2.47e-4 / 7.96e-6 | 1.09e-3 / 6.30e-5 |
| 8 | 9.68e-5 / 5.79e-6 | 4.01e-5 / 6.04e-6 | 1.01e-4 / 5.77e-6 | 5.33e-3 / 1.04e-4 |

全部 8 次原生 F16 GPU run 退出 0、数组有限。GPU 4 次独立 4 步 replay 的 Mel SHA-256 全部是 `619ef3323c64d178739fc75707760a21f07da9c45370e033dbdd1121bd4defaf`（1 unique / 4）。

### 4.3 同一步数下各精度相对于 F32 golden（短语 2）

| 步数 | 原生 F16 GPU replay Mel | Loxi CUDA FP16 真机 DiT Mel | 原生 F16 GPU draft PCM | Loxi CUDA FP16 真机 full PCM |
|---:|---:|---:|---:|---:|
| 1 | 9.76e-4 | 6.34e-3 | 2.52e-2 | 0.652 |
| 2 | 1.21e-3 | 4.56e-3 | 8.67e-2 | 0.429 |
| 4 | 4.69e-3 | 7.70e-3 | 1.81e-2 | 0.461 |
| 8 | 3.57e-3 | 1.89e-2 | 4.13e-2 | 0.113 |

（单位为 max abs；原生 F16 与对应 W-only 参考对 F32 的偏差基本相等，见 `.local/mf-f16/reference_compare.json`。）Loxi CUDA FP16 真机误差更大，主要来自把 `condition.onnx` 路径（cond_emb/preflow）与 Vocos **backbone** 也转成 FP16，以及激活 autocast；所以本实现比 Loxi 真机 FP16 更接近 F32，同时仍使用同一 DiT FP16 权重集合。

### 4.4 CPU 的 F16 结果（不推荐，仅记录）

| 步数 | CPU replay Mel vs W-only | CPU draft PCM vs W-only |
|---:|---:|---:|
| 1 | 2.77e-3 | 0.310 |
| 2 | 1.56e-3 | 0.110 |
| 4 | 1.23e-2 | 0.351 |
| 8 | 3.63e-3 | 0.0396 |

CPU 的 GGML F16 矩阵路径精度低于 Vulkan（F16 权重/计算 kernel 的舍入更大）。**GPU 用 F16；CPU 回退请用 F32 模型**（Loxi 的推荐精度也只对 CUDA 开启）。

### 4.5 大小与耗时

- 权重文件：F32 1,774,469,024 B → **F16 1,000,620,032 B**（−773,848,992 B，−43.6%）；backend 分配 `weights=` 1,774,453,248 → 1,000,604,160 B。F16 中仍保留 101 个 F32 tensor（全部 norm/time/interval/bias 与 `diff_step_mlp` 权重）。
- `replay gpu` 四步的 `dit_s`（不含加载/解码，单轮并行负载下）：F16 0.324 / 0.465 / 0.801 / 1.519 s，对应 F32 的 0.371 / 0.505 / 0.864 / 1.576 s（大致持平略快）。`load_s` 4.95–6.40 s（F32 约 6.0–6.5 s）。这些是单轮带机器噪声的数据，不是性能承诺；F16 的主要收益是权重显存/文件大小。
- 确定性：F32 MeanFlow GPU 与 F16 MeanFlow GPU 均重复哈希一致（本会话分别 6/6 与 4/4 次）。

### 4.6 同轮其他量化候选

并行量化会话的 Q8_0 初测（`.local/mf-quant/{q8_0,q8_layers,q8_attn,q8_ffn}`）：全矩阵 Q8_0 相对 F32 的 PCM cosine 0.868、PCM max 0.741；仅 layers 0.962、仅 self-attn 0.963、仅 FFN 0.986。`gguf.quants.quantize` 的 Q4_K 在本机抛 `NotImplementedError`。因此 Q8/Q4 目前不应替代 F32/F16；本报告只推荐 selective F16。

### 4.7 八句 4 步 GPU（F16 vs 原生 F32，同前端/同噪声）

`.local/mf/f16_all_phrases.py` 对全部 8 句固定夹具（183–391 帧）运行 `draft gpu --steps 4 --cfg 0 --dit dit-f16.gguf`，数组有限、退出 0、帧数全部相符；表为对同输入的 native F32（`.local/mf/native/all`）的差：

| 句 | 帧 | 终 Mel max | PCM max | PCM RMSE | PCM 余弦 |
|---:|---:|---:|---:|---:|---:|
| 1 | 335 | 9.47e-4 | 3.10e-2 | 1.29e-3 | 0.999955435 |
| 2 | 276 | 4.61e-3 | 1.86e-2 | 1.05e-3 | 0.999960706 |
| 3 | 297 | 1.25e-3 | 4.62e-3 | 4.80e-4 | 0.999994782 |
| 4 | 183 | 1.72e-3 | 4.52e-3 | 3.19e-4 | 0.999996863 |
| 5 | 290 | 9.38e-4 | 1.04e-2 | 4.13e-4 | 0.999994258 |
| 6 | 378 | 1.63e-3 | 1.72e-2 | 1.31e-3 | 0.999947659 |
| 7 | 387 | 2.00e-3 | 2.50e-2 | 6.65e-4 | 0.999984653 |
| 8 | 391 | 1.70e-3 | 3.90e-2 | 1.09e-3 | 0.999959961 |

8 句最大：Mel 4.61e-3（句 2）、PCM 3.90e-2（句 8）、最低 PCM 余弦 0.999947659（句 6）。结果在 `.local/mf-f16/all_phrases.json`、输出 `.local/mf-f16/native/all/`。这是 F16 权重的精度变化，不是实现误差；完整听感/边界仍待后续。

## 5. 命令与产物

```powershell
# GPU：使用 Loxi 推荐精度的 selective F16 DiT
.local\build-mf\Release\gas.exe draft gpu .local\mf-f16\models --steps 4 --cfg 0 ^
  --dit .local\mf-f16\models\dit-f16.gguf .local\m1\in\2 OUTPUT
# CPU 回退：仍用 F32 模型
.local\build-mf\Release\gas.exe draft cpu .local\mf\models --steps 4 --cfg 0 .local\m1\in\2 OUTPUT
```

- **F16**：`docs/F16_REPORT.md`（本文件）；模型 `.local/mf-f16/models`；manifest `.local/mf-f16/manifest.json`；验证 `.local/mf-f16/validation.json`、`reference_compare.json`；日志 `.local/mf-f16/native/`。
- 参考：`.local/mf-f16/golden_wonly`（W-only）、`.local/mf-f16/golden_loxi_cuda_fp16`（Loxi CUDA autocast）；脚本 `.local/mf/f16_export.py`、`.local/mf/reference_f16.py`、`.local/mf/reference_loxi_cuda_fp16.py`、`.local/mf/f16_validate.py`。
- 代码：`tools/export_score.py` 的 `--quant f16` 集合；`src/model.cpp` 的 F16 矩阵类型；`src/cli.cpp` 的 `--dit`。

## 6. 未做 / 后续

- 未把 `condition.onnx` 与 `vocos.onnx` 按 Loxi 也做 selective FP16（cond_emb、vocoder backbone half；vocoder head FP32）。当前它们在 ONNX 侧保持 F32；若要逐项复刻 Loxi 真机 FP16，需要单独导出半精度 ONNX 并重验（且 Loxi 真机 PCM 的 F32 偏差会显著增大）。
- 未启用 Vulkan F16 compute/协作矩阵；当前 F16 只是权重载荷，计算仍 F32（因此误差小得多）。若要追性能需单独做 F16 shader/精度回归。
- 设备自适应已实现：未传 `--dit` 时，实际 Vulkan 后端且模型目录有 `dit-f16.gguf` 就用 selective-F16，实际 CPU（含回退）用 `dit-f32.gguf`；缺 F16 时 GPU 也回退 F32，显式 `--dit` 优先。测试目录 `.local/mf-f16/models` 同时放置 F16 与 F32 GGUF；自动 GPU/CPU 4 步 replay 分别与对应已验证参考逐字节一致。在无 `ggml-vulkan.dll` 的运行时副本中以 `auto` 启动（`.local/mf-f16/no-vulkan-check`）：回退 CPU、选 `dit-f32.gguf`、weights=1774453248，输出与 F32 CPU 参考逐字节一致（`.local/mf-f16/native/auto-fallback-check`）。最终模型包仍需决定两份 GGUF 的打包布局。
- Q4_K 已从导出选项和类型白名单移除（本机 `gguf.quants.quantize` 未实现）；Q8_0 仅保留为实测后明确不推荐的导出选项，见 `docs/QUANTIZATION_PROBE.md`。GPU 的 Loxi selective-F16、CPU 回退的 F32 基线与设备自适应均已落地；主机接入与 M1.2 卡拍链仍未完成。
- 合成边界 `tail288`（phrase2 + 0.24 s 句尾 SP）上 F16 对 F32 的 Mel 误差仍小（max 9.76e-4），但 PCM max 0.1167、RMSE 4.73e-3、余弦 0.998990；两次重跑各自逐字节相同，属于确定性精度放大，尚无听审结论。详见 `docs/M1_1_BOUNDARY.md`。
