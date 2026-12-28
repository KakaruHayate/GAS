# 历史快照 · GAS 项目状态（2026-12-26）

> 本文的“当前”均指下方更新时间。后续宿主已能渲染、回填、播放和导出。请从 [PLAN.md](../PLAN.md) 和其中指向的最新本机审计了解当前进度。下文的断点及步骤仅供追溯。

更新时间：2026-12-26 14:22（Asia/Shanghai）\
依据：当前工作区、宿主测试和本地输出复核。

## 一句话目标

在 Windows x64 的 OpenUtau CLASSIC 中，让用户继续使用现有 Classic 音源和编辑曲线，由 GAS 以整句方式生成自然连唱、可编辑音高且可回填宿主的离线音频。中文先作为主线，日语采用独立的 CFM 双后端。

## 当前产品决策

| 范围 | 已确认方向 |
|---|---|
| 宿主 | 先做 OpenUtau Fork 的 CLASSIC 整句接入，再评估原版 CLASSIC 外部适配器。不开新 Renderer。 |
| 中文 | MeanFlow 模型，默认 4 步、CFG 0。GPU 使用 selective-F16 DiT，CPU 回退 F32。 |
| 日语 | **CFM + CacheDiT + 日文 kit 模型 + 完整 LoRA**。日语不强行套用中文 MeanFlow。 |
| CacheDiT | GAS 中早期粗糙 FnB0 已移除。日语应先做无缓存 CFM 基线，再移植旧 mureka-sampler 的 DBCache/TaylorSeer 版本进行验证。 |
| 发布边界 | GAS 离线包与 OpenUtau Fork 分开，均不带用户音源。只支持 Windows x64、Vulkan/DirectML，CPU 仅作回退。 |

## 已经完成并有实测证据

### M0 / M1.1 / M1.2 原生离线链

- 模型边界、MeanFlow GGUF v2、selective-F16 选择、CPU 回退、参数契约和模型检查入口已经落在 src/ 与 docs/。
- 原生链已能完成 24 kHz 草稿 → TIFA/局部时间映射 → RMVPE/UV → pc-nsf → 44.1 kHz WAV。
- 8 句中文固定夹具均有 44.1 kHz WAV。复核得到 8 句、合计 50.74 秒，输出长度、RIFF 格式、finite 样本和裁切长度均通过。
- 用户已对 8 句试听和频谱草稿作出“这步暂且算作通过”的裁定。重复音、延续音和 TIFA 离群仍是技术备注，不能被写成自动指标已解决。
- 可复查材料：docs/M1_2_ALL8.md、docs/M1_2_TIFA.md、.local/review/m1_2_spectrogram_20261226/index.html。

### M2 宿主骨架

- Fork 代码在 ..\OpenUtau-GAS，当前分支 gas，存在未提交的 GAS 骨架改动。
- 已有 GasResampler、GasPhraseRouter、GasPhraseRequest、GasEngineClient。
- 已验证整句 GAS 路由会在创建逐音 ResamplerItem 前分流，混用非 GAS 或 direct phone 时明确报冲突。
- C# 真实 RenderPhrase → camelCase JSON → 原生 gas host-request 预检已经贯通。
- GasPhraseRequestTest 当前实跑 4/4 通过。
- CUA 已在 Fork 中看到并选择真实 GAS Resampler。Zhizi 音源只作为本机测试副本放在 .local/m2/voicebanks，没有复制进发布包。
- 已新增 `src/host_score.*` 与 `Frontend::prepare(const HostScorePlan&)`。真实 RenderPhrase dump 可稳定转换为 50 fps 的 Score plan，再编码成 `Score::encode` 所需 token/mel2note 数组。真实 fixture 的 `A` Classic alias 在模型词表编码阶段明确 OOV，当前不做静默猜测。详见 `docs/M2_HOST_SCORE_PLAN_2026-12-26.md`。

### 日语研究

- docs/JP_DUAL_BACKEND_2026-12-26.md 是当前日语方向的准则。
- kit 的完整条件侧和 LoRA 在两条短句上得到 CFM 2/2 的 ASR 正确文本，MeanFlow 只有 1/2。该结果仍然是单参考、单 seed、ASR 代理，不能替代人工听审。
- preflow+embedding 去掉 LoRA 的路线在 CFM/MeanFlow 上都失败，因此不能把 LoRA 省略。
- 日语模型、词表、condition ONNX、CFM DiT GGUF、前端 K 约定和后端维度缓存键尚未接入 GAS 产品路径。

## 当前真正的断点

1. **M2 还没有宿主音频。** 现在 WholePhraseGas 分支经过预检后仍抛 NotSupportedException，不会生成或回填 RenderResult。
2. **请求已能转成可复核的 GAS Score plan，但尚未成为可渲染请求。** 原生 reader → plan → `Frontend::prepare` 已贯通，真实 Classic alias 到模型 token 的语言映射、prompt/reference 音频、TIFA、render44 和宿主波形回传仍未接入。
3. **宿主真实工程尚未完成。** 已能选 GAS，但没有完成加音符、真实渲染、播放、保存重开、切回传统采样器、ENG/DIR、取消和过期任务防回写。
4. **日语双后端尚未实施。** src/cli.cpp 明确让 --cachedit 报错，当前代码只有中文 MeanFlow 产品模型和旧 CFM 回归分支。不要把已有日语 probe 当成 GAS 集成完成。
5. **文档存在时间顺序冲突。** HANDOFF.md §4 的早期 M1.2 下一步仍写着“先做 phrase2 原生 fine Mel”，这部分后来已有原生实现和 8 句试听记录。接手时应以本文件、PLAN.md 的 M2 段落、docs/M2_KICKOFF.md 和最近实测为准。

## 推荐下一步

### 第一优先级：完成 M2 最小可出声闭环

1. 在 OpenUtau 请求协议中增加有语言/模型依据的 GAS Score token，保留原始 Classic alias 供诊断，并用真实中文 phrase 验证 alias→token 映射。
2. 在 ..\OpenUtau-GAS 继续实现 GasEngineClient 的正式请求路径，让 native engine 读取 host request、构造 Score、取得 prompt/reference 并进入现有生成链。
3. 再回到 CUA，给 Zhizi 的 CLASSIC/GAS 工程加音符，验证真实渲染、音频回填、播放、保存重开和切回传统采样器。

### 第二优先级：建立日语 CFM 资产

1. 从 kit 导出独立 condition_ja.onnx、49-token phone_set_ja.json 和合并 LoRA 的 dit_ja_cfm.gguf，与中文 MeanFlow 资产分目录和分配对摘要。
2. 先在 GAS CLI 中复现 Q00/Q03，再跑 9 条 holdout 和人工听审，暂不启用 CacheDiT。
3. 将旧 mureka-sampler DBCache/TaylorSeer 移植为日语后端可开关选项，用同一组 fixtures 比较耗时、Mel/wav_mel、ASR/CER、F0 和听感。

## 常用核验命令

    # 工作区
    # 从 GAS 仓库根目录执行，假设 Fork 位于同级目录
    Get-Content docs\PROJECT_STATUS_2026-12-26.md -Encoding UTF8

    # GAS 原生 host request 预检
    & .local\build\Release\gas.exe host-request .local\m2\real-host-dump\phrase-7e1f8b8f78e977b8.json

    # 冲突请求应以 exit 1 失败
    & .local\build\Release\gas.exe host-request .local\m2\host-request-conflict.json

    # Fork 宿主请求测试
    $env:GAS_ENGINE_PATH = (Resolve-Path '.local\build\Release\gas.exe').Path
    Set-Location -LiteralPath '..\OpenUtau-GAS'
    & .\OpenUtau.Test\bin\Debug\net10.0-windows\OpenUtau.Test.exe -class OpenUtau.Core.Render.GasPhraseRequestTest -noColor

## 约束

- 不要把 .local/ 的模型、音频、真实音源或本机路径提交到公开仓库。
- 不要恢复 GAS 中已经废弃的粗糙 FnB0 CacheDIT，也不要把旧中文 DBCache 的指标直接外推到日文 LoRA。
- mureka-sampler 是只读参考仓库，保留其现有 dirty 状态，不做 reset/clean。
- 在没有真实宿主音符、音频回填和取消测试前，不宣称 M2 已完成。
