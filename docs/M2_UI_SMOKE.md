# M2 GUI 实机冒烟记录（2026-12-26，Computer Use）

工具：`cua`（Windows，sessionLocked=false；accessibility/screenRecording可用，window级输入可用，systemInput=false）。使用窗口定向的 accessibility `invoke`，未使用系统鼠标键盘注入，未改动源码或用户打开的窗口。测试完成后已关闭自己启动的两个程序。

## 1. 未修改 upstream 基线

- 启动：`..\OpenUtau-upstream\bin\win-x64\OpenUtau.exe`（self-contained DirectML publish）。
- Linux? 否，Windows 实际窗口：标题 `OpenUtau v0.0.0.0`，另有 `检查更新` 弹窗（稳定版频道提示有新更新 v0.1.576）。
- 关闭更新弹窗（AX Button"关闭"），留下主窗口。
- 点击主窗口 `新建`：AX `invoke` dispatched；进入空工程编辑界面，出现节拍4/4、120BPM、Track1、`选择歌手`、`Select Phonemizer`、`SINE`渲染器、`音轨设置`等轨道控件。未崩溃。
- 关闭主窗口，进程窗口列表归零。

## 2. GAS Fork

- 启动：`.local\m2\fork-publish-win-x64\OpenUtau.exe`（自包含发布版，含当前未提交GAS骨架）。
- 实际窗口：`OpenUtau v0.0.0.0` + `检查更新` 弹窗。
- 关闭更新弹窗；点击主窗口 `新建`；进入空工程编辑界面，轨道控件与 upstream 同样出现（Track1、选择歌手、SINE、音轨设置等）。未崩溃。
- 点击 `选择歌手`：出现歌手搜索面板（搜索歌手Edit、安装歌手/打开歌手路径/刷新按钮），内容明确为 **`此处没有歌手`**。因此当前干净用户/便携配置没有任何 voicebank 可选，无法在 GUI 中把轨道设为 Classic 歌手，也无法走到 Resampler下拉里查看/选择 `GAS`，更不能触发真实整句渲染。
- 关闭该面板所在主窗口后，窗口列表归零。

## 3. 结论与边界

- 通过 CUA 已实际验证：**两套发布版都能启动、显示自己的更新弹窗、点击“新建”进入编辑界面，且不崩溃**。Fork 与 upstream 基础启动/新建流程均正常。
- 真实测试环境阻塞被实际界面确认：应用没有安装任何歌手（`此处没有歌手`），所以本轮没有做到：
  - 选择中文 Classic 歌手；
  - 打开轨道设置并在 Resampler 下拉确认 `GAS` 出现；
  - 生成/播放音频、检查波形回填；
  - 存档/重开/切回传统采样器/ENG、DIR覆盖/取消等。
- 需要安装/提供一个可用的 Classic voicebank（或把你的 OpenUtau 歌手路径/工程接入这两套构建）才能继续真实 GUI 两类测试。当前上游基线用于无singer启动/新建正常；Fork用于同流程+GAS工具发现源码测试，不能把 GUI 冒烟当M2完成。
- 没有提交/推送改变；没有修改 upstream 源码；CUA操作只产生了应用正常启动/新建的会话状态，应用已关闭。

## 4. 修正：已安装测试用 Zhizi 音源并完成真实 GAS 下拉选择（2026-12-26 后续）

- 在本地只读音源目录找到 `东方栀子_Era_CVVCHN -酡颜-`（4429文件/约1246MB）与 Lianyu；**把 Zhizi 副本复制到** `.local\m2\voicebanks\Zhizi`（没有写旧仓库）。
- 在 upstream portable `..\OpenUtau-upstream\bin\win-x64\Singers\Zhizi` 与 Fork portable `.local\m2\fork-publish-win-x64\Singers\Zhizi` 各建指向该副本的目录 junction；upstream `git status --short` 仍为空、源码未改。
- 重新用 CUA 启动两套程序：
  - **upstream**：新建工程→点击“选择歌手”，搜索框出现真实条目 `東方梔子_Era_CVVCHN_Soft`；用搜索+键盘 Down/Enter 选中成功，Track1 显示该歌手，渲染器为 `WORLDLINE-R`；未保存临时工程，退出选择“否”，窗口归零。
  - **Fork**：新建工程→搜索/选择同一 Zhizi 成功；打开渲染器菜单，真实菜单项包含 `WORLDLINE-R`、`WORLDLINE-R1.1`、`CLASSIC`，选择 `CLASSIC`；Track1 显示歌手 `東方梔子_Era_CVVCHN_Soft` + 渲染器 `CLASSIC`。
  - Fork 点击 `音轨设置` 打开真实对话框：Resampler默认`worldline`，展开后 ListItem 实际列出 **`worldline`、`hifisampler`、`GAS`**；用 SelectionItem.Select 选中 **`GAS`**，对话框ComboBox显示`GAS`，Wavtool=`convergence`；点击“好”关闭设置。主界面截图确认歌手与`CLASSIC`存在。未给工程添加音符/未触发播放渲染/未保存，退出选择“否”，窗口归零。
- **实际GUI已证明**：GAS 在带真实Uta Singer（Zhizi）的 CLASSIC 轨道设置里可见且可被选择；upstream没有该选项、保持普通流程；不依赖任何手写fixture才能看到工具。此结果取代§3“没有歌手”的环境限制。
- 下拉选择时尚未完成整句推理，后续验证如下。

### 4.1 真实乐句、存档与回切（2026-12-26）

使用 Fork 自包含 win-x64 版和 Zhizi 本机副本。启动时只传入独立的 USTX 副本，歌词为“你、+、好”，第一个音符带最高 +100 音分的 PITD。环境变量指向本机 GAS、模型和隔离的 v1 设置文件，初值为 2 步、warp_alpha 0.95。采用 Windows 无障碍控件、宿主日志、请求快照和文件回读交叉核对。没有人工听审或扬声器录音，也没有对画布波形作视觉确认。

1. 打开工程后界面识别東方梔子、ZH CVVC 和 CLASSIC，音轨设置为 GAS 与 convergence。预渲染完成。播放从 0 到 2.987 s。原生请求含 4 个真实 OTO，乐句位置 1000–2500 ms，预发声 432.174 ms。使用文件菜单的导出音频 → 导出 Wav 文件。
2. 在音轨设置选择 worldline，保留 convergence，出现 4 份独立的传统采样器缓存。Ctrl+S 保存测试副本并关闭。对比 USTX，采样器由 GAS 变为 worldline，宿主把声部 duration 从 0 补为 1920 tick，歌词、音符、PITD、音源、音素器和 wavtool 保持一致。
3. 在新进程打开保存后的另名副本，播放从 0 到 2.994 s。按同一路径导出，没有新增或改写 GAS 请求。下表两份 WAV 均为单声道 44.1 kHz PCM16。播放计时含宿主尾段，音频长度以回读文件为准。

| 采样器 | 样本数 | 非零样本 | 首末非零索引（含） | 峰值 | RMS |
|---|---:|---:|---|---:|---:|
| GAS | 110250 | 69596 | 25043–110249 | 0.13248 | 0.03549 |
| worldline | 112801 | 84584 | 25049–110262 | 0.41705 | 0.12079 |

GAS 分轨含工程零点到预发声前的静音，结束位置正好为 2.5 s。传统分轨尾部更长，未裁切该对照。

### 4.2 更新便携版后的缓存复测

初测在预渲染结束后按播放，仍会启动第二次相同的原生推理。更新 RenderEngine、MixPlanner 等代码并重新发布后，重新打开原始 GAS 工程副本，预渲染完成后播放到 2.989 s。请求文件写入时间未变，isPreRender 仍为 true，播放开始与乐句完成日志时间相同。回到零点，只把隔离设置的步数从 2 改为 4 后再播放，生成了新哈希和 isPreRender=false 的请求，观察到新的 gas.exe，约 8.52 s 后完成，播放到 2.962 s。关闭测试实例并恢复临时设置。原始测试工程和原始设置的哈希保持一致。

第 4.1 节的两个分轨导出发生在缓存修复前。新版独立导出、变速、负起点、取消及旧混音槽释放另由 [宿主测试](M2_HOST_SCORE_PLAN_2026-12-26.md) 验证。PITD 编辑在自动化中完成，GUI 实际编辑的是轨道采样器。GUI 内的逐音 ENG/DIR 冲突提示、钢琴卷帘编辑和播放中途操作仍待复核。

## 5. gas-host-v7 预渲染、回放与冲突定位（2026-12-26）

使用两个独立的 win-x64 自包含发布目录。前半段复测原 v7，后半段使用新增冲突提示的构建。声库均为同一份本地 Zhizi 副本。宿主和引擎的音频协议、缓存版本保持不变。操作仅针对测试工程副本。

### 5.1 正常乐句

首次测试进程未继承 GAS_ENGINE_PATH，日志报错 “GAS whole-phrase rendering requires GAS_ENGINE_PATH”。补全引擎、模型目录、TIFA 和 PC-NSF 路径后，预渲染成功。界面显示東方梔子、ZH CVVC、CLASSIC。首音前预留 960 tick，音符为“你、+、好”，第一个音符的 PITD 最高增加 100 音分。

宿主只产生一份预渲染请求。positionMs 为 1000，leadingMs 为 432.174，endMs 为 2500。选样依次为 - ni_D#4、i h_D#4、hao_D#4、ao R_D#4。预渲染完成后从零播放，日志中的 StartPlayback 与 Part rendered 相隔 218 ms，请求写入时间和 isPreRender=true 均未变化。界面最终显示 00:02.988。该计时包含宿主尾段，不能作为输出 WAV 长度。

### 5.2 冲突工程

在上面的副本中只改最后一个“好”的 phoneme_expressions。索引 0 设置 eng=1，项目选项 1 为 worldline。索引 1 设置 dir=1。新构建在预渲染和播放时都拒绝该乐句。后台通知已写入日志，未直接读取短暂显示的通知。按空格播放后通过 Windows 无障碍树读到中文错误框，要求统一句内采样器并关闭直通，或拆分乐句。位置为工程绝对 tick。

| 轨号 | Tick | 音素 | 冲突设置 |
|---|---:|---|---|
| 1 | 1848 | i h_D#4 | ENG=worldline |
| 1 | 1920 | hao_D#4 | DIR=on |

播放计时停在 00:00.000，隔离目录没有生成 GAS 请求，关闭后测试文件哈希不变。两个测试进程均已正常退出。此次未通过鼠标在钢琴卷帘设置参数，未复测 GUI 保存重开、回切或导出，也没有人工听审。编辑中取消由宿主集成测试覆盖。

### 5.3 复测入口

从仓库根目录运行。HostDir 指向已识别测试歌手的便携版，Project 使用只含歌声轨的测试 USTX，复制单个工程文件不会复制相对路径音频。先检查路径，再启动。每次启动都在 .local/m2 下创建新的工程副本、请求目录位置和独立设置路径。可传 -Settings 复制一份测试设置，否则使用引擎默认值。脚本只给子进程注入环境变量。正常工程与冲突工程分开运行。

~~~powershell
$params = @{
    HostDir = $portable
    Project = $testUstx
    PcNsf = $pcNsfModel
}
.\tools\start_host_smoke.ps1 @params -CheckOnly
.\tools\start_host_smoke.ps1 @params
~~~

引擎、模型目录和 TIFA 优先使用 GAS_ENGINE_PATH、GAS_MODELS_DIR、GAS_TIFA_MODEL，其次使用本地开发目录。也可传 -Engine、-Models、-Tifa。PC-NSF 可改用 GAS_PCNSF_MODEL。脚本检查路径存在性，实际模型兼容性仍由渲染验证。

## 6. gas-host-v9 命名音色回退（2026-12-27）

重新发布 win-x64 自包含 DirectML 便携版。目录内无 installed.txt，Singers 仅含 ZhiziNamed 副本，附加音源路径与最近文件为空。该测试库用 Zhizi 的四份实际录音、十一行 OTO 和测试用 character.yaml，未附头像。日志有 Avatar can't be found，未妨碍选样或合成。测试库的 Partial 缺少 hao_B3，保留了 i h_B3 和 ao R_B3。

在“你、+、好”的副本中保留 PITD 和首音前 960 tick 空间，最后一个音符的三个音素均设 CLR=Partial。启动前执行 start_host_smoke.ps1 -CheckOnly，实际启动使用新工程副本和独立的默认设置。Windows 无障碍树显示 ZhiziNamed、ZH CVVC、CLASSIC，并在预渲染后读到“部分音素未切换到指定音色，GAS 已保留可用录音。具体位置和选样见日志。”日志同时记录了警告及通知，均包含 `#1 · tick 1920 · CLR=Partial → hao_D#4 (other-subbank)`。界面中只确认了通知正文。

| 工程 tick | 实际别名 | 请求及结果 |
| ---: | --- | --- |
| 960 | - ni_D#4 | 默认 |
| 1848 | i h_B3 | Partial 命中 |
| 1920 | hao_D#4 | Partial 缺样，使用默认层 |
| 2340 | ao R_B3 | Partial 命中 |

按空格后实际计时从 00:00.000 经过 00:00.535 到 00:02.996。播放时只有原有的一份预渲染请求，写入时间与 isPreRender=true 均未改变。宿主日志中的 Part rendered 与 StartPlayback 相隔 1 ms。此结果没有测量扬声器延迟。

在同一工程副本选择“文件 → 导出音频 → 导出Wav文件”。界面返回导出成功路径，原请求的时间更新且 isPreRender=false，日志再次记录相同的音色回退。导出的 color9_Track1.wav 为 44100 Hz 单声道 PCM16，共 110250 样本，其中 69213 个非零，首末非零索引 25043 和 110249，峰值 0.125122，RMS 0.034745。工程文件哈希未变。测试窗口已关闭。此次未操作钢琴画布，未重做 GUI 保存重开及回切，也未做听审。

## 7. gas-host-v10 书面休止与渲染中回切

2026-12-27 用新目录发布 win-x64 自包含 DirectML 版。便携目录只放入一份完整的 Zhizi 副本，附加歌手路径为空。工程、设置、日志和波形都留在本机。两次运行均先执行 start_host_smoke.ps1 -CheckOnly，核对唯一测试窗口后操作，结束后两个进程都已正常退出。

**准备。** 从 zhizi-edited 的 roundtrip 工程另存测试源 rest10.ustx，保留单轨 Zhizi、ZH CVVC、CLASSIC、GAS 和 convergence。声部起点设为 960 tick，初始 duration 为 0，清空曲线。声部内从 960 tick 起每音 480 tick，使用两遍“你、+、好、R”，每遍 MIDI 65、67、60、60。每个音符使用独立 ID。速度 120 BPM，首音位于工程 1920 tick。预渲染请求除 phraseHash 和 isPreRender 外与 zhizi-rest-joined 完全相同。

**播放和分轨。** 将首次预渲染的 requests 复制到独立目录。空格播放，界面计时从 00:00.000 经过 00:00.992 到 00:06.490，唯一请求的写入时间及 SHA-256 未变。选择“文件 → 导出音频 → 导出Wav文件”，界面显示成功路径。相同哈希的请求切换为 isPreRender=false。GAS 分轨从工程零点起，将独立渲染的 195459 个浮点样本放到 [69141, 264600)，按乘 32767 向零截断转换为 PCM16。264600 个样本全部相同，含两处共同计 39027 个样本的完全静音区。

**撤销、重做和保存。** 在音轨设置将 GAS 换为 worldline，保留 convergence，出现 6 个 res-*.wav 缓存。仅在该测试副本的独立 settings.ini 写入 version=1 和 steps=8，核对 gas params 后按 Ctrl+Z。12:33:53 出现新哈希的 GAS 预渲染请求及运行中的 gas.exe。12:34:06 按 Ctrl+Y 恢复 worldline，旧进程退出，约 240 ms 后日志显示 Part rendered。直至 12:34:48 退出，未再看到乐句完成通知。取消请求仍作为诊断快照留存。这里核对了进程、请求与完成通知，旧槽是否发布另由宿主自动化检查。Ctrl+S 保存后逐字段对照，只有采样器变为 worldline、声部 duration 从 0 补为 5280 tick。

**重开。** 在新进程中打开保存文件的逐字节副本，预渲染完成后空格播放，计时从 00:00.000 经过 00:01.121 到 00:06.487。再次导出分轨，界面显示成功路径。未产生 GAS 请求，保存文件与重开副本哈希一致。下表是实际 44100 Hz 单声道 PCM16 文件，传统输出保留宿主原始尾长。

| 采样器 | 样本 | 非零样本 | 首末非零索引（含） | 峰值 | RMS |
|---|---:|---:|---|---:|---:|
| GAS | 264600 | 139363 | 69143–242765 | 0.131287 | 0.032220 |
| worldline | 267606 | 193386 | 69151–264523 | 0.431000 | 0.109225 |

复核脚本依赖 NumPy 和 PyYAML。按顺序传入原始测试源、第一次运行目录、重开目录、宿主自动化请求根目录和 check_host_rests.py 的输出目录。--pre 可传首次预渲染请求快照。脚本检查工程数据、两次请求身份、重开后是否出现 GAS 请求、原生静音窗口和实际分轨。GUI 操作顺序、进程退出和计时来自上述实测。

~~~powershell
& $py -B tools\check_host_gui_rests.py $source $firstRun $reopenedRun $dump $rests --pre $preSnapshot
~~~

本次使用 Windows 无障碍控件，没有可直接选取的卷帘音符。未在画布修改音符或曲线，未目视确认波形，也未做人工听审。上述结果只覆盖这份工程和本机音源。

## 8. 首错提示和轨道设置

2026-12-27 在独立目录复制 Debug 测试程序集，用 TestAppBuilder 启动 Avalonia Headless。检查英文、简体中文和繁体中文各 8 个资源键。读取真实请求和对应 host-render 失败响应，交给 GasEngineClient.RenderFailure，再从简体中文 MessageBox 的文本控件读取下列结果。音轨从 1 起，音符索引从 0 起，tick 为工程绝对位置。

| 乐句 | 音轨 | tick | 音符索引 | 选中别名 | 界面提示要点 |
|---|---:|---:|---:|---|---|
| 014 | 1 | 67680 | 65 | - huoC4 | 在方括号内填写实际读音并用数字 1–5 标调 |
| 021 | 1 | 74640 | 100 | zheF4 | 核对所选音素并填写匹配的带调拼音 |
| 022 | 1 | 78240 | 120 | teD5 | 核对所选音素并填写匹配的带调拼音 |
| 029 | 1 | 97060 | 230 | UoG4 | 声调无法还原滑转，保留过渡需切回传统采样器 |

在内存中创建 CLASSIC、GAS、simple 的测试轨。打开 TrackSettingsDialog，依次选择 worldline、GAS，确认并重新打开轨道设置，再切到 worldline 并确认。五次检查中，GAS 均显示整句拼接说明并隐藏 wavtool 选择框，worldline 均显示原来的 simple。两次确认后工程文档中的 wavtool 都保留 simple。

本节只验证无头控件与内存工程。仍需在桌面核对通知、播放与导出时的错误框、保存 USTX 后跨进程恢复设置、实际卷帘操作及听感。复测范围与第 7 节的实机记录分开。

## 9. 桌面首错与非默认 wavtool 恢复

2026-12-27 使用两个全新的自包含 win-x64 DirectML 目录，分别验证第 8 节构建及本次通知修复。每个目录仅复制一份本地 Zhizi，未改原音源。以下均用 start_host_smoke.ps1 预检和启动，使用独立工程与默认引擎设置。观察依据为 Windows 无障碍树、宿主日志、文件与原生复跑。

**保存与重开。** 在第 7 节源工程的副本上只把 wavtool 改为 simple。GAS 设置显示整句拼接说明，隐藏 wavtool。选 worldline 后显示 simple。确认、保存、撤销回 GAS、再保存，两份存档均保留 simple，除采样器及声部 duration 补至 5280 外，内容与输入一致。另起进程重开保存的 GAS 副本，设置仍显示说明，再选 worldline 仍显示 simple。两次 GAS 预渲染请求逐字节相同，和 zhizi-rest-joined 的差异仅为 phraseHash、isPreRender 和 wavtool。两次保存的 worldline 工程逐字节相同。

第二次保存后通过文件菜单导出 worldline 分轨，原 GAS 请求未变。44.1 kHz 单声道 PCM16 共 267652 个样本，193377 个非零，首末非零索引 69151、264569，峰值 0.430542，RMS 0.109225。比第 7 节的 worldline 与 convergence 分轨多 46 个样本。本次没有另导出正常 GAS 分轨。

**实际错误。** 在另一份 simple 源副本的第一个“好”设置 phoneme_overrides，index 1、phoneme mei_D#4、offset 24。请求中原核为 hao_D#4，实际核为 mei_D#4。乐句起点 1920，核从相对 960 移至 984，绝对位置为 2904 tick。预渲染通知有中文提示和详情入口，但未显示标题中的位置。播放及导出 Wav 文件的错误框均显示“音轨 1 · tick 2904 · 音符索引 2 · mei_D#4”，保留原生歧义详情。播放停在零点，导出未写 WAV。旧日志在轨号等处留下格式占位符。

**修复与复查。** NotificationCard 只显示 Message。ToastControl 在翻译后把非空标题作为纯文本追加到正文，保留可点击的错误详情。通知日志记录位置，错误日志用单次格式替换，异常模板保留原文。修复前两项定向测试重现丢失位置，修复后九项通过。重新发布后两次打开同一错误工程。预渲染正文已读到 “#1 · tick 2904 · N2 · mei_D#4”，播放错误框保留完整中文位置，日志写入实际值。原生 host-render 复跑返回 pronunciation、noteIndex 2、absoluteTick 2904 和退出码 1。修复后未重复 GUI 导出，包装异常另有自动化检查。未点击短时通知、未操作卷帘音符或曲线、未目视波形或进行听审。

## 10. 通知修复后的分轨错误导出

2026-12-27。用当前 Fork 重新发布自包含 win-x64 DirectML 版本，复制独立 Zhizi 并对第 9 节的错误工程副本执行预检。启动后在无障碍树读到预渲染提示“#1 · tick 2904 · N2 · mei_D#4”。尝试点击时短时通知已消失，未验证其详情入口。

在“文件 → 导出音频 → 导出Wav文件”触发错误。独立错误窗口显示“音轨 1 · tick 2904 · 音符索引 2 · mei_D#4”，详情含原生退出码 1、Host Score note 2 和所选别名的发音冲突。日志中的位置也已填入。未产生 WAV，工程副本与原测试文件逐字节一致。已关闭本次实例。卷帘编辑、目视波形及人工听审仍待验证。

## 11. 持续错误通知和带 PITD 的工程重开

2026-12-27。使用第 10 节后将两类 GAS 错误通知设为持续显示的 win-x64 DirectML 构建。复制便携文件到新目录，只复制一份 Zhizi（4429 个文件）。每次先用 start_host_smoke.ps1 -CheckOnly 检查，再以独立工程副本启动。一次启动因另一个 OpenUtau 实例存在而退出。确认该进程已退出后重新启动，并按发布路径和工程路径选定窗口。

**预渲染错误。** 在第 9 节的错误工程中，Windows 无障碍树持续显示“#1 · tick 2904 · N2 · mei_D#4”和“点击此处查看详情”。超过原来的 10 秒时限后点击这条通知，独立错误窗口显示“音轨 1 · tick 2904 · 音符索引 2 · mei_D#4”。折叠再展开“错误详情”，仍可读取原生退出码 1、Host Score note 2 和歧义别名。点击“好”返回主窗口，原通知消失。工程哈希未变化，没有 WAV。此次实机点击仅覆盖发音错误。Fork 测试另外检查了发音和 ENG/DIR 冲突两类通知的过期时间为零、点击处理存在，普通无异常通知仍然限时显示且没有点击处理。

**音符和曲线。** 以第 9 节的 simple 工程为对照，在启动前的独立副本里把第一个延续音从 MIDI 67 调到 68，在声部内 tick 960、1200、1440、1920 写入 PITD 0、100、0、0 音分。宿主请求仅 phraseHash、notes、pitchesByTick 发生变化。第 2 个音符的 tone 和 adjustedTone 增加 1，852 个音高值中有 191 个改变，最大增加 100 音分。8 个音素的 OTO 及全部时序不变。

在桌面按 Ctrl+S 保存，除声部 duration 从 0 补到 5280 tick，工程各字段都与预设副本一致。退出并在新进程打开保存文件的逐字节副本，两次预渲染请求字节相同。通过“文件 → 导出音频 → 导出Wav文件”导出，回读请求只有 isPreRender 由 true 变成 false。分轨为 44100 Hz 单声道 PCM16，共 264600 个样本，其中 139256 个非零，首末非零索引 69143 和 242770，峰值 0.125977。所有本次启动的测试进程均已退出。

本节未在钢琴卷帘内拖动音符或绘制曲线。无障碍树未给出画布音符，截图审批只接受文本。没有目视波形或人工听审。此次带 PITD 的分轨随后已与独立原生渲染逐样本对照。

2026-12-27。已在新的只读隔离目录完成独立对照。对导出请求运行 `host-render auto` 和 `align gpu`，再用 `tools/check_host_render.py --recheck` 校验。8 个宿主分段类型为 `[2,3,2,1,2,3,2,1]`，所有者索引为 0 至 7，步骤为 4，`warpAlpha` 为 1，`warpWarnings` 为 0。两段静音区间是 `[154571,171328]` 和 `[242771,264600]`，最终 F0 为 382 帧，TIFA 原始与重对齐结果均为 4 组且没有零宽标记或跨度乱序。导出的 264600 个样本中有 139256 个非零样本，首个非零索引为 69143，末个非零索引为 242770。导出 WAV 从 69141 样本起与独立原生渲染量化为 PCM16 后逐样本完全一致。导出请求相对于 `before-export.json` 只有 `isPreRender` 从 `true` 变为 `false`。复核输出保存在 `.local/m2/pitd-review-20261227-153137`。

## 12. 无头钢琴卷帘恢复、编辑、重开和波形像素复核

2026-12-27。在独立的 Avalonia Headless 测试进程中使用 `tools/host_roll`，只操作测试程序自己的控件和工程副本。新批次保存在 `.local/m2/posthandoff-roll-b49c598f/harness03`。`Program.cs` 使用 `PngBitmapEncoderOptions.Default` 保存帧图，程序自身的过时 `Bitmap.Save` 警告已消失，引用的 `HeadlessUi.cs` 仍有既有的可空性警告和编码器警告。

恢复模式打开带 WAL 的副本，确认两条轨道后按一次 Ctrl+Z 回到单轨。双击 `PartControl` 打开钢琴卷帘，在 `NotesCanvas` 选中第 2 个音符，依次执行上移、撤销和重做，实际音高为 `68 → 69 → 68 → 69`。Ctrl+S 后另起进程重开保存文件。两个阶段的 `roll.bindings.log` 各有 13 条启动期绑定警告，全部来自允许的 `PlaybackViewModel` 或 `SearchNoteViewModel`，没有其他错误。

`tools/check_host_roll.py` 以 `yaml.BaseLoader` 对照源工程、保存工程和重开工程。USTX 只发生两项预期变化，声部 `duration` 从 `0` 补为 `5280`，第 2 个音符 MIDI 从 `68` 改为 `69`。PITD、音素、OTO 和时序保持不变，保存文件和重开文件逐字节一致。两次编辑请求与重开请求只改变预期的 phrase hash、音符 tone/adjustedTone、`pitchesByTick[179:275]` 的 96 个值各增加 100 音分。导出请求只把 `isPreRender` 从 `true` 改为 `false`。

对重开请求执行 `host-render auto`、`align gpu` 和 `tools/check_host_render.py --recheck`。8 个分段类型为 `[2,3,2,1,2,3,2,1]`，步骤为 4，`warpAlpha` 为 1，`warpWarnings` 为 0，最终 F0 有 382 帧，最大误差为 `6.06e-05 Hz`。两处静音区间为 `[154571,171328]` 和 `[242771,264600]`。导出的 `roll_Track1.wav` 是单声道 44.1 kHz PCM16，共 264600 个样本，从 69141 样本起与独立原生浮点渲染量化结果逐样本一致。

波形复核读取两帧的 RGB 差分，只取 `wave.json` 指定的 `x=60, y=792, width=1116, height=60` 区域。按照 120 BPM、480 PPQ、完整工程浮点 PCM 的列边界和极值重建半开行区间，编辑和重开两帧均逐像素匹配预期，波形差分为 2996 个像素。工具还翻转一个预期像素并确认负例被拒绝。

复核入口如下。`$old` 指向保存前的原始工程，`$out` 指向已完成的隔离批次。

~~~powershell
& $py -B tools\check_host_roll.py $old $out
~~~

这项结果只证明无头控件、文件、请求、导出和波形像素的一致性。它没有替代 Windows 实际桌面上的钢琴卷帘拖动、手绘 PITD、目视整窗波形或用户本人听审。

## 13. 无头卷帘拖音、绘制 PITD 和取消后的回放

2026-12-27。沿用第 12 节单轨源工程，`drag` 模式只复制 USTX，不复制恢复历史。测试仅向 Avalonia Headless 的控件发送输入。由 `TestOutput` 从宿主的立体声混音读取浮点样本，未接入声卡。以下时间是工程时间。

1. 打开卷帘，等待初次预渲染。按空格播放，读取 110250 帧后暂停，播放位置为 tick 2400（2.5 秒）。恢复播放后，按控件当前布局定位第一个延续音，用鼠标上拖一行。检查音符的 ID、选中状态和 MIDI 变化。撤销、重做后为 `68 → 69 → 68 → 69`。
2. 在该进程独占的临时目录内，等待仅改音符的任务写出 `align/f0.f32`。保留其请求和 F0，确认尚无 `render.f32`。再次按空格暂停，以 Shift+1 选择音高画笔，在第二个“你”上连续拖过声部内 tick 3000、3060、3120、3180、3240，分别画到 0、+60、0、−60、0 音分。此时宿主使暂停的会话失效，旧任务目录释放。检查旧哈希没有出现在已渲染的视图通知中，也没有在此时或最终渲染完成时命中 PCM 缓存。
3. 撤销画笔，音符仍为 69，重做后曲线控制点恢复。Ctrl+S 保存，从工程零点重新读取 6 秒播放混音。另起进程重开逐字节相同的 USTX，再调用分轨导出。两次进程各有第 12 节的 13 条初始化绑定警告。

| 版本 | 乐句哈希 | 与前一步相比 |
| --- | --- | --- |
| 载入 | `5cd3d95097aee623` | 单轨，保留原有 PITD |
| 拖动延续音 | `4f1c04948423ceef` | 音符 1 的 tone 和 adjustedTone 加 1，96 个音高值加 100 音分 |
| 绘制 PITD | `a6c6bc31e134d47a` | 46 个音高值改变，音素、时序和 OTO 不变 |
| 重开及导出 | `a6c6bc31e134d47a` | 重开预渲染请求逐字节一致，导出仅改变 isPreRender |

USTX 保存时声部 duration 补至 5280。曲线简化移除了共线的 1920、3120 两点，在 3245 保留零值。独立检查以每 5 tick 的目标音高为准。两个版本均有 382 帧 F0，变化位于索引 220–241。最终目标最大误差为 6.06×10⁻⁵ Hz，4 组元音偏差为 −2.174、−2.174、−2.174、7.826 ms，4 步、alpha 1，无 warp 警告。

导出为 44100 Hz 单声道 PCM16，264600 个样本中 139274 个非零。按第 12 节的绝对起点及量化方法逐样本对照，差异为零。居中声像的两个声道各按原生浮点样本乘以 1/√2 计算，264600 帧的最大绝对误差为零。两段休止均为全零。编辑及重开后的波形开关差分都与独立重建的 3002 个像素匹配。

**反向检查。** 用只改音符的完整对照确认它与被取消的请求及 F0 一致。分别把对照的单声道原生结果按居中声像混音、使用对照分轨、使用对照波形，都必须被成品检查拒绝。实测旧混音最大误差 0.10936，旧分轨有 59890 个样本不同，旧波形有 30 个像素不同。另有一像素负例通过同一比较函数验证。

**复测。** 按第 12 节准备源工程。使用已构建的 Fork Debug 测试程序集，配置 `GAS_TEST_ZHIZI`、`GAS_ENGINE_PATH`、`GAS_MODELS_DIR`、`GAS_TIFA_MODEL`、`GAS_PCNSF_MODEL`。以下每组都使用新建的输出路径和独立设置。执行前设置 `$fork`、`$old`、`$py`。每步检查退出码，出错即停止。

~~~powershell
$batch = Join-Path "$PWD\.local\m2" ("roll-" + [guid]::NewGuid().ToString("N"))
foreach ($mode in "edit", "drag") {
    $out = Join-Path $batch $mode
    $env:GAS_SETTINGS_FILE = "$out\isolated.ini"
    dotnet build tools\host_roll\HostRoll.csproj "-p:ForkRoot=$fork" --artifacts-path "$out\build" -p:UseSharedCompilation=false -p:NuGetAudit=false
    if ($LASTEXITCODE) { throw "Build failed" }
    $harness = "$out\build\bin\HostRoll\debug\HostRoll.dll"
    dotnet $harness $old $mode "$out\edit"
    if ($LASTEXITCODE) { throw "Edit failed" }
    dotnet $harness "$out\edit\roll.ustx" reopen "$out\reopened"
    if ($LASTEXITCODE) { throw "Reopen failed" }
    $req = (Get-ChildItem "$out\reopened\requests\phrase-*.json").FullName
    $n = "$out\native"
    & $env:GAS_ENGINE_PATH host-render auto $env:GAS_MODELS_DIR $env:GAS_TEST_ZHIZI $env:GAS_TIFA_MODEL $env:GAS_PCNSF_MODEL $req $n
    if ($LASTEXITCODE) { throw "Render failed" }
    & $env:GAS_ENGINE_PATH align gpu "$n\render.wav" "$n\align\phones.txt" $env:GAS_TIFA_MODEL "$n\align\render-alignment.tsv" "$n\align\render-tifa.json" "$n\align\groups.txt"
    if ($LASTEXITCODE) { throw "Alignment failed" }
}
& $py -B tools\check_host_roll.py $old "$batch\drag" --drag --note-control "$batch\edit"
~~~

本次 `drag` 结果在 `.local/m2/roll-drag-474464c5/harness03`。Windows 便携版通过预检，但启动时自动审批服务返回 HTTP 400。未打开 Windows 编辑窗口，未目视整窗波形，未做人工听审。
