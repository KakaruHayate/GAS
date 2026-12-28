# 日语方案调研：MeanFlow 基座、两条 CFM 参考与 JA 数据集

版本：调研草稿 v1 · 2026-12-26\
本文记录日语适配调研和本地只读检查，未进行训练或推理。
依据：[PLAN.md](../PLAN.md)、[DESIGN.md](../DESIGN.md)、[MEANFLOW_REPORT.md](MEANFLOW_REPORT.md)、旧项目 `mureka-sampler\docs\phase2\FIXEDLLAMA_JP_LORA_REVIEW_2026-12-24.md`、旧 `out/analysis/jp_lora/REPORT.md`，以及 2026-12-26 对两条参考的在线复核、对本地权重的只读检查和对 `ds_dataset` 的只读盘点。

---

## 0. 结论（TL;DR）

1. **两条日语参考都停留在 CFM 基座，和 MeanFlow 不是可直接替换的关系。** syxppp kit 是 49 个 IPA `_ja` token + DiffLlama q/v LoRA + preflow 微调，推理和评测都走 32 步、CFG 3/4（并依赖 prompt_scale 之类的 CFM 期调参）；fixedllama 路线是 33 个 `jp_` token + preflow LoRA + cond_emb/embedding、冻结 DiffLlama，同样是 CFM 训练。截至 2026-12-26 没有发现公开的、适配 MeanFlow 的日语权重或训练代码。
2. **MeanFlow 只换了 DiT，条件侧和声码器逐位没变。** 对照 `model.pt` → `model-mf.pt`：588 vs 587 个 state_dict key；`diff_estimator` 260/260 个 tensor 全部变化并新增 `interval.weight`（1024×1024）；其余 327 个 tensor 全部 `torch.equal`（preflow 40、note_text_encoder 3000×512、pitch/type/f0 encoder、cond_emb、Vocos）。所以 kit 的 49 行 `_ja` 嵌入（原嵌入行 2820–2868）和 40 个 preflow tensor 与 MeanFlow **键名、形状、数值参照全部对得上**，问题集中在 DiT 上的 LoRA 与 CFG 失效。
3. **但 kit 的“LoRA”不是小补丁。** 只读权重检查：44 个 LoRA delta 的 Frobenius 范数相对对应 q/v 基座权重，中位数约为基座的 **77%**（0.39–1.998），而 CFM→MeanFlow 在同样的 q/v 上的相对变化中位数只有 **3.5%**（2.4%–7.7%）；两者方向余弦中位数约 0。也就是说，日语适配量远大于基座蒸馏带来的权重位移；把 LoRA 直接加到 MeanFlow 权重上值得先做**零训练移植探针**，但不能预设成功。共训出来的 `ja` 行（范数均值 5.22，基座行 22.53）和 preflow（相对变化中位 24%）也是显著修改，不是轻量 nudge。
4. **MeanFlow 只接受 1/2/4/8 步、cfg=0，且没有负分支。** kit 的最优配置（cfg=4 / prompt_frames=250 / prompt_scale 0.65–0.9、32 步）在 MeanFlow 下不可达；“CFM 32 步效果”不能当作 MeanFlow 4 步的预期。
5. **建议按 A → B 的顺序，C 只作经项目方同意的实验性旁路：**
   - **A（先做）**：零训练移植探针——`model-mf.pt` + kit 的 49 行嵌入 + kit preflow + 把 kit LoRA delta 加到 MeanFlow 的 q/v 上，cfg=0 跑 1/2/4/8 步；只求“比不加适配器明显接近可懂、稳定”，不当作产品路线。
   - **B（A 不够时）**：在 MeanFlow 上做日语适配训练——先冻结 DiT 只训条件侧（ja 行 + preflow；cond_emb 跨语种共享，默认不动），再考虑 DiT LoRA；必须补一个 MeanFlow 一致的目标（JVP 的 MeanFlow loss 或从 CFM 教师蒸馏），**官方/Loxi 都只有 MeanFlow 推理，没有训练器**。这是研究工程，不是改配置。
   - **C（旁路）**：先用 kit 的 CFM 模型导出成 GAS 现成 CFM 路径可跑的日语实验包（32 步、cfg 3/4），只用于打通 假名→token→TIFA→Score→提示音 全链和取得可听的对照；它违反“产品推理用 MeanFlow”的现行设计，需项目方明确同意，且只能标实验性。
   - **D（不建议）**：用 `ds_dataset` 从零重训 SoulX。标签只有 9.24 小时，且需要实现 MeanFlow 训练/大规模算力；不是本项目的默认范围。
6. **数据够做增量适配，但许可风险高。** `JA_*` 去重后 8 个数据集、**3,365 段 / 9.241 小时**（`JA_lianyu_1222_norm` 是同 170 段的规整副本，不计入；含它 9.711 h）。全部 44.1 kHz 单声道，均带 `ph_seq/ph_dur/note_seq/note_dur`，除 `JA_pjs` 和 `JA_f00001j_yoko_fix` 外均有 `note_slur`；每段都能在 CSV 找到对应行。日语音素并集 40 个，**与 TIFA-ja 的 40 个符号几乎逐一对应**（只差数据独有的 `sw` 和 TIFA 独有的 `um`），很适合作为统一时间轴的 phone 视图；但它与 kit 的 49 IPA token、fixedllama 的 33 `jp_` token 都不是同一套，需要显式映射。**许可上，只有 PJS（CC BY-SA 4.0）与 NIT-SONG070-F001（按 HTS Voice README 为 CC BY 3.0）较明确可训练；东北きりたん/イタコ、おふとんP、御丹宮くるみ 限非商用且分发模型需批准，波音リツ DB 条款禁止用于基座/微调，`JA_lianyu_1222` 身份（疑为“潋妤 Lian Yu”而非洛天依）与许可未确认**（网络核查，见 §5.1，非法律意见）。
7. **一个需要拍板的 token 设计问题。** 如果走 A/B 并复用 kit 初始化，就用 kit 的 49 个 `_ja` IPA token（更丰富的区别特征，但有映射损失：本地数据没有无声化/长音等显式标注）；如果先在本地数据上从条件侧自训，则 TIFA 对齐的 40 符号集合更省事。两套不能混用，模型、词表、前端、导出必须成套。

---

## 1. 基座已切到 MeanFlow：对日语意味着什么

### 1.1 已核实的事实

| 项 | CFM 基座 | MeanFlow | 证据 |
|---|---|---|---|
| 权重 | `SoulX-Singer/model.pt`，2,818,092,278 B | `model-mf.pt`，2,822,276,153 B，SHA-256 `99a8e26e…`；来自 HuggingFace `Soul-AILab/SoulX-Singer` | [MEANFLOW_REPORT.md](MEANFLOW_REPORT.md) §2；旧 `out/analysis/meanflow/REPORT.md` §1 |
| diff_estimator | 260 tensor | 260 tensor 全部变化 + `interval.weight` (1024,1024,F32) | 同上；本次只读复核一致 |
| 非 DiT | — | **327 个 tensor 与 CFM 逐位相同**：preflow 40、note_text_encoder (3000×512)、note_pitch/type/f0 encoder、cond_emb、vocos、mel | 本次 `compare_weights.py` 复核，和旧报告一致 |
| 时间条件 | 标量 t（每样本） | `diff_step_mlp(emb(t)) + interval(emb(h) − emb(0))`；`(t,h)` 送入 diff_estimator，`h = 1/N` | Loxi `llama.py` L281–290、`flow_matching.py` L294–312 |
| 步数/CFG | 32 步、CFG 3 的产品回归；CFM 可任意 | **只允许 1/2/4/8 步，cfg 必须 0**，无负分支、无 CFG rescale | Loxi `flow_matching.py` L297–298；GAS CLI 同样校验 |
| 训练代码 | 官方仓库只有推理（无 `train/`）；kit/fixedllama 是社区 CFM 训练 | **未发现官方或 Loxi 的 MeanFlow 训练/蒸馏代码；Loxi 的 `reverse_diffusion` 标 `@torch.no_grad`** | 2026-12-26 检查 GitHub `Soul-AILab/SoulX-Singer` main 树、HF 文件列表、Loxi engine |

MeanFlow 的权重位移很小但覆盖全部 DiT：按模块看，`(W_mf − W_cfm)/||W_cfm||` 的中位数约为 q_proj 3.55%、v_proj 3.06%、k_proj 3.56%、o_proj 3.07%、gate/up 3.5–3.6%、down 3.51%；这是蒸馏更新，不是换架构。**它保留了和 CFM 相同的条件层，因此“条件侧兼容、DiT 侧不兼容”是这次变数的核心。**

### 1.2 对日语路线的影响

- kit 的推理脚本直接 `model.load_state_dict` CFM `model.pt` 并要求 32 步 CFG：**在 MeanFlow 上不能原样运行**（`diff_estimator` 需 `(t,h)` 输入、缺 `interval` 层会报错；即使补上，语义也不同）。
- kit 的 LoRA 目标层（22 层 × q_proj/v_proj = 44 个 1024×1024 矩阵）在 MeanFlow 上仍然存在、可包；`interval`、`diff_step_mlp` 不受 LoRA 影响。**结构可装**，但功能上是不是合适的任务向量，只能靠实验回答。
- CFM 时代的“cfg 4 / prompt_scale / 32 步”调参结论对 MeanFlow 无参考价值。若想做 MeanFlow 的 prompt 强度调参，那是另一组实验。

---

## 2. 两条参考的现状（2026-12-26 在线复核）

### 2.1 syxppp / soulx-singer-ja-zeroshot-kit（ModelScope）

- 最后更新 **2026-11-29**（commit `7ca1883` 等；文件列表 213 项）。有 `README.md`、`使用指南.md`、完整权重和评测日志。
- 词表：`ja_id_map.json`：base 2820 不变，新增 **49 个 IPA `_ja` token 占据 2820–2868**（`extended_vocab_size` 2869，`embedding_capacity` 3000）；例如 `ç_ja i̥_ja k_ja a_ja ɾʲ_ja … aː_ja tː_ja`；`<SP>=1, <AP>=2` 保留。每套 22MB 的 `*_step_*.pt` 只含 `ja`(49×512) + 44 个 LoRA(A 16×1024, B 1024×16) + `preflow`(40 tensor) + 元数据；`soupC_step_16000.pt` SHA-256 `26be60a9…`（与线上一致）。
- 训练（`train_ft.py`，本次已从 ModelScope 拉到 `.local/jp_research/kit_scripts/`）：
  - 数据：GTSinger Japanese（`metadata.json`/`metadata_speech_b2.json`，含朗读）+ Kiritan 合成；`--extra_meta` 可并入合成数据。GTSinger 的许可是 **CC BY-NC-SA 4.0**（非商用）；kit 权重自身的再分发条款在 ModelScope 页未明确，发布前需核对。
  - 目标：**CFM 速度回归** `flow_pred − (x − (1−σ)z)`，`fm.diff_estimator(xt_in, t, cond_emb, xm_in)`，t 用 cos 调度随机；带了 prompt 训练（Track B/C 的 prompt 比例）和 `preflow`（前 40% 冻结、之后 3e-6）与 ja/lora 一起训。
  - 推理：`synth_prompt.py` 默认 32 步、cfg 3、`--n_steps/--cfg/--prompt_scale`；README“最终推荐”是 cfg 4、prompt_frames 250、prompt_scale 0.9（男声）/0.65（女声）。
  - **训练脚本不是自包含的**：`train_ft.py` 依赖作者未上传到 ModelScope 的 `train_full.py`/`build_batch.py`（`/root/work/data/SoulX-code`）；本地 kit 只有 4 个推理脚本。要复现训练得自己补数据管线（fixedllama fork 有较完整的一份）。
- 结果规模：作者 9 条手写短 hold-out（60 mora，CER 用 SenseVoice+pykakasi 口径）上 Track A 基线为无参考 0.250 / 女高音参考 0.267 / 男高音参考 0.383 / 洛天依参考 0.250，短句 A≈C（改善约 0.01）；后续 Track C + 推理调参在 12 条长句上做到 sop 0.105 / tenor 0.151（同一作者口径）。高音区 MIDI 69–74 是主要短板；prompt 2–3 s+0.2 s 静音最佳。旧项目只跑过 3 条 smoke（CFM 32 步 cfg3；F0 median 4.8–5.5 c），**不是发音评测**（见旧 `jp_lora/REPORT.md`）。
- 结论：这是目前唯一“有公开权重、有 prompt 条件、可听”的日语路线，但它是 CFM 专用、效果本来就属实验性；不能把它的数字搬到 MeanFlow。

### 2.2 Henley04 / soulx-singer-fixedllama（GitHub）

- HEAD `73b5619`，最后提交 **2026-07-03**；仓库无 release、无公开的完整训练权重。
- 设计（旧审查文档 + 本次复核）：**33 个 `jp_*` token 放在 3033 词表的 3000–3032**（base 2820 + 180 `<UNUSED_…>` + 33 JP）；`preflow` 的 `pwconv1/pwconv2` 上 LoRA r=32 α=64，`cond_emb` 全量微调，`note_text_encoder` 的 JP 行（v3 另放开 23 个复用的 `en_*` 行，lr 1e-5）；**`diff_estimator` 冻结**；损失是 CFM flow loss；数据 PJS（100 首≈15 min）+ JVS-MuSiC（约 120 min）+ 可选 GTSinger Japanese / JSUT。8GB 级显卡 batch 1 可训（作者 README 口径，未复现）。
- `train/lora_jp/` 有完整数据准备/训练/导出代码（`prepare_dataset.py` 等）；另有 `train_jp_lora_cloud*.py`。本地 `onnx_models/fp16/JP/` 只有 `note_text_encoder.onnx`（3033×512）和 `preflow.onnx` 两个文件；SXSEditor 需要的 4 文件（含 `cond_emb`/`diff_step_dml`）不齐。
- 在线复核：ModelScope `syxppp/SoulX-Singer-onnx-fp16-lora-jp` **仍 404**；`syxppp/soulx-singer-ja-v3` **仍 404**；`syxppp/SoulX-Singer-onnx-fp16-fintuned-jp` 仍只有旧版 2 文件（`note_text_encoder`、`preflow`），不是可直接用的 JP v3；`syxppp/jp-svs-assets` 是 Leapsinger，不同项目。
- 结论：**fixedllama 是“怎么自己训”的参考实现，不是可直接部署的产物；它的训练同样是 CFM，且冻结 DiT 的假设在 MeanFlow 上要先解决训练目标问题。**

### 2.3 两套不能混

`_ja` 49-token / 2869 词表 与 `jp_` 33-token / 3033 词表互不兼容；加上 MeanFlow/CFM 的差别，目前实际有 **三套互不兼容的输入约定**（kit 49、fixedllama 33、MeanFlow 原生 2820）。任何“先试哪个”的方案都要按模型配置隔离词表、嵌入、嵌入行、前端、ONNX/GGUF 与缓存键（[PLAN M4](../PLAN.md) 已写此要求）。

---

## 3. 兼容性量化（本次只读检查）

脚本：`.local/jp_research/inspect_kit.py`、`compare_weights.py`（结果见 §1、§2 数字；不进仓库、不参与构建）。

| 指标 | 数值 |
|---|---:|
| `soupC_step_16000.pt` 的 `ja` | 49×512，ids 2820..2868，`loc_of` 49 项 |
| LoRA 模块数 / 形状 | 44 = 22 层 × (q_proj, v_proj)；A 16×1024、B 1024×16；scale=α/r=2 |
| LoRA delta `‖BA·scale‖F / ‖W_cfm‖F` | 中位 **0.7725**，min 0.389，max 1.998 |
| 同一 delta 对 `W_mf` 的相对范数 | 中位 0.7723，min 0.389，max 1.993 |
| CFM→MeanFlow 的 q/v 相对变化 `‖W_mf−W_cfm‖F / ‖W_cfm‖F` | 中位 **0.0348**，min 0.0237，max 0.0766 |
| `cos(LoRA delta, W_mf−W_cfm)` | 中位 ≈ **0.000**（正交，无方向继承） |
| preflow：kit 相对 MeanFlow/CFM 基座的相对变化 | 40/40 key 匹配；中位 **0.244** |
| `ja` 行范数均值 vs 基座行 | 5.217 vs 22.530（训练后显著缩小） |
| 非 DiT tensor | 327 个与 CFM 逐位相同、0 个不同；DiT 260 个全部变化 |

解读与限度：
- 这对 **A 路线是正面信号**：基座位移相对任务 delta 较小（~3.5% vs ~77%），且条件侧键值完全对齐，值得先零成本试装。
- 但 LoRA 是 kit 的主体修改，方向与 MF−CFM 无关；MeanFlow 的 `(t,h)` 语义与 CFM 的标量 t 不同，CFG 被蒸馏掉后 kit 适配后的行为也未知。**权重范数不是功能等价证据**，最后只能以推理结果判定。
- 另一点：kit 的 49 个 `_ja` token 在 `note_text_encoder` 中占 2820–2868；`cond_emb` 未训（与基座相同）。如果只移植“条件侧”而不移植 LoRA，则等于拿掉了 kit 的主要修改，效果预期差。

### 3.1 若走 B：只读代码检查出的训练实现要点

- **时间输入**：MeanFlow 的 `diff_estimator` 要 `(B,2)` 的 `[t,h]`（Loxi `flow_matching.py` L305–311；`llama.py` L285–288 用 `unbind(-1)`）。官方 `loss_t` 仍传标量 t，`forward_diffusion` 仍按标量采样，所以**现有训练路径接不上 MeanFlow**；B 必须绕开 `loss_t` 自写损失和 `(t,h)` 调度。
- **h=0 只是对角线**：`interval(emb(h)−emb(0))` 在 h=0 时精确为 0，模型退化为瞬时速度预测器；用 h=0 的 CFM loss 是合法的 MeanFlow 对角线目标，但**不监督 h>0 的平均速度**，不能保证 1/2/4/8 步。用 `(t,h=1/N)` 配普通 CFM loss 只是启发式（目标是平均速度，偏差 O(h)；N=1 语义明显不对），最多当弱正则。
- **真正的 MeanFlow 目标**：MeanFlow 恒等式 `u_θ(z_t,r,t)=v(z_t,t)−(t−r)·d/dt u_θ(z_t,r,t)`，沿概率流 ODE 的全导数需 `torch.func.jvp`（切向量要对应“固定 r、t 变”，在 Loxi 的 `(t,h=t−r)` 坐标下 dt 与 dh 同时变，别固定 h），加对角线项与 adaptive weight；`v` 应是带 guidance 的 CFM 教师速度（Loxi 注释 “Guidance is distilled”，推理已无 guidance-scale 输入），不是裸数据速度。**本地没有上述任何实现**（官方/Loxi/GAS/fixedllama 都没有）。
- **教师蒸馏备选**：用 `model.pt`（或 CFM JP kit）作教师，对 `h∈{1,1/2,1/4,1/8}` 从 `z_t` 用教师积分到 `z_{t+h}`，回归 `(z_t−z_{t+h})/h`；教师前向代价另计。这是可落地的 B 方向，但属研究实现。
- **梯度/模块边界**：`DiffLlama.forward` 本身没有 `@torch.no_grad`，冻结 DiT 时梯度可以穿过它到条件侧；但 Loxi `llama.py` L362–363 的 `gradient_checkpointing and training` 直接 `raise NotImplementedError`，省显存要先改。`cond_emb` 不在 DiffLlama 里，而在 `FlowMatchingTransformer.cond_emb`（`flow_matching.py`），被所有语种共享——加进训练有中文回归风险；kit 的优化器只有 ja/LoRA/preflow 三组（`train_ft.py` L212–217），**没有训 cond_emb**。
- **参数量（实测）**：整模型 705,520,002；`diff_estimator` 443,613,312（约 0.44B；0.7B 是整模型含 vocoder）；preflow 4,229,120；cond_emb 525,312。kit 可训练合计 5,696,000（ja 25,088 + preflow 4,229,120 + LoRA 1,441,792）。fixedllama README 写“~4.25M（preflow + JP embedding + cond_emb）”，但 4,229,120 + 49×512 = 4,254,208，算术上没把 cond_emb 算进去。
- **8 GB 2070 的粗估**：冻结 DiT 权重 fp16 约 885 MB / fp32 1.77 GB；真正吃显存的是激活。batch=1、L≈1400 帧、fp16+SDPA 约 1.5–2.5 GB 量级，数学注意力/fp32 约 3–5 GB，峰值可能 3–6 GB；**batch=1+短段+FP16 AMP 有望，长段偏紧**。只训条件侧不省激活（反向仍穿过全部 DiT 层），冻结 DiT 训练 LoRA 的激活开销相同。RTX 2070 无原生 bf16，要用 FP16 AMP+GradScaler（fixedllama 的 bf16 方案不能照搬）。以上是估算，未实测。

---

## 4. 可选路线与取舍

| 路线 | 做什么 | 新增工作 | 数据/算力 | 主要风险 | 产品契合 |
|---|---|---|---|---|---|
| **A 零训练移植探针** | `model-mf.pt` + kit 的 `ja` 行 + kit preflow + kit 的 q/v LoRA delta（保留 MeanFlow 的 `interval`/`diff_step_mlp`），cfg=0，1/2/4/8 步；Python 里先跑 | 一个研究脚本（加载 Loxi engine/官方模型、改 q/v、扩展 phone2idx）；无需导出 GGUF | 无训练；8GB 2070 可做推理探针 | 可能输出乱码/金属音/不稳定；无法判断是 LoRA 还是 CFG 失效；结论只有“可用/不可用” | 若可用，最接近“MeanFlow 基座 + 日语”，但仍需 B 收尾/量化与导出 |
| **B MeanFlow 一致适配训练** | 冻结 MF DiT，训 49 行 `ja` + preflow（`cond_emb` 共享，可不训），热启动自 kit；不够再加 DiT LoRA。目标要满足 MeanFlow 语义（μ_θ(z_t,t,t+h)） | 需要实现/接入 MeanFlow 训练目标（JVP 或用 CFM 教师做轨迹蒸馏）；数据清洗/映射；评测；gradient checkpointing 修复 | 8GB 2070 上 B0 条件侧有望跑（batch1/FP16，见 §3.1；fixedllama 8GB 先例），B1 及更大 batch 需云端（粗估 ≥24GB，未测）；数据总量 9.24h，但按 §5.1 仅 0.878h 较明确可训练 | 无公开训练器；蒸馏质量/稳定性未知；可能引入基座中文回归风险（要做回归） | 唯一能长期落在 MeanFlow 产品决策上的路线 |
| **C CFM 日语实验包** | 把 kit 当成品导出：合并 LoRA 到 CFM DiT，扩展词表/preflow 条件图，走 GAS 现成 CFM 分支（32 步、cfg 3/4） | 词表 2869、condition.onnx、CFM DiT GGUF、语言分发/配置隔离；`prompt_scale` 等推理参数 | 无训练 | 32 步慢；与“产品用 MeanFlow”冲突；效果仍是 kit 的实验水平；两套推理语义要维护 | 仅作**实验性**旁路/对照，需项目方同意；不能作为稳定支持来宣传 |
| **D 用 9.24h 从零重训** | 在 MeanFlow 上从头训练日语 | 数据规模、完整训练管线、算力 | 9.24h 标注；远不够从零学 0.7B 的日语 | 产量/成本不成比例 | 不符合 PLAN 的“自训不是默认任务” |
| **E 等上游/社区** | — | — | — | 截至 2026-12-26 未见公开的 MeanFlow 日语权重或代码；kit 与 fixedllama 自 2026-11/07 后无更新 | 不可作为计划 |

### 推荐

1. **先 A**，一两天内得到“能/不能”的证据；同时在 A 的脚本里把评测集和指标冻结（见 §6）。
2. **A 有信号 → B0**（条件侧小步适配）→ 视需要 **B1**（DiT LoRA + 蒸馏）。A 与 B 的预热权重都来自同一套 49-token 权重，避免同时开多条线。
3. **C 可作旁路**：如果项目方能接受一个实验性 CFM 日语包，它能在不训练的前提下最快打通“假名读音→模型 token→TIFA→统一时间轴→GAS 原生/或 Python 推理”的全链，并给 B 提供可听参照；纯工程，不改变 MeanFlow 结论。**需要项目方先明确同意**，不要默认做。
4. 不建议 D/E。
5. **2026-12-26 第二轮追加**：用户提出更省事的 **preflow-only 直接移植**，以及**在 CFM 基座上冻结 DiT、只训 preflow+embedding（用相似音素初始化）后再移植到 MeanFlow**。两者都值得优先验证，尤其第二条是目前“绕开 MeanFlow 训练器”的最佳候选；详见文末 §9。

---

## 5. `ds_dataset` 的 JA_* 盘点（只读，2026-12-26）

口径：只看 `JA_` 前缀目录；`ZH_EN_JA_*` 按用户说明不计入日语数据。`JA_lianyu_1222_norm` 与 `JA_lianyu_1222` 是同一批 WAV 的规范化副本，不重复计数。脚本 `.local/jp_research/inventory.py`（输出 `inventory.json`）与 `aggregate.py`。

| 目录 | WAV | 小时 | 主标注（行数） | 符号种数 | 备注 |
|---|---:|---:|---|---:|---|
| `JA_f00001j_yoko_fix` | 219 | 0.438 | `raw/transcriptions.csv`（219，`note_glide`，**无 `note_slur`**） | 32 | 名称 `nitech_jp_song070_f001_003_segNNN`，NIT SONG070 片段 |
| `JA_itako` | 432 | 1.006 | `transcriptions.csv`（432） | 37 | 含 `by dy sw`；多 prefix（itako01…） |
| `JA_kiritan_singing` | 560 | 1.476 | `raw/transcriptions.csv`（560）+ `raw/*.lab` 560 | 38 | 含 `cl v EP GS` |
| `JA_lianyu_1222` | 170 | 0.470 | `transcriptions.csv`（170） | 53 | **6 段含 `en/*` 英文音素**；身份疑为“潋妤 Lian Yu”（VocaDB，非洛天依），许可不明 |
| `JA_lianyu_1222_norm` | 170 | 0.470 | 同上 | 53 | 响度规整副本（另有 audit 报告），**不重复计入** |
| `JA_namineritsu_normal` | 1070 | 3.056 | `raw/transcriptions.csv`（1070）+ `raw/*.lab` 1070 | 36 | 体量最大 |
| `JA_ofuton` | 403 | 0.974 | `transcriptions.csv`（403） | 41 | 含 `gw kw ty dy v` |
| `JA_oniku_kurumi` | 413 | 1.381 | `raw/transcriptions.csv`（413）+ `raw/*.lab` 413 | 43 | 含 `gw kw ty dy v` |
| `JA_pjs` | 98 | 0.440 | `ja/transcriptions.csv`（98）+ 98 TextGrid | 35 | PJS 样本；含 Label Studio 缓存目录（忽略） |
| **合计（去重）** | **3,365** | **9.241** | — | 日语音素并集 **40** | 另有 SP/AP/EP/GS 与 20 个 `en/*` 符号；含 `_norm` 时 3,535 段/9.711 h |

质量/格式观察：
- 全部 WAV 44.1 kHz、单声道（`wave` 头读取）；CSV 的 `ph_dur` 总和与实测音频总时长逐数据集吻合（如 itako 3620.3 s vs 1.006 h；namineritsu 11002.5 s vs 3.056 h）；CSV 行数与 WAV 数逐集相等。`ph_seq` 空格分隔，`ph_dur` 秒、空格分隔，`note_seq`（音名+音分）与 `note_dur` 基本齐全。
- 片段时长：min 0.57 s，p50 9.22 s，p90 15.0 s，p99 18.86 s，max 34.67 s（PJS）；>20 s 27 段，>28 s 2 段。SoulX 训练需过滤/分段（kit/固定参照用 max_frames 上限，如 1400 帧=28 s）。
- 音素并集 40（去 SP/AP/EP/GS 与 `en/*`）：`a i u e o N k s sh t ch ts n m r w y g z j d b p f h ky gy ny hy my ry py by cl dy ty gw kw v sw`。**和 TIFA GGUF 的 `ja/` 40 个符号几乎相同**（TIFA：`N a b by ch cl d dy e f g gw gy h hy i j k kw ky m my n ny o p py r ry s sh t ts ty u um v w y z`）：数据独有 `sw`（仅 itako），TIFA 独有 `um`。这说明这批标注的“phone 视图”可以直接接 TIFA-ja（统一时间轴中 TIFA 只做对齐，不要求等于 SoulX token）。
- 相对 fixedllama 33 `jp_` 的超出项：`N`（其映射为 `jp_n`）、`ty dy gw kw v sw`；`en/*` 需按规则并入英文或丢弃；`EP/GS/AP/SP` 需归为静音/特殊。相对 kit 49 IPA `_ja` 需要逐音素等价映射，且本地数据没有无声化/长音/促音的长短变体标注（`cl` 现为一个音素），映射会丢信息。
- 目录内没有许可/README（只有 `config_tpl` 的 DiffSinger 配置模板，和 `dictionary-ja.txt` 等顶层字典；它们不是授权文件）。**用于训练前必须由项目方确认每个来源的训练许可**（尤其名称指向具体音源/歌手的集：Lianyu、kiritan、oniku_kurumi、namineritsu_normal、itako、ofuton 等）；本文只做盘点，不做授权结论。
- 数据量只够“增量适配/蒸馏”（量级与 fixedllama 的 ~2.25 h、kit 的 GTSinger-JA 训练池相当），不足以从零训练 0.7B 日语基座。

### 5.1 来源与许可（网络核查，2026-12-26；非法律意见）

| 本地目录 → 推断来源 | 研究使用 | 用于生成式训练 / 对外分发的风险 |
|---|---|---|
| `JA_pjs` → [PJS Corpus ver1.1](https://sites.google.com/site/shinnosuketakamichi/research-topics/pjs_corpus)（官网称 100 首短歌，本地 98 wav） | **CC BY-SA 4.0**（官网，明确可商用） | 可用于训练；署名/标注改动/同许可共享义务需履行；权重是否算衍生作品有法律不确定性 |
| `JA_f00001j_yoko_fix` → NIT-SONG070-F001（`nitech_jp_song070_f001`） | 同名语料在 [HTS Voice README](https://oov.github.io/emsinsy/) 下为 **CC BY 3.0**，需署名 | 8 套里最适合训练；数据库本体未见独立官方条款页，使用前宜再核对 |
| `JA_kiritan_singing` → [東北きりたん歌唱DB](https://zunko.jp/kiridev/login.php)（50 曲） | 仅限**非商用研究**、禁止再分发、需 ©SSS 标注 | 把模型嵌入公开软件/服务前须联系 SSS 获准；商用另议，**高风险** |
| `JA_itako` → [東北イタコ歌唱DB](https://zunko.jp/itadev/login.php) | 同上（非商用、禁止再分发、©SSS） | 同上，**高风险**；`itakoNN` 是曲目号（不是 50 个歌手；[itako_singing](https://github.com/mmorise/itako_singing) 举例 itako04/itako50） |
| `JA_ofuton` → [おふとんP歌声DB](https://sites.google.com/view/oftn-utagoedb) | 非商用可用，需标注“DB制作:おふとんP” | 商用、法人使用、制作新数据库、分发音声模型/库均须先询问（可能收费），禁止再分发 → **高风险** |
| `JA_oniku_kurumi` → [御丹宮くるみ歌唱DB](https://onikuru.info/db-download/)（ENUNU） | 个人非商用可用，需署名 | 商用、法人、不署名、制作新数据库均须先询问；训练是否算“新数据库”需问作者 → **高风险** |
| `JA_lianyu_1222` / `_norm` → 疑为“潋妤 Lian Yu”（[VocaDB](https://vocadb.net/Ar/151922)，声源玖蝶；非洛天依） | 未找到公开研究许可 | 属私有/商业声库，须联系权利人；若其实是洛天依，ACE 文档要求 Vsinger 第三方许可 → **高风险** |
| `JA_namineritsu_normal` → 波音リツ歌声DB Normal（[NNSVS recipe](https://github.com/taroushirani/nnsvs_namine_ritsu_utagoe_db) 称 60 曲） | 声库一般条款允许商用，但**数据库专用条款更严** | 据数据库专用条款（[DiffSinger Wiki](https://diffsinger.miraheze.org/wiki/Ritsu_Namine) 等第三方整理）：禁止用作难以体现原音质的基座模型、禁止迁移学习/微调（官方基座除外），须同时署名“波音リツ”“カノン” → **不宜作为生成式训练数据** |
| （不在 ds_dataset）GTSinger Japanese | [dataset_license.md](https://github.com/AaronZ345/GTSinger/blob/main/dataset_license.md)：**CC BY-NC-SA 4.0** | kit 的训练来源；非商用。8 套本地数据命名都不像 GTSinger（GTSinger 日语为 JA-Tenor-1/JA-Soprano-1 两名匿名歌手），**不应把本地 8 套当 GTSinger** |

对路线的直接影响：
- 仅按公开条款，**可用于训练的稳妥池大概是 `JA_pjs` + `JA_f00001j_yoko_fix`（合计 317 段 / 0.878 h）**；量很小，做条件侧适配可以试，做 B1 蒸馏恐怕不够。另外可考虑取得明确许可的 GTSinger-JA（非商用）或 JVS-MuSiC（需另核许可）。
- 其余各集即便“本项目内部研究试用”也可能违反“禁止用于模型训练/制作新数据库”的专项条款；**在项目方取得许可前，不应把这些数据用于训练，更不应随模型发布**。本报告 §6 的“数据准备”默认只对已清权数据执行。
- 上述为网络公开资料的整理，可能与实际授权/最新条款有出入；需要项目方逐集确认。

---

## 6. 推荐的下一步（调研之后的实施顺序，带判定门）

**阶段 0 · 冻结评测与决定（0.5 天）**
- 冻结：`model-mf.pt`、`soupC_step_16000.pt` 的哈希；`ds_dataset` 清单（本文 §5）。
- 评测集（**不要用训练池里的片段**）：用 kit 的 9 条手写短 hold-out（`configs/phrases_holdout.json`）和 12 条长句，提示音用一份真实 GAS 音源参考（NurseRobotTypeT / 眠歌ユメ 的片段；或 kit 自带的洛天依 `ref_lt` 作跨语言 prompt 对照），做 A/B：MeanFlow 适配器 vs kit CFM 32 步 cfg3/4 vs 无适配器。指标沿用旧 `jp_lora`：F0 覆盖/中位 cents（pyworld/harvest）、时长与 TIFA 对齐；mora-CER 参考 kit 的 SenseVoice+pykakasi 口径但**只作辅助**（ASR 对歌声/重复音不稳）。人工听“可懂、节奏、稳定性”。不按音色相似度设门槛。
- 要项目方回答（见 §7）。

**阶段 1 · A：零训练移植探针（1–3 天，Python 研究脚本）**
- 加载 MeanFlow（带 `interval`）→ `note_text_encoder` 的 2820–2868 行换成 kit `ja` → `preflow` 换成 kit 的 40 个 tensor → 22 层 q/v 外包 `base(x) + B(A(x))·(α/r)`，A/B 来自 kit → 用 MeanFlow 的 `(t,h)`、cfg=0 采样。
- 先跑 4 步（产品默认），再 1/2/8 步看稳定性；对照不加适配器与 kit CFM。
- **判定门**：明显好于“不加适配器”、能听出日语且 F0/时长稳定 → 进入 B0 做收尾/加固；否则评估 B 的代价，决定是否启动训练或只走 C。

**阶段 2 · B：MeanFlow 一致适配**
- B0：冻结 MeanFlow DiT，只训 49 行 `ja` 嵌入 + `preflow`（`cond_emb` 属 `FlowMatchingTransformer`、跨语种共享，默认不动），用 A 的权重或 kit 权重初始化。
- B1：不够再加 DiT q/v LoRA（或只在部分层）并做 MeanFlow-一致目标：
  - 方案 i：用 CFM 教师（基座 `model.pt` 或 CFM JP kit）做轨迹/平均速度蒸馏——采样 (z_t, t, h)，让教师积分得 z_{t+h}，目标 `u=(z_t−z_{t+h})/h` 回归；教师已存在，代价是教师前向。
  - 方案 ii：实现 MeanFlow 论文的 JVP/恒等式目标（需要 `torch.func` 风格 JVP 并改 `DiffLlama.forward` 的 `(t,h)` 输入）；没有现成代码。
  - `h=0` 的 CFM loss 只是合法的**对角线目标**（不监督 h>0 的平均速度）；`(t,h=1/N)` 配 CFM loss 是另一条**启发式**。两条都不能当完整 MeanFlow 训练，只可做小规模消融。
- 数据准备（与 A 并行、互不阻塞）：**只对已清权数据（见 §5.1）执行**。把已清权集转成 24 kHz（44.1→24）、RMVPE F0/或 note-F0、按 `_ja` 映射（或 TIFA 40）生成 SoulX metadata；过滤 >28 s；去重；`en/*` 处理。仅 PJS+NIT 只有 0.878 h，不够 B1 时需先解决 GTSinger-JA（NC）等许可。算力：本地 2070 8GB 先跑 B0 小规模；B1/更大 batch 需云 GPU（先做 1 个短测估算显存/步时）。
- **判定门**：4 步结果接近或优于 kit CFM、1/2/4/8 不崩、中文回归不退化 → 才做产物化（条件 ONNX / GGUF / 词表 / 缓存键隔离 / 宿主接入）。

**阶段 3 · C（可选旁路，需同意）**
- 导出 kit 的 CFM JP 包并用 GAS 现有 CFM 路径跑通，作“可听基线”和打通 TIFA/统一时间轴/字表映射；任何对外表述都标“实验性、32 步、CFM、非 MeanFlow”。

**不做**：不改 PLAN/DESIGN 的已定决策（尤其“产品推理使用 MeanFlow”），除非项目方在看完 A/B 结果后明确改；不把 kit 的数字外推到 MeanFlow；不用用户音源做训练数据。

---

## 7. 待项目方拍板 / 未验证项

1. **C（CFM 实验包）是否允许？** 若不希望出现非 MeanFlow 的日语包，就只做 A/B 的 PyTorch 研究，不导出。
2. **训练算力**：本地只有 RTX 2070 8GB（`nvidia-smi` 实测）。B0 可尝试本地；B1 或蒸馏是否需要云 GPU、愿意投入多少卡时？
3. **token 设计**：A/B 复用 kit 的 49 `_ja`（推荐作为最小路径）还是为 ds_dataset 的新 40 符号/TIFA 对齐集单独训？前者能复用 kit 预训练条件侧，后者数据→标签最顺。
4. **数据授权**：按 §5.1，只有 PJS 与 NIT-SONG070-F001 较明确可用于训练（合计 0.878 h）；其余集（kiritan、itako、ofuton、oniku_kurumi、namineritsu、lianyu）都需先取得权利人许可，其中波音リツ的数据库条款明确禁止基座/微调用途。项目方能否取得这些许可，或改用/补充 GTSinger-JA（CC BY-NC-SA，非商用）与 JVS-MuSiC？
5. **评测用参考音源**：用哪个已授权音源/片段（NurseRobotTypeT、眠歌ユメ 或 kit 的洛天依 ref）？是否需要预留人工听审者？
6. **未验证**：LoRA 幅度只是权重统计，不等于实际功能；`ja` 行/`preflow` 在 MeanFlow 上的数值输出尚未跑；TIFA-ja 的具体映射/`um`、`sw`、`cl` 的处理尚未在 GAS 上验证；ds_dataset 的标签质量只做了总量/格式核查，没有逐段 audit；许可为网络核查、非法律意见，仍待项目方逐集确认。
7. **并行边界**：本次没有改动 `src/`、`PLAN.md`、`DESIGN.md`、`HANDOFF.md` 或 M1.2 会话新增的 `docs/M1_2_*.md`；新文件只有本篇与 `.local/jp_research/`（被 `.gitignore` 忽略）。A/B 要写原型时建议同样放在 `.local/jp_research/` 下，不碰 M1.2 的构建和测试夹具。

---

## 8. 本地研究材料（`.local/jp_research/`，不入库）

| 文件 | 内容 |
|---|---|
| `inventory.py` / `inventory.json` / `summarize_inventory.py` | JA_* 数据集只读盘点（WAV 时长/采样率、CSV 行数/词表/时长） |
| `aggregate.py` | 去重合计、时长分位、OOV 音素、`en/*` 片段计数 |
| `inspect_kit.py` | kit ckpt 结构、`ja`/LoRA/preflow 统计，MeanFlow q/v 层发现 |
| `compare_weights.py` | CFM→MeanFlow 逐模块相对变化、与 LoRA delta 的余弦、非 DiT 逐位相等复核 |
| `tifa_vocab.py` | 从 `tifa-1.0-st-q4_0.gguf` 元数据读出 TIFA `ja/` 40 符号，与数据集并集比较 |
| `kit_usage_guide.md`、`kit_scripts/`、`kit_runall.log`、`kit_watch_train.log` | 2026-12-26 从 ModelScope kit 拉取的只读参考（使用指南、`train_ft.py` 等、训练日志） |

所有脚本只读输入、无副作用；未改任何构建产物、模型或数据集。

---

## 9. 追加（2026-12-26 第二轮）：preflow-only 移植 & “CFM 冻结 DiT 训练 → 搬到 MeanFlow”

> 本节按本地 JA_* 数据已获训练许可的前提估算。§5.1 保留早期来源核查记录。原始数据不随仓库分发。

### 9.1 两个想法是什么关系

- **想法 1（零训练，直接移植 preflow-only）**：把 kit 的 `preflow`（40 tensor）与 `ja`（49×512）行装进 MeanFlow 的条件栈，**不装** kit 的 44 个 q/v LoRA，MeanFlow DiT 原样，cfg=0，1/2/4/8 步。装上去没有问题（§3）。问题是效果：kit 的 preflow/ja 是和 LoRA 联合训练出来的，仅从权重无法知道拿掉 LoRA 后还剩多少。
- **想法 2（训练，然后移植）**：在 **CFM `model.pt`** 上冻结 DiT，只训 `preflow` + 新 token 的 embedding 行（初始 embedding 用已有相似音素，或用 kit 已训的 `ja` 行），走 CFM 训练代码；训完把 preflow 和 embedding 行**原样复制**到 MeanFlow model 的条件栈。为什么可行：这两块在 CFM 与 MeanFlow 之间逐位相同（preflow 40/40；`note_text_encoder` 3000×512 同一初始权重），所以“同一条件输入 → 同一条件表示”的路径完全不变；MeanFlow 的 DiT 根本不在训练里，也就绕开了“没有 MeanFlow 训练器”的问题。
- 两者关系：想法 1 是想法 2 的“现成权重、零训练”版本；想法 2 是把 kit 的做法（DiT 冻结版）重做一遍，也可以把 kit 的 preflow+ja 当作 warm start。

### 9.2 支持它的证据

- MeanFlow 只改 DiT（260 tensor + `interval`）；非 DiT 327 个 tensor 逐位相同。
- 可训练集合完全在相同侧：preflow 4,229,120；`ja` 行 25,088；`cond_emb` 525,312（也相同，可选）；pitch/type/f0 encoder 不变；Vocos 不变。全部移植后 **MeanFlow DiT 的 F16/F32 GGUF 完全不用重新导出/量化**，只需要 JP 版 `condition.onnx`（换 embedding 行与 preflow）与扩展 `phone_set`。
- fixedllama 先例：冻结 DiT，训 preflow（LoRA r32 on pwconv1/2）+ cond_emb + JP 行，作者称 8GB 级显卡可跑；其 `jp_phoneme_mapping.json` / `init_embeddings.py` 有“现有相似音素初始化”的具体做法（见 9.4）。
- 数据：全部 JA_* 可用后为 8 集 **9.24 h / 3,365 段**，大于 fixedllama 的 ~2.25 h；与 kit 的 GTSinger-JA+Kiritan 训练池量级相当（确切小时数未核）。对 ~4.25M 级条件侧适配足够，不需要从零训练。

### 9.3 为什么还不能当作已成立

1. **没有消融证据**：kit 的 49 `_ja` 行、preflow、LoRA 是同时训练的；公开文档没有 preflow-only / embedding-only 的结果。权重幅度上 LoRA 是主要改动（delta 总 Frobenius 范数 ≈170 vs preflow ≈14；逐元素 RMS：LoRA delta 0.0251 vs q/v 基座 0.0254，preflow delta 0.0068 vs 基座 0.0382）。拿掉它可能损失很大，也可能不大（语义信息也许主要在 cond 侧）——只能靠对照推理回答。
2. **“条件移植”有前提**：MeanFlow DiT 是 CFM 的蒸馏近似（Loxi 注释表明蒸馏的是带 guidance 的场）。在 CFM 上训好/调好的条件向量，对 MeanFlow DiT 可能属于未见过的条件；近似误差在 OOD 条件上可能被放大。**结构可移植 ≠ 功能可移植**，必须在 MeanFlow 上验证。
3. **CFG 语义**：CFM 上的日语效果通常靠 cfg 3–4；MeanFlow 只有 cfg=0（guidance 已蒸馏进去）。CFM 上训出来的 preflow 是否依赖 CFG、在 MeanFlow 4 步下是否成立，未知。
4. **冻结 DiT 不省激活**：preflow 的梯度要经 DiT 反传，显存/计算仍按穿过全部 22 层算；还要修 gradient checkpointing（Loxi `llama.py` 在 training+checkpoint 时 `raise NotImplementedError`；fixedllama fork 修过）。`cond_emb` 虽也在相同侧、可移植，但它影响所有语种的共享条件；若与 zh 共用一张 condition 图就要隔离。
5. **preflow 是共享的**：JP 版 preflow 必须作为单独的 JP condition 资产（不能拿它编码中文目标）；prompt 也会经过它——kit 训练本来就用中文 prompt，故不矛盾，但要在 GAS 的真实音源 prompt 路径上重测。

### 9.4 初始化 embedding 的具体做法

- **最省事的 warm start**：直接用 kit 训练好的 `ja` 49×512 行（就是同一 `note_text_encoder` 的行 2820–2868，与基座同空间），比从头做相似音素映射更强。若自训，也可同时用 kit 的 preflow 作起点（先到达想法 1 的状态，再在 CFM 冻结 DiT 上继续训）。
- **从已有相似音素初始化（新训/其它 token 集时）**：fixedllama 的 `jp_phoneme_mapping.json` 给了逐 token 配方：如 `jp_a←en_AA1`、`jp_i←en_IY1`、`jp_e←en_EH1`、`jp_o←en_OW1`、`jp_u←en_UW1`（init_weight 0.5，日语 u 不圆唇）、`jp_r←en_L`（0.5）、`jp_ts←en_T(0.6)+en_S(0.4)`（0.5）、`jp_ky←en_K(0.6)+en_Y(0.4)`、`jp_ry←en_Y`（0.3）、`jp_cl←<SP> 均值 + 高斯噪声 0.01`；然后做 L2 归一化 + 全局 std 匹配（`init_embeddings.py`）。它的 v2/v3 “复用 `en_*` 行”是更激进的版本：共享音素不再新建行。
- kit 自己的 `--ja_init official` 是把基座 `note_text_encoder.weight[2820:2869]` 抄给 `ja`——**这些槽位不是零向量**（实测范数均值 22.66，与有效行 22.53 同量级），所以“用已有行初始化”在 kit 里已有先例。
- 若采用 kit 的 49 IPA token：需要一张 49 项映射表（a/i/u/e/o、k/s/t/n/h/m/r/w/y/g/z/d/b/p/f/j/ch/sh/ts、ky/gy/ny/hy/my/ry/py/by/cl、长音 aː iː eː oː ɯː、无声化 i̥ ɯ̥、ɴ、ʔ、ɡ/c/ɟ、ɾʲ mʲ bʲ、nː pː tː ɴː、ɰ̃ 等）；English ARPAbet 没有的（长音、无声化、促音、腭化擦音等）只能用近似（同部位辅音、元音+时长启发式），并给小众行更小的 init_weight。若用 TIFA 对齐的 40 符号集，映射到 `en_*` 更直接（`ty→T`、`dy→D`、`kw→K+W` 等）。
- 初始化只是起点：trainable 至少包括全部 49 个新行（否则新行没有意义）；基座 2820 行应冻结以保护 zh/yue/en。

### 9.5 先做的零训练对照（2×2 因子实验）

同一句子、同一 prompt、同一 seed：

| # | DiT | 条件侧 | 用途 |
|---|---|---|---|
| 1 | CFM `model.pt` | kit 全部（preflow+ja+LoRA） | 复现 kit 基线（32 步 cfg3/4） |
| 2 | CFM `model.pt` | **仅 kit preflow+ja（不装 LoRA）** | 衡量“拿掉 LoRA 还剩多少” → 想法 1 的 CFM 内对照 |
| 3 | MeanFlow `model-mf.pt` | 无 | 乱码对照 |
| 4 | MeanFlow | **仅 kit preflow+ja** | **想法 1 直接移植**（4 步 cfg0，1/2/4/8） |
| 5 | MeanFlow | kit 全部（preflow+ja+LoRA） | 直接移植上限（上一轮 A 路线） |

判读：
- #2 差、#4 也差 → preflow-only 不足，需想法 2 训 preflow+embed（或加 cond_emb；再不够才考虑 DiT LoRA）。
- #2 好、#4 差 → 问题在基座切换/CFG 语义，**只在 CFM 上训练大概率也移植不过去**；应转向 MeanFlow 一致训练（JVP/蒸馏），而不是继续 CFM。
- #2 好、#4 好 → 直接用 #4（零训练），不必自己训。
- #4 一般、#5 好 → kit 的 LoRA 贡献大；想法 2 用 CFM 冻结 DiT 训 preflow+embed 来“补回 LoRA”值得试，但每个检查点都要移植到 MeanFlow 上评（9.6）。

### 9.6 想法 2 的训练与判定

- 起点：CFM `model.pt`；冻结 DiT 全部参数；可训练 = preflow（4.23M）+ 49 个新 embedding 行（25K）；可选加 `cond_emb`（0.53M，仍在两基座相同侧、可移植；提供额外容量，但会改共享条件映射）。
- 数据：全部 JA_*（9.24 h）→ 44.1→24 kHz、RMVPE/note-F0、把标签映射到 `_ja`（或 TIFA 40）、处理 note_type/`cl`/长音、过滤长段；prompt 用真实音源 prompt（GAS 参考路径）。
- 损失：先沿用 kit/fixedllama 的 CFM flow-matching（`diff_estimator` 用标量 t）；不需要 MeanFlow 的 (t,h) 目标，因为这里训练的就是 CFM 底座。**真正要监控的是“移植到 MeanFlow 后”的指标**：每隔若干步把当前 preflow+embedding 复制进 MeanFlow，跑 4 步 cfg0 的同一评测（mora-CER 辅助 + F0/时长 + 人工听）并与 CFM 侧对照。若 CFM 侧上升、MeanFlow 侧不跟着上升 → 停止，转 B。
- 可选强化：以 kit 的 CFM-JP 完整模型（含 LoRA）当教师，把“冻结 CFM DiT + 新 preflow/ja”作为学生做速度/轨迹蒸馏，可能比纯 CFM loss 更容易补回 DiT-LoRA 的作用；仍是研究假设。
- 显存：冻结 DiT 不降激活；本地 8GB 用 batch1/短段/FP16 AMP + gradient checkpointing 可试（fixedllama 8GB 先例）；先跑 100–200 步短测测显存与步时。
- 判定门：MeanFlow 移植版 4 步明显可懂、稳定、1/2/4/8 不崩、其他共享 DiT 语言不回归 → 才进入导出/集成。若只做到“CFM 上可懂”而 MeanFlow 上不行，本路线不成立。

### 9.7 产品/工程量（好消息）

- 若走“preflow+embedding only”，**只需 JP 版 `condition.onnx` + `phone_set`（2869）**：MeanFlow DiT 的 GGUF（F32/F16）、Vocos、`model-mf.pt` 配对都无需改，不重新导出/量化 DiT。代价是每语言一份 condition + 词表（缓存键与配置按语言隔离）。
- GAS 现有约束：`frontend.cpp` 词表上限 3000（2869 可行）；`Score::encode` 的 token 输入上限 3000；`phone_set.json` 的 id 顺序必须与 embedding 行一致。若把 `cond_emb` 也训了，仍只是换 condition 图。
- 若以后加 DiT LoRA，就不再是“DiT 不变”，需换 GGUF 与配套导出；所以 preflow+embed 路线的最大价值是**保持单一 MeanFlow DiT、避免重新导出**。

> 本轮仍未跑任何推理/训练：以上是结构/幅度/代码层面的分析 + 可执行的判定设计。

数据从 DiffSinger 标注到 SoulX note 网格的对齐与音素表选择，见 [JP_DATA_ALIGNMENT_2026-12-26.md](JP_DATA_ALIGNMENT_2026-12-26.md)。

**实验更新（2026-12-26 更晚）**：零训练移植探针（`soupC_step_16000`，Q00/Q03）已完成，见 [JP_PREFLOW_PROBE_2026-12-26.md](JP_PREFLOW_PROBE_2026-12-26.md)。结果：**仅 preflow+embedding 在 CFM 与 MeanFlow 上都失败**（2/2 句；先去掉 LoRA 就已经坏），所以上文“先试 preflow-only、冻结 DiT 只训条件侧”的期望下调；**全量 kit（含 LoRA）搬 MeanFlow 为 1/2**（Q03 正确、Q00 错），值得继续评估但未稳定。下一步应是有 DiT 侧可训练参数的 MeanFlow 适配（或 MeanFlow 蒸馏），而不是只训 preflow+embed。
