# 开源日语 preflow+embedding 放到 MeanFlow 上是否 work：零训练移植探针

日期：2026-12-26（第二轮试验）\
对象：ModelScope `syxppp/soulx-singer-ja-zeroshot-kit` 的 `soupC_step_16000.pt`（SHA-256 `26be60a9…`）与官方 `SoulX-Singer/model-mf.pt`（SHA-256 `99a8e26e…`）。\
结论先行：**preflow+embedding only 不 work。** 把 kit 的 `preflow`（40 tensor）和 49 行 `ja` 嵌入（写进 `note_text_encoder` 的 2820–2868 行）装到 MeanFlow 上、不装 LoRA，4 步 cfg=0 的两句 holdout（Q00、Q03）都不可懂（Whisper large-v3 听成“ご視聴ありがとうございました”）。**对照组说明这首先不是 MeanFlow 的锅：把同样的“仅 preflow+ja”放到原版 CFM 上（32 步 cfg=3）也不好（Q00 同样幻觉，Q03 识别成“ミンティアイ”）。拿掉 LoRA 这件事本身就坏了。**\
**另一个发现：全量 kit（preflow+ja+LoRA 合并进 q/v）直接搬到 MeanFlow，Q03 识别完全正确（“君に会いたい”），Q00 不正确（“おやすみなさい”）——1/2，属于“有希望但未稳定”，值得再测更多句子/seed。**\
本轮只改 `.local/jp_research/probe/` 的研究脚本；不改产品代码/模型/构建。

---

## 1. 做了什么（方法与公平性）

- **CFM 基线**：直接用 kit 自己的 `synth_prompt_lt.py`（官方 SoulXSinger + `model.pt`，CPU FP32，32 步、cfg 3、seed 1000，`t0=2.8,t1=9.0,max_frames=250` 的洛天依 `ref_lt` prompt，Q00 target）。另用 kit 的 `synth_prompt.py` 里的 `GATE.enabled=False` 关闭 44 个 LoRA 模块，得到同一 ckpt 的 **“仅 preflow+ja”** CFM 对照；再测无适配器（base 行 2820–2868 + LoRA 关闭）。
- **MeanFlow**：用 Loxi Studio engine 的 `build_model(model-mf.pt, cfg, device="cpu", use_fp16=False)`（只更换推理底座；Weights 2.8 GB，CPU FP32）。prompt/target 的构造、token id、`note_pitch_note/note_type_note/mel2note`、f0 逐字复制 kit 的 `build_seg`/`load_prompt_notes`/`encode_cond`（`probe_common.py`）。把 `ckpt["ja"]["weight"]` 写入 `model.note_text_encoder.weight[2820:2869]`（与 kit 的 `ja_emb` 覆盖等价），`model.preflow.load_state_dict(ckpt["preflow"])`。然后 `cond_emb(cond)` → `fm.reverse_diffusion(cond_emb, pmel, n_timesteps, cfg=0)` → `model.vocoder`。**只有“底座”和“采样分支”不同**；prompt、target、seed、噪声分布、`prompt_scale=1.0`、vocoder 全同。
- **adapter 模式**：
  - `preflow_embed`：kit 的 preflow + 49 行 ja 嵌入，**不装** LoRA（用户问的方案）；
  - `full`：再加上 kit 的 44 个 q/v LoRA delta（把 `B@A·α/r` 加进 MeanFlow 的 q/v 权重；对 CFM 等价于 kit 的 LoRA 包装）；
  - `base`：什么都不装（`ja` token 指向基座已有的 2820–2868 行）。
- **评测**：
  - F0：pyworld harvest（5 ms 步长），在 50 fps 帧中心取估计值，对 `note_pitch` 的 Hz；报 voiced 目标帧上的覆盖、|cents| 中位、±20/±50c 命中。用途只是“有没有跟上音高”，**不能代表发音内容**。
  - ASR 代理：本机缓存的 **faster-whisper large-v3**（CPU int8，`language=ja`，beam 5）；pykakasi 把识别文本转平假名，字符错误率 CER 对 `kana`（Q00 的 `ゆめがみえた`）。这是辅助检查，不是发音真值；Whisper 对不可懂短音频会输出常见幻觉句。

脚本与全部产物：`.local\jp_research\probe\`；日志有每步耗时/形状；音频可直接听。

---

## 2. Q00（`ゆめがみえた`，6 mora / 11 phones / 143 帧 = 2.86 s）结果

| 运行 | 底座 | 条件侧 | 步数 / cfg | F0 覆盖 | 绝对 cents 中位 | ±20c | ASR（平假名） | CER |
|---|---|---:|---:|---:|---:|---:|---|---:|
| `cfm_full_Q00_s32_c3.wav` | CFM `model.pt` | preflow+ja+LoRA | 32 / 3 | 0.993 | 6.5 | 83% | 夢が見えた（ゆめがみえた） | **0.00** |
| `cfm_preflow_embed_Q00_s32_c3.wav` | CFM | **仅 preflow+ja** | 32 / 3 | 1.000 | 4.1 | 90% | ご視聴ありがとうございました | 2.33 |
| `mf_base_Q00_s4.wav` | MeanFlow `model-mf.pt` | 无 | 4 / 0 | 1.000 | 6.4 | 90% | ご視聴ありがとうございました | 2.33 |
| `mf_preflow_embed_Q00_multi_s1.wav` | MeanFlow | **仅 preflow+ja** | 1 / 0 | 1.000 | 4.1 | 89% | ご視聴ありがとうございました | 2.33 |
| `mf_preflow_embed_Q00_multi_s2.wav` | MeanFlow | 仅 preflow+ja | 2 / 0 | 1.000 | 5.4 | 87% | ご視聴ありがとうございました | 2.33 |
| `mf_preflow_embed_Q00_s4.wav` | MeanFlow | **仅 preflow+ja** | 4 / 0 | 1.000 | 5.5 | 92% | ご視聴ありがとうございました | 2.33 |
| `mf_preflow_embed_Q00_multi_s8.wav` | MeanFlow | 仅 preflow+ja | 8 / 0 | 1.000 | 5.5 | 90% | ご視聴ありがとうございました | 2.33 |
| `mf_full_Q00_s4.wav` | MeanFlow | preflow+ja+LoRA | 4 / 0 | 1.000 | 10.9 | 75% | おやすみなさい | 1.00 |

（`cfm_full` 的 F0 数字与旧 `jp_lora` 报告的 Q00 同量级；Whisper 识别“夢が見えた”与目标完全一致。）

### 怎么读

1. **F0 指标没有区分度**：连无适配器的 `mf_base`、以及完全不可懂的 `preflow_embed` 都有覆盖 1.0、误差 4–7 cents——因为 f0 条件（RMVPE f0/note pitch 走 `f0_encoder`）与音高结构在；音高跟得准 ≠ 唱对字。**不能用 F0 覆盖率判断这次移植是否成功。**
2. **仅 preflow+ja 在 CFM 上就已经不行**：`cfm_preflow_embed`（32 步 cfg3、原版 CFM 底座、只关掉 LoRA）和 MeanFlow 版听成同一句幻觉。**“拿掉 LoRA”是决定性损失，先于 MeanFlow 的问题**。所以“preflow+embedding 单独搬到 MeanFlow 就能用”不成立；原提案里的“LoRA 是主体修改（δ 范数中位 0.77×基座）”在行为上得到印证。
3. **同一 ckpt 全量（含 LoRA）搬到 MeanFlow 是 mixed**：Q00 输出“おやすみなさい”（不是目标句）；Q03 输出“君に会いたい”（目标句，正确）。所以“全量 kit 直接搬 MeanFlow”并不是全面失败，但绝不稳。`preflow_embed` 在 1/2/4/8 步全部失败——**多给步数救不了**。
4. 因而：
   - 原计划的“冻结 DiT、只训 preflow+embed（CFM 上训、搬 MeanFlow）”必须补回 LoRA 那部分效果；**只训这两个模块是否够，需要训练实验，不能按 zero-shot 结果预期它能白拿**（而且现在它在 CFM 上就差一截，训练目标至少得先在 CFM 把 CER 从 2.33 拉回 0，再谈移植）。
   - 如果走 MeanFlow，**更现实的下一步是带 DiT 侧可训练参数（LoRA 或全量）的 MeanFlow 适配/蒸馏**，而不是只训 preflow+embed。这正好对上前一轮“B1：LoRA + MeanFlow 一致目标”的结论。
   - 全量 kit 在 MeanFlow 上的 mixed 结果还可能混有**输入约定不同**的因素：我们的 probe 用 kit 的“每音素一条、无 BOW/EOW”约定（该约定下 CFM 全量 Q00/Q03 都正确）；官方 MeanFlow 是在 DataProcessor 的 `<BOW>…<EOW>` 约定下蒸馏的。若要继续这条线，下一步应测“加 BOW/EOW 的变体”，并增加句子/seed。

---

## 3. 重要限制

- **两条 holdout 短句**（Q00、Q03），一个 prompt（kit 的洛天依 `ref_lt`）、一个 seed（1000）、`prompt_scale=1.0`。未做 Q01/Q02/Q04… 或长句，未做多 seed，未做听审（以 ASR+CER+F0 为代理）；ASR 以目标假名做字符 CER，Whisper 对“不可懂短音频”的幻觉会放大 CER 的绝对含义，但“同一条 CFM 全量能对、preflow_embed 都是幻觉/错句”的对照是清楚的。Q03 的 `君に会いたい` 被 pykakasi 读成 `くんにあいたい`（应为 `きみに`），CER 0.29 是归一化误差，ASR 文本本身与目标一致。
- 我们的 MeanFlow probe 走 kit 的 phone-entry 元数据（无 BOW/EOW），**不是**官方 DataProcessor 格式；见 §2 第 3 点。对“preflow+embed 单独不行”的结论，因为 CFM 同格式对照也失败，所以结论不受这一限制影响。
- 只验证了 `soupC_step_16000.pt`；未测 `soupB4_step_12000`、`soupB35`、B5p/A 等其它权重。
- 没有训练。CPU FP32（MeanFlow 加载约 42–120 s；4 步 DiT 约 6 s / 句，CFM 32 步约 68 s / 句）。
- 所有 ASR 是“代理”，人工听审仍需做。

---

## 4. 下一步建议（按代价从低到高）

1. **preflow_embed 从“零训练候选”里划掉**（2/2 句失败，CFM 和 MeanFlow 都失败）。若还想让它成立，需要一个小训练实验：冻结 CFM DiT 训 preflow+embed，看能否把 CFM 的 Q00/Q03 从失败拉回正确；以现在的结果，预期不高（要补的是 LoRA 承担的那部分）。
2. **优先把“全量 kit 搬到 MeanFlow”测清楚**：它对 Q03 已经正确、Q00 错，说明 MeanFlow 直搬可能有部分可行性。下一步：跑完 9 条 `phrases_holdout`（至少 Q00–Q08）+ 若干 seed，加人工听审；再试 `<BOW>/<EOW>`（DataProcessor 格式）变体，排除输入约定影响。若成功率够，可作为**实验性 MeanFlow 日语方案**（无需训练，但依赖 kit 的 LoRA）；若不行，再转训练。
3. **MeanFlow 侧的训练路线**（若直搬不够）：不要再只训 preflow+embed，至少带上 **DiT LoRA（q/v 或更多层）**。目标用 CFM 教师（`model.pt` 或 CFM-JP kit）做轨迹/平均速度蒸馏，或 MeanFlow 恒等式/JVP。可把 kit 的 LoRA delta 当初始化（结构已在 MeanFlow 验证可合并）、但要在 MeanFlow 上重训；训练评测直接看 MeanFlow 4 步 ASR + 人工。
4. 如果“preflow+embed 自训”仍想做：先在 CFM 上把 Q00/Q03 训练到正确，再观察 MeanFlow 移植是否跟着好——用 3 中的教师/评测闭环。

---

## 5. Q03 确认（`きみにあいたい`，7 mora / 11 phones / 148 帧 = 2.96 s）

| 运行 | 底座 | 条件侧 | 步数 / cfg | F0 覆盖 | 绝对 cents 中位 | ±20c | ASR | 说明 |
|---|---|---:|---:|---:|---:|---:|---|---|
| `cfm_full_Q03_s32_c3.wav` | CFM | preflow+ja+LoRA | 32 / 3 | 1.000 | 5.5 | 82% | 君に会いたい | 正确（CER .29 是 pykakasi 把 君 读成 くん） |
| `cfm_preflow_embed_Q03_s32_c3.wav` | CFM | 仅 preflow+ja | 32 / 3 | 1.000 | 3.4 | 96% | ミンティアイ | 错 |
| `mf_full_Q03_s4.wav` | MeanFlow | preflow+ja+LoRA | 4 / 0 | 1.000 | 5.4 | 82% | 君に会いたい | **正确** |
| `mf_preflow_embed_Q03_s4.wav` | MeanFlow | 仅 preflow+ja | 4 / 0 | 1.000 | 3.0 | 95% | ご視聴ありがとうございました | 错（幻觉） |

Q03 说明：`preflow_embed` 的失败在第二句复现（CFM 与 MeanFlow 都是）；而 `mf_full`（含 LoRA）在 Q03 上与 `cfm_full` 识别一致。两句合起来：**preflow+embed only = 0/2；CFM 全量 = 2/2；MeanFlow 全量 = 1/2（Q03 对、Q00 错）**。

---

## 6. 产物

- 脚本：`probe_common.py`（kit 的 metadata/prompt 构造）、`probe_kit_cfm.py`（CFM：full/preflow_embed/base）、`probe_meanflow.py`（MeanFlow：base/preflow_embed/full，支持 1/2/4/8 步）、`probe_eval.py`（F0）、`probe_asr.py`（Whisper 代理）。
- 日志/音频/json：`.local\jp_research\probe\*`。文件名即上表 `运行` 列；每个 wav 旁边有 `.json`（步数、adapter、seed、帧数、peak/rms）与 `*.mel.npy`（最后一轮 Mel）。
- 汇总：`eval_all_Q00.json`、`asr_all_Q00.json`（Q00 的 F0/ASR），`cfm_preflow_embed_Q00_s32_c3.log` 等。
