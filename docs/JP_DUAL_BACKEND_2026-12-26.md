# 日语双后端方向：日语走 CFM（+CacheDIT）+ kit 日语模型 + LoRA

日期：2026-12-26（用户方向：**直接双后端**——中文/默认继续 MeanFlow；**日语模式用老版本 CFM + CacheDIT + 日语模型 + LoRA**）。\
状态：**方向确认，尚未实施**；本文只记录依据、需要恢复/新建的资产与验证缺口。不改 PLAN/DESIGN（并行会话仍在改 M1.2 文档）。

---

## 1. 为什么这个方向有依据

- 零训练探针（[JP_PREFLOW_PROBE_2026-12-26.md](JP_PREFLOW_PROBE_2026-12-26.md)，`soupC_step_16000.pt`，kit 的洛天依 prompt，Whisper large-v3 代理）：
  - **CFM + 全量 kit（preflow+ja+LoRA，32 步 cfg=3）**：Q00 `ゆめがみえた` → “夢が見えた”；Q03 `きみにあいたい` → “君に会いたい”——**2/2 正确**。
  - **MeanFlow + 全量 kit**：Q03 正确、Q00 输出“おやすみなさい”——**1/2**，不稳。
  - **仅 preflow+embedding（去 LoRA）**：CFM 与 MeanFlow 都 0/2 失败 → LoRA 不能去掉；只训 preflow+embed 的路线预期低。
- 所以“日语保留 CFM + 完整 kit 权重（LoRA 不能省）”是当前唯一被两句 holdout 支持的零训练路线；中文主线继续 MeanFlow 不冲突。把语言与后端绑定（ja→CFM，zh→MeanFlow）是合理的**产品级双后端**，不是把 MeanFlow 改成 CFM。
- 仍只有两句、单 prompt、单 seed、ASR 代理——**在定为默认前应把 9 条 `phrases_holdout` 跑完并人工听审**。

## 2. 日语 CFM 模型集（需要新建/导出，尚未做）

现有 GAS 原生已保留旧 CFM 推理分支（`src/dit.cpp`，`--steps 32 --cfg 3`，v1 GGUF、有正负 CFG 分支）；只需把 kit 的日语权重变成同一套 GAS 资产，**与 MeanFlow 模型集隔离**：

| 资产 | 内容 | 备注 |
|---|---|---|
| `condition_ja.onnx` | CFM 条件图：`note_text_encoder` 的 2820–2868 行换成 kit `ja`（49×512）；`preflow` 40 tensor 换成 kit preflow；`cond_emb` 与基座相同（不动） | 词表 2869；`phone_set_ja.json` 按 kit `ja_id_map.json` 的 id 顺序（2820–2868）。模型形状与 MeanFlow 的 condition 不同处仅在权重和词表 |
| CFM DiT `dit_ja_cfm.gguf` | `model.pt` 的 CFM `diff_estimator`，把 kit 的 44 个 q/v LoRA delta（`B@A·α/r`）**合并**进 q/v 权重；无 `interval` | 与 MeanFlow GGUF v2 区分（v1）；GAS CFM 分支可直接用；CPU F32 / GPU F16 的精度策略另定 |
| Vocos / mel basis / hann | 与 CFM 基座相同（Vocos 逐位等于 MeanFlow） | 可共用文件 |
| 配套 | `model.yaml/descriptor`：backend=cfm, steps=32, cfg=3, prompt_scale=1.0（我们探针的设定；kit README 的 cfg4/scale0.9 是另一组调参，未复测）；语言=ja；pairing digest / 缓存键含 backend+model+vocab | GAS 当前用 `condition.onnx` 的 `gas-dit.checkpoint_sha256` 配对；JP 集要独立 metadata |
| 前端 | 统一时间轴产出 **K 约定**（每音素一条 entry；GS 并入邻居、sw token、类型 2/3；详见 [JP_DATA_ALIGNMENT_2026-12-26.md](JP_DATA_ALIGNMENT_2026-12-26.md)）→ 当前 `frontend.cpp` 的“每 note 一 token”形态可接收，但 JP Score 生成器是新增工作 | 探针里我们直接用 kit 的 `build_seg`（每音素一条、type 全 2、无 BOW/EOW）→ CFM 结果正确；GAS 原生 CFM 走的 `frontend.cpp` 是 BOW/token/EOW + 类型来自 entry，**需与探针对拍后再定**（见 §4） |

注意：① kit 的 LoRA **必须**保留/合并；② 词表、嵌入、preflow 与 CFM DiT 必须成套（不能和 MeanFlow 1820 词表混）；③ 语言配置要隔离缓存键（同一首歌混合语言时不能共用 JP condition）；④ 原生 prompt 路径（GAS 用音源实际采样拼参考）也走同一 `condition_ja.onnx`，需用真实音源 prompt 复测（探针用洛天依 prompt）。

## 3. CacheDIT 的情况（必须写清楚：有两代，别搞混）

- **GAS 里被移除的那一版（2026-12-25，FnB0）**：`src/dit.cpp` 已删掉 residual 图/参数，`--cachedit` 现在直接报错（`--no-cachedit` 是兼容空操作）。它的固定夹具实测（`.local/m1/fnb0-batch-summary.txt`，RTX 2070 Vulkan，32 步 cfg3，8 句中文）：32 步→“14 满步 + 18 缓存步”，DiT 20.96 s→9.77 s（约 2.1×）；**质量偏差大**：Mel RMSE 均值 0.0231，PCM cosine 最低 0.4889（句 3；这是相位敏感的 PCM 指标）。当时结论是“仅 opt-in 实验性”，之后被明确废弃。恢复它只需从 `.local/m1/codex_cache_patches.txt` / 旧构建取回，但这是**被废弃的粗糙版本**。
- **老 mureka-sampler 里更完善的 DBCache（FnB0 + TaylorSeer 一阶）**：`mureka-sampler\src\svs\dit.{h,cpp}`（62.7 KB / 7.2 KB，代码还在）。设计：每步只跑一张图；命中步 `embed → 前 fn=2 层 → +rm_pred → head`，未命中步跑全图并更新 residual（`rm = hm−hf`）；延迟一步的命中判定（两个 CFG lane 的 velocity 相对 L1 都 < threshold，默认 0.15）；`max_continuous_cached=12`；**accum gate 必须开**（默认 0.10，防止残差漂移）；`cache_downsample=1`（必须，否则 GPU 数值抖动会让同一配置给出 cosine 0.9993 或 0.6048）；TaylorSeer 一阶外推。
  - 旧中文 32 步 CFM 实测（`mureka-sampler\docs\NOTES.md` §DBCache 参数扫描）：无 cache denoise 15287 ms → 默认 accum=0.10 **8009 ms（≈1.9×）**，命中率 59.4%，**mel cosine 0.999416**，**wav_mel（感知代理，相位无关）0.998426**；wav_cos 0.886（相位敏感，旧文档明确说不宜作判据）。accum=0.05 更保守：50% 命中，mel 0.999905 / wav_mel 0.999198，8408 ms。
  - 这些数字是**旧中文模型/输入**上的；**没有**在日语 `_ja` + LoRA 模型上验证过。
- 因此：“老版本 CFM + cachedit”如果要恢复，建议**移植老 mureka 的 DBCache（FnB0+TaylorSeer1）**，而不是 GAS 那版被废弃的粗糙 FnB0；并保留 `accum gate`、`downsample=1` 等稳定性约束。两者的接口/实现不同，需评估从 `svs` 代码移植到 GAS `dit.cpp`（~63 KB 的 `dit.cpp` 有 CFM 正负分支结构，不一定能直接贴）。

### 建议的验证顺序（不要把 cache 当作已通过）

1. **先不启用 CacheDIT**：只做 JP CFM + kit（preflow+ja+LoRA）的 GAS 原生资产与对拍（Q00/Q03 应复现 ASR 正确；若原生 `frontend` 的 BOW/EOW 格式与探针的 kit 约定结果不同，应记录并以实际 GAS Score 的格式为准重新验证）。
2. 跑完 9 条 holdout（或至少 Q00–Q08）+ 人工听审，确认 CFM+LoRA 的日语可用性基线。
3. **再**把 DBCache 接回 CFM JP 路径（GFX 依赖、图结构、residual 缓冲；先只对 JP 后端开放），在**同一 JP 模型/同一 fixtures** 上测：命中率、Mel/wav_mel 与无 cache 的差、ASR/CER、F0、时长、人工听；特别看 LoRA 模型的 velocity 变化率是否让 gate 命中率/残差行为不同于旧中文模型。
4. 通过后作为**可开关的加速选项**（默认是否开由项目方决定）；不通过就保留 32 步 CFM。若仍太慢，可另测 CFM 步数/CFG 折中（如 24/16 步）与缓存做对照，不预设。

## 4. 与既有决策/文档的冲突（待并行会话或项目方更新）

- [DESIGN.md](../DESIGN.md) §2：“核心生成 … 产品推理使用其 MeanFlow 蒸馏权重（1/2/4/8 步、cfg=0）”与 §5.1“CacheDIT 已从推理代码移除，不进入产品设置或验收”。双后端 + JP CacheDIT 是对这两条的产品层修订：**中文/默认仍 MeanFlow；日语后端 CFM（32 步 cfg3；可选 CacheDIT 加速）**。需要项目方在 DESIGN/PLAN 里明确写入（本轮我未改，避免与并行会话冲突）。
- 设置 UI：现在只有全局 `Steps`（1/2/4/8，默认 4，MeanFlow 用）。双后端后 CFM 的 Steps 固定 32、cfg=3，不能套用 1/2/4/8；更换语言/后端不应让另一后端的缓存无端失效。建议“Steps 只对 MeanFlow 生效；日语 CFM 用固定/内部配置”，或引入后端维度配置；CacheDIT 若开放，也应绑定 CFM 后端。
- 发布：GAS 离线包要同时带两套模型（MeanFlow 中文集 + CFM 日语集）；`M6` 的许可、NOTICE、校验清单要加 CFM `model.pt`（Apache-2.0）与 kit 权重/其训练数据（GTSinger 为 CC BY-NC-SA 4.0；kit 权重自身条款需核对）等条目。注意 kit 权重随包分发是否允许；**不能**把用户音源/参考打进包。
- 性能预期：32 步 CFM 在 RTX 2070 Vulkan 旧测约 21 s/句（3–4 s 句，含 CFG 双分支）；DBCache 约 8 s/句；MeanFlow 4 步约 0.9 s/句。**日语模式明显慢于中文**，DBCache 只能减到约一半，不能当交互级实时。是否可接受由产品定；必要时要分清“草稿 MeanFlow/试听 vs 最终 CFM”之类的流程——但这会重新引入 MeanFlow 日语的质量问题，需实验后再谈。

## 5. 一句话回答

**同意“双后端”：日语 = CFM + 完整 kit（preflow+ja+LoRA）；中文继续 MeanFlow。** CacheDIT 不是当然可用：GAS 里被删的是粗糙 FnB0（PCM cosine 最低 0.49，已废弃）；老 mureka 的 DBCache（FnB0+TaylorSeer1，中文旧测 ~1.9×、wav_mel 0.9984）质量更好但**未在日语/LoRA 模型上验证**。建议先把 JP CFM 无 cache 的正确性基线做好，再把 DBCache 作为可开关的加速去测；不要一开始就跟进默认路径。
