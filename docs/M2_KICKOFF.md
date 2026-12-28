# 历史快照 · M2 / OpenUtau CLASSIC 接入起点

> 仅记录 2026-12-26 的骨架阶段。后续 Fork 已接通原生整句渲染和音频回填。当前状态以 [PLAN.md](../PLAN.md) 和其中指向的最新本机审计为准。下文的未完成项与命令保留作历史对照。

日期：2026-12-26\
位置：`..\OpenUtau-GAS`，分支 `gas`（git `edd6c4a`，工作区原有0修改；本文件对应的改动尚未提交）。\
状态：**开始 M2**。只在 Fork 内加入 GAS 采样器发现与“整句前分流”骨架；尚未连接原生引擎、不产生 GAS 音频，M2 任何验收项都未勾选。

## 1. 改动范围

- 新增 `OpenUtau.Core/Classic/GasResampler.cs`（namespace `OpenUtau.Classic`）：
  - `internal sealed class GasResampler : IResampler`，built-in name **`GAS`**，`FilePath=%RootPath%/GAS`，`NoWrapperScript=true`，Manifest 暂为空，`SupportsFlag=false`。
  - `DoResampler/DoResamplerReturnsFile` 明确抛 `NotSupportedException`：GAS 是整句引擎，禁止逐音/逐音素调用；不会假装成传统 resampler 输出。
- `ToolsManager.SearchResamplers()` 将 `new GasResampler()` 加入 built-ins，因此之后 `Renderer=CLASSIC` 的 Resampler 选择器可以发现/选择 `GAS`；同名外部 resampler 文件名冲突仍由原 builtInNames 去重覆盖。
- 新增 `OpenUtau.Core/Render/GasPhraseRouter.cs`：
  - `Inspect(RenderPhrase)` 在经典渲染前分类：`NotGas`、`WholePhraseGas`、`Conflict`。
  - 非GAS短语完全走原流程（`NotGas`，即使包含传统 direct phone）。
  - 短语中只要出现 GAS：若还有 direct phone 或非GAS resampler，返回 `Conflict` 并列出每个冲突 phone 的 index/phoneme/direct/resampler；**不静默覆盖/不改写工具**。
  - 所有 phone 都为 GAS 时返回 `WholePhraseGas`。
- `ClassicRenderer.Render` 在创建任何 `ResamplerItem` 之前调用 `GasPhraseRouter.Inspect`：
  - Conflict → `InvalidOperationException`（具体冲突文本）。
  - WholePhraseGas → `NotSupportedException`，明确“已进入整句分支，但本M2骨架尚未连接GAS引擎；未启动逐音GAS进程、未写GAS音频”。
  - NotGas → 原 `RenderInternal/RenderExternal` 行为逐行未改。

## 2. 构建与核对

- `dotnet build ..\OpenUtau-GAS\OpenUtau.Core\OpenUtau.Core.csproj -c Release --nologo`：**0 个错误**，耗时约40s；项目原有1171条 nullable/旧代码警告（不是本次新增功能的失败）。
- git status：`ClassicRenderer.cs`、`ToolsManager.cs` modified；`GasResampler.cs`、`GasPhraseRouter.cs` untracked。
- 传统流程未改代码路径；没有提交/推送。

## 3. 明确未完成（不能当M2通过）

- 尚未把 `WholePhraseGas` 接到原生 `gas` 引擎/常驻进程，也没有 host→engine 的 JSON/IPC请求、任务版本、取消；GAS 当前选中后会在渲染时得到明确 NotSupported 错误，不是可用功能。
- 未实现整句波形回填/布局、wavtool 配对语义、ENG/DIR 每音覆盖验算、存档恢复、缓存失效、混合/直通冲突的实际分段试验。
- 尚未做真实 OpenUtau GUI 启动/选择测试（仅源码接入+Core构建）；未运行 OpenUtau.Test。
- 未构建完整 OpenUtau app、未做同句混用/切回传统采样器/重新连接测试。
- M2 第1项只做了前两步的发现与前分流骨架，仍保持 `[ ]`；M2 其余全部未开始。

## 4. 下一步

1. 定义 host→engine 整句请求契约（phrase id/版本、track、tempo map、notes、phones、实际 OTO/别名与发音组、ENG/DIR、F0/用户曲线、采样路径、缓存键），先做可离线复现的 fixture 导出。
2. 将 `WholePhraseGas` 接到常驻GAS/CLI或IPC，渲染后按 `RenderResult` 回填；在此之前保留明确错误，不伪装支持。
3. 处理任务版本/取消/重连与设置指纹缓存失效；再做真实工程与切回传统采样器回归。

## 5. 后续补充：host→engine 请求快照（2026-12-26 后续，仍未接引擎）

- 新增 `OpenUtau.Core/Render/GasPhraseRequest.cs`：
  - `GasPhraseRequest`（schemaVersion1、phraseHash、trackNo/isPreRender、wavtool、tick与绝对ms的 position/end/duration/leading、pitch interval、`PitchesByTick`、`DynamicsByTick`、notes、phones）；
  - notes 保留 host 已解析的 lyric/tone/tuning/adjustedTone/noteIndex/extends/相对tick与ms；
  - phones 保留 phoneme/tone/noteIndex、相对tick/leading、绝对ms、tempo/adjustedTempo、preutter/overlap/durCorrection、resampler/direct/suffix/suffix2、volume/velocity/modulation、flags（含abbr与值）。
  - `GasPhraseRequestBuilder.Build(phrase,trackNo,isPreRender)` 只做只读快照，不重新推导 leading/OTO/ENG/DIR/F0。
- `ClassicRenderer.Render` 进入 WholePhraseGas 时调用 `GasPhraseDiagnostics.TryDumpRequest`：仅当环境变量 `GAS_HOST_REQUEST_DUMP_DIR` 指向目录时，把请求写到 `phrase-{hash:x16}.json`；未设置时完全不写盘。随后仍抛 NotSupported（当前骨架不能渲染），异常文字附带 hash/tick/ms/leading/notes/phones/pitches 摘要。
- `dotnet build OpenUtau.Core -c Release` 再次 **0 errors**（1171原警告）。新增DTO完成编译；尚未用真实 RenderPhrase 实例运行 dump、也没有引擎读取/校验 JSON、没有版本/取消/缓存字段接入。
- 该快照是未来host→engine契约的起点，不是协议定稿，也未验证 OpenUtau 的真实项目数据内容。M2验收仍全部未勾选。

## 6. 原生 `gas host-request` 契约校验首步（后续）

- 新增 `src/host_request.h/.cpp`：使用项目已有的 tifa internal JSON reader 解析 `gas.phrase.request` v1；字段与C# DTO对应（camelCase序列化，C# `JsonOptions.PropertyNamingPolicy=CamelCase` 已补）。
- 校验：根对象/必需字段/有限数字/数组；schemaVersion=1、kind；notes/phones与毫秒/ticks范围；phone必须有正时长；**每个phone必须 `resampler=="GAS"` 且 `direct==false`**，否则报明确冲突。提取phraseHash/track/wavtool/tick+ms/leading/pitches/dynamics/notes/phones/flags供后续引擎使用。
- CLI开发入口 `gas host-request REQUEST.json`：打印单行摘要JSON，不产生音频、不启动渲染。
- 合成样例（**不是实际 OpenUtau RenderPhrase dump**）：`.local/m2/host-request-sample.json`（1 note/1 GAS phone/101 pitch+dynamics点）→exit0，摘要 `schemaVersion1,hash0123456789abcdef,track0,notes1,phones1,pos0,end1000ms`；把phone.direct改true的冲突样例→exit1并报 `Host request conflict: every phone must be non-direct GAS (got a, direct)`。`.local/build` Rebuild成功、Core Release再build0errors。
- 仍只是 reader/validator：没有用真实RenderPhrase运行C# dump，没有C#测试，也没有把host请求映射到 Score/TIFA/render44或回填波形；M2全部仍未勾选。

## 7. 真实 RenderPhrase 的 C# dump → 原生 reader 贯通（后续）

- 新增 `OpenUtau.Test/Core/Render/GasPhraseRequestTest.cs`：用现有 `PhraseSourceHashTest.BuildFixture()` 构造真实 `RenderPhrase`，把 track `resampler="GAS"`，经 `TestPhrases.Build` 得真实 phrases；断言 `GasPhraseRouter.Inspect==WholePhraseGas`，调用 `GasPhraseDiagnostics.TryDumpRequest`，读回JSON并检查 camelCase键、schemaVersion1、kind、phraseHash、phones/notes/pitches长度、phone.resampler=GAS/direct=false。
- 运行方式（本机 .NET10 的 `dotnet test` 走VSTest报不再支持；Release测试工程有既有 `FrozenTest.DebugHash/Verify` 11个编译错误，不是本次新增）：
  - `dotnet build OpenUtau.Test -c Debug` → **0 errors**；直接运行 `OpenUtau.Test.exe -class OpenUtau.Core.Render.GasPhraseRequestTest -noColor` → **Total1 Failed0 Errors0**，耗时约1.25s。
- 真实测试dump：`.local/m2/real-host-dump/phrase-a6d8109ceaa6cc2e.json`（6511 bytes；2 notes、2 phones、193 pitch/dynamics点，positionMs1000/endMs2000，wavtool空字符串——测试fixture未设wavtool）。原生 `gas.exe host-request` 读取该真实dump → exit0，摘要 `hash a6d8109ceaa6cc2e, track0, notes2, phones2, pos1000ms, end2000ms, leading0, pitches193,dynamics193`。这验证了C#真实RenderPhrase→camelCaseJSON→原生reader的实际贯通（仍无音频）。
- 仍未做：真实OpenUtau UI/GUI工程、真实wavtool/ENG/DIR、host请求到Score/TIFA/render44的映射、音频回填、取消/任务版本/缓存；M2验收仍未勾选。

## 8. 宿主快照 → 原生 `host-request` 预检调用（后续）

- 新增 `OpenUtau.Core/Render/GasEngineClient.cs`：`Preflight(phrase,trackNo,isPreRender)` 仅在 `GAS_ENGINE_PATH` 显式配置时启用；把真实phrase序列化成camelCase临时请求JSON，启动 `gas.exe host-request REQUEST.json`，60s超时，非0退出则把stderr作为错误抛出，成功返回原生摘要stdout。**不产生音频、不填RenderResult、不改变普通Classic路径**。
- `ClassicRenderer.Render` 的 WholePhraseGas分支：若配置了 `GAS_ENGINE_PATH`，先调用原生preflight；成功才继续抛 `NotSupportedException` 并附 `Native preflight: <summary>`；失败则明确报preflight错误。随后仍无引擎音频，仍是骨架。
- 新增第二个真实测试 `NativeHostRequestPreflightAcceptsRealRenderPhraseWhenConfigured`：真实 `RenderPhrase`→`GasEngineClient.Preflight`→原生摘要断言 phraseHash/schemaVersion/notes/phones。测试仅在设置 `GAS_ENGINE_PATH` 时执行（否则直接return，作为本地集成测试）。
- 实跑：`dotnet build OpenUtau.Test -c Debug` 0errors；设置 `GAS_ENGINE_PATH=.local\build\Release\gas.exe` 后 xunit v3直接运行：**Total 2 Failed 0 Errors 0**（约1.15s）。`OpenUtau.Core -c Release` 重新build 0errors（1171原warnings）。
- 至此已验证：真实RenderPhrase→C# DTO→JSON文件→原生解析校验成功返回→C#收到stdout摘要。仍未验证：真实GUI工程/OpenUtau应用、独立wavtool/ENG/DIR、请求→Score/TIFA/render44、波形回填/播放、任务版本/取消/缓存；M2全部验收项仍未勾选。

## 9. ClassicRenderer 分支与 wavtool 字段实测（后续）

- 测试fixture设置 `track.RendererSettings.wavtool="convergence"`，真实dump中 `wavtool` 为 `"convergence"`（不再为空）；验证宿主的wavtool字段被快照保留，并未施加或篡改它。
- 新增第三个真实测试 `ClassicRendererTakesGasBranchBeforeAnyResamplerItemAndDoesNotReturnAudio`：用真实GAS phrase、真实 `ClassicRenderer`、`Progress(1)`、CancellationTokenSource 调 `Render`；断言抛 `NotSupportedException`，消息包含 `before ResamplerItem creation` 与 `No per-phone GAS process was started`；若配置 `GAS_ENGINE_PATH`，消息还包含 `Native preflight:`。
- 实跑（Debug build0errors；设置 `GAS_ENGINE_PATH`）：xunit **Total3 Failed0 Errors0**（约1.27s）。确认在创建ResamplerItem之前就离开经典逐音路径、没有调用GAS逐音、没有返回音频。
- 仍无 phrase→Score/TIFA/render44或返回RenderResult；未做真实GUI/wavtool配对/ENG/DIR覆盖/缓存取消；M2全部未勾。

## 10. 工具发现实机测试（后续）

- 新增第四个真实测试 `GasResamplerIsDiscoveredAsBuiltInClassicTool`：调用 `ToolsManager.Inst.SearchResamplers()`，断言 `ToolsManager.Inst.Resamplers` 中包含 `GAS`，`GetResampler("GAS")` 返回 `GasResampler`、name规定为`GAS`、NoWrapperScript=true；证明不仅是源码定义，真实内置工具表能发现它。
- 运行（Debug build0errors；设置`GAS_ENGINE_PATH`）：xunit **Total4 Failed0 Errors0**（约1.28s）。
- 这验证了“工具发现”这一小项；尚未验证真实GUI下拉列表显示/选择、工具设置存档或 GAS音频。M2仍未完成、全部未勾选。

## 11. host request → Score plan（2026-12-26 后续）

- GAS 新增 `src/host_score.*`。`build_host_score_plan` 将已校验的 host request 转成确定性的 50 fps Score plan，保留 phrase 的 tick/ms/leading、phone 的原始 spelling、noteIndex、tempo、adjustedTempo、时长和宿主的 pitch/dynamics 曲线。
- 非停顿 phone 按宿主 note 边界生成 `type=2`，同一 note 的后续 phone 生成 `type=3`；SP/AP/EP/GS 归一成 `<SP>` / `type=1`。此处不猜测 Classic alias 的语言含义。
- `Frontend::prepare(const HostScorePlan&)` 已将 plan 编成 `Score::encode` 所需的 `phoneme/note_pitch/note_type/mel2note` 数组，并对模型 `phone_set.json` 做严格 OOV 检查。
- `gas host-score REQUEST.json [PLAN.json]` 与 `gas host-score-encode REQUEST.json MODELS_DIR [OUTDIR]` 为开发入口；`gas_host_score_check` 对真实 `.local/m2/real-host-dump/phrase-7e1f8b8f78e977b8.json` 实测通过，得到 2 段、50 帧、193 个 pitch/dynamics 点。
- 真实 OpenUtau 测试 alias `A` 在模型编码阶段明确报 OOV。这是当前协议缺口的实测证据，不能把它静默替换成中文或日文 token。下一步需由宿主导出有语言/模型依据的 GAS Score token，并继续接 prompt/reference、native 渲染和 RenderResult 回填。
