# M1.1 边界、动态维度与内存验证

日期：2026-12-26\
范围：完成 PLAN 的 M1.1 最后一项；在固定 Prompt 的合成短句、变长和句尾用例上检验 MeanFlow 原生链的帧数、动态 ONNX、padding、后端选择、内存与误差。

## 1. 结论

- 5 个有效用例在三种执行路径（GPU 自动 selective-F16、GPU 显式 F32、CPU 自动 F32）下共 **15/15 次退出 0**；输出全部有限，目标帧数、累计条件帧数、PCM 样本数、WAV 字节数全部精确匹配请求。8 个官方夹具的原有回归继续成立。
- 发现并修复一个真实短句边界缺陷：**Vocos 的动态长度在 1–2 个 Mel 帧时失败**（ONNX Runtime CPU 与 DirectML 都报 `/Div`/`/Expand` broadcast 错误），而 condition 图在 132 帧正常。修复为：Vocos 输入不足 3 帧时在右侧补零到 3 帧，推理后把波形裁回原始目标帧数（`src/score.cpp::Score::decode`）。2 帧（40 ms）目标现在返回 960 个有限样本；≥3 帧不补零、不走裁剪，普通句输出与修复前已验证参考逐字节一致。
- 1 帧（20 ms）目标不是合法的 Score 完成音：frontend 以 `Too few frames for BOW/EOW at note 1` 明确拒绝，未进入模型。这是受支持的明确拒绝边界，不是崩溃。
- 全部有效用例 ONNX 动态轴实际撑到了目标帧 **2–552**、累计条件帧 **132–682**；Vocos 实际长度 2/8/26/288/552 帧（其中 2 帧经 3 帧 padding/crop）。未发现固定长度上限内需要额外 padding 的其他用例。
- GPU→CPU 自动回退（去掉 `ggml-vulkan.dll` 的运行时）已用当前二进制复测：实际选择 `dit-f32.gguf`，与 F32 CPU 参考逐字节相同。
- **注意 F16 精度观察**：在带 0.24 s 句尾 SP 的 `tail288` 上，GPU F16 对 GPU F32 的 Mel 误差很小（max 9.76e-4、RMSE 1.34e-4），但 PCM max **0.1167**、RMSE 4.73e-3、余弦 **0.998990**，明显大于普通短语；重复运行 F16/F32 均逐字节一致，说明是确定性的精度放大，不是随机漂移。该用例仅用于边界，没有人工听审，不能据此宣称 F16 在所有句尾均无质量风险。

## 2. 输入与参考口径

- 固定 Prompt：`.local/m1/in/2/prompt.wav` + `prompt.json`，Prompt 目标帧 `p=130`（24 kHz mono，格式与官方夹具相同）。
- 有效目标的 `target.json` 由 `.local/m1/boundary.py` 生成；合成用例是 `phrase2` 的口径扩展，不冒充官方八句或新歌手参考。噪声为 `np.random.default_rng(20261226 + frames).standard_normal(...).astype(float32)` 写入的 `noise.f32`，三个路径读同一个文件（`noise_exact=true`）。
- 全部由同一源码构建的 `.local/build/Release/gas.exe`、`.local/mf-f16/models`（同目录含 selective-F16 和 F32）运行，`--steps 4 --cfg 0`。GPU 自动选 F16，CPU 自动选 F32；另跑 GPU 显式 `--dit ...dit-f32.gguf` 隔离精度差异。
- 原始输入/输出/日志在 `.local/m1/boundary/{inputs,prepared,runs}/`，机器可读结果 `.local/m1/boundary/results.json`。`boundary.py` 生成输入；`boundary_run.py` 执行矩阵。合成数据只在 `.local`，不纳入 Git。

## 3. 用例

| 用例 | 目标构造 | 目标帧 t | 累计帧 p+t | 目的 |
|---|---|---:|---:|---|
| `min2` | 单个 `<SP>` 0.04 s | 2 | 132 | 可进入的最小两帧完成音；触发 Vocos 最小长度 |
| `short8` | 单个 `zh_yan2` 0.16 s，无前导 SP | 8 | 138 | 极短句、零前导静音 |
| `short26` | `zh_rong2 zh_yan2` 0.24+0.28 s | 26 | 156 | 多音符短句 |
| `tail288` | phrase2 原目标 276 帧 + 尾部 `<SP>` 0.24 s（12 帧） | 288 | 418 | 句尾休止、尾部不被裁掉 |
| `long552` | phrase2 目标音符序列重复两次，11.04 s | 552 | 682 | 超过原八句最长 391 帧的长目标 |
| `invalid1` | 单个 `<SP>` 0.02 s | 1 | — | 过短、不合法的完成音应明确拒绝 |

原有覆盖面不变：8 个 Lianyu 官方夹具为 183/276/297/335/290/378/387/391 帧。本轮额外覆盖 min=2、8、26、288、552，累计帧覆盖 132–682。

## 4. ONNX 动态维度与 padding

`condition.onnx`（opset 17，float32 主图）元数据：

| 输入 | 形状（含符号轴） | dtype |
|---|---|---:|
| `phoneme`, `note_pitch`, `note_type` | `[1, "tokens"]` | int64 |
| `mel2note` | `[1, "frames"]` | int64 |
| 输出 `condition` | `[1, "frames", 1024]` | float32 |

`vocos.onnx`（opset 17）：输入 `mel [B,128,"T"]` float32，输出 `audio [B,1,"L"]` float32，`L=T*480`。原生路径固定 `B=1`。实际验证：

| 用例 | condition 输出帧（实际文件大小） | mel 帧 | PCM 样本 | `draft.wav` 字节 |
|---|---:|---:|---:|---:|
| `min2` | 132（540,672 B） | 2 | 960 = 2×480 | 3,884 |
| `short8` | 138（565,248 B） | 8 | 3,840 | 15,404 |
| `short26` | 156（638,976 B） | 26 | 12,480 | 49,964 |
| `tail288` | 418（1,712,128 B） | 288 | 138,240 | 553,004 |
| `long552` | 682（2,793,472 B） | 552 | 264,960 | 1,059,884 |

所有值满足 `condition_samples=(p+t)*1024`、`mel_samples=t*128`、`pcm_samples=t*480`、`wav_bytes=44+pcm_samples*4`。这说明条件/声码器均按真实长度动态执行，没有固定补到 276 或某个窗口倍数。

**Padding 规则**：Score/DiT 全程无长度 padding；所有 mask 按实际帧数要求为全 1，原生实现仍只接受未填充 all-ones mask（padded mask 被拒绝）。唯一 padding 是 Vocos 的最小长度：`T<3` 右侧补零到 3 帧，Vocos 输出后 `.resize(t*480)`；≥3 帧不补。对 8 帧语义检查替代了 ONNX 直接测试：直接用 ORT 运行 Vocos，T=1 在 `/Expand_1` 失败（负尺寸）、T=2 在 `/Div` 广播失败（960 vs 1920），T=3/4/5/6/7/8 均成功。修复后 `min2` 的三条原生路径均成功且 PCM 有限。

## 5. 三种路径的结构结果与后端选择

| 用例 | GPU F16 路由/权重字节 | GPU F16 峰值工作集 | CPU F32 峰值工作集 | 结果 |
|---|---|---:|---:|---|
| `min2` | `dit-f16.gguf` / 1,000,604,160 | 1,162.5 MiB | 2,740.8 MiB | 15/15 项中的 3 项均 exit 0、长度正确、有限 |
| `short8` | 同上 | 1,162.6 MiB | 2,740.8 MiB | 同上 |
| `short26` | 同上 | 1,162.1 MiB | 2,741.0 MiB | 同上 |
| `tail288` | 同上 | 1,162.8 MiB | 2,756.7 MiB | 同上 |
| `long552` | 同上 | 1,162.9 MiB | 2,787.7 MiB | 同上 |

- GPU F16/F32 日志 `condition.onnx=DirectML`、`vocos.onnx=DirectML`、`dit=Vulkan0`；GPU F32 权重 1,774,453,248 B；CPU F32 日志 `condition.onnx=CPU`、`vocos.onnx=CPU`、`dit=CPU`、权重 1,774,453,248 B。GPU F16 峰值包含模型加载、ORT 会话和单进程框架；CPU 约 2.68 GiB 主要来自 F32 权重。
- DiT 有效 arena（`result.arena_bytes`）随累计帧增长：2→7.29 MiB，8→7.62 MiB，26→8.62 MiB，288→23.07 MiB，552→47.38 MiB；CPU 与 GPU 差值在几十字节量级。三轮各自记录 `arena`/`peak_ws` 于 `results.json`。
- `draft gpu --steps 4 --cfg 0` 的 DiT 用时（同机、4 步）：F16 0.46–1.37 s，GPU F32 0.43–1.31 s，CPU F32 1.27–8.49 s；Vocos 解码 F16 0.16–0.22 s、GPU F32 0.17–0.22 s、CPU 0.08–1.93 s。加载权重另计约 5–15 s，受热缓存/系统负载影响，不作性能承诺。
- 故障注入回退：当前 `gas.exe` 放入无 `ggml-vulkan.dll` 的 `.local/mf-f16/no-vulkan-check`，`replay auto .local/mf-f16/models` 打印 `GGML Vulkan plugin unavailable. Using slower CPU DiT.`、`dit_file=dit-f32.gguf`、weights 1,774,453,248；输出对 F32 CPU 参考逐字节一致（`.local/mf-f16/native/postpad-auto-fallback-check`）。

## 6. 数值对拍

### 6.1 GPU selective-F16 对 GPU F32（同前端/同噪声/同 4 步）

| 用例 | Mel maxabs | Mel RMSE | PCM maxabs | PCM RMSE | PCM 余弦 |
|---|---:|---:|---:|---:|---:|
| `min2` | 3.104e-4 | 9.579e-5 | 1.301e-7 | 4.001e-8 | 0.999997334 |
| `short8` | 7.114e-4 | 1.628e-4 | 2.275e-3 | 4.642e-4 | 0.999960603 |
| `short26` | 7.013e-4 | 1.212e-4 | 5.097e-4 | 7.796e-5 | 0.999999665 |
| `tail288` | 9.764e-4 | 1.340e-4 | 1.167e-1 | 4.730e-3 | 0.998989550 |
| `long552` | 9.586e-4 | 1.385e-4 | 2.440e-2 | 1.068e-3 | 0.999959015 |

`min2` 的极小 PCM 差因尾部接近静音，余弦对近零信号不具有鉴别力；不据此判定精度优劣。

### 6.2 GPU F32 对 CPU F32（后端误差分离）

| 用例 | Mel maxabs | PCM maxabs | PCM 余弦 |
|---|---:|---:|---:|
| `min2` | 3.70e-6 | 1.21e-8 | 0.999999991 |
| `short8` | 6.26e-6 | 7.38e-5 | 0.999999918 |
| `short26` | 5.95e-6 | 6.80e-5 | 0.999999974 |
| `tail288` | 1.85e-5 | 2.09e-3 | 0.999999660 |
| `long552` | 1.24e-4 | 3.62e-4 | 0.999999960 |

### 6.3 句尾、重跑与边界异常

- `tail288` 最后 12 帧（0.24 s）音频 RMS：F16 GPU **6.982e-4**、F32 GPU 6.985e-4、CPU F32 6.985e-4，最大值约 2.27e-3，整句 RMS 约 0.1052；尾部真实存在、没有丢帧，且接近静音。F16 与 F32 的最大样本差出现在约 2.59 s 的正文而非尾部约 5.5 s 静音区，故不能把它描述为“句尾丢音”；但该确定性差异应进入后续听审。
- `tail288` F16、F32 各独立重跑一次，与各自首跑 `mel.f32/pcm.f32/positive_flow.f32` 逐字节相同，排除本次大差异由运行随机性造成。
- `invalid1` 在 `prepare` 阶段返回 1 并明确报 `Too few frames for BOW/EOW at note 1`；没有生成输出目录。
- 修复 padding 后重新跑普通 phrase2 的 GPU F32、GPU F16 自动、CPU F32 自动 replay，`mel.f32/positive_flow.f32/condition.f32/pcm.f32` 与修复前各自已验证参考逐字节相同（`.local/mf/native/postpad-check`、`.local/mf-f16/native/postpad-check`、`.local/mf-f16/native/postpad-cpu-check`）。

## 7. 剩余限制

- 本报告验证的是 native 模型边界和确定性；合成短/长/句尾没有官方或 PyTorch 数值参考，因此不报告模型质量或人工听感。F16 `tail288` 的 PCM 偏差是明确的后续听审风险。
- 原生仅支持全 1 的 unpadded masks；如未来要批处理 padded masks，需要单独实现并测试 mask，当前不做且已在输入端限制。
- 仍待 M1.2：TIFA 48 kHz 全链、F0/UV 融合、RMVPE、24→44.1 kHz 局部映射、Melos 表情与完整用户时序；M1.1 通过不意味着 M1 结束。
