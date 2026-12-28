# 日语数据对齐与音素方案：ds_dataset（DiffSinger）→ SoulX-Singer

版本 2 · 2026-12-26 · 只读核查 + `.local` 研究原型；**不改产品代码/模型**，与 M1.2 会话并行。\
v2 修订（当日第二轮）：**GS 不设 token、时长并入相邻音素；`sw` 保留为 token；保持“辅音对音符”**；并按核查更正 kit 的 `note_type` 约定（主路径 `ep_types` 全 2；见 §1.3）。\
关联：[日语方案调研](JP_MEANFLOW_OPTIONS_2026-12-26.md)（MeanFlow 兼容性、preflow-only/训练路线）、[PLAN.md](../PLAN.md) M4、[DESIGN.md](../DESIGN.md) §6–§7。\
本地统计以已获训练许可的样本为限，仓库不包含训练数据。
本文的统计都基于 `ds_dataset\JA_*`（去重，3365 段 / 9.241 h）；脚本与原型见 §7。

---

## 0. 结论

1. **“SoulX 的 embed 是音节、ds_dataset 是音素级”——对官方中/粤语成立，但不是全语言规律。** SoulX 论文明确：“For Mandarin and Cantonese, the modeling units are defined as character-level pinyin, whereas English is represented using phonemes”；`phone_set.json` 2820 = 20 special + 70 `en_`（ARPAbet 音素）+ 1529 `yue_`（带调粤音节）+ 1201 `zh_`（带调拼音音节）。**英语本来就是音素级 token**，只是放在一个词 token（`en_HH-EH1-L-OW1`）里、每个 note 用 `<BOW>…<EOW>` 包住，`DataProcessor` 用 `-` 拆开并在 note 内轮转分配帧。日语两条社区路线也都用**音素级** token（kit 49 个 IPA `_ja`，fixedllama 33 个 `jp_`）；它们没有造“日语音节/马莱 token”。所以日语走音素级不违反 SoulX 的设计；真正要解决的是下面第 2 点——音素 token 放进 SoulX 的 **note 单元**里怎么组织。
2. **ds_dataset 确实是“元音卡拍”，SoulX 的 note 起点是音节（辅音）起点。** 对 8 个 JA 集（每集前 120 行，PJS 98 行全量；非休止 note 共 19,921 个）：**90.8% 的 note 起点正好落在元音音素的起点**（音素边界到 note 起点的中位偏差 0.1 ms，p95 3 ms）；note 时长 ≈ 该元音到下一个元音的区间（= 元音 + 下一音节起首辅音；90.0% 的差 <30 ms）；元音前辅音簇（lead）中位 **65 ms**、p90 137 ms、p99 327 ms。`note_slur=1` 的 note 起点在**元音内部**（连音/一字多音），不产生新音素。其余约 9% 是 `N` 自身占 note（3.8%）、`cl`（0.24%）、GS/辅音/无边界等例外。
   - SoulX 是 note-level 模型：一个 note 对应一个“文本单元”（zh/yue 是一个带调音节 token；en 是一个词 token 内的多个音素），论文说 length regulator 把 note 的 type/pitch/text 嵌入按**每个音乐 note 的时长**展开到 Mel 帧。note 开始 = 音节开始（有辅音则辅音先起）；**不能**把 ds_dataset 的 `note_seq/note_dur` 直接当 SoulX 的 note 网格用。
   - 旁证：旧项目 Lianyu 的 score 基线（未 warp）TIFA vowel-onset 平均绝对误差 5.67 TIFA 帧 ≈ 57 ms，和 65 ms 的辅音 lead 同量级，符合“元音在 note 起点之后出现”。社区实现也如此：kit 的 `official_infer_ja.py` / `build_meta_from_notes` 把辅音放在 note 起点、元音在其后；fixedllama 以“音节”对 MIDI note，一个 note 一个 BOW/EOW 块、块内放 C(+V)。
3. **对齐方案（默认 K：每音素一个条目，兼容 kit）**：把 `ph_seq/ph_dur` 的真实音素时间作为唯一时间真相；按“起首辅音簇 + 元音核（或 N）/ 休止”切成**音节单元**；单元的音高取与“元音核”对齐的 DS note；每个音素一条 metadata 条目（时长用真实 `ph_dur`；音高=所属单元/当前 note 的音高；**按官方 note_type 语义：新 note 的音素 `type=2`，只有内部 note 断点后的续接段 `type=3`**）；DS 的 note 断点若落在元音内部 → 按断点拆元音、以 `type 3` 重复同一元音 token 并换音高（slur）；休止/`SP/AP/EP` → `type 1`。**GS 不设 token：其时长并入相邻音素**（见 §3.3）。这样训练出来的模型行为是“**note 起点=音节起点、元音在辅音之后**”；GAS 侧的“元音卡拍”仍按既有设计由 TIFA + 局部 C/V warp 完成（也可在 Score 里把元音条目的起点直接放到用户拍点，见 §5）。
4. 原型已在全部 3365 行上跑通（**v2：GS 并入相邻音素；type 按官方语义**）：**65,251 个音节单元；121,533 个音素条目；10,958 个休止条目；总帧数 1,663,401 = 9.241 h × 50 fps，精确相等**。落在单元内部的额外 note 事件 2,919 个（790 个吸附到音素边界、2,129 个在音素内部切开）；未归属 note 118 个（0.17%）、无 note 的单元 150 个（0.23%）、悬空起首辅音 31 个（0.1%）、量化后 0 帧的音素条目 394 个（0.33%，需要最短 1 帧规则）；`GS` 881 个已全部并入相邻音素。这些边角要在训练前清理/审查（§4）。
5. **音素方案**：自训（冻结 DiT + 训 preflow/embedding）建议**新设一套与 ds_dataset / TIFA-ja 对齐的 40 个日语音素 token**（`N, a i u e o, k s sh t ch ts n m r w y g z j d b p f h, ky gy ny hy my ry py by cl, ty dy gw kw v sw`；**`sw` 保留为 token**；**`GS` 不设 token，时长并入相邻音素**），**不要**为了“音节 embed”去造一百多个马莱/音节 token。只有想复用 kit 的 49 `_ja` 权重（preflow/embedding）时才用 49 IPA 表；fixedllama 的 33 `jp_` 是子集且无公开权重，不建议作为新设计。

---

## 1. SoulX-Singer 的 token / note 约定（核查）

### 1.1 官方词表与 token 粒度

| 类别 | 数量 | 形态 | 例 |
|---|---:|---|---|
| special | 20 | 角括号 token | `<PAD> <SP> <AP> <BOW> <EOW> <SEP> …` |
| en | 70 | **ARPAbet 音素**（元音带 0/1/2 重音） | `en_AA1`, `en_HH`, `en_UW` |
| yue | 1529 | 带调粤语**音节** | `yue_aa1` |
| zh | 1201 | 带调拼音**音节** | `zh_tian1`, `zh_shang4` |

- 论文（`assets/technical-report.pdf`，本次抽取到 `.local/jp_research/soulx_tech_report.txt`）：
  - “**For Mandarin and Cantonese, the modeling units are defined as character-level pinyin, whereas English is represented using phonemes.** To explicitly distinguish phoneme boundaries across different words, the phoneme sequence corresponding to each English word is wrapped with special boundary tokens, starting with `<BOW>` and ending with `<EOW>`.”
  - “the dataset is organized at the **musical note level**, which serves as the fundamental unit for synthesis. Specifically, each note is represented as a tuple consisting of its corresponding textual token, pitch class, and note type. The note type … values 1, 2, and 3 corresponding to rest, lyric, and slur notes.”
  - “the embeddings corresponding to note type, note pitch, and text tokens are expanded **according to the duration of each musical note**, aligning all note-level representations to the mel-spectrogram time scale.”
- 官方 metadata 例子（`..\SoulX-Singer\example\audio\music.json` 等）：`phoneme / duration / note_pitch / note_type` 四个列表**等长、逐 note**；`zh_*` 一条 = 一个音节；`<SP>` 是休止（type 1）；`type 3` 是重复同一个音节的 slur note（如 `zh_shang4` 连续出现、第二/三次标 3）；`en_*` 条目形如 `en_HH-UW1`（一个词内多个音素用 `-` 连起来）。

### 1.2 `DataProcessor` 实际做了什么（`soulxsinger/utils/data_processor.py`）

- 对每个 metadata 条目（= 一个 note）：先插 `<BOW>`，再加 token，再插 `<EOW>`；`note_pitch`/`note_type` 按 token 复制给 BOW/token/EOW。
- 若条目以 `en_` 开头：按 `-` 拆成 `en_` 开头的多个音素，末尾加 `<SEP>`；它们都在**同一个** BOW…EOW 内。
- `mel2note`：首帧=BOW，末帧=EOW；中间帧 `while k+j < next_start: mel2note[k:k+j] = ph_idx+1 … ph_idx+j` —— **note 内的 j 个 token 在整个 note 时长上均匀轮转**（不是按真实音素时长对齐）。所以官方 en 路线是“note 内均匀的多个音素 token”，不是细粒度对齐。
- 其余语言（zh/yue/任何单 token 条目）：中间帧全部是这一个 token。
- 结论：**note 是基本单位；note 内可以有一个（音节）token 或多个（词内音素）token**；note 起点的语义 = 这个 note 的文本单元开始。

### 1.3 两条社区日语路线对 note 的用法

| | kit（49 `_ja` IPA） | fixedllama（33 `jp_`） |
|---|---|---|
| 单元 | 每个 phone 一条 metadata 条目（kit 的 `build_meta_from_notes`） | 每个**音节**一条（`lab_phonemes_to_notes`），token 字符串 `jp_k-a` |
| 一条里的音素 | 1 个（C 与 V 是两条） | 1–2 个（C+V，用 `-` 连接） |
| DataProcessor | 不用改 | fork 里改了 `data_processor.py`：`jp_` 前缀的 token 按 `-` 拆成 `jp_*` 音素（不加 `<SEP>`），一个 note 内轮转 |
| note_type | **主路径（`synth_prompt*.py`、`batch_eval*.py`）用 `phrases_*.json` 的 `ep_types`：holdout/long 配置里全为 2**（每个 phone 条目 type 2，同 note）。`official_infer_ja.py`（另一条官方基线脚本）才把 C 设 2、V 设 3 | 音节正常=2，slur=3，休止=1 |
| note 起点 | 音节的第一个音素（C） | 音节的第一个音素（C） |

> 更正（2026-12-26 第二轮核查）：之前说“kit 约定 C=2、V=3”来自 `official_infer_ja.py` 的基线脚本；kit 的主推理 `synth_prompt.py` / `synth_prompt_lt.py` 及 eval 脚本走 `build_seg(e)` 的 `ep_types`，其 `phrases_holdout.json`（107 个 phone）与 `phrases_long.json`（318 个）**全部是 2**。因此 K 方案的 `note_type` 按官方语义：**正常音素条目=2，只有内部 note 断点之后的续接段=3**（详见 §3.2）。

**所以“SoulX 是音节”只描述了官方 zh/yue 的 token 粒度；模型完全可以吃音素级 token**——en 已证明，两条日语路线也都走音素级。对 ds_dataset 来说，不需要把 40 个音素合成音节 token；需要的是选择 **K 或 S** 哪种 note 内组织方式（§3）。

---

## 2. ds_dataset 的 note 网格（核查）

### 2.1 统计（每集前 120 行；PJS 98 行全量；非休止 note 19,921 个）

| 数据集 | 非休止 note 起点 | 其中起点在元音 | N | cl | 其它/无边界 | 元音占比 |
|---|---:|---:|---:|---:|---:|---:|
| JA_itako | 2789 | 2573 | 104 | 0 | 112 | 92.3% |
| JA_ofuton | 1854 | 1753 | 66 | 5 | 30 | 94.6% |
| JA_kiritan_singing | 2300 | 2073 | 90 | 29 | 108 | 90.1% |
| JA_namineritsu_normal | 2365 | 2252 | 38 | 4 | 71 | 95.2% |
| JA_lianyu_1222 | 2990 | 2771 | 64 | 0 | 155 | 92.7% |
| JA_f00001j_yoko_fix | 1521 | 1411 | 70 | 8 | 32 | 92.8% |
| JA_pjs | 4268 | 3561 | 233 | 0 | 474 | 83.4% |
| JA_oniku_kurumi | 1834 | 1698 | 92 | 2 | 42 | 92.6% |
| **合计** | **19921** | **18092** | **757** | **48** | **1024** | **90.8%** |

其它数值：
- 对所有 note 起点求最接近的音素边界：95%+ 在 50 ms 内；元音起点的情况中位偏差 0.1 ms、p95 3 ms（基本精确对齐）。
- `note_dur − 元音 ph_dur`：p10 0 ms、p50 +48 ms、p90 +119 ms——因为 note 区间还包含**下一音节的起首辅音**。把“元音开始 → 下一个元音开始前的所有非元音音素之和”与 `note_dur` 比较：**90.0% 的差 <30 ms**（中位差 0 ms）。即 note 区间 = [本元音, 下一元音)，辅音归在下一个音节的起点、物理上落在前一个 note 区间的尾部。
- 元音前辅音簇（lead，从前一元音之后到本元音之前的连续辅音时长和）：**中位 65 ms，p90 137 ms，p99 327 ms，max 1.358 s；16.4% 为零**（元音直接起音）。
- `note_slur=1`：itako 364、ofuton 151、kiritan 363、namineritsu 338、lianyu 218、oniku 90 个（1.4%–4.0% 的 note）；**起点落在元音内部**（例：itako01_003 的 `e` 0.464 s 跨 note 20（G3−8，0.323 s）+ 21（A3+10，0.141 s，slur=1））。PJS 无 `note_slur` 列；`JA_f00001j_yoko_fix` 只有 `note_glide`，全为 `none`（3358 个）→ **不能依赖 slur 列，必须由“note 起点是否在音素内部”推断**。
- 例子（`JA_itako` / `itako01_000` 开头，秒）：
  - 音素：`SP 0–1.00 | AP 1.00–1.49 | d 1.49–1.50 | a 1.50–1.64 | r 1.64–1.68 | e 1.68–1.77 | m 1.77–1.83 | o 1.83–1.98 | o 1.98–2.16 | k 2.16–2.27 | a 2.27–2.46 | s 2.46–2.59 | e 2.59–2.78 | n 2.78–2.88 | a 2.88–3.33 | i 3.33–3.72 | AP 3.72–3.95 | d 3.95–3.96 | a 3.96–4.09 | …`
  - DS notes：`rest 1.00 | rest 0.50(1.00–1.50) | F#4 0.18(1.50–1.68) | G4 0.15(1.68–1.83) | G4 0.15(1.83–1.98) | G4 0.29(1.98–2.27) | G4 0.32(2.27–2.59) | G4 0.29(2.59–2.88) | E4 0.45(2.88–3.33) | D4 0.39(3.33–3.72) | rest 0.24(3.72–3.96) | …`
  - 可以看到每个 note 起点都 = 元音起点（a@1.50=F#4、e@1.68=G4、o@1.83、o@1.98、a@2.27、e@2.59、a@2.88、i@3.33）；`d@1.49、r@1.64、m@1.77、k@2.16、s@2.46、n@2.78` 等起首辅音都在对应 note 起点**之前**；最后 `d@3.95` 被放在 `rest(3.72–3.96)` 的尾部（下一音节“da”的起首辅音）。
- 例外/噪声（约 9%）：`N` 有自己的 note（体量核，如 `a N n a` 中 N 占一个 note）——v2 原型中 N 单元 2,069 个，作为 coda 的 25 个；`cl` 占 note 起点 48 次；GS 在 kiritan/namineritsu/oniku 中出现（如 `g a GS i w`，GS 可以有自己的极短 note）；还有少量 note 起点落在辅音中间（如 kiritan 05_seg012 的 F4−49 在 `sh` 内、pjs004 的 G3+44 在 `t` 内）——属于标注粒度/量化差异，要对齐吸附处理。

### 2.2 SoulX 侧“辅音与音符对齐”的依据

- 论文的 note-level 建模 + zh 的 token 是整个带调音节 + length regulator 按 note 时长展开 → 音节（含起首辅音）从 note 起点开始。没有单独的“辅音时长”输入。
- 官方 metadata 的 `zh_shang4`（type 2）后接 `zh_shang4`（type 3）就是“同一个音节的 slur note”；即一个音节的音高变化/连音用 note_type 3 的重复 token 表示。这与 ds 的 `note_slur=1` 语义一致。
- 社区实现（§1.3）：kit 的 C 在 note 起点、V 在其后（`cd = min(0.045, max(0.02, 0.30*d))`，V 取剩余）；fixedllama 一个 MIDI note=一个音节，块内 C→V。
- 旧项目 TIFA 基线：未做局部 warp 的 score 模式，元音起点平均误差 5.67 TIFA 帧（≈57 ms，见旧 `docs/phase2/FINAL_RHYTHM_SOLUTION_2026-12-24.md`）——和“note 起点先出辅音、元音后到”相符（旁证，不是严格证明）。

**结论：用户两点均成立，但需精确化**：(1) “音节级 embed”只针对 zh/yue，en 与两条 JP 路线都是音素级；(2) “元音卡拍 vs 辅音对音符”是真差异，且是数据转换的关键。

---

## 3. 数据对齐方案

### 3.1 三个时间网格，不要混

| 网格 | 谁定义 | 起点含义 |
|---|---|---|
| DS 音素网格 | `ph_seq` + `ph_dur` | 每个音素的真实起点/终点（最可信） |
| DS note 网格 | `note_seq` + `note_dur` + `note_slur` | **元音起点**到下一元音起点（vowel-to-vowel）；slur note 在元音内 |
| SoulX note 网格 | metadata 的 `phoneme/duration/note_pitch/note_type` 每条 | **音节起点**（起首辅音簇开始）到下一音节起点 |

转换的实质：**丢弃 DS note 的边界作为时间依据，只保留它的“音高+连音”信息；用音素网格重建 SoulX 的 note 单元。** 不要把 DS `note_dur` 直接喂 SoulX。

### 3.2 方案 K（默认推荐：每音素一个条目，兼容 kit 的 49 `_ja` 与 GAS 现有前端）

输入：一行 ds_dataset（`ph_seq, ph_dur, note_seq, note_dur, note_slur`），输出：SoulX metadata 的 `phoneme[] / duration[] / note_pitch[] / note_type[]` + 帧级 `f0`。

1. **解析/规范化**：`note_seq` 解析为 MIDI（整数，四舍五入掉后附 cents；音高斜率交给 f0 或 slur 拆分）；`rest`→type 1/pitch 0。`note_slur` 可能缺失 → 用“note 起点是否落在元音内部”推断。
2. **处理 GS（按 2026-12-26 用户决定：不设 token，合并进相邻音素）**：把每个 `GS` 的时长并入相邻音素——优先并入后续第一个非停顿音素（没有后续则并入前一个）；GS 自身不产生条目，也不单独成单元。并入后该音素的起点提前到 GS 起点。GS 上的 DS note 断点按通用规则处理（若在音素内部 → 内部切分；若恰在边界 → 吸附）。v2 原型全量并入 881 个 GS。
3. **切音节单元**（只看音素流；GS 已合并）：
   - 遇 元音 `a i u e o`：本单元 = 此前累积的起首辅音簇 + 该元音。
   - 起首辅音簇：元音之前连续的辅音（含 `ky gy …`、`cl` 等；不含停顿）。单元起点 = 簇中第一个音素的起点；元音只有自己的单元（V 单独）。
   - `N`：若它的起点与某个非休止 DS note 起点对齐（±30 ms）→ **自成一个单元**（体量核）；否则作为前一单元的 coda（原型 25 个）。
   - 停顿 `SP/AP/EP` 跳过（归休止）；`en/*` 见 §3.3。
4. **把 DS note 指给单元**：非休止 note 落在某单元区间 [start,end) 内即属于该单元（note 起点一般=单元里的元音起点）。
   - 单元的第一个 note = **基准音高**（该音节所有音素的初始音高）。
   - 单元内后续 note（音高变化）：
     - 起点在音素边界 ±30 ms 内 → **吸附到边界**，从该音素起换为该 note 音高（例如原 GS 处的 note 断点，在 GS 并入相邻元音后若位于元音内部，则按内部切分处理）。
     - 起点在音素内部（典型是元音内部 = slur）→ 在起点**切开该音素**：前半段旧音高、后半段新音高，都是同一个 token。
5. **生成条目（K）**：每个音素 → 一条；`duration` = 真实 `ph_dur`（被切开的按段）；`note_pitch` = 当前生效的 note 音高；**`note_type` 按官方语义：新音节（= 该单元的第一个 note）的所有音素条目 = 2；只有落在该单元内部 note 断点之后的续接段（slur / 切开的后续段）= 3；休止 = 1**。
   - 这与 kit 主推理路径一致：`synth_prompt*.py` 的 `phrases_holdout/long` 全部 `ep_types=2`。`official_infer_ja.py` 的“每音节 C=2、V=3”是另一条基线脚本，不用于本方案。
   - `V` 单元：元音 type 2。
   - `N` 单元：N type 2。
   - `cl`：作为下一元音单元的第一个音素；例如 `cl ch a` → 一个单元，`cl, ch, a` 都 type 2（除非其间有 note 断点）。
6. **休止**：所有未被上面条目覆盖的时间（停顿音素 + 纯间隔）→ `<SP>` 条目，type 1、pitch 0、duration=间隔；相邻合并。
7. **帧量化**：24 kHz / hop 480 = **50 fps**；不要逐条 `round(d*50)`——用**累计边界** `F_i = round(50 * t_i)`、帧数 = `F_{i+1} − F_i`，保证总帧 = `round(50*T)` 不漂移。
   - **最短 1 帧**：本数据 0.94% 的音素 <20 ms（多为 `r` 632、`t` 155、`d` 71 …），累计量化后出现 0 帧条目（v2 原型 394 条，0.33%）。对 0 帧条目要从相邻（通常是元音）“借”1 帧（保持总帧不变），否则 `d(0.01s)` 这类起音/C 的条目会消失。
8. **f0/wav**：44.1→24 kHz 重采样；按 50 fps 提取 RMVPE 真实 f0（训练用的 `f0_frames`）与 note 音高派生的 f0（`f0_from_note`）分开保存（kit 的训练按比例混用）。DS 的 `note_seq` 带 cents，可作为 note-f0 的 cents 精度来源（SoulX 的 `note_pitch` 是 int，吃不到 cents）。
9. **自检**：entry 时长和 = `T`（音频长度）± 1 帧；每个非休止 DS note 要么映射为某单元基准，要么成为边界/内部拆分的 note 事件；重建验证：K 条目的元音起点 = DS 元音起点（直接由 ph_dur 保证），且单元起点 = 元音起点 − 起首辅音簇时长；抽查 TIFA。

### 3.3 规则备忘（ds_dataset 现象 → 处理）

| DS 现象 | 频率（全量，见 §6） | 处理 |
|---|---|---|
| CV/CkyV 等，note 起点在元音 | 90.8% note 起点 | 单元 = C 簇 + V；该 note 段内的 C、V **都是 type 2**（同一 note），同音高；单元起点移到 C 簇起点（辅音与音符对齐） |
| V 单独（元音起音）| — | 单元 = V，type 2 |
| 长音/重复元音（`o o` 等）| 常见 | 每个元音是独立单元；若第二个元音有自己的 note → 新 note 新 type 2（不是 slur）；若 note 起点落在同一元音内 → 拆元音（type 3，换音高） |
| `note_slur=1`（或 note 起点在音素内）| 1395 个 labeled；v2 原型内部切开 2129 个（含 GS 并入造成的原元音边界）| 在音素内按 note 起点切开：第一段 type 2、后续段 type 3（同一 token，新音高）；不增加音素种类 |
| `N` 在 note 起点 | 3.8% 的 note 起点 | 独立单元 `N`，type 2，用该 note 音高（v2 原型 2069 个单元） |
| `N` 非 note 起点（coda）| v2 原型 25 个 | 并入前一单元；若同一 note 内则仍为 type 2，只有 note 断点之后的段才为 type 3 |
| `cl`（促音）| 647 个音素；48 次在 note 起点 | 归下一元音的起首辅音簇（`cl ch a` → 一个单元，cl 先起）；作为单元首音素 type 2 |
| `GS`（喉塞/起音）| 881 个（kiritan 308、namineritsu 537、oniku 36） | **不设 token、不单独成单元**：时长并入相邻音素（优先后一个非停顿音素，无则前一个），该音素起点提前到 GS 起点；GS 上的 note 断点按通用吸附/切分规则处理 |
| `EP` | 308 | 休止（→SP） |
| `SP/AP` | 8576 / 3818 | 休止；合并 |
| `en/*`（6 个 lianyu 片段，38 个 token）| 38 | 用官方 `en_*` 行（需映射 stress）或直接丢弃这 6 段；不进 JP token 集 |
| `sw` | 4（仅 itako）| **保留为 token（`jp_sw`）**；TIFA-ja 的 40 符号无 sw，只影响“TIFA 对齐视图”的映射（可映射 s+w 或在该视图跳过） |
| `note_glide` 全 none；PJS 无 slur 列 | f00001j 3358、pjs 全部 | 不依赖 slur 列；用 note 起点是否落在音素内部来推断 |
| note 起点在辅音中间（kiritan/pjs 少量）| 例：kiritan 05_seg012 的 F4−49 在 `sh` 内、pjs004 的 G3+44 在 `t` 内 | 吸附到最近音素边界（30 ms）；超出容差则按内部切分并记录 |
| `notes_unassigned` / `units_without_note` / `dangling_onset` | 118 / 150 / 31（原型） | 训练前清理：日志 + 人工审查（多为标注/量化边角） |

> **K 的 `note_type` 按官方语义**：type 2 = 新 note（一个音节段内所有音素），type 3 = 同一单元内后续 note 段（slur/切开的续接），type 1 = 休止。这与 kit 主推理路径（`ep_types` 全 2）一致；`official_infer_ja.py` 的 C=2/V=3 是另一条基线脚本的约定，不采用（见 §1.3 更正）。

### 3.4 从标注转换时要检查的边界

本地原型 `align_convert_check.py` 对比了元音卡拍的 DS 标注与逐音素的 K 表示。起首辅音可以早于原谱元音拍点。相邻同元音各有新音符时，后一个元音仍用 type 2。另有约 12 ms 的短辅音在 50 Hz 网格上舍入为零帧，需按 §3.2 第 7 条处理。原始逐音标注和转换结果仅留在本地。

### 3.5 备选 S（音节条目，fixedllama/官方 zh 语义更近）

- 一个音节 = **一条** metadata；`phoneme` 用 `-` 连接（如 `jp_d-a`、`jp_cl-ch-a`）；`note_pitch` = 该音节音高；`note_type` = 2（普通）/ 3（slur）/ 1（休止）；`duration` = 整个音节（起首辅音簇 + 元音 + coda）；slur note 追加同 token 的 type 3 条目（时长=元音内的分段）。
- 需要：改 `DataProcessor` 支持 `jp_` 的 `-` 拆分（fixedllama 已给出补丁），并且**不要**用官方的“note 内均匀轮转”来对齐——应改成按真实 `ph_dur` 分配 note 内的帧（自定义 `mel2note`），否则 C/V 时长信息丢失（fixedllama 正是均匀轮转 + 把 note 时长 clamp 到 0.12–2.0 s）。
- 优点：与官方 zh/English 的 note 结构最一致；一个 BOW/EOW 块 = 一个音节。缺点：GAS 现有 `frontend.cpp`（`expand`：每个 note 一个 token，BOW/token/EOW 三段）需要扩成多 token note；kit 的 49 `_ja` 权重是用 K 训的，不直接兼容。
- **当前建议走 K**：可复用 kit 的 49 `_ja` 预训练权重/约定，也与 GAS 现有“每 note 一条 token”的前端兼容；S 留作自训时更“正统”的备选。

### 3.6 与 GAS 推理侧的关系（“元音卡拍”怎么办）

- K 下，模型的 note 起点 = 音节（辅音）起点。**中文旧链的用法不变**：Score 的音节起点给模型 → 生成 → TIFA 量真实元音位置 → 局部 C/V warp 把元音搬到用户拍点 Bᵢ（DESIGN §7.2 的 α=1 公式）。因此本方案**不要求**模型自己把元音放在拍上，而是训练数据与“音节起始→音符起始”的模型语义对齐，避免把 DS 的“元音在 note 起点”学进模型而与 Score 语义打架。
- 也可以（需实验）在 GAS 的 JP Score 里直接显式给出 C/V 两个条目：V 条目起点 = Bᵢ，C 条目起点 = Bᵢ − 辅音时长（K 的训练就是这个结构）。“元音卡拍”直接入 Score，TIFA/warp 负责残余偏差；是否比 warp 方案更好待 A/B。无论哪种，**都必须保留 TIFA 验证/修正**，不能假设模型严格守时。
- prompt 也要用同一套约定（起首辅音在 note 起点；type 2 = 新 note、type 3 = 内部续接，或按 S），并保证 reference 与 target 的时间轴一致。
- GAS `frontend.cpp` 当前只支持“每 note 一个 token”（BOW/token/EOW）；K 的单 token 条目正好能吃，但 **JP 的 Score 生成器必须产出按音素拆分的多条 entry（含 C、V 各自的 duration/type/pitch）**——这是 M2/日语接入的改动点。`Score::encode` 的 3000 token 上限：2860（40 个新 token）没问题；fixedllama 的 3033 词表会超（需重排或扩上限）。
- 若选 S，则需要改前端与 `mel2note`（多 token note、按真实音素时长），工作量更大。

---

## 4. 音素方案

### 4.1 ds_dataset 的实际音素

- 40 个日语音素（去 SP/AP/EP/GS 与 `en/*`）：`a i u e o N k s sh t ch ts n m r w y g z j d b p f h ky gy ny hy my ry py by cl dy ty gw kw v sw`。
- 频次（全量 3365 行，全部音素 133,025 个）：元音 `a 18557, o 14254, i 13370, u 8669, e 8332`；辅音 `k 7761, n 6696, t 5818, r 5799, m 4906, s 3094, d 2618, w 2476, sh 2008, y 1966, g 1861, h 1414, b 1356, ts 1112, ch 900, z 860, j 612, f 549, p 450, ky 203, ry 186, ty 106, hy 91, gy 90, ny 89, my 87, by 80, v 65, py 63, dy 56, kw 53, gw 51, sw 4`；`N 2095, cl 647`；特殊 `GS 881, EP 308, AP 8576, SP 3818`；`en/* 38`（6 段）。
- **TIFA-ja 40 符号**（从 `tifa-1.0-st-q4_0.gguf` 的 `tifa.vocab.json` 读出）：`N a b by ch cl d dy e f g gw gy h hy i j k kw ky m my n ny o p py r ry s sh t ts ty u um v w y z`。与 ds 并集只差：数据有 `sw`（4 次），TIFA 有 `um`（数据没有）。

### 4.2 三套候选 token 表

| 方案 | 词表 | 优点 | 问题 |
|---|---|---|---|
| kit 49 IPA `_ja` | base 2820 + 49（ids 2820–2868） | 有公开权重（preflow/embed 可 warm start）、有评测 | ds 的 40 音素 → 49 IPA 需等价映射，且**缺长音/无声化/促音长短变体的标注**（映射会丢信息）；kit 的 preflow 是用 49 token + K 约定训练的 |
| fixedllama 33 `jp_` | base + 180 unused + 33（ids 3000–3032） | 有训练代码与 `jp_phoneme_mapping.json` 初始化；接近 ds 标注 | 无公开权重；把 N 并到 `jp_n`，无 `ty dy gw kw v`；3033 词表超 GAS 3000 上限；v2/v3 策略不统一 |
| **新 40 音素表（推荐自训）** | base 2820 + 40（`jp_a`…`jp_sw`）→ 2860 | 与 ds 标注 **1:1**、与 TIFA-ja 几乎 1:1（除 `um`/`sw`）；无 IPA 映射损失；便于 TIFA 对齐与统一时间轴；可仿 fixedllama 从 `en_*` 行初始化 | 无现成权重；需自己训 preflow/embed（正是当前计划） |

- 推荐：**新 40 表**（**含 `sw`**）。命名用 `jp_*` 或 `ja_*` 均可，但不要与 kit 的 `_ja` 49 混用；id 放在 base 2820 之后，顺序与 `phone_set.json` 一致。**`GS` 不设 token：时长并入相邻音素**（用户决定）。`EP`→休止，`en/*`→官方 `en_*` 或丢掉 6 段。
- 初始化（`en_*` 相似音素）：可直接复用 fixedllama 的思路与表并扩展（`a←en_AA1`、`i←en_IY1`、`u←en_UW1×0.5`、`e←en_EH1`、`o←en_OW1`、`r←en_L×0.5`、`ts←T0.6+S0.4`、`ky←K0.6+Y0.4`、`cl←<SP>均值+噪声`、`N←en_NG` 或 `en_N`、`v←en_V`、`f←en_F`、`sh←en_SH`、`ch←en_CH`、`j←en_JH`、`ty←T+Y`、`dy←D+Y`、`kw←K+W`、`gw←G+W`、`sw←S+W` …），再 L2 归一化 + 全局 std 匹配。**这些都是起点**：新 token 行需要放开训练（至少 40 行），基座 2820 行冻结以保护中英粤。
- **注意 `S` 方案**下多音素 token 串（如 `jp_d-a`）不能直接作为 `phone2idx` 的键（固定音素表只有单音素）；需要像 fixedllama 那样在 DataProcessor 里拆。K 不需要这一点。

---

## 5. 需要拍板 / 未验证

1. **K 还是 S？** 我推荐 **K**（默认）：能复用 kit 的 49-token 权重约定、GAS 现有前端无需多 token note；S 更贴官方 zh 语义但要改 DataProcessor/前端。K 的 `note_type` 已按官方语义（2=新 note，3=续接/slur）修订。
2. **已定**：`GS` 不设 token，时长并入相邻音素（v2 原型已做，881 个）；`sw` 保留 token（`jp_sw`）。
3. **`en/*` 的处理**：用官方 `en_*` 行（需映射重音）或丢弃这 6 段（38 个 token）——成本极低，待定。
4. **帧量化**：0 帧的 394 个条目（0.33%）需最短 1 帧规则；是否允许相邻元音少 1 帧。
5. **未验证**：原型只检查了“时长覆盖=总帧数、单元/条目数量、note 归属”；没有产出最终 metadata/f0，也没有跑 TIFA、训练或听测。`other/no-boundary` 的 9% 例外（尤其是 kiritan/namineritsu 的 GS 型 note 与 PJS 的辅音中 note 起点）需要逐类人工审查后再进入训练。
6. 与上一轮路线的关系：K 与 [JP_MEANFLOW_OPTIONS §9](JP_MEANFLOW_OPTIONS_2026-12-26.md) 的“冻结 DiT、训 preflow+embed、CFM→MeanFlow 移植”配套；如果走 kit 49-token warm start，就用 kit 的 K 约定；如果从新 40 表自训，K 仍是这个方案（只是 token 换成新表），S 也可以作为自训的“正统”对照实验。

---

## 6. 数据/统计口径与文件

- 全部统计只读：`ds_dataset\JA_*`（去重）；`JA_lianyu_1222_norm` 是同一 170 段的响度副本，不计入。
- `align_check.py`：note 起点 ↔ 音素边界的 50 ms 容差检查（每集前 120 行）。
- `align_scheme_stats.py`：分集元音/N/cl/other 占比、辅音 lead 分布；`note_glide`、EP/GS 上下文。
- `align_detail.py`：全音素种类直方图、note_dur−元音时长、slur 例子。
- `align_convert_check.py`：K 方案原型 + 全量统计；`sample_itako01_000_converted.json` 为示例转换结果。
- `slur_diag.py`：单元内额外 note 的去向分类（inside phone / boundary；slur 标签对照）。
- `tifa_vocab.py`：TIFA-ja 40 符号。

**原型汇总 v2（3,365 行，全部可解析；GS 并入相邻音素、官方 note_type 语义）**

| 量 | 值 |
|---|---:|
| 非休止 DS note 起点 | 68,138 |
| 音节单元 | 65,251 |
| 音素条目 | 121,533 |
| 休止（SP）条目 | 10,958 |
| 单元内额外 note：吸附到边界 / 在音素内部切开 | 790 / 2,129 |
| N 单元 / N coda | 2,069 / 25 |
| GS（并入相邻音素，不设 token） | 881 |
| 未归属 note / 无 note 单元 / 悬空起首辅音 | 118 / 150 / 31 |
| 量化后 0 帧条目 | 394 |
| 总帧 / 期望帧（9.241 h × 50 fps） | 1,663,401 / 1,663,401 |

> 说明（v2）：`GS` 881 个已将其时长并入相邻音素（优先后一个非停顿音素），不产生 token/单元；`EP` 当停顿；`en/*` 从音素流中跳过（会变休止）；`sw` 保留为 token；note 起点 ≤30 ms 的偏差吸附到最近音素边界；未做最短 1 帧修正。正式数据管线要补这些策略并人工抽检未归属项。
