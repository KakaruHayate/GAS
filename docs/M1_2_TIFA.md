# M1.2 TIFA 原生化：48 kHz、发音组映射与跳音诊断

日期：2026-12-26\
范围：完成 M1.2 第一项；现有 `gas align` 从“单音素 TSV 原型”补充为可输出诊断 JSON、支持发音组并在 C++ 内验证 48 kHz 输入。

## 1. 结论

- `gas align` 现在通过 tifa.cpp 的 `Model::align_tokens` 显式传入 token id、**发音组**、`skip_handling=omit` 和 `skip_penalty=0.5`，输出仍保持原 TSV 格式；另可输出 JSON 诊断。
- **8/8 个审计参考短语**：非休止音素的标签、顺序、起止时间与 `.local/audit/tifa/vulkan/phrase*_score.TextGrid` **逐项完全相同（最大边界差 0.0 s）**；`num_frames`、agreement、confidence、determinacy、monotonicity 与审计 `*.diagnosis.json` 的最大差 `<5e-7`。8 句均无零宽 span、无乱序。
- **48 kHz 直输验证**：将 phrase2 的 24 kHz 参考 WAV 外插到 48 kHz 后直接输入 `gas align`，其 TSV 与 24 kHz 输入逐字节相同；诊断 JSON 记录 `input_sample_rate=48000, analysis_sample_rate=48000, hop_size=480, fft_size=2048, frame_seconds=0.01`。也核对了 24 kHz 输入会被 tifa.cpp 内部重采样到模型配置的 48 kHz。
- **发音组映射**：phrase2 的 18 个语音音素按 9 个普通话音节分为 9 组（`z ai`, `y ie`, ..., `y ian`），AP 为组外单 token；经 `AlignTokenRequest.groups` 进入 TIFA 后，返回的分组与请求一致，并输出每组跨度。未分组时的 TSV 与旧 7 参数调用结果逐字节一致。
- **跳音/过滤诊断**：JSON 明确列出被 stop 符号过滤的 token（如首尾 `SP`）、返回 span 中的零宽 token、span 是否单调、采用 `omit` 语义。当前 8 句参考与 8 句实际 MeanFlow F16 草稿的零宽 token 均为 0，未出现跳音；若将来出现零宽，`zero_width_tokens` 会列出原始 token 索引与标签，便于降级/复核。

## 2. 实现要点与调用

- 代码：[src/align.cpp](../src/align.cpp)、[src/align.h](../src/align.h)、[src/cli.cpp](../src/cli.cpp)。
- **重要接口坑**：当前 tifa.cpp 的 `Model::align()` 虽接受 `AlignRequest.groups`，内部却会重建 `groups[i]=i+1`，分组传不进去。本实现改用 `Model::align_tokens()`，通过 `Model::resolve_symbol(label, {"zh"})` 解析 token id，并显式传入 labels/words/groups/group_scripts。仍保持 stop symbol 先过滤（`SP/sil/pau`）、`AP` 等 global symbol 保留。
- 调用（旧 7 参数仍兼容）：

```powershell
gas.exe align gpu DRAFT.wav PHONES.txt TIFA.gguf OUT.tsv
gas.exe align gpu DRAFT.wav PHONES.txt TIFA.gguf OUT.tsv DIAG.json
gas.exe align gpu DRAFT.wav PHONES.txt TIFA.gguf OUT.tsv DIAG.json GROUPS.txt
```

- `GROUPS.txt`：空白分隔整数，数量必须等于 `PHONES.txt` 中的总 token 数（含被过滤的 stop 符号）；`0` 表示独立 token（AP/休止等），正整数表示同一发音组，正数必须非递减。示例 `.local/m1/align2/phrase2.groups.txt`：`0 0 1 1 2 2 ... 9 9`（20 个整数对应 `SP AP z ai ... y ian`）。
- JSON 字段：`audio`（samples/input rate/analysis rate/hop/fft/frame_seconds）、`num_frames/num_tokens/num_groups`、`metrics`、`jump_diagnostics`（stop_symbols_filtered、zero_width_tokens、span_order_monotone、cli_omit_policy）、`tokens`（原始 index/label/group/source_group/onset/offset/zero_width）、`groups`（合并首末 span 的 onset/offset 及 phones）。所有时间单位为秒，帧网格 10 ms。

## 3. 8 句 TIFA 对拍（24 kHz 参考 WAV，Vulkan）

| 句 | TIFA 帧 | 非休止 token 行 | 与审计 Vulkan 最大边界差 | agreement Δ | confidence Δ | determinacy Δ | monotonicity Δ | 零宽 |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 670 | 28 | 0.0 s | −4.1e-7 | −2.4e-7 | +4.8e-7 | +4.6e-7 | 0 |
| 2 | 552 | 18 | 0.0 s | −7.6e-8 | −4.0e-7 | −2.1e-7 | −1.1e-7 | 0 |
| 3 | 594 | 11 | 0.0 s | −2.0e-7 | −2.6e-7 | −3.6e-7 | +1.9e-7 | 0 |
| 4 | 366 | 10 | 0.0 s | −3.7e-7 | +3.6e-7 | −3.2e-7 | −6.6e-8 | 0 |
| 5 | 580 | 18 | 0.0 s | +2.3e-7 | +3.3e-7 | +3.3e-7 | −2.2e-7 | 0 |
| 6 | 756 | 14 | 0.0 s | −1.4e-7 | +3.6e-7 | −3.3e-7 | +8.5e-8 | 0 |
| 7 | 774 | 14 | 0.0 s | +4.9e-7 | −1.8e-7 | +4.6e-7 | −4.1e-7 | 0 |
| 8 | 782 | 14 | 0.0 s | +9.7e-8 | −2.0e-7 | +4.6e-7 | +1.1e-7 | 0 |

- 数据：`.local/m1/align2/ref/phrase{1..8}.{tsv,json,log}`；对比汇总 `.local/m1/align2/compare_ref.json`。
- stop symbol 过滤：句 1/3/6/7 各2个 `SP`，句 2/4/5/8 各1个 `SP`；均只从模型 token 流移除（位置仍保留在 JSON index），未丢边界。
- 所有参考输出均 `span_order_monotone=true`、`zero_width_tokens=[]`。

## 4. 发音组映射（phrase2）

- 组1 `AP`：0.54–0.88 s（独立，`source_group=0`）。
- 9 个普通话音节组（二列/三列均为该组 C、V 起点与组尾，单位秒）：

| 目标音节 | TIFA 音素组 | 组起点 C_i | 元音起点 V_i | 组尾 |
|---:|---|---:|---:|---:|
| 1 zai | `z ai` | 0.88 | 1.03 | 1.19 |
| 2 ye | `y ie` | 1.19 | 1.26 | 1.38 |
| 3 mei | `m ei` | 1.38 | 1.46 | 1.82 |
| 4 neng | `n eng` | 1.82 | 1.89 | 2.15 |
| 5 wang | `w uang` | 2.15 | 2.21 | 2.83 |
| 6 diao | `d iao` | 2.83 | 2.89 | 3.32 |
| 7 ni | `n i` | 3.32 | 3.37 | 3.56 |
| 8 rong | `r ong` | 3.56 | 3.64 | 4.18 |
| 9 yan | `y ian` | 4.18 | 4.26 | 5.52 |

- 组跨度 = 组内首 token onset 到末 token offset；分组解码的逐 token 结果与未分组 TSV 逐字节相同。这里只做了 **TIFA span→音节组映射**，还没有把组起点/元音起点按 DESIGN 的 α 锚点公式施加到 Mel 局部时间映射（下一阶段）。

## 5. 48 kHz 验证

- 直接 48 kHz 输入：`resample_poly(24000→48000)` 写 `.local/m1/align2/phrase2-48k.wav`（264,960 samples），`gas align` 得 `.local/m1/align2/phrase2-48k.{tsv,json}`；TSV 与24k输入逐字节相同，JSON `input_sample_rate=48000`、`analysis_sample_rate=48000`、`hop=480`、`frame_seconds=0.01`。
- 24 kHz 原生草稿路径：`.local/m1/align2/phrase2-ref.json` 记录 input rate24000、analysis rate48000；同一音频内部重采样后 552帧结果与 24k/48k 直接路径都保持一致。
- 48 kHz 直接路径的 agreement/confidence/determinacy/monotonicity 与24k路径略有数值差，但边界网格完全一致；这些数值是 TIFA 诊断量，不是音高/听感真值。

## 6. 实际 MeanFlow F16 草稿测量

对 `.local/mf-f16/native/all/{1..8}/draft.wav` 运行 `gas align gpu ... DIAG.json`，结果 `.local/m1/align2/meanflow-f16/phrase*.{tsv,json,log}`。8 句均 exit0，帧数 670/552/594/366/580/756/774/782（与 TIFA 参考同句帧数相同），`zero_width_tokens=[]`、`span_order_monotone=true`。eg. phrase2：`agreement=0.999897, confidence=0.663154, determinacy=0.944635, monotonicity=0.971296`；这些是“当前 MeanFlow 草稿自己的 TIFA 读数”，不是对旧参考的误差。

## 7. 未完成 / 下一步

- 本项只验证 TIFA C++ API、48 kHz 网格、组 ID→span 聚合并记录跳音。尚未把分组跨度锚点用于局部时间映射；尚未验证不同采样率（44.1k→48k）或更极端跳音样本；TIFA 只是测量/修正的一侧，不能当唯一真值。
- 后续 M1.2：用这里的组跨度与目标拍点实现 DESIGN §7.2 的局部 C/V 映射；做 24k→44.1k/hop512 链路；源域 F0/UV 同映射和最终轴 F0；RMVPE 融合与正式 CLI。
