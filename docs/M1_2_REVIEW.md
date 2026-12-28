# M1.2 独立复核与绝对位置补验

## 2026-12-28 · 宿主双红线与成品复核

**M1.2 第 6 项通过。** 本轮只验收中文 CVVC 的时序和严格失败。原工程可准备的 13 句全部完成复测，原有 22 句拒绝仍归 M2。用户在栀子四组对照交付后反馈“听了下应该没问题”，按本组试听暂准记录。下方离线八句及 Windows 可见桌面另计。

### 两条线如何传到成品

OpenUtau 的 PhonemeCanvas 在音素 Position 处画线。拖动经 PhonemeMoveState 和 PhonemeOffsetCommand 写入偏移。宿主先按 noteIndex 与 rawPositionTick 识别音节核，再由 Tempo Map 提供编辑后的绝对 positionMs。中文独立 VC 须在同一音符内紧邻 CV，允许核后另有收尾音素。以输出原点 positionMs − leadingMs 为基准，将 VC 与 CV 的绝对毫秒分别换算为局部秒。预发声增量与成对预发声状态仍可审计，均不再次移动这对边界。

Score 的 consonantMs 只在有独立辅音线时给出，beatMs 为核位置。groups.tsv 以 targetC= 秒值把两个目标传给实际 render44，warp.json 同时记录 targetC、targetBeat 及源、目标锚点。C 与 V 必须可分别映射到草稿，拒绝次序冲突、零宽或缺失的源跨度。只有单个 CV 时保留原来的草稿时长规则，零声母只固定 V，核后的 R 不生成起音，延续不重新发音。最终轴 F0 仍直驱 pc-nsf。请求 schemaVersion 仍为 1，输出 timingVersion 为 2，Fork 缓存键为 gas-host-v12，旧结果会被拒绝。更新时配套使用新引擎与 Fork。

### 栀子无头卷帘

使用同一工程副本，在 Avalonia 音素面板对第一处“好”实际发送指针事件。表中时间为工程绝对毫秒，末两列为成品 TIFA 复测减目标，正值表示偏晚。

| 状态 | C 目标与锚点 | V 目标与锚点 | C 复测差 | V 复测差 |
|---|---:|---:|---:|---:|
| 原位置 | 2925.000 | 3000.000 | −7.174 | +17.826 |
| C −25 tick | 2898.958 | 3000.000 | −11.132 | +7.826 |
| V +19 tick | 2925.000 | 3019.792 | −7.174 | +8.034 |
| 两条都拖 | 2898.958 | 3019.792 | −11.132 | +8.034 |

- 四组的 382 帧最终 F0 逐字节一致，195459 个输出样本，各组 PCM 不同。独立复算全部 warped Mel。另一次中间编辑在原生 F0 落盘后被取代，旧进程目录释放，缓存和渲染视图未发布旧结果。Ctrl+Z、Ctrl+Y 恢复对应哈希。保存后另一进程重开，预渲染请求逐字节相同。立体声播放最大误差 0，导出 PCM16 逐样本一致，波形 3424 像素与独立预测吻合。原始、只拖 C、只拖 V 三份旧混音、导出及波形均被拒绝。无头 UI 初始化保留 13 条既有绑定提示。
- 频谱和试听在私有 lines/listen.html。四段均取工程 2600–3400 ms，未改增益，PCM16 窗口逐样本核对。红实线给出目标，可切换白虚线看复测。四张图的 1024 样本 Hann 窗和色阶相同。TIFA 受全句影响，复测不回写目标。
- 变速例在 tick 1900 由 120 切到 100 BPM，C 和 V 分处两侧，分别为 1911.458 和 2027.917 ms，且有 −7、+8 ms 的预发声手改。单改 CV 预发声 +8 ms、红线固定时，Mel、PCM 和 F0 均未改变。零声母“爱”位于 tick 0，核后有 ai R，绝对样本区间 [−19249, 22050)，仅一个 V。另将隔离工程第一处“好”改为“你”，连续的“你 + 你”保留两个实际起音，整句四个起音、两个延续，成品及导出一致。
- 五组宿主休止均通过。三种歧义或冲突的请求、负 leading、缺核、零宽音素均拒绝。离线八句 4381 帧直驱回放保持一致，改 34 帧音高有效，九个反例均被拒绝。Warp 边界检查覆盖 α 为 0.5、1、1.5 时独立目标不动，以及首点、顺序和时长冲突。未启用降级。

### Lianyu 原工程

v12 同一工程的 35 份请求只有 phraseHash 相对 v11 发生变化，准备通过 13/35，首错未变。两套请求均经新引擎重渲，可准备的 13 句 PCM、最终 F0 在两套请求间逐字节一致。对照旧引擎 v11 的成品，八个含演唱的乐句波形发生变化，五个独立呼吸保持原样，全部最终 F0 相同。共 568588 样本、1116 帧最终 F0、27 个 V、19 对独立 C/V，零 Warp 告警。成品 TIFA 复测绝对偏差 C 平均 7.163 ms、最大 17.998 ms，V 平均 4.157 ms、最大 15.635 ms。两者超过 40 ms 的均为 0。音频复测、锚点核验和人工听感分别报告。

### 复现与证据

Release 引擎与 Debug 宿主测试工程构建成功，保留既有依赖和分析器警告。最终定向 xUnit 10 类 93/93，见 final-ten.xml。私有根目录为 `.local/audit/m12-redlines-20261228/`。对照 lines.log、lines-reopen.log、lines/renders/report.json、check-lines.log、edits.log、rests.log、repeat-check.log、direct-edges/result.json、lianyu-v12/report.json 及 score-map.tsv。用新目录运行，保护历史输入。下例沿用宿主测试的模型变量，$zh 指栀子，$old 指含“你+好R你+好R”和原 PITD 的独立工程，$suite 指启用真实音源和请求导出的新测试批次。按 M2_UI_SMOKE.md 的无头卷帘步骤构建 HostRoll，使用配套的 Debug 宿主 DLL。

~~~powershell
dotnet $h $old lines "$newRun/lines/edit"
dotnet $h "$newRun/lines/edit/roll.ustx" lines-reopen "$newRun/lines/reopened"
python -B tools/check_host_lines.py $gas $models $zh $tifa $pc $old "$newRun/lines"
python -B tools/review_host_lines.py "$newRun/lines" "$newRun/lines/listen.html"
python -B tools/check_host_edits.py $gas $models $zh $suite --renders "$newRun/edits" --synthesize $tifa $pc
python -B tools/check_host_rests.py $gas $models $zh $tifa $pc $suite "$newRun/rests"
python -B tools/check_host_project.py $gas $models $bank "$suite/project"
python -B tools/check_host_project_render.py $gas $models $bank $tifa $pc "$suite/project" "$newRun/lianyu"
~~~

原件准备命令因 22 句既有问题返回 1，成品命令只核验成功集合。已有批次的卷帘、休止和整句成品可用 --verify-only 复核。旧版以预发声改变 C 的记录仅供历史对照。

## 2026-12-28 · 按实际起音重对齐的严格复测

**当时离线八句严格重渲通过。宿主双红线见上方后续验收。** 下方旧批 6/8 保留作对照。两个历史错误都发生在 type 3 延续音上。旧测试对 77 个非休止音符分别安排起音，产生了 13 个多余的发音组。第 5 句第 6 组、第 6 句第 2 和第 6 组的辅音冲突都在延续音上，另有六条重复风险也在延续音上。保留旧表重放，两句仍会被严格拒绝。

**目标与测量分开。** OpenUtau 音素面板中，辅音和元音的目标边界都以对应音素编辑后的红线为准。TIFA 的强制对齐受全句上下文影响，同一片段放在不同音频中可能得到不同边界。SoulX 训练数据也可能存在时序漂移。允许用户对照频谱拖动音素拉杆修正。不能用成品 TIFA 读数自动重写用户时序。离线八句只有工程元音拍点，不能证明两条宿主红线都生效。

### 方法及证据

- `tools/m12_alignment.py` 读取冻结 Score、原音素拼写和工程的字序、拍点、时长。type 2 独立起音，type 3 核对父音后只保留音高与时长，休止切断延续，两个相同的 type 2 保持分开。第 1 句“为”有 `zh_wei4` → `zh_wei2` 的旧标注差异，字、无调音节与实际音素相同，记录在 `tone_variants`。没有改 Score，也未放宽宿主对延续 token 的校验。
- `tools/audit_m12.py` 对原有 24 kHz 浮点草稿重新做 TIFA，重建 64 个起音组，保留 13 个延续音的原始位置与音高，严格执行 `render44-astraf0-batch`，再对成品重新对齐。无手工删点，默认 α=1，未允许降级。旧目录仍可按原 77 点口径只读复核。
- 私有根目录为 `.local/audit/m12-20261228-0913/`。`absolute/` 和 `gpu/absolute/` 分别为 TIFA CPU 和 GPU。两批均 8/8，均零 Warp 告警，组数为 14、9、6、5、9、7、7、7。每批自己的整轨按绝对位置逐样本核对，覆盖 2241162 个样本，另含 6174 样本尾静音，共 2247336 样本，44.1 kHz，50.96 秒，未覆盖样本 0。跨后端 WAV 字节不同，起音汇总一致。
- 两批元音平均绝对偏差 3.90625 ms，中位 0 ms，±20 和 ±40 ms 均为 63/64（98.44%）。第 5 句最大 10 ms，第 6 句最大 0 ms。仅第 3 句第 4 组零声母“偶”超出 40 ms，目标为句内 4.050 s，草稿 TIFA 为 4.000 s，成品 TIFA 为 3.940 s。前后元音连续，保留 −110 ms 读数待听审。第 2 句两个旧风险窗口的输入、输出均未检出无声帧。
- 以声码器有效有声输入帧为分母，AstraF0 对成品检出 3265/3279（99.57%），音分绝对偏差中位 CPU 1.87、GPU 1.87。这里只是离线诊断，真实宿主最终 F0 直驱约束不变。
- `tools/check_m12_direct.py` 将 CPU 批已有的 4381 帧最终 F0 作为外部输入重放，八句 Mel、声码器输出、裁切及 WAV 与本批基线逐字节一致。在第 6 句延续音上单独改 34 帧音高，Mel 和时长不变，波形有响应。另用 AstraF0 在这 34 帧估计相对改变量，中位绝对误差约 3.00 音分。旧 5、6 句锚点和负时间、短辅音空间、缺列、重复拍点共 6 个负例均拒绝且未输出成品。
- `tools/test_m12_alignment.py` 七项通过，含同字重起、连续休止、错配、缺失、零宽、零声母。`gas_warp_edge_check`、`tools/check_analysis_render.py` 通过。`tools/check_host_rests.py` 用 v11 请求新跑 joined、split-0、split-1、explicit、only 五组均通过。尚未验证这五组在新双红线规则下的结果。
- `listen/index.html` 提供整轨、逐句和两处重点片段。原始拼接在 18.18 s 处相邻样本差 0.08152，另存 `listen/seam-preview.wav` 只对前 221 个样本做余弦淡出，差值降至约 0.000021。该试听对照不参与验收，未更改原始整轨或生产实现。未取得新版人工听审。

### 复现本轮

在仓库根目录配置下方历史复测段的 `$inputs`、`$pcnsf`，每次新建私有批次。将 cpu 改为 gpu 并换输出根可复测其他后端。

~~~powershell
$out = ".local/audit/m12-$([guid]::NewGuid().ToString('N'))"
python -B tools/test_m12_alignment.py
python -B tools/audit_m12.py @inputs --output $out --absolute --render --pcnsf $pcnsf --backend cpu
python -B tools/audit_m12.py @inputs --output $out --absolute
python -B tools/check_m12_direct.py $out $pcnsf "$out/direct"
~~~

## 历史记录 · 2026-12-26 至 27 日

2026-12-26 · **听审暂准，技术验收按主链口径继续收紧。** 只读复核与主会话分别从原批文件重算，时长、命中数及离群点一致。用户在[原报告第 9 节](M1_2_ALL8.md#9-用户听审与裁定2026-12-26-1122)的裁定适用于原八句和重复音复核。本次没有新增人工听审。当前主链由最终用户 F0 直接驱动 pc-nsf，RMVPE 仅保留为可选诊断，不再作为主链通过条件。

## 六项裁定

| PLAN.md 条目 | 证据及边界 | 裁定 |
|---|---|---|
| 1 · TIFA、48 kHz、分组、跳音 | `src/align.cpp:119–145,170–235`，`M1_2_TIFA.md:29–44,65–73`。复查 compare_ref.json，8/8 标签与边界相符，最大边界差 0，诊断差 ≤4.94e−7，第二句 24k 与 48k TSV 相同。完整重复分组的草稿 p5、p6 各检出一个零宽 ir、i，早期“无跳音”限当时的分组。 | 保留勾选 |
| 2 · 草稿至最终声码器 | `src/render44.cpp:71–115`，`src/warp.cpp:220–244`，`M1_2_RENDER44_PROTO.md` 第 2、9、10 节。八句 WAV 与 raw 裁切前缀逐样本一致。旧同名 fine-Mel 文件曾被整链重用，本次用原 Python x44 单独重跑 finemel，243,328 值对 Python 最大差 1.907e−6。 | 保留勾选 |
| 3 · 源域与最终轴 F0 | `src/warp.cpp:148–217`，`M1_2_F0.md:54–70,80–91`。按与实渲时长相符的 labeled-check 锚点独立计算，原八句 Mel 最大差 9.54e−7，F0 最大差 1.54e−5 Hz，UV 逐帧一致。合成最终轴滑音及颤音闭环的 455 个共同有声帧中位 6.68 cents。真实宿主编辑另验。 | 保留勾选 |
| 4 · 最终 F0 直驱与输入契约 | `src/pcnsf.cpp:24–61`、`src/render44.cpp:71–125`、`M1_2_F0.md:6–9,81–90`。`render44` 直接读取目标帧 F0，pc-nsf 没有独立 UV 输入。F0 非有限、负值和帧数不匹配会报错，最终曲线不经过 Warp。RMVPE 仅作 `render44-rmvpe` 可选诊断。 | 主链证据已具备，真实宿主曲线留在 M2 |
| 5 · 离线 CLI 与设置 | `src/cli.cpp` 的 check-model、draft、replay、render44 及两种 batch，`src/render_params.cpp:31–108`，`ui/Gas.Settings/SettingsWindow.xaml.cs:19–85`。模型检查 8/8，GGUF 仅 magic 与大小。发现并修复 draft 单独读取 APPDATA 的问题，版本和步数试验见下。CLI 回放、阶段导出和独立工具支持对拍，尚无统一差异命令或全流程性能表。WPF 加载不严格检查版本。 | 按离线能力保留勾选，明确限制 |
| 6 · 异常与降级 | `tools/warp_edge_check.cpp:27–86` 实跑 PASS。负 C、间隔、直接构造 has_vowel=false 等七例只测规划器。正式 TSV 读取器 `src/render44.cpp:40–57` 不能表达该布尔值。完整分组已测到重复风险，但仅告警。 | 保持未勾 |

最小补验不再要求 RMVPE 清浊融合。第 4 项改为固定 F0 帧数、非有限值、负值、零值语义和最终轴直采的错误契约。异常输入采用严格失败，历史诊断可显式传 `allow_degraded=1`。第 6 项需让真实连续 SP、负 leading、跨音符延续、同字重起音、缺失及零宽音素通过正式入口，合法语义继续渲染，无法可靠解释的输入直接报错。

## 交付及通过条件

## 主链口径收紧与实测

本次按最终用户 F0 主链重新划分职责。`gas render44` 直接读取目标轴 F0，`PcNsf::synthesize` 只接收 Mel 和逐帧 F0。RMVPE 保留在 `render44-rmvpe`，作为可选诊断入口。新增 `gas check-model-core`，主链模型检查通过 7 项，包含 RMVPE 的旧完整检查仍为 8 项。

Warp 规划器产生 `repeat_risk` 时继续写诊断 warning。出现 `unreliable_consonant_anchor`、`short_consonant_conflict`、`no_vowel_span` 或 `beat_anchor_nonmonotone` 时，生产 `render44` 默认直接报错。历史复核可以显式传 `allow_degraded=1`。

本次实测结果如下。

- phrase2 使用外部用户 F0 的 `render44` exit 0，输出 243432 样本且 warnings 0。
- phrase5 默认模式 exit 1，原文为 `Render44 rejected degraded input: group 6: unreliable_consonant_anchor: skip_consonant_anchor`。
- phrase5 显式传 `allow_degraded=1` 后 exit 0，仅用于历史诊断。
- `gas_warp_edge_check` 仍为 `PASS`，`check-model-core` 和原完整 `check-model` 均通过。

- **原生入口、逐阶段对拍与性能**已有分段资料。模型前段见 `F16_REPORT.md`、`M1_1_BOUNDARY.md`，后段见 `M1_2_RENDER44_PROTO.md` 和下表。异常和听感记录见 `M1_2_EDGES.md` 及 `M1_2_ALL8.md` 第 9 节。复核页 17 段音频与 23 张图均在。没有逐项听审记录，也没有把准备、草稿、对齐和声码器合计的统一基准。
- **第 2 句旧 UV 空洞局部补验通过。** 该结果保留为历史诊断记录，不作为用户 F0 主链验收。原批和新批第二句 WAV 哈希一致。取 M0 复核指定的风险点，2.84–2.88 s 旧未搬运输入最低 28.77 Hz（未归零），此次最低 310.68 Hz。3.58–3.62 s 旧输入 4/4 帧为零，此次 0/4，最低 248.43 Hz。两窗输出 RMVPE 各 4/4 有声，RMS 分别 0.15987、0.12569。
- **绝对回填在新批通过。** 原批 2,237,634 样本即 50.74 s。各句比工程区间短 441、0、441、441、441、882、441、441 样本，顺接会让第 8 句早 70 ms。新批沿用相同 24k 草稿和 C/V/B，源时长取实际样本，目标取工程绝对终点减起点，用带标签 TSV、α=1、阈值 0.03 重新运行原生批处理。8 个区间全部占满，写入 2,241,162 样本后保留工程规定的 6,174 样本静音。44.1 kHz 单声道 float32 共 **2,247,336 样本，50.96 s**。按区间读回与每句 crop 字节相同，累计偏移 0。未淡化接缝，第 3→4 句 18.18 s 处相邻样本差最大 0.09564，建议重点听审。拼接由离线复核脚本完成，宿主尚未回填。
- **§3 回归预算有偏差。** 旧报告原批总长 44.58 s、命中 60/77 和 69/77 均有误。按 M0 毫秒取整且含边界的定义重算如下。原工程 64 个 B 与 type 2 逐句逐点相符。type 3 的 13 个延续位置另列，同时保留完整 77 点。均为逐句 TIFA 对齐，没有拿 M0 整曲结果替代本次测量。

| 批次与分组 | 平均 / 中位 / 最大绝对误差 ms | ±20 ms | ±40 ms |
|---|---:|---:|---:|
| 原批 77 点 | 37.79 / 0 / 710 | 64/77 | 66/77 |
| 原批 64 起音 | 10.78 / 0 / 180 | 59/64 | 60/64 |
| 新批 77 点 | 37.66 / 0 / 710 | 64/77（83.12%） | 66/77（85.71%） |
| 新批 64 起音 | 10.63 / 0 / 170 | 59/64（92.19%） | 60/64（93.75%） |
| 新批 13 延续 | 170.77 / 50 / 710 | 5/13 | 6/13 |

新批起音均值、中位及 ±20 ms 达标，±40 ms 低于 95%。77 点中缺测 0。超过 40 ms 的 11 处见下表，按展开后的组号计，正数偏晚。7 处为延续，4 处为起音。相同音素相邻时切分存在歧义，TIFA 同时参与校正与评估，不能单独判定有无实际重起音。原批离群点见 `M1_2_ALL8.md` 第 5 节。

## 新批逐句指标

| 句 | 绝对区间 [起,终) | 渲染秒 / 告警 | ±20 / ±40 ms 命中 / 总点 | 超差组与毫秒 | 共同有声 / 输入有声 | 音分中位 | ±20 / ±50 cents 命中 |
|---|---|---|---|---|---|---:|---|
| 1 | 0–295911 | 11.23 / 1 | 14 / 14 / 16 | 4 +60、9 −90 | 537/539 | 1.99 | 497 / 530 |
| 2 | 295911–539343 | 10.46 / 0 | 9 / 9 / 9 | 无 | 390/391 | 2.43 | 371 / 385 |
| 3 | 539343–801738 | 10.77 / 2 | 5 / 6 / 9 | 5 −170、6 −270、8 −330 | 254/254 | 1.80 | 239 / 248 |
| 4 | 801738–963585 | 10.25 / 0 | 6 / 6 / 6 | 无 | 275/275 | 1.33 | 257 / 273 |
| 5 | 963585–1219806 | 10.58 / 3 | 9 / 9 / 12 | 6 −50、8 −80、12 +710 | 379/380 | 2.94 | 347 / 373 |
| 6 | 1219806–1554084 | 12.07 / 2 | 7 / 8 / 9 | 5 +70 | 440/440 | 1.73 | 408 / 427 |
| 7 | 1554084–1895859 | 10.80 / 1 | 7 / 7 / 8 | 8 +610 | 484/484 | 1.51 | 470 / 484 |
| 8 | 1895859–2241162 | 12.18 / 0 | 7 / 7 / 8 | 4 +140 | 498/498 | 1.67 | 485 / 495 |

两批均将 crop 转 16 kHz，再用原生 RMVPE 0.03 提取输出。分母取裁切区内 pc-nsf 实际输入有声帧，按 hop512 中心找最近 10 ms 输出估计，只在共同有声帧统计音分。原批 3,251/3,255，缺 4，中位 1.85 cents，±20/50 为 3,067/3,209 帧。新批 3,257/3,261，缺 4，覆盖 99.88%，中位 1.85 cents，±20/50 为 3,074/3,215 帧（94.38%/98.71%）。两批均无超过 600 cents 或距一个八度 ≤50 cents 的误差。该代理达到建议线，输入和输出估计共用 RMVPE，无法证明真实用户编辑跟随性。原批和新批批处理耗时分别 48.82 s 和 88.34 s，仅计草稿后的 render44-rmvpe 阶段，未控制系统负载。

## AstraF0 复核（2026-12-27）

原八句保持只读，当前工具直接测量当时的 WAV。共 2237634 样本，AstraF0 在 3255 个有声输入控制帧中检出 3222 帧，绝对偏差中位数 1.87 音分。原批时序读数仍为 60/64 个起音落在 ±40 ms 内。

使用当前引擎按项目绝对长度严格重渲，第一至四、七、八句成功，共 1650663 样本。第 5 句第 6 组辅音锚点不可靠，第 6 句第 2 组辅音时长冲突。脚本保留原生错误，继续检查其余句子并返回 1。六句中 45/48 个起音落在 ±40 ms 内，最长偏差 180 ms。未拼整轨，未补听审。不得用六句数据替代历史八句结果。

## 重跑

在仓库根目录，用含 NumPy、SciPy 的 Python，令 `$v` 指向本机 M0 冻结的 vowel_timing 目录，`$pcnsf` 指向本机声码器模型。指定全新的私有输出目录。原批仍在 `.local/m1/warp/all8/`，不需要旧模型。

```powershell
$out = ".local/audit/m12-$([guid]::NewGuid().ToString('N'))"
$inputs = @("$v\song_phrases\phrases.json", "--legacy-f0", "$v\localwarp_full\localwarp\phrase2_a100_f0_in.npy")
python -B tools/audit_m12.py @inputs --output $out --measure
python -B tools/audit_m12.py @inputs --output $out --absolute --render --pcnsf $pcnsf
```

离线复查可省去 `--measure` 或 `--render --pcnsf $pcnsf`，脚本检查测量输入哈希。查看 `report.json`、`absolute/batch.json`、`absolute/report.json`。八句全部成功后才会生成 `absolute/assembled.wav`。旧 `*.check.json` 除第二句外尾锚与原批不符，第六句还缺压缩后辅音锚点，原批复算用 `*.labeled-check.json`。新批重新从 TSV 规划。原细帧复核另存 `p2-same-input.f32`。

原生 Release 构建成功，重跑 `gas_warp_edge_check` 为 PASS。独立测试设置用 `GAS_SETTINGS_FILE` 指向临时 ini，MeanFlow GPU min2 验证步骤 2 → 单次覆盖 1 → 持久值仍为 2，输出均 960 样本。v2 报 `Unsupported GAS settings version`，exit 1。WPF 未重新构建或操作。
