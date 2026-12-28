# M2 中文 CLASSIC 请求、Score 与参考音频

本记录始于 2026-12-26，按时间顺序保留历次试验。第 010、013 句通过了早期 CLASSIC 整句渲染测试。后续的原件与显式声调副本分别统计，详见文末。当前进度和验收范围见 [PLAN.md](../PLAN.md) 及最新本机审计。M2 验收未完成。

## 测试入口与时间轴

Fork 测试 GasPhraseRequestTest 复用 DocValidationPipeline 的分组、PhonemizeWorkUnit、覆盖和 OTO 校验，再由 PhraseSource 构建 RenderPhrase。内置 zh_cvvc 只有配置和 OTO，测试加载时暂用 VoicebankLoader.IsTest。本机工程另走真实 WAV 检查。诊断导出目录按用例隔离，旧的手填 JSON 只用作兼容性对照。

- 请求为 v1。乐句 tick 是工程绝对位置，note 和 phone 的 tick 相对乐句，毫秒为工程绝对时间。pitchTimesMs 按宿主 Tempo Map，从 positionTick 减 leadingTick 起每 5 tick 取一次，和原始 pitchesByTick 对应。Score 帧从乐句 positionMs 算起，50 fps，尚未为草稿预留句首 leading。
- 以原始位置等于音符起点的 phone 标记 CVVC 元音核，使用覆盖后的实际位置作为 beatTick / beatMs。段起点保留 VC 过渡。自动尾音归在原音节，显式休止歌词映射为 <SP>。无独立 phone 的延续按子音符起点分段，继承父 token，用自己的音高和 type 3。phoneCount 为零表示没有新增 phone。
- 汉字取 TONE3，字典返回无调的汉字轻声补 5。用户提示可指定带调拼音。元音核别名覆盖优先，去除 OTO 子库修饰及残留音区后，仅在音节一致时补用提示或原词声调。无法确认时输出 scoreTokenError，原生错误包含 noteIndex。未解决无调拼音、多音字上下文、特殊气声、所有 CVVCEX 尾缀或非中文逐音音素器的完整映射。
- GAS 乐句哈希额外包含歌词、覆盖、音符时序、OTO 路径及切片等信息。整句接入后补入外部输入指纹和任务过期保护。传统路径沿用原哈希。

| 宿主测试 | 结果 |
|---|---|
| 你、好 | noteIndex 1、2。- niF4 / i hF4 / haoC#4 / ao RC#4 归成 1+3，zh_ni3 和 zh_hao3，7 tokens，帧 0–22–50。过渡起点 424 tick，元音拍点 480 tick。 |
| 你、+、好、R | 索引 1–4，type 2、3、2、1，pitch 65、67、60、0，帧 0–25–47–75–100。13 tokens。尾音 ao RC#4 属于显式休止。 |
| 好[mei3] 与 meiC#4 手动覆盖 | 原 CV 在 480 tick，偏移 +24 后为 504 tick / 2525 ms，Score 导出 zh_mei3。 |
| 负例 | 旧 A 保留 OOV。改为 meiC#4 却无匹配声调时报歧义。ENG=worldline 和 DIR=on 都定位到 phone 2、note 2。 |

三份正例 leading 71 ticks / 74.065 ms，曲线长度 207 或 399。tools/check_host_cvvc.py 直接读取宿主导出的原件，分别调用 host-request、host-score 和 host-score-encode，逐值核对区间、拍点、曲线及四个二进制数组，验证请求内容未变。三正四负通过。host-score-encode 仅导出目标，prompt_mel.f32 为空是预期行为。

## 本机工程与选样

本次用本机 Lianyu CVVCEX+ 工程的 78 BPM 版本，第一轨第一个 UVoicePart，在内存中指定 CLASSIC、GAS、convergence。未写回工程，未将旧 M1 八句编号套用到此工程。第一个错误按句统计，无法由此推算全部错误音符。

| 句号 | OTO 切片数 | 参考帧 | 目标帧 |
|---|---:|---:|---:|
| 003 | 3 | 70 | 67 |
| 006 | 5 | 113 | 87 |
| 010 | 3 | 44 | 67 |
| 016 | 2 | 88 | 36 |

首次检查有 4/35 句通过 host-prepare。其余 21 句读音覆盖与可用声调不匹配，9 句词表未命中，1 句 note 59 不足两个 Mel 帧。后者已在下文处理。完整原因在本地 project/audit.json。全批检查返回 1。

host-prepare 只读音源目录内的相对录音路径。每个 type 2 目标取一个实际元音核 OTO，负 cutoff 表示从 offset 开始的长度，非负 cutoff 从文件尾部回退。混为单声道，重采样至 24 kHz，截到完整 20 ms 帧，首尾各淡化 5 ms。参考音高取 alias 音区，缺失时用目标音高并在 reference.tsv 标记。参考和目标各自保留 PAD，合并时目标 mel2note 加上参考 token 数。当前未独立选用 VC、尾音或延续片段，不代表最终选样策略。

010 的 3 个录音均为 C4。host-draft 使用 Vulkan selective F16、DirectML、4 步 MeanFlow、seed 2026。输出 32,160 个单声道样本，1.34 秒，峰值 0.06207535，RMS 0.01666827。与另跑的 host-prepare 逐字节比较 reference.tsv、plan.json、prompt_mel.f32、四个整型数组一致。condition、Mel 和 PCM 均有限。工程区间约 1346.154 ms，leading 193.448 ms，仍需按绝对布局对齐与裁切。没有人工听审。

## 复现

从主仓在 PowerShell 执行。将 GAS_FORK、GAS_TEST_USTX 和 GAS_TEST_VOICEBANK 指向本机 Fork、上述工程和包含 character.txt 的目录。仅跑内置测试时同时移除后两项并略去工程步骤。使用全新的导出目录以排除旧快照。

~~~powershell
cmake --build .local/build --config Release --target gas gas_host_score_check -j 4
$gas = "$PWD\.local\build\Release\gas.exe"
$models = "$PWD\.local\mf-f16\models"
$env:GAS_ENGINE_PATH = $gas
$dump = "$PWD\.local\m2\zh-cvvc-live"
$env:GAS_HOST_REQUEST_DUMP_DIR = $dump
$test = "$env:GAS_FORK\OpenUtau.Test"
dotnet build "$test\OpenUtau.Test.csproj" -c Debug --no-restore --nologo -v:q
if ($LASTEXITCODE) { throw 'Build failed' }
& "$test\bin\Debug\net10.0-windows\OpenUtau.Test.exe" -class OpenUtau.Core.Render.GasPhraseRequestTest -class OpenUtau.Plugins.ZhCvvcTest -class OpenUtau.Core.Pipeline.PhraseSourceHashTest -noColor
python -B tools\check_host_cvvc.py $gas $models $dump
$d = "$dump\project\010"
$request = (Get-ChildItem $d -Filter 'phrase-*.json').FullName
& $gas host-draft auto $models $env:GAS_TEST_VOICEBANK --seed 2026 $request "$d\draft"
python -B tools\check_host_project.py $gas $models $env:GAS_TEST_VOICEBANK "$dump\project" --draft 010
~~~

上述记录对应首次草稿验证，三个类 23 项通过。重新导出务必换空目录，避免不同版本哈希混入同一用例。

## 原生整句与独立复测

在 PowerShell 中另设 GAS_MODELS_DIR、GAS_TIFA_MODEL、GAS_PCNSF_MODEL，分别指向原生模型目录、TIFA GGUF、pc-nsf ONNX。以下命令接续上面的变量。可选的 GAS_SETTINGS_FILE 指向 v1 文件，默认 4 步、warp_alpha 为 1。命令行覆盖只影响单次运行。

~~~powershell
$env:GAS_MODELS_DIR = $models
$out = "$d\render"
& $gas host-render auto $models $env:GAS_TEST_VOICEBANK $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $request $out
if ($LASTEXITCODE) { throw 'host-render failed' }
& $gas align gpu "$out\render.wav" "$out\align\phones.txt" $env:GAS_TIFA_MODEL "$out\align\render-alignment.tsv" "$out\align\render-tifa.json" "$out\align\groups.txt"
if ($LASTEXITCODE) { throw 'output alignment failed' }
python -B tools\check_host_render.py $request $out --recheck
~~~

原生端把 24 kHz 草稿前补预发声空间后做局部映射。混音区间从 positionMs − leadingMs 到 endMs，两端分别按 SampleSlot 的规则转采样点并朝零截断，再取差。允许句首在工程零点之前。负的预发声长度会明确报错。每 512 样本的帧中心用 pitchTimesMs 对用户音分曲线插值，转 Hz 后直接交给 pc-nsf。句前、休止和无声处为零。RMVPE 只用于可选诊断。以下复测使用原有 35 句导出中能准备参考的四份原件。

| 句号 | 步数 | warp_alpha | 采样点 | TIFA 复测元音起点相对目标偏差，ms |
|---|---:|---:|---:|---|
| 003 | 4 | 1 | 62,443 | +0.205、−2.103、+3.282 |
| 006 | 4 | 1 | 79,153 | +5.903、−6.405、−8.712、−1.020、−15.635 |
| 010 | 4 | 1 | 67,896 | +6.552、−5.756、−2.358 |
| 016 | 4 | 0.75 | 33,216 | −2.049、+1.220 |

003 的首个 y 在草稿中零宽且与 iu 同起点，按元音单锚处理，score-map.tsv 保留 omittedGlide。只允许同起点且有有效元音的 y/w 使用此规则。016 首辅音 40 ms，前置空间 32.049 ms，默认参数触发 short_consonant_conflict，生产入口拒绝降级。表中这次显式传入 `--warp_alpha 0.75`。四份输出均无零宽 token，13 个复测元音全部在 ±20 ms 内。475 帧送入声码器的 F0 与直接按请求计算的最大差小于 0.00007 Hz。该数值只描述控制输入，输出声学音高和主观质量仍需复核。

## CLASSIC 回填与编辑验证

Fork 的 GasEngineClient 启动独立本地进程，串行限制模型并发。结果必须符合请求哈希、绝对样本区间、44.1 kHz 单声道 float32 和有限值要求。ClassicRenderer 在 GAS 分支应用一次 DYN。WorkGraph 在开始混音前检查设置内容、引擎、模型和录音的路径、大小、写入时间。变化时替换不可变乐句快照。回填前检查取消和当前声部是否仍含同一快照。保留时间戳且大小相同的原地替换仍可能漏检。

设置 GAS_TEST_ZHIZI 指向本地测试音源副本后，额外运行以下测试。Lianyu 测试依赖上方全部引擎和工程变量。未配置本机数据时相关测试提前返回。

~~~powershell
& "$test\bin\Debug\net10.0-windows\OpenUtau.Test.exe" -class OpenUtau.Core.Render.GasPhraseRequestTest -class OpenUtau.Plugins.ZhCvvcTest -class OpenUtau.Core.Pipeline.PhraseSourceHashTest -class OpenUtau.Core.Pipeline.PhraseSourceBuilderTest -class OpenUtau.Core.Render.XsyVariantTest -class OpenUtau.Core.Pipeline.PhraseBuildGateTest -noColor
~~~

首批已配置本机数据实跑 34 项全部通过。包含 010 经 ClassicRenderer 返回完整波形和第二次调用中途取消、过期及取消结果不注册、文件身份和长度检查、DYN 单次应用、ENG/DIR 冲突与原有传统路径回归。Zhizi 的“你、+、好”在内存中编辑 PITD 后保存并重开，核对原音高数组、选样、采样器和 wavtool，切回 worldline 后走传统分支。重开请求另用临时设置 2 步、warp_alpha 0.95 渲染。85,209 样本，两个起音，延续 note 1 归入首组，复测偏差 +7.826 和 −2.174 ms。后续 GUI 播放和分轨回读见 [实机记录](M2_UI_SMOKE.md)。

## 播放、取消与变速回归

在上面的六类命令中加入 `-class OpenUtau.Core.SignalChain.MixPlanTest -class OpenUtau.Core.SignalChain.MixPlanHammerTest`，每次使用新的 GAS_HOST_REQUEST_DUMP_DIR。配置全部模型和两套测试素材，最终运行 48 项，无失败或跳过。未运行完整 xUnit。未做人工听审。

- GAS 继续使用 v1 JSON。缓存标记更新至 gas-host-v4，加入实际起止位置及主、副 OTO 的别名和切片信息。预渲染、播放复用同一 MixPlanner 中已完成 DYN 的 PCM。命中仍检查当前乐句和外部输入。导出使用独立 MixPlanner。GAS 的 isPreRender 仅在预渲染时为 true。
- 播放被预渲染接替时，先移交等待中的槽位，再取消旧任务。当前任务结束时，将仍然等待的 GAS 槽位置为 Failed，播放继续推进，不写入缓存，也不将声部标为完成。旧任务无法释放下一轮播放的同名槽位。导出遇到缺失或过期的 GAS 结果，写文件前报错。引擎运行期间约每 500 ms 核对一次外部输入。文件大小与时间戳均未变化的替换仍可能漏检。
- ConfiguredZhiziPlaybackAndExportCrossTempoAtNegativeStart 从 tick 0 开始，在延续音中间的 tick 720 将速度从 120 改为 100 BPM。逐点校验时间轴，第二个音节从 1050 ms 开始，结束于 1650 ms。第一轮推理中改步数，原槽位释放且无 PCM 注册。新一轮使用 2 步和 warp_alpha 0.95，重播复用同一缓冲区，分轨导出独立渲染。最后再换步数，播放任务中途取消，未注册取消的 PCM。
- 实测区间为 [−19058, 72765)，完整波形 91,823 个样本。导出从零开始逐样本核对左右声道，保留 72,765 帧。另取播放请求独立运行 host-render 与 TIFA，两个元音偏差 +7.826、−2.174 ms，180 帧输入 F0 最大误差 0.000025 Hz 以内。上述测试涉及负的绝对起点，负预发声长度仍被拒绝。

## 013 延续音修正与全批复核

013 的 note 58、59 属于同一个发音。后一个音节的 VC 在句内 125 ms 处开始，给 note 59 留出 28.846 ms。原始取整使首两个分段占用 5 帧与 1 帧，后一段无法同时容纳 BOW 和 EOW。现在仅对紧接同一音节父音的无独立 phone 延续，允许借用父音最后一帧。要求原有一帧、实际长至少 20 ms、父音调整后至少 3 帧、边界仍在元音拍点之后且偏移不超过 20 ms。零帧和过短案例继续拒绝。

只改变模型帧分配，plan.json 的 startFrameAdjustment 记录差值。该句分配改为 4 帧和 2 帧，note 59 的调整值为 −1。保留原始 tick、毫秒、拍点、最终 F0 及总帧数。两帧段只有 BOW 和 EOW，保留 type 3 和子音高。TIFA 仍只对父音起音一次。

参考 71 帧、目标 90 帧。默认 4 步、warp_alpha 1，输出 83,609 样本，5 个起音组，零警告。TIFA 复测元音偏差 −12.998、+4.694、+2.387、+0.079、−4.537 ms，无零宽 token。164 帧输入 F0 最大误差 0.000062 Hz 以内。check_host_cvvc.py 原 7 例和新 3 例均通过。check_host_project.py 实际返回 1，5/35 句通过准备。

| 剩余首错分类 | 句数 | 核对与处理边界 |
|---|---:|---|
| 汉字与手改读音不一致 | 15 | 如 douF4 改为 touF4。不能由原字确定新读音声调，需要保留用户别名和明确带调提示。 |
| 其他别名覆盖歧义 | 6 | zhe、Uu、Uei、Uo、Iing、Aang。分开核对无调拼音和 CVVCEX 韵尾。 |
| br 开头的词表外项 | 7 | 001、005、012、017、019、026、031。先核对气声录音和时序，不直接替换成静音。 |
| 其他词表外项 | 2 | 014 的 huo 无声调，024 的 H 实际为 a HF4。保留错误，不推测新音节。 |

分类只统计每句的首个失败。016 默认参数的短辅音冲突仍保留严格失败，表中的 5 句仅表示准备通过。

## CVVCEX+ 呼吸录音与绝对位置

本机音源手册的“特殊音素表”B289:C338 将呼吸音写成 br 加元音，C332 为 bruei，实际音源的 _dui_BRE_dui.wav 选用 brui。B139:G230 列出滑转音，B19:G20、B88:D88、B107:D107 区分 R、RL、H、HL。不能把这几类都当成吸气。35 个原始请求里实际有 12 处呼吸，另 5 处在 008、021、022（两次）、029 的其他错误后面。原始音源和工程保持只读。

1. Fork 的 GasPhraseRequestBuilder 在逐音语言为 ZH、歌词匹配、单个未改别名的核、实际音区与别名及 Breath 子目录一致、文件符合 _X_BRE_X.wav 时，才标记 recordingKind 为 cvvcex-breath。允许歌词直接写带音区的完整别名，例如 031。要求没有提示冲突或延续。未知别名继续报错。请求协议仍为 v1，缓存标记为 gas-host-v5。带标记的请求如果缺少匹配的输出记录，宿主拒绝回填。
2. 原生只接受独立呼吸，或接在未手改发音的显式休止后且预发声完全落在休止内的句尾呼吸。Score 在这个区间用 type 1、零音高和 <SP> 占时。TIFA 不增加起音。保留原始用户曲线，声码器控制在休止和呼吸窗内为零。独立呼吸不调用生成模型、TIFA 或声码器。host-draft 对独立录音会提示改用 host-render。
3. 取宿主已选的同一条 OTO，按 offset、cutoff 切片，必要时转单声道并重采样至 44.1 kHz。使用最终 phone 的 positionMs 减 leadingMs 作为起点，按宿主规则分别对绝对起止采样点朝零截断。原速播一次，超长裁尾、过短余下留空。两端各淡化最多 221 样本，应用逐音 Volume 一次。混合句从前一休止开始把生成声淡出，最长 221 样本，呼吸由原录音独占。宿主随后应用一次 DYN。没有调整音高、重复拉伸 Velocity 或重新查询 alias。
4. prepared/plan.json 和 host-render.json 记录 recordedBreath 的音符、phone 和绝对区间。prepared/breath.wav 保存实际插入的切片。render44/waveform-crop.f32 保留插入前的声码器输出，最终结果为 render.f32 和 render.wav。带 --bank 的检查逐样本从原 WAV 重算切片和淡化。独立源对拍目前限 44.1 kHz 单声道 PCM16。

下表为默认 4 步、warp_alpha 1 的真实请求。起点为相对最终乐句 WAV 开头的样本数，包含预发声。七份输出均通过源 WAV 对拍。五份独立录音的 F0 控制全部为零。

| 句号 | 选样 | 总样本 | 呼吸起点 | 呼吸样本 | 成品 TIFA 元音误差（ms） |
|---|---|---:|---:|---:|---|
| 001 | briaC4 | 14605 | 0 | 14605 | 无起音组 |
| 005 | bruC4 | 56021 | 45350 | 10671 | +1.419、−0.889 |
| 012 | bruiF4 | 48528 | 39011 | 9517 | −2.732、+4.960 |
| 017 | bruC4 | 13805 | 0 | 13805 | 无起音组 |
| 019 | brianF4 | 14024 | 0 | 14024 | 无起音组 |
| 026 | briaF4 | 10365 | 0 | 10365 | 无起音组 |
| 031 | bruiC4 | 18281 | 0 | 18281 | 无起音组 |

005、012 各两个起音组，复测均无零宽 token。合计 205 帧 F0 控制相对宿主曲线最大差小于 0.000055 Hz。CLASSIC 直接返回 001、005、012 的完整波形。未进行人工听审。正式入口仍拒绝 016 的默认短辅音冲突。

## 原工程与带调提示副本

原工程 35 句，准备通过 001、003、005、006、010、012、013、016、017、019、026、031。其余 21 句的首错为覆盖歧义，014 是无调 huo，024 是手册中的短音尾息 H，当前均保留失败。原工程脚本返回 1。全批只统计准备结果，不能由此推断成品质量。

ConfiguredCvvcToneHintsPreserveSelectedPhonesAndRejectGlides 在内存中给 22 句各自首个问题加测试提示。对 16 个普通拼音覆盖与 014 的 huo，显式带调提示能确定该音符的 Score token。另 5 个上滑转音 Uu、Uei、Uo、Iing、Aang 仍拒绝按普通拼音替换。22 句原有的选样路径、alias、切片、起止、leading 及音高数组均保持一致，哈希均更新。测试音调仅用于验证机制，未推断作者意图，未存盘。

副本的整句准备通过 002、004、007、011、014、018，共 6/22。其余 14 句仍有覆盖歧义，008 和 021 分别在 note 37 的 ou HC4、note 110 的 ang h-EF4 报出呼吸前手改尾音冲突。副本脚本返回 1。原工程中未接呼吸的手改 R 仍按显式休止占时，H、HL、RL 的独立发声尚未实现。此限制同样影响先前已能渲染的 003、006、010、013、016。

## Zhizi 音区与时序编辑

同一句“你、+、好”，在“好”的第 1 号音素上依次累加下列操作。两种音区指向同个 WAV 中不同切片，offset 为 1503.360 和 2420.436 ms。reference.tsv 使用双精度记录切片，plan.json 用 nucleusPreutterMs 单独保留实际元音核的预发声，段的 leadingMs 属于起始 phone。

| 状态 | 参考 alias | 参考 MIDI | VC 起点 tick | 核预发声 ms | 元音拍 tick | 目标 MIDI |
|---|---|---:|---:|---:|---:|---:|
| 原样 | hao_D#4 | 63 | 888 | 75.000 | 960 | 60 |
| Tone Shift +12 | hao_G#4 | 68 | 869 | 94.792 | 960 | 60 |
| 再将 Velocity 设为 150 | hao_G#4 | 68 | 896 | 66.667 | 960 | 60 |
| 再将预发声增加 8 ms | hao_G#4 | 68 | 896 | 74.667 | 960 | 60 |

四个哈希各不相同。参考为 94、101、101、101 帧，目标均 75 帧。核的预发声没有再次叠加到 VC 或元音拍点。当前内部 CV 的预发声单独变化只在诊断中保留，尚未作为独立声学控制。

四份输出均为 85,209 个样本、2 个起音组、1 个延续。使用默认 4 步和 warp_alpha 1。成品独立 TIFA 复测的两个元音偏差均为 +7.826、−2.174 ms，无零宽 token 或映射警告。每份 167 帧声码器输入 F0，四份逐字节相同，相对原曲线的最大差小于 0.000015 Hz。原样、移调选样、Velocity 三份 PCM 互不相同，最后增加 8 ms 的版本与 Velocity 版本 PCM 完全相同。尚未测输出声学 F0。

接续上文的八类测试，配置 GAS_TEST_ZHIZI 并使用全新 dump 目录。最终 54 项通过，无跳过。变速测试改为等待本次新建的对应哈希临时目录中出现 prepared/plan.json 后再改设置或取消。原 CVVC 10 例、呼吸的 12 个拒绝和 3 个波形测试均通过。以下命令中的两批工程检查会分别返回 1，详情见各自的 audit.json。

~~~powershell
$dump = $env:GAS_HOST_REQUEST_DUMP_DIR
$bank = $env:GAS_TEST_VOICEBANK
python -B tools\check_host_cvvc.py $gas $models $dump
python -B tools\check_host_breath.py $gas $models $bank "$dump\project" $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL
python -B tools\check_host_edits.py $gas $models $env:GAS_TEST_ZHIZI $dump
python -B tools\check_host_project.py $gas $models $bank "$dump\project"
python -B tools\check_host_project.py $gas $models $bank "$dump\hints"
~~~

对单句运行前文 host-render 后，使用 check_host_render.py 加 --bank 指向真实音源。只在有发音组时运行独立 align 和 --recheck。

要复测上表四份成品，对 dump 下的 zhizi-control、zhizi-shift、zhizi-velocity、zhizi-preutter 分别运行 host-render 和独立 align，音源设为 GAS_TEST_ZHIZI。输出目录沿用这四个名字。在 check_host_edits.py 的参数后加 `--renders` 和这四个输出目录的共同父目录，检查切片、数组、F0 和复测结果。

## v6 的 H、HL 尾息与手改保护

本节及后文更新上面的 v5 结果。原工程、带调副本与 Zhizi 分开统计。请求仍是 v1，Fork 缓存标记为 gas-host-v6。模型文件与原工程均未修改。

本机音源手册“特殊音素表”B19:G20 区分 R、RL、H、HL，B88:D88 指出 H 可由音符长短控制，B107:D107 指出 HL 长度固定。实际 OTO 中，H 对应四次同音再接 H 的录音，HL 对应三次同音再接 H 的录音。两者切片开头都有前字元音。以 010 为例，按已经调整过的 leading 直接播放会从前一个元音中间开始，甚至早于用户指定的尾息位置 466.482 ms。006 的宿主预发声与源录音标记还相差约 99.5 ms。

1. 宿主对单个 ZH phone 核对歌词、原始位置、实际 OTO 拼写、音区、Regular 子目录和录音文件。仅识别未改写的 H 或 HL，以及 R 经手改指向同一韵尾 H 或 HL 的情况。用户更换韵尾、指定未知别名或改为 RL 时继续报告具体覆盖。前置有手改的休止或尾息仍不能接入下一次呼吸。
2. 引擎复核录音身份、相邻演唱、单一归属及句末位置。录音在 Score 内用零音高的 type 1 占时，TIFA 不增加起音。最终起点直接取 phone.positionMs，保留用户位移。两端各自按绝对样本截断。原始 OTO 预发声只用于查找录音中的切点。
3. 以 44.1 kHz 的 offset 到 cutoff 切片为基准，从原始预发声标记后分析 20 ms 窗，步长 10 ms。去均值后检查 66 至 441 样本延迟的最大归一化自相关。前 150 ms 内找到连续两个功率超过 4×10⁻⁸ 且相关低于 0.60 的窗，取第一窗起点。其后若连续两窗相关高于 0.88 且功率超过 6.31×10⁻⁶，拒绝可能的新起音。无可信切点、源标记后超 2 秒也拒绝。阈值是本机试验值，弱周期声、底噪、其他声区和音源仍需听审。
4. H 仅对截出的非周期段做 20 ms 分段重叠相加，首尾对齐到用户区间。变长范围为原长的 0.25 至 3 倍，调整时最短 30 ms。HL 原速播一次，到宿主末端为止，余量补零。成品在尾息前保持原生成声，边界起最多 221 样本交叉淡化。尾息本身首尾各淡化一次，应用一次 Volume，宿主整句应用一次 DYN。没有把原录音的前元音混入演唱或重写 F0。
5. prepared/plan.json 和 host-render.json 含 recordedRelease。prepared/release.json 的 releaseSkipSamples 从 OTO 切片起始计算，recordedSamples 是实际使用的输出样本数。prepared/release.wav 保存已淡化、已调音量的独立片段。render44/waveform-crop.f32 是插入前，render.wav 和 render.f32 是插入后。成品检查可从 44.1 kHz 单声道 PCM16 原录音复算切点、变长、淡化和每个回填样本。

| 句号 | 选样 | 原始 → 实际 tick | OTO 预发声 ms | 切点再后移 ms | 丢弃样本 | 使用样本 |
|---|---|---:|---:|---:|---:|---:|
| 003 | ou HLC4 | 720 → 644 | 375.945 | 60 | 19225 | 13852 |
| 006 | {n HLC4 | 960 → 905 | 402.385 | 80 | 21273 | 12367 |
| 010 | ai HLC4 | 720 → 691 | 466.482 | 30 | 21895 | 10530 |
| 013 | {n HLC4 | 960 → 960 | 402.385 | 80 | 21273 | 11661 |
| 016 | v HC4 | 420 → 359 | 238.582 | 40 | 12285 | 6431 |
| 024 | a HF4 | 795 → 795 | 144.139 | 20 | 7239 | 3180 |

表中样本来自准备阶段。原工程通过 13/35，新增 024。其余 21 句首错为发音覆盖歧义，014 是无调 huo。带调副本通过 002、004、011、014、018，共 5/22。另 14 句仍有歧义。007 的 ou RLC4 现在明确拒绝，因此少计一份以前把该覆盖当作休止的副本。008 的 ou HC4 和 021 的 ang h-EF4 与随后的呼吸仍冲突。两批检查均返回 1。

## v6 的内部预发声

宿主传入的 appliedPreutterDeltaMs 取实际预发声与自动值之差，已考虑 Velocity、邻音时长限制和零下限。仅在音节内部、核之前另有 phone 时使用。首个 phone 的 leading 不在此处重复扣减。模型参考、Score 起点与元音拍点独立保留。

- 只改内部 CV 时，辅音目标时长取 α × 草稿辅音时长 + 实际增量，元音锚点保持不变。故预发声加 8 ms 使辅音锚点早 8 ms。
- VC 与 CV 均有非零手改增量时，直接采用宿主最终 CV 预发声作为辅音长度。006 的第 4 组草稿辅音 170 ms，直接再加 34.336 ms 会超过与前一元音相隔的 192.308 ms。成对控制给出的 CV 预发声约 131.64 ms。该选择依据两处手改，独立于是否发生冲突。缺失可信辅音、手改后时长不为正或破坏单调的情况仍报错。
- groups.tsv 保留旧四列，必要时添加 deltaMs 或 pairedMs。warp.json、score-map.tsv 记录实际增量和结果。宿主检查 timingVersion。检查脚本从锚点和 fine_mel.f32 独立复算声码器的每个输入 Mel 值。

新增 check_host_release.py 共 32 项，含 21 个身份和区间拒绝、7 份切片对拍及 4 个异常录音测试。将 024 尾音增加 42 tick，输出由 3180 增至 6149 个样本，半音量检查通过。将 010 尾音增加 300 tick，HL 仍原速，前段不变，最多用到 24980 个样本。006 与 013 使用同一原始标记和切点。八类宿主测试 57 项通过，无跳过。CVVC 10 项、呼吸 15 项也全部通过。

~~~powershell
python -B tools\check_host_release.py $gas $models $bank $dump
python -B tools\check_host_render.py $request $output --bank $bank --recheck
python -B tools\check_host_f0.py $gas .local\deps\libastraf0\models\astraf0.onnx $request $output
~~~

后两条使用本次同一请求及完成独立 align 的输出。纯录音省去 --recheck。当前脚本把成品重采样到 16 kHz，以 AstraF0 阈值 0.06、10 ms 间距估计 F0。下列历史读数使用 RMVPE 阈值 0.03。在实测韵母区间两端各排除 30 ms，并排除宿主休止及零目标。以原请求时间轴计算目标，单列有声帧覆盖率，只在检出有声的位置统计绝对音分差。另在实际插入录音的两端各排除 30 ms，统计检出有声的帧数。诊断不回写合成控制。

## v6 成品复测及未结项

同一套新请求中，13 份准备成功的原件全部试跑。默认 4 步、α=1 成功 12 份，其中 5 份为独立呼吸。016 默认遇到第 1 组短辅音冲突。仅在另设的诊断目录中把 --warp_alpha 0.75 放在请求和输出路径之后才渲染 016。加上四份 Zhizi 对照，合计 17 份成品。所有成品均通过布局、音高控制及 WAV 回读检查。包含演唱的 12 份均通过细粒度 Mel 到声码器输入的独立插值复算及成品 TIFA 复测，无映射警告或零宽 token。

| 句号 | 总样本 | 录音起点（相对样本） | 成品元音误差 ms | 韵母有声点 / 取样点 | 绝对音分误差中位数 / P95 |
|---|---:|---:|---|---:|---:|
| 003 | 62443 | 48591 | +0.205、−2.103、+3.282 | 69/69 | 5.35 / 11.71 |
| 005 | 56021 | 45350 | +1.419、−0.889 | 51/51 | 10.58 / 16.58 |
| 006 | 79153 | 66786 | +5.903、−6.405、+1.288、−1.020、−15.635 | 41/41 | 6.42 / 21.33 |
| 010 | 67896 | 57366 | +6.552、−5.756、−2.358 | 59/59 | 8.01 / 19.17 |
| 012 | 48528 | 39011 | −2.732、+4.960 | 54/54 | 11.38 / 21.92 |
| 013 | 83609 | 71948 | −2.998、+4.694、+2.387、+0.079、−4.537 | 43/43 | 2.12 / 28.50 |
| 024 | 66642 | 63462 | +5.001、+2.693、+0.386、−1.922、+3.463 | 55/55 | 2.78 / 18.78 |
| 016 仅 α=0.75 | 33216 | 26785 | −2.049、+1.220 | 33/33 | 9.71 / 21.58 |

原工程 12 份默认输出合计 25 个起音组，元音误差最大绝对值 15.635 ms。1051 个声码器输入 F0 帧对宿主曲线的最大绝对差小于 0.000068 Hz。成品测量的 372 个韵母内部点全部检出有声，其中 371 个在目标 ±50 音分内。录音内部测量的 255 个点均未检出有声，H 和 HL 贡献 86 个，024 仅两个。单独的 016 诊断有 9 个尾息内部点，均未检出有声。这些数值无法排除边界泄漏、未检出的弱周期声或听感问题。

Zhizi 四版均为 85209 样本，复测元音偏差 +7.826、−2.174 ms。Velocity 版与预发声版的参考、草稿、TIFA 草稿对齐和细粒度 Mel 相同，第二组辅音锚点由 1.262174 s 提前到 1.254174 s，元音锚点仍为 1.432174 s。两个元音拍点之间的声码器输入 Mel 及成品 PCM 改变，区间外各 Mel 帧不变。四版各 167 帧 F0 控制逐字节相同。成品 TIFA 对两版的 h 起点均给出 1.260 s，当前精度无法证实实际发音提前整整 8 ms。

韵母内部音高偏差集中在延续音附近。013 的 ui 在成品 170 ms，测得 385.512 Hz，目标 362.981 Hz，差 +104.256 音分，延续音起点约 189.152 ms。Zhizi 四版合计 450 个点均检出有声，442 个在 ±50 音分内。每版的 920、930 ms 各有一个偏高点，偏差 +79.34 至 +120.54 音分。应核对估计器的时间原点、窗口与声码器过渡响应，尚不能断定发生了实际音高提前。没有人工听审，未更新早期 GUI 结论或勾选 M2。

## v7 的 XSY 选样、混合和导出

请求仍用 schemaVersion 1。宿主缓存标记更新到 gas-host-v7。只在 CLASSIC 整句 GAS 路径启用新的混合方式。传统采样器保持原来的选样和混合算法。

测试先运行 ChineseCVVCPhonemizer。Zhizi 的原始 prefix.map 有多个音区，没有命名的备用音色。测试仅在内存中的歌手实例增加 Alternate 映射，调用真实的 CLRY、子音源查询、OTO 切片和渲染函数。两个候选来自相同 WAV 中不同的录音区间。这个实验能验证音区与切片，不能代表任意命名音色。所有原音源和工程保持只读。

| 请求 | 第一个核及偏移 ms | 第二个核及偏移 ms | 参考 MIDI | 成品元音偏差 ms |
| --- | --- | --- | --- | --- |
| 主声部 | - ni_D#4，2340.253 | hao_D#4，1503.360 | 63，63 | +7.826，−2.174 |
| 副声部 | - ni_G#4，4245.163 | hao_G#4，2420.436 | 68，68 | −2.174，−2.174 |
| 第二个核 Tone Shift +12 后的副声部 | - ni_G#4，4245.163 | hao_B3，1055.582 | 68，59 | −2.174，−2.174 |

第三行的低音录音由这份测试映射指定，用于区分正确选样和沿用未移调查询。三个目标的 MIDI 均为 65、67、60，含一个延续，均有两个起音组、85209 个样本和 167 帧相同的 F0 控制，最大误差小于 0.000015 Hz。成品 TIFA 没有零宽 token。reference.tsv 与 score-map.tsv 记录实际 otoAlias，老请求缺失该字段时才回退到 phoneme。原始发音、时序与副声部选样分开核对。

宿主按乐句相对 tick 保护预发声区间。只有副声部实际换样时才为 GAS 渲染两次。两层共享同一个原始快照，在最终混合之前不施加 DYN。以 2048 样本的周期 Hann 窗、512 样本步长做频谱混合，窗口中心对准曲线时刻，首尾覆盖不足一窗的样本，独立归一化每个输出样本。两条输入必须等长。播放只缓存已完成且仍然有效的整句，导出独立渲染两层。其他采样器保留原有缓存。

测试工程首音在片段内 960 tick，XSY 工程另将片段放在工程 960 tick。变速测试在工程 1680 tick 从 120 改为 100 BPM，首个元音在 1000 ms，最后一个元音在 2050 ms，末端在 2650 ms。等待取消时检查被渲染的乐句状态。前段静音可立即读取，不能作为已结束的判断。负样本区间仍由独立的元数据和 PCM 边界测试覆盖。

使用带 NumPy 的 Python 运行 tools/check_host_xsy.py，三个参数依次为新的 xUnit 导出目录、原生渲染目录和只读测试音源。渲染目录需有 zhizi-xsy-a、zhizi-xsy-b、zhizi-xsy-shift 三个子目录，逐一使用对应请求运行 host-render 和成品 align。脚本从原始切片、目标 Score、最终控制及细粒度 Mel 复核两层，再用 NumPy 独立计算 55% XSY 和 −6 dB DYN。播放和导出两份样本与复算结果的平均绝对差约为 2.18×10⁻⁸，最大绝对差小于 3×10⁻⁷。尚未进行听审。

## 延续音附近的控制帧时序诊断

本节为早期 RMVPE 测量记录。当前 tools/check_host_transition.py 使用 20 ms 去均值波形自相关和独立的 AstraF0 测量。下方命令已更新。calibrate 在第 58 帧的固定韵母谱上做六次 340 Hz 与 390 Hz 间的双向过渡，分别测量解析信号与 pc-nsf 的输出。时间基准取相邻控制帧中心之间的中点。跨过几何平均音高的时刻用相邻测量点的对数频率插值，负数表示提前。这里的测量只用于定位控制帧相对波形的时间原点，不用于验收或否定 pc-nsf-hifigan 的变调忠实度。以下为中位数，单位 ms。

| 受测信号 | 自相关 | RMVPE |
| --- | ---: | ---: |
| 已知相位积分的解析对照 | +0.118 | +0.132 |
| 主声部固定韵母谱，经 pc-nsf | −9.006 | −4.541 |
| 副声部固定韵母谱，经 pc-nsf | −9.145 | −4.429 |

Zhizi 主声部 920 ms 与 013 的 170 ms 都能观察到控制变化与测量窗口之间的提前关系。该校准只覆盖本机声码器、有限的谱帧、音区和测量窗口。它不能证明变调不准确，也不能将提前量当作所有声码器的固定时延。正式合成仍按最终轴帧中心直接读取用户音高，不用估计器重写曲线。

~~~powershell
& $py -B tools\check_host_xsy.py $dump $renders $env:GAS_TEST_ZHIZI
$astra = ".local\deps\libastraf0\models\astraf0.onnx"
& $py -B tools\check_host_transition.py $gas $astra calibrate $env:GAS_PCNSF_MODEL "$renders\zhizi-xsy-a\render44\warped_mel.f32" 58
$q = (Get-ChildItem "$dump\zhizi-xsy-a\phrase-*.json").FullName
& $py -B tools\check_host_transition.py $gas $astra slur $q "$renders\zhizi-xsy-a"
~~~

### 延时候选的扩大校准（v7.1）

上一节的六次 340/390 Hz 交替只覆盖一个固定 Mel 帧。为判断 9 ms 是否能成为生产规则，另用三个真实 XSY 成品的 44.1 kHz `warped_mel.f32`，各取第 10、83、157 个 Mel 帧，生成 220→330、330→220、294→440、440→294、440→523 和 523→440 Hz 的单次上行或下行控制。控制转折的参考时刻按相邻 512 样本控制帧中心的中点计算，即 `frameIndex × 512/44100`。这与前一节的 `calibrate` 定义一致。共 54 个请求，48 个自相关测量得到可信转折。排除第 10 帧的 12 个早期谱例后，36 个测量的自相关偏移中位数为 **−7.965 ms**，绝对值 P95 为 **10.183 ms**，范围为 −10.334 至 −6.346 ms。按频率方向分组的中位数如下。

| 控制方向 | 自相关偏移中位数 |
|---|---:|
| 220→330 Hz | −8.884 ms |
| 330→220 Hz | −6.769 ms |
| 294→440 Hz | −10.028 ms |
| 440→294 Hz | −8.001 ms |
| 440→523 Hz | −7.758 ms |
| 523→440 Hz | −7.398 ms |

同一组第 83 帧的 RMVPE 10 ms 网格给出 −7.112、−0.436、−8.293、−1.905、+2.406、−1.270 ms。RMVPE 的离散网格和方向依赖明显，不能作为固定时间原点。第 10 帧的两组宽音区转折无可信自相关交点，另有上下行约 +0.6 ms 的异常值，保留为无效样本，没有用邻近结果填补。

结论保持保守。9 ms 是本机 pc-nsf 在若干中低音区和真实谱帧上的控制帧时序诊断候选，不能当作变调误差或稳定的全局声学常数。正式链继续按最终轴帧中心直接读取用户 F0，不写入固定延时、不改写用户曲线，也不把 RMVPE 测量回填控制。后续若要处理过渡响应，应在声码器、谱帧、音区和控制方向均有覆盖的前提下设计局部策略，并保留可独立核验的最终控制数组。

~~~powershell
$grid = "$PWD\.local\m2\tail-e7ca\transition-grid-v3"
& $py -B .local\m2\tail-e7ca\transition_grid.py $gas $env:GAS_PCNSF_MODEL $grid `
  --mel "$renders\zhizi-xsy-a\render44\warped_mel.f32" `
        "$renders\zhizi-xsy-b\render44\warped_mel.f32" `
        "$renders\zhizi-xsy-shift\render44\warped_mel.f32" `
  --spectra 3 --frames 180
~~~

## v7 宿主冲突与连续编辑回归（2026-12-26）

按用户指示，将 PC-NSF-HiFiGAN 的变调忠实度作为前提。上节诊断已归档。此次未更改声码器、时延、最终 F0 采样或原生模型。

- GasPhraseRouter 仍在建立 ResamplerItem 前拒绝同句混用。GasPhraseConflictException 通过宿主的可翻译异常传入完整列表，音素字符串按参数插入。轨号从 1 开始，位置为 phrase.position 加 phone.position。后台通知使用首处位置，播放错误框列出所有冲突。英文、简体和繁体中文资源随应用发布。真实界面及复现步骤见 [GUI 记录](M2_UI_SMOKE.md) 第 5 节。
- ConfiguredZhiziRapidEditsCancelTheRunningXsyVariant 使用真实两层 OTO、隔离的引擎设置和共用的 MixPlanner。第一版 PITD 峰值为 +20 音分。等待副层原生临时目录出现 prepared/plan.json 后，依次发布 −50 和 +95 音分的两个编辑版本，调用与实时预渲染相同的取消路径。旧播放槽最终解除等待并进入 Failed，旧主副层、中间版本及最新副层在两个 PCM 缓存中均无单独结果。最新混音非静音且有限，再次播放命中同一缓冲区，无新请求。此用例验证后台取消、缓存及重播，未验证实时扬声器能无缝衔接。
- 本机设置了 GAS_TEST_ZHIZI、GAS_TEST_USTX、GAS_TEST_VOICEBANK、GAS_ENGINE_PATH、GAS_MODELS_DIR、GAS_TIFA_MODEL、GAS_PCNSF_MODEL 和新的 GAS_HOST_REQUEST_DUMP_DIR。先跑单音素 ENG、DIR、双冲突和 XSY 连续编辑共 4 项，再跑十类 66 项，均无失败或跳过。环境变量缺失时部分集成测试会提前返回，须检查 zhizi-xsy-edit 下实际生成的主副层请求。
- 同批 CVVC 10、呼吸 15、尾息 32、编辑 4 项通过。原件准备 13/35，带调副本 5/22，首错清单不变。三份 XSY 独立请求与此前请求逐字节相同，沿用匹配的独立渲染和 TIFA 对齐，复算本次宿主实际播放与重新导出的混音。各 85209 样本，平均绝对差约 2.18×10⁻⁸，最大约 2.96×10⁻⁷。未重跑其余完整成品或全部 xUnit。

## v8 的休止边界、句首辅音与指定音色（2026-12-26）

### 实际 R 和构造 SP 分开核对

ConfiguredZhiziPreservesRestBoundariesAndSlurs 从原始歌词经过 ChineseCVVCPhonemizer、OTO 校验和 CLASSIC 构句。声部起点和声部内首音各留 960 tick。未修改的 Zhizi 可用 ao R_D#4 收尾。句首 R 和连续的第二个 R 查找 - R 时没有录音。宿主保留缺样诊断，构句时过滤这三个音素。相邻休止音符可保留在请求中作为音高上下文，不能据此增加演唱组、参考或延长输出。各行的样本区间左闭右开，含预发声。

| 原始输入 | 绝对样本区间 | 演唱组 | 延续 | F0 零帧 / 全帧 |
| --- | --- | ---: | ---: | ---: |
| 你+好R你+好R | [69141, 264600) | 4 | 2 | 123 / 382 |
| R你+好RR你+好RR 第一句 | [94271, 198450) | 2 | 1 | 75 / 204 |
| 同上第二句 | [204521, 308700) | 2 | 1 | 75 / 204 |

两句之间的样本间隔为 6071，即 500 ms 休止减去第二句的 15979 个预发声样本。另由 tools/check_host_rests.py 从第一行的副本派生带六个显式 SP 的引擎输入，首、中、尾各两段，分界刻意偏离 20 ms 帧格。phones.txt 中 0、1、6、7、12、13 号 SP 的源组为 0。实测 TIFA 在解码前将其列入 stop_symbols_filtered，TSV 仍保留其余音素的原始索引。尾部 SP 不会写入 TSV，现有 read_alignment 计数足够。纯书面休止用例为 22050 个零样本，44 帧 F0 均为零，不调用歌声合成或对齐。未知音素、手改休止和录音角色仍分别校验。

仅将 F0 置零会留下非周期声音。新版在最终 PCM 上对相邻的书面休止共用一次包络。休止内最多用 221 个样本淡出或淡入，下一次实际辅音起点前保留一帧 Score 的余量。尾部没有淡入，开头没有淡出。呼吸仍按实际预发声起点独立插入，H、HL 仍保留原切片。工具按原请求重算每帧 F0，检查静音区及淡变，逐字节核对处理区外的 PCM 和所有提前起音。初测连句的完全静音区间为 [154571, 171769) 和 [242771, 264600)。未改写用户曲线。

~~~powershell
& $py -B tools\check_host_rests.py $gas $models $env:GAS_TEST_ZHIZI $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $dump $newOutput
~~~

使用新输出目录。复核现有结果时追加 --verify-only。此工具需要本机 Zhizi 实测导出的三份请求。

### 016 的句首

沿用与 v7 相同的 13 份原件请求，用新引擎逐句重新渲染。MeanFlow 4 步、α=1。13 句共 568588 个样本，独立复核所有录音回填及 27 个演唱组。八句含演唱的成品重新对齐，元音最大绝对偏差为 15.635 ms，未见零宽。只覆盖第一轨第一个 UVoicePart 中准备通过的子集。

016 第 81 号音符实际选用 - daoC4。宿主给出 32.049 ms 的预发声，TIFA 把 d 标在草稿起点，ao 标在 40 ms。原路径将其作为短辅音冲突拒绝。现在仅当首核在乐句拍点、草稿 C 为零、前缀为引擎补零、未手改预发声、α=1 且超出量不大于一帧 TIFA 时，才将补零之后的 C 映到输出样本 0。预发声本身须至少有一帧。warp.json 标记 startsAtLayoutEdge。句首前 44 个样本做线性淡入，后续样本与未淡入对照一致。未移动元音和后续锚点。非首组、非补零、手改、超差和非默认 α 的冲突仍由严格检查处理。成品 33216 样本，两个元音偏差为 −2.049 和 +1.220 ms，尾端复核 6431 个 H 样本。

### 音色命中、缺样和录音保护

宿主缓存更新至 gas-host-v8，schemaVersion 仍为 1。CLR 和 CLRY 有命名请求时，诊断请求在每个 phone 上分别保留 clr、clry 的 name、alias、fallbackReason。宿主查询可能成功返回默认子库，需同时核对目标子库和实际别名。主层成功时汇总回退到日志，包含轨号、绝对 tick、所选音色及实际别名。提供三种语言的提示资源，未在本次 GUI 中观察该通知。

设置 GAS_TEST_ZHIZI_COLORS 为隔离测试目录。使用原 Zhizi 的 presamp.ini、四个 WAV 和对应的 OTO 行，别名主体为 - ni、i h、hao、ao R。用 character.yaml 定义三个 C1–C7 音区，默认后缀 _D#4，Bright 后缀 _G#4，Partial 后缀 _B3，删除测试库中唯一的 hao_B3 行。原音源未修改。两个命名音色为测试配置，录音来自真实的音区切片。ConfiguredZhiziNamedColorsReportTheSelectedOtoAndFallback 对调 CLR 与 CLRY 验证两种顺序。Bright 的两个核参考 MIDI 均为 68。Partial 的第一个核为 59，在 tick 1920 缺少 hao_B3，回退到 hao_D#4，参考 MIDI 为 63。四份 host-prepare 的 reference.tsv 与所选切片一致。目标始终为 65、67、60。主副层共用同一条最终音高曲线。

ConfiguredXsyPreservesRecordedBreathAndReleaseOtos 在测试歌手上添加指向 A4 的映射。001 的独立呼吸不触发第二次渲染。005、010、024 的副层使用 A4 演唱参考，末尾的呼吸、HL、H 各自保留原录音。原因记录为 recording-preserved。四份副层请求已通过原生准备，尚未独立听审混合后的录音。


### v8 回归结果

本次设置 GAS_TEST_ZHIZI_COLORS 及前述真实音源、工程和模型路径，指定十类 xUnit 共 70 项通过，失败、跳过、未运行均为 0。CVVC 10、呼吸 15、尾息 32、编辑 4 和休止 5 项通过。35 份原件与 22 份提示副本的请求仅 phraseHash 与 v7 不同，准备仍分别为 13/35 和 5/22。四份录音副层的 breath.wav 或 release.wav 与未换层的准备文件逐字节一致。三份独立 XSY 成品重新生成并复核，宿主播放和独立导出各 85209 样本，与复算的平均绝对差均为 2.18249×10⁻⁸，最大差 2.96194×10⁻⁷。连续编辑测试实际捕获四份请求。未跑完整 xUnit，未发布 v8 GUI 或做听审。

## v9 的 XSY 录音保护与音色诊断（2026-12-27）

在隔离歌手上对 Lianyu 副层设置 A4、XSY 55%，保留工程原来的 DYN。ConfiguredXsyExportsRecordedTailsWithProjectDynamics 由真实 RenderTracksAsync 导出四个乐句槽。001 只发一份请求，另三句各有两份。旧版虽然为两层选择相同的呼吸或尾息录音，频谱窗仍会改变两层的公共部分。005 的 [42461,45350) 应当全零，实测 2889 个样本全部非零。旧版 005、010、024 的录音起点至句尾相对主层一次 DYN 的最大绝对差分别约为 0.00001834、0.00016266、0.00123412。

v9 使用已识别的录音角色和与原生输出相同的绝对采样取整。H、HL 从末音素实际起点保护，br 包括前面连续书面休止的淡出和静音。只在 GAS 混合路径上，在保护区前最多 221 个样本内线性过渡回主层，从保护起点到末尾保留主层原样，之后宿主一次性施加 DYN。即使末音素没有 CLRY，前面的演唱有换层也要保护。该规则不处理未经确认的录音，未改变普通 CLASSIC 混合。

| 句号 | 样本数 | 保护起点 | 录音起点 | 整句相对独立复算峰差 | 保护区峰差 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 001 | 14605 | 0 | 0 | 0 | 0 |
| 005 | 56021 | 42240 | 45350 | 6.11e-7 | 0 |
| 010 | 67896 | 57366 | 57366 | 5.14e-7 | 0 |
| 024 | 66642 | 63462 | 63462 | 1.56e-6 | 0 |

重新运行七份实际请求，核对原始 OTO、参考、F0、成品对齐和 XSY 包络，按五 tick 间隔独立插值工程增益，逐样本核对真实分轨槽。上述四句的过渡开始前与旧版一致，005 的间隔恢复为全零。该批独立层最大成品元音偏差 16.552 ms，无零宽 token。没有对混音成品作听感判断。

音色诊断按核音素的音高与移调检查主层音域。过渡 VC 可能查前一音的音高，主层只核对实际别名。副层按其选样音高查首个命中的命名子库。Restricted 与默认层共用后缀，音域只含 C5–C7，MIDI 65 得到 no-matching-range，移调 +12 后命中而目标不变。手改 hao_G#4 与全零 XSY 分别记录 phoneme-override 和 xsy-inactive，不发缺样警告。六份独立命名请求均通过。Bright 的参考为 68、68，Partial 为 59、63。两组互换时各自沿用主层布局，分别长 84492 和 90838 样本，同一对的 F0 逐字节相同。音域及手改用例各 85209 样本。实际 GUI 通知见 [第 6 节](M2_UI_SMOKE.md)。

~~~powershell
& $py -B tools\check_host_recorded_mix.py $gas $models $bank $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $dump $newOutput
& $py -B tools\check_host_colors.py $dump $renders $env:GAS_TEST_ZHIZI_COLORS
& $py -B tools\check_host_xsy.py $dump $renders $env:GAS_TEST_ZHIZI
~~~

第一条重跑原生层，已生成时加 --verify-only。后两条读取在同名子目录下独立执行 host-render 和成品 align 的输出。命名测试需要 colors-1-a、colors-1-b、colors-2-a、colors-2-b、colors-range、colors-manual。使用上述测试库和默认引擎。十类宿主回归 75 项全部通过，CVVC 10、呼吸 15、尾息 32、编辑 4 项通过。工程准备仍为原件 13/35，带调副本 5/22。未跑所有 xUnit。

## v10 的句中呼吸冲突与双层书面休止（2026-12-27）

### 句中呼吸的可用空间

从真实请求各取一组连续的三个音符，保留实际 OTO、绝对毫秒、位移和已施加的预发声。按 44.1 kHz 读取呼吸录音，从 offset 和 cutoff 计算源切片长度。宿主窗口从呼吸音素实际位置减去 leading 开始，到音素末端为止。下一字的预发声起点由它自身的实际位置和 leading 计算。下表的可用样本只考虑下一字，尚未扣除前音手改占用的空间。绝对区间左闭右开。

| 句号、音符与别名 | 前一手改 | 源切片样本 | 宿主窗口 | 下一预发声起点 | 可用样本 | 重叠样本 |
| --- | --- | ---: | --- | ---: | ---: | ---: |
| 022 · 157 brongA4 | 156 o HLA4 | 20635 | [5926008, 5936538) | 5932439 | 6431 | 4099 |
| 022 · 175 brirA4 | 174 {n RG4 | 20163 | [6121372, 6131596) | 6127384 | 6012 | 4212 |
| 029 · 241 bruoA4 | 240 o HD5 | 20917 | [7115294, 7123846) | 7120807 | 5513 | 3039 |

三个呼吸的起点均落在手改音素内，后面紧接另一个手改起音。不能从这些样本推断可以裁去多少呼吸，也不能用后一音的书面拍点代替其起音。引擎仍拒绝句中呼吸。失败时附加两侧音素、绝对 tick、录音窗口和预发声重叠量。022 仍先报原件第 120 号 teD5 或带调测试副本第 122 号 jiangA4 的歧义，再列两处冲突。测试副本将下一预发声清零后重叠量归零，原有手改错误仍在。独立去掉前音的片段同样被拒绝。

007 的 ou RLC4 与前一手改 fengF4、029 的 e RLF4 与前一手改 h7_LF4 分别列出。RL 属于普通长音尾。音源手册“特殊音素表”E197:G234 的滑转音按大小写识别，并核对 ZH 音节核、所选别名、音高后缀、Voice 目录与 OTO 拼写。实测包括将音高写进别名的 G4Soft Voice。带调提示无法替代滑转采样。已确认的滑转改为专门报错，保留既有的手改歧义及休止冲突优先级。八种实际滑转分别测试裸片段、构造普通 token 和更换目录的反例。尚未实现 RL、滑转或多个录音的渲染。

### 普通休止与 XSY

在隔离的 Zhizi 上构造“你+好R你+好R”，沿用 v7 的 Alternate 映射，主副层分别使用 MIDI 63、68 的四个实际参考，XSY 为 55%，DYN 为 −6 dB。通过真实播放、缓存重播和独立分轨导出。v9 的播放与导出在句中和句尾的静音区分别出现 1610 和 1986 个非零样本，区内峰值约为 7.42×10⁻⁶ 和 4.15×10⁻⁴。旧宿主的带休止测试按预期失败。

引擎按原来的逐层 Warp、提前一帧保护和淡变生成 PCM，在 host-render.json 中用 silentWindows 报告书面休止的完全静音段。位置是绝对样本，不含淡变或由 br 接管的间隔。含实际书面休止的请求必须使用配套引擎。没有所属音素的上下文休止不触发检查。宿主验证区间顺序、边界及每个样本为零，换算成槽内相对位置，取两层交集。在交集内清除频谱混合漏音，两侧 221 样本内过渡到已淡变的时域混合。随后沿用 v9 的录音尾部保护和一次 DYN。普通 CLASSIC 路径不变。

独立渲染两层均为 195459 样本，四组起音、两个延续、382 帧 F0，控制数组相同。两层的静音区都是 [154571, 171769) 与 [242771, 264600)，共 39027 个样本。两份单层成品的元音最大绝对偏差分别为 2.174 和 12.174 ms。另用不同边界的合成数组测试某一层较早恢复发声的情况。复现需启用与 v9 同样的工程、模型和音源环境变量，使用新的导出目录。

~~~powershell
& $py -B tools\check_host_performances.py $gas $models $bank $dump
& $py -B tools\check_host_rest_mix.py $gas $models $env:GAS_TEST_ZHIZI $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $dump $newOutput
~~~

第二条从 zhizi-rest-mix 下真实的两份播放请求重新渲染，按原始工程曲线独立复算全句频谱混合、边界过渡及 DYN。复用同一次导出的独立层可追加 --verify-only。

### v10 复测结果

播放和分轨导出各 195459 个样本，两处休止的非零样本数均为 0。与独立复算的平均绝对差为 1.95×10⁻⁸，最大绝对差为 2.96×10⁻⁷。与 v9 的实测结果比较，各有 4094 个样本发生变化，全部位于休止及相邻 221 样本过渡区内。普通无休止 XSY 和 v9 的四组录音混音缓冲区逐字节未变。未对听感作判断。

十类宿主回归 78 项通过，错误、失败、跳过和未运行均为 0。连续编辑捕获四份请求。CVVC 10、呼吸 15、尾息 32、编辑 4 及特殊音素回归通过。原件和提示副本 57 份请求除 phraseHash 外均与 v9 一致，准备通过的集合不变。原件 13/35，余下首错为歧义 16、滑转 5、无调 huo 1。提示副本 5/22，余下首错为歧义 6、滑转 8、手改休止冲突 3。没有重跑全部 xUnit、所有单层成品或 GUI。M2 仍开放。

### v10 单层成品与静音区间补验

2026-12-27 使用同一批 v10 宿主请求、默认 Release 引擎、MeanFlow 4 步和 α=1。以下区间为 44.1 kHz 工程绝对样本，左闭右开，不含淡变。五项均通过，单层 render.f32 和 align/f0.f32 分别与 v8 同名实测文件逐字节一致。check_host_rests.py 现在要求引擎实际报告 silentWindows，并核对从请求和锚点独立算出的区间。

| 用例 | 输出样本 | silentWindows | 成品元音最大绝对偏差 |
|---|---:|---|---:|
| 你+好R你+好R | 195459 | [154571, 171769)、[242771, 264600) | 2.174 ms |
| 连续 R 分句 0 | 104179 | [176621, 198450) | 7.682 ms |
| 连续 R 分句 1 | 104179 | [286871, 308700) | 7.682 ms |
| 首、中、尾各两个显式 SP | 198450 | [66150, 84451)、[154571, 172210)、[242771, 264600) | 20.000 ms |
| 仅两个显式 SP | 22050 | [66150, 88200) | 无演唱组 |

分句间隔为 6071 样本。显式 SP 来自复制后派生的请求，纯休止的 44 帧 F0 和整段 PCM 全零，没有生成草稿。另用 --verify-only 复核了已有 XSY 双层结果，两份混音的休止非零样本数均为 0。

Lianyu 第一轨首个声部沿用 check_host_project.py 的 35 条审计记录，只渲染其中准备成功的 13 句。五句为独立呼吸，其余八句为 003、005、006、010、012、013、016、024。共 568588 样本，含 27 个演唱组和两次延续。所有录音尾部均核对原始 OTO 切片，八句歌声额外检查 Mel 插值及成品 TIFA 对齐。没有 Warp 警告或零宽 token。成品元音平均绝对偏差 3.405 ms，最大 15.635 ms。005、012 均有实际书面休止，受 br 接管，元数据为显式空数组。13 句的单层 PCM 和 F0 都与 v8 一致。其余 22 句仍未通过准备。

~~~powershell
& $py -B tools\check_host_rests.py $gas $models $env:GAS_TEST_ZHIZI $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $dump "$newOutput\rests"
& $py -B tools\check_host_project_render.py $gas $models $bank $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL "$dump\project" "$newOutput\project" --baseline $priorRenders
~~~

两条命令首次使用新目录，复核时追加 --verify-only。第二条要求 project 下有 audit.json 及全套编号目录。可选的 --baseline 指向旧版各编号成品的父目录，用于同一输入、配置与后端的严格对照。report.json 汇总逐句计数和绝对区间，score-map.tsv 逐行列出演唱组的目标音节起点与元音拍点、草稿 C/V、输出锚点、实际 OTO、延续归属和成品元音偏差。独立呼吸只进入逐句报告。以上文件包含私人音源与工程信息，只保留在本机。GUI 分轨与绝对位置的对照见 [GUI 记录第 7 节](M2_UI_SMOKE.md#7-gas-host-v10-书面休止与渲染中回切)。

## 宿主首错定位

2026-12-27 在 gas-host-v10 上增加失败响应。请求和成功响应不变，宿主缓存仍计入引擎文件指纹。仅当 host-render 以退出码 1 返回可定位的 HostScoreError 时，stdout 输出一个 schemaVersion 为 1、kind 为 gas.host.error 的 JSON 对象。stderr 保留原始首错及附加录音冲突。其他命令保留原来的文本诊断。

| code | 触发条件和提示 |
|---|---|
| pronunciation | 处理该段时命中 scoreTokenError。核对实际发音，在歌词后写匹配的带调拼音 |
| missing-tone | 普通中文音节缺少 token，未覆盖的音节核与小写歌词匹配，原符号查词失败且词表含相应带调拼音。由用户指定声调 |
| vocabulary | 其他音节查词失败。核对歌词、发音和所选录音 |
| glide | 已确认 CVVCEX+ 滑转音。保留滑转需回切传统采样器 |
| rest、rest-breath | 手改休止无法解释，或与后续呼吸冲突。保留手改和原始冲突详情 |

宿主核对 phraseHash、trackNo、noteIndex 和 absoluteTick。后者是乐句位置加上实际音素位置，包含手动偏移。对照同一快照取唯一匹配的音节核或手改休止，优先显示 otoAlias，空值才用 phoneme。缺失、不匹配或无法解析的响应保留通用失败路径。对话框按一次格式替换插入别名，详情保留原生错误。后台预渲染使用相同提示和可打开详情的通知。取消或输入失效时丢弃旧返回。

引擎沿用原有错误顺序。022 原件首先定位到 120 的 teD5（78240），带调测试副本首先定位到 122 的 jiangA4（78600），两条句中呼吸冲突均保留。021 从 100 的 zheF4（74640）推进到 110 的 ang h-EF4（76800）。029 两份请求都先报 230 的 UoG4（97060），详情仍含 bruoA4 和 e RLF4。014 原件定位到 65 的 - huoC4（67680）。测试副本显式指定 huo2 后，4 步成品为 64666 样本，3 个演唱组、127 帧最终 F0，尾息核对通过。该取值仅供测试。

复测时先用全套环境变量将宿主请求导出到新目录。对 project 和 hints 分别执行 check_host_project.py 生成 audit.json，再执行下列命令。脚本在临时目录复跑失败请求，与审计中的完整报错逐字核对，并用实际音素复算绝对位置。

~~~powershell
& $py -B tools\check_host_diagnostics.py $gas $models $bank $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $dump
~~~

十类宿主 xUnit 共 80 项通过。两批 57 份请求和审计条目除哈希外均与 v10 一致，原件通过 13/35，带调副本通过 5/22。其余 39 份全部核对首错、位置和原始报错。反例覆盖非中文、特殊歌词、拼写不一致、DIR 冲突及改动后的核位置。CVVC、呼吸、尾息、编辑和特殊音素复测通过。原件 13 句重渲的 568588 个样本和最终 F0 与上次 v10 逐字节一致，27 个演唱组的成品元音最大绝对偏差为 15.635 ms。滑转、RL、多录音和句中呼吸仍未放行。

## RL 长音尾复核

2026-12-27。声库手册“特殊音素表”E19:E20、E27、E45 和 B70:D70 区分普通长音尾和尾息。“音色咬字优化方案”A7:A13 说明可以改变 CV 的韵腹而保留原来的韵尾。因此不能根据前后韵母不同自动纠正用户的选样或补调。以下数量均为 44.1 kHz 单声道样本。以实际 OTO 的 offset、负 cutoff 和原始预发声计算切片和标记。宿主时序使用已经调节的 leading 和实际音素位置。

| 请求 | 切片 / 原始标记 | 前一核起点至 RL 预发声起点 | 预发声与前核重叠 | 标记对应的编辑位置至句末 | 标记前 / 后强周期窗 |
|---|---:|---:|---:|---:|---|
| 007 fengF4 → ou RLC4 | 36174 / 24262 | 5012 | 16402 | 12510 | 54/54、0/26 |
| 029 h7_LF4 → e RLF4 | 36358 / 20246 | 9 | 17871 | 7563 | 44/44、0/35 |

从原始标记向两侧分别取完整 20 ms 窗，步长 10 ms。去均值后在 66–441 样本延迟范围取最大归一化自相关，功率大于 6.31×10⁻⁶ 且相关大于 0.88 记为强周期窗。标记后不达此标准不能证明完全无声。对照 003 的 HL 和 024 的 H，标记后各有 18、17 个高于底噪的低相关窗，两个 RL 只有 0、5 个。只取标记后会丢掉主要有声部分，直接从预发声起点回填又会覆盖手改元音。当前没有通过时序、发音、最终 F0、XSY 和单次 DYN 验证的混合实现。

此前在 007 临时副本上去掉覆盖标记会被当作静音，赋予普通带调 token 会额外起音。新版从 ZH、实际别名、音区、Regular 子目录和三次同音录音识别 RL，按实际 tick 报 long-ending。宿主提供英文和简繁中文回切提示。原件 007 仍先报 29 fengF4 的读音歧义，带调测试副本定位 30 ou RLC4，绝对 tick 60663。029 仍先报 230 UoG4，保留 bruoA4 和 e RLF4。反例见 tools/check_host_long_endings.py，参数依次为 gas、bank、dump。旧 audit.json 的完整报错与新版不同，复测要用新目录。

原件和提示副本准备仍为 13/35、5/22，39 个首错复核通过。五项宿主定向测试通过。13 句单层成品 568588 样本和最终 F0 与上批逐字节一致。新 UI 文案尚未做桌面实测。

## 更换分析工具后的宿主回归

2026-12-27。默认 Release 引擎的核心检查 7/7，完整检查 9/9。十类宿主 xUnit 82/82，无跳过。新导出 35 份原请求和 22 份带调副本，除哈希外请求和审计均与上批一致。分别准备 13 和 5 句，其余 39 份首错复核通过。原件 13 句和两批基准逐样本比较，568588 个 PCM 样本和最终 F0 字节一致。27 个演唱组的成品元音最大偏差为 15.635 ms。014 带调副本另验 64666 样本及 11873 样本 HL 尾息。

独立 AstraF0 检出 405/405 个实测韵母内部目标有声帧，403 帧在 ±50 音分内。录音内部 264 帧没有检出有声。这些结果仅供诊断。三份 Zhizi 参考不同，最终 F0 相同。55% XSY 和 −6 dB DYN 复算与宿主播放及导出各 85209 样本的最大绝对差均小于 3e−7，缓存重播未发起渲染。另见[桌面错误导出](M2_UI_SMOKE.md#10-通知修复后的分轨错误导出)。

## v11 读音和显式声调

2026-12-27。M2 保留第一轨首个声部全部 35 句目标。当前优先处理读音与明确提供的声调。原词、手改发音、实际 OTO、时序和宿主最终音高均须保留。

### 如何填写

在原词后用半角方括号写明拼音和声调，例如 `好[hao4]`。末尾用 1–5，具体可选值以模型词表为准。原词和所选音节一致时可以改调。要改成另一个音节，先确认实际元音核选样也匹配。音区后缀不是声调，`zhanG4` 的音节是 `zhan`。无调拼音没有作者提示时仍报错。不能从唯一可用的词表项推断作者意图。

ChineseCVVC 会保留原词对应的 OTO。此前未手改音素时，`好[mei3]` 可能仍选 `haoC#4` 却把 `zh_mei3` 交给 Score。现在当普通音节核与原词能相互印证时，拼音不匹配就返回 `pronunciation`，保留原词、别名和编辑后的绝对 tick。手改选中 `meiC#4` 时，`好[mei3]` 仍有效。此检查不推断特殊录音或多音字的含义。宿主缓存标识更新为 `gas-host-v11`，请求结构仍是 v1。

### 三组独立证据

- 原件 13/35。其余首错为 16 处手改歧义、5 处滑转、1 处无调拼音。
- 首轮 22 份只改首错的副本通过 5 份。第 009 句从 N41 推进到 N43。原件与首轮副本合计 39 份失败请求，二者不能按独立乐句累加。
- 另取 002、004、009、011、014、018，使用隔离副本中的七处测试声调。009 同时给 N41 和 N43 提示，宿主实际保留 `guaG4`、`naC4`，绝对 tick 为 62760、63000。六句保存并重开后，请求逐字段一致。对比原请求，仅允许乐句哈希和指定音符的歌词、Score token、来源、读音错误字段变化。未编辑的 29 句在添加提示后哈希不变。没有将任何提示写回原件。

| 句 | 输出样本 | 最终 F0 帧 | 最大元音绝对偏差 ms |
|---|---:|---:|---:|
| 002 | 77387 | 152 | 10.769 |
| 004 | 65726 | 129 | 4.615 |
| 009 | 78872 | 155 | 6.154 |
| 011 | 63765 | 125 | 9.767 |
| 014 | 64666 | 127 | 10.192 |
| 018 | 113077 | 221 | 5.903 |

六句均按默认 4 步、α=1 严格渲染，合计 463493 样本、909 帧最终 F0，最大误差 8.993×10⁻⁵ Hz。24 个成品元音平均绝对偏差 4.332 ms，无零宽音素。逐句复查参考切片、最终音高、声码器输入和尾息。TIFA 参与校正和复测，指标不能替代人工听审。这组测试声调未获作者确认，不能把六句记为原工程新增通过。滑转、RL、呼吸重叠、多录音和不可靠的短辅音仍拒绝。

### 复测与逐音确认

按上文设置本机工程、音源、模型和独立输出目录。使用新构建的 Debug 测试程序集。将 `$dll` 指向 OpenUtau.Test.dll，`$dump` 指向全新的 GAS_HOST_REQUEST_DUMP_DIR。确认测试 XML 确实包含目标方法，并检查项目导出数量。未配置真实素材时，部分集成测试会提前返回。

~~~powershell
$env:GAS_HOST_REQUEST_DUMP_DIR = $dump
dotnet $dll -class OpenUtau.Core.Render.GasPhraseRequestTest -noColor -result-xml "$dump.xml"
# 原件和首轮副本保留严格拒绝，预期分别为 exit 1、13/35 和 exit 1、5/22。
foreach ($name in 'project','hints','explicit') {
    python -B tools/check_host_project.py $gas $models $bank "$dump\$name"
}
python -B tools/check_host_diagnostics.py $gas $models $bank $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $dump
python -B tools/check_host_tones.py $gas $models $bank $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $dump
python -B tools/review_host_tones.py $models "$dump\project" "$dump\tones.json" --explicit "$dump\explicit"
python -B tools/check_host_project_render.py $gas $models $bank $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL "$dump\explicit" "$dump\rendered-explicit"
~~~

`review_host_tones.py` 只读已审计的 ZH 请求，枚举实际 Regular 单音节核在模型词表内的声调。共列出 43 处，包含首错之后的音符。报告分别列原词、实际别名、绝对 tick、候选和独立测试值。单个声调可用也不代填。它不分析所有特殊发音，不替代原生首错判断。输出文件必须为新路径，本机报告和音频不要提交。
