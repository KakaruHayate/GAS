# GAS M0 基线审计

2026-12-25 · M0 已完成本机基线冻结。可以开始 M1.1 原生对拍。尚无 GAS 原生渲染成绩。

## 证据范围

已重新读取本地 `docs/M0.assets.json` 全部 135 项，逐项比对字节数和 SHA-256，全部一致。原清单的 SHA-256 为 `6f865226d9649195f21d0842c97e3d6d640bd11eb337856d07d23365f1ba00b9`。清单记录旧资产，后续检查使用 `.local/audit/` 下的附加记录。清单、交接单和 `.local/` 仅本机保留。

旧 dev 包含 inpaint、参考构造和未跟踪的 Vocos 导出器，ggml 有 Vulkan / RoPE 工作树修改。分别留存 `dev.*` 和 `ggml.*` 的 HEAD、状态、子模块与相对 HEAD 的二进制兼容补丁，另存 `legacy_scripts.zip`。这份快照只覆盖相关源码差异与精选脚本，不包含用户音源。旧仓库及宿主工作树未改动。

## 版本与硬件

| 对象 | 版本或现场 |
|---|---|
| GAS / OpenUtau gas | `64589eb5e53ababc083f843eb8258d48533454d5` / `edd6c4aa43b6810228d7ef8b420c3de1c81fa0f1` |
| 旧 dev / ggml 子模块 | `acbad2371f28fd49c93d8f61475f785e2d0913e6` / `30bf8685ed4eb0a47f2b06229543327749904150`，均有本地修改 |
| Melos | `e1e888d95af4964c3f543f2959b0ba15847a80a7`，干净 |
| 旧 Python DSP | hifisampler main `9bd0dfc56adb6c5eb5c70f72d9e3cff279f4d0b9`。Melos Rust 尚未运行 |
| SoulX-Singer | `81aeb3ae772c70093c3de74dc23c92d983801ae4`，干净。权重 SHA-256 为 `447eaf41f91a6b6659d55e9ec3c9b809221724fb8592aebaec35a23751a5b500` |
| tifa.cpp | `923c125bee88195868ace0364dbfa99ac5ee52fb`，0.2.0。ggml v0.19.0 从上述子模块提交导出干净源码，仅应用 tifa.cpp 自带构建补丁。pocketfft `32424d20`，dr_libs `243e26ff` |
| 测试机 | Windows 11 x64 10.0.26340，Xeon E5-2675 v3，16 核 32 线程，约 32 GiB RAM，RTX 2070 8 GiB，驱动 630.20 |

按 LUID 核对后，Vulkan 0 唯一匹配 DXGI 0。本次 ORT DirectML 指定 device_id 0。DXGI 1 同名但 LUID 不同，DXGI 2 为软件适配器。运行时须重新枚举，不能把序号或 LUID 持久化为硬件身份。记录见 `adapters.json`。研究环境使用 Python 3.10.20、NumPy 1.26.4、PyTorch 2.12.1+cu130 和 ORT 1.23.0。CUDA 仅用于上游对照。

## 官方 Score 的最小复现

第 2 句使用上表的干净源码和严格加载的权重。配置与词表和旧快照统一换行后逐字节相同。原始文件哈希见 `.local/golden/phrase2/official-fp32/manifest.json`。音频读取适配使用 SoundFile，保留上游的 DataProcessor、infer 与声码器。两侧各 31 个 token（各含 PAD），参考录音裁至 62,400 个样本。参考 130 帧，目标 276 帧。两侧合计 406 帧。

1. 固定 Score、auto_shift 关闭、pitch_shift 0、32 步、CFG 3、seed 2026。干净版本没有旧脚本的 init_noise 参数。首次运行直接调用官方 infer，在第一次条件 DiT 调用提取真实噪声，随后独立回放。保留旁路对照，避免把修改过的推理当作官方首次结果。
2. 第 2 句 FP16 按种子重复运行，FP32 另用已保存的噪声替换唯一一次同形 randn 进行回放。两组各自保存的 20 个数组全部逐值一致。每次运行仅 1 次 preflow、1 次 F0 嵌入、1 次 cond_emb、64 次 DiT、1 次声码器。两侧 F0 索引都为 0，嵌入向量非零。全程检查有限值。
3. **旧噪声已定位。** 8 个候选 f32 均逐值匹配每句重新初始化的 `np.random.default_rng(2026).standard_normal(shape, dtype=np.float32)`。旧 run_score_full.py 没有读写这些文件，而是用 CUDA torch.randn 生成 FP32 后转换为推理精度。文件名和种子均不足以确定输入。跨框架对拍使用保存的实际张量。
4. 在相同输入嵌入、权重与帧索引下，仅将联合 preflow 改为分段执行。第 2 句 FP32 的 1024 维条件最大绝对差 **2.590611**，平均绝对差 **0.014515**，余弦相似度 0.991120。276 个目标帧全部受影响，目标后半段最大差仍为 0.010121。卷积跨接缝，GRN 沿整段 token 轴求范数。不能只在拼接点局部补帧。

| 第 2 句初噪声 | 形状 | 原始连续数据 SHA-256（不含 NPY 头） |
|---|---|---|
| FP32 跨实现参考 | 1 × 276 × 128 | `fa73ecd52515ea77f4902deb3fe18976413d872400ca122e258a2ab319233768` |
| FP16 历史复现 | 1 × 276 × 128 | `b158d65c8ff98d5057d74d4bd7b487371a1150c7eb8e71f12f938b87b2951be0` |

### M1.1 张量与算子归属

| 阶段 | 输入、运算与输出 |
|---|---|
| C++ 前端 | 解析时长、合并 SP、构造 PAD / BOW / EOW。分别构造两段 mel2note，目标索引加参考 **token 数** 再拼接。先验证范围。Score 的帧数取时长，不能让任意外部 F0 曲线缩短它。官方 DataProcessor 有按元数据 F0 长度取最小值的行为，需检查输入。 |
| C++ 参考 Mel | 24 kHz、FFT/window 1920、hop 480、两侧 reflect 720、center=false、128 bins、0–12000 Hz。幅度为 sqrt(实部²+虚部²+1e−9)，投影后取 ln(max(x,1e−5))，再加 4.92 并除以 sqrt(8.14)。输出 [1,P,128]。 |
| Score ONNX | batch=1，int64 的 phoneme、note_pitch、note_type 各 [1,N]，mel2note [1,P+T]。嵌入相加、联合 4 层 ConvNeXtV2、按索引展开、加 f0_encoder.weight[0]、一次 cond_emb 512→1024，输出 float32 [1,P+T,1024]。 |
| DiT GGML | 只包含 diff_estimator，保留 cond_mlp、时间和 Mel 的 MLP、22 层 DiffLlama 与输出归一化。正支首步拼接 Prompt Mel 与噪声，取输出的目标后缀。负支只收目标噪声和独立全零 [1,T,1024]，不带 Prompt，不经过 cond_emb。两支无填充时掩码全 1，分别长 P+T 与 T。 |
| C++ CFM | 步长 1/32，时间取每步中点，首步 1/64。正支目标部分为 p，负支为 u。g = p + 3(p − u)，按上游整张量 std 做 0.75 × g × std(p) / std(g) + 0.25 × g，再乘步长累加。 |
| Vocos ONNX | 将终 Mel [1,T,128] 转为 [1,128,T]，波形 [1,1,480T]。只解码目标。 |

四份旧 GGUF 各含 521 个张量，按前缀为 mel 2、score 44、cond 2、dit 194、vocos 279。用官方 checkpoint 对照旧 F32 GGUF，按 Q/K/V、gate/up 顺序展开融合权重，**194/194 个 DiT 张量逐值相同，覆盖 diff_estimator 的 260 个源张量**。F16、F16b、F16c 的 DiT 各为 141 个 F16 与 53 个 F32，仅做结构检查。详细映射见 `dit_weight_map.json`。旧 Dit::prepare 仍收 512 维，compute_cond_proj 仍执行 cond_emb，compute_uncond_vec 仍依赖该偏置构造零向量。必须同步改造导出、加载、输入校验及两条分支，再评价 GGML 算子精度。

### 联合条件图实测

本机审计脚本从 checkpoint 直接提取嵌入、preflow 和 cond_emb。Score 固定使用第 0 行 F0 权重。图 `.local/audit/score_m0_probe.onnx` 为 FP32、opset 17、batch 1，token 数 N 与帧数 P+T 两轴独立动态化。SHA-256 为 `8f21ae2633e56be6d83c9c61dced6af15da1adbeefd03f1b093f50fdb8cd2e40`。已通过 ONNX checker。导出使用旧版 TorchScript 接口，运行时有弃用提醒，正式导出器尚待实现。

| 对照 | ORT CPU 最大绝对差 | DirectML 最大绝对差 |
|---|---:|---:|
| 第 2 句对官方 FP32 infer 捕获值 | 1.0431e−6 | 2.0266e−6 |
| 8 句对同权重 PyTorch CPU 独立条件模块 | 1.5498e−6 | 2.5034e−6 |

8 句分别运行 269–541 帧，输出均为有限值。DirectML 会话的 560 个带 provider 的节点执行事件全由 DirectML 处理。完整记录见 `condition_results.json`。本测试使用已保存的 token 和帧索引，尚未覆盖 C++ 前端、非法索引、填充批次和 GGML。

## 模型对拍与选择

下表均为第 2 句的实测。ORT 使用顺序执行、关闭 memory pattern。以 profile 中带 provider 的节点执行事件计数，允许图中部分 CPU 算子。pc-nsf 每个会话重复了两次，其余各一次。不同模型的误差单位不同。

| 图与 SHA-256 前缀 | 实际张量 | DirectML / CPU 事件 | DirectML 对同图 CPU 最大绝对差 |
|---|---|---:|---:|
| Vocos `2976bb8f05a6` | 官方 FP32 终 Mel → 132,480 样本 | 346 / 16 | 9.2134e−5 |
| pc-nsf FP32 `b297c0c790db` | Mel [1,476,128]、F0 [1,476] Hz → 243,712 样本 | 450 / 0 | 1.9152e−4 |
| HN-SEP 240512 `0b46499d7179` | spec → mask，均为 [1,2,1025,480] | 232 / 25 | 5.0902e−4 |
| HN-SEP slim `0a3e1d47499a` | input → output，形状同上 | 236 / 0 | 5.0902e−4 |
| RMVPE 230917 `bb00595b185f` | 16 kHz 单声道、阈值 0.03 → 553 帧 F0 与布尔 UV | 257 / 32 | 0.00054932 Hz，UV 0 处分歧 |
| RMVPE 旧候选 `7d0621ec1350` | 同输入，固定 batch=1 | 257 / 30 | 0.00042725 Hz，UV 0 处分歧 |

- **Vocos** 与官方 FP32 波形相比，CPU / DirectML 最大绝对差分别为 6.8858e−5 / 5.0262e−5。旧导出器原来未跟踪，本地已归档。只验证了此句长度。
- **pc-nsf** 采用 2025.02 FP32 作首轮参考。Hifisampler、OpenUtau 已安装模型与本机 oudep 包内模型逐字节一致。按旧 C/V 日志与实际拍点重建，476 个 F0 全同。两个后端分别重跑结果均完全一致。与旧成品 PCM16 比，CPU 有 121 个样本偏差 1 个量化单位，DirectML 最大偏差 7 个单位。FP16 尚未对拍。
- **HN-SEP** 更正前次记录。240512 包内模型与 OpenUtau 已安装模型相同，与 Hifisampler slim **不同**。按 Melos 参数补至 32 帧的倍数，零填充、周期 Hann、2048/512、实部和虚部分通道。两份 CPU 掩码最大差 1.1921e−7。本轮选可追溯的 240512。尚未验证 Rust iSTFT 和表情。
- **RMVPE** 采用 230917 作 M1 候选。使用上游 `preprocess/tools/f0_extraction.py` 严格加载 `rmvpe.pt`（`6d62215f4306`），同一 16 kHz 输入，hop 160。CPU 两图与 PyTorch 的 553 帧 UV 均相同，452 帧共同有声。发布图的中位 / 最大误差 0.0712 / 25.28 cents，旧候选为 1.7506 / 70.16 cents。不能由单句输出推断权重完全相同。保留逐帧误差，最终用户曲线不受估计音高改写。

HN-SEP 与 RMVPE 的 oudep 包 SHA-256 均匹配 [设计报告第 11 节](../DESIGN.md)。完整指纹分别见 `docs/M0.assets.json` 和 `.local/audit/M0.lock.json`。模型与压缩包只留在本地，发布前另做许可审查。

### TIFA 边界

用 CMake 4.4.3、MSVC 19.50 和 Vulkan SDK 1.4.363 构建 x64 Release。TIFA-1.0-ST Q4_0 来自本机归档，SHA-256 为 `0fda1e462c33be864f916286505a6e21ab08a6098cb835e53190f79f8d0d8d8f`。inspect 确认 48 kHz、hop 480、FFT 2048、80 Mel。旧日志指向 Python TIFA-1.0-ST，当前本地 checkout `7b210ca3`，现存 model.pt 指纹 `8d9bf896da18`。不能反推旧运行时源码和权重一定未变。

两种强制后端各运行 8 句。每次只送旧草稿 WAV 和从旧 TextGrid 提取的音素符号序列，不输入时间。旧 lab 是文字，不能直接传给 tifa.cpp。保留 AP / SP 等非空标记。8 句共 145 个非空区间，按句去掉首尾后得到 137 个内部边界，按 10 ms 帧格比较。

| 对照 | 发生移动的边界 | 最大偏移 |
|---|---:|---:|
| CPU 对旧 TextGrid | 7 / 137 | 20 ms |
| Vulkan 对旧 TextGrid | 7 / 137 | 30 ms |
| CPU 对 Vulkan | 4 / 137 | 10 ms |

第 2 句两后端均仅有一处变化，第 4 组的辅音起点从 1.83 s 变为 1.82 s。旧元音拍点未参与解码。这个测试覆盖 CLI 加载和边界输出，仍需原生 API 接入、音素生成、跳音和独立人工复核。

## 旧实验的时间轴

Lianyu 8 句共 64 个发音组。旧报告使用手工起点和 TIFA 复测，不能作为 GAS 渲染质量验收。第 2 句参考为 24 kHz、62,585 个样本。旧 Score 草稿 132,480 个样本，时长 5.52 s。分句声码器输出 243,712 个样本。全曲按绝对起止截取每句前缀，44.1 kHz 共 2,247,336 个样本，最后 0.14 s 留白。

旧链经 Vocos 得到 24 kHz 草稿，按 147/80 重采样。旧 Python 分析使用 44.1 kHz、FFT 2048、hop 128，映射到 hop 512 的 pc-nsf 输入。旧源域 F0 与 Mel 同步搬运。最终轴上的 OpenUtau 曲线直接采样，不能二次搬运。离散 UV 需单独处理。Melos 的 HN-SEP 用 hop 512。表情与自动 fry 均留待中性链通过后验证。

| 句 | 发音组 | 参考帧 P | 目标帧 T | pc-nsf 帧 | 44.1 kHz 绝对区间 [起, 终) | 句末裁去样本 |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 14 | 206 | 335 | 578 | [0, 295911) | 25 |
| 2 | 9 | 130 | 276 | 476 | [295911, 539343) | 280 |
| 3 | 6 | 90 | 297 | 513 | [539343, 801738) | 261 |
| 4 | 5 | 86 | 183 | 317 | [801738, 963585) | 457 |
| 5 | 9 | 144 | 290 | 501 | [963585, 1219806) | 291 |
| 6 | 7 | 120 | 378 | 653 | [1219806, 1554084) | 58 |
| 7 | 7 | 125 | 387 | 668 | [1554084, 1895859) | 241 |
| 8 | 7 | 115 | 391 | 675 | [1895859, 2241162) | 297 |

**两次独立检查。** ① 全部 8 句上游 FP16 Score 重新生成并量化为 PCM16，合计 1,217,760 个样本，与各自的旧 24 kHz 草稿逐样本相同。删去元数据 F0 重新预处理，所有 token、pitch、type 和 mel2note 均不变。第 6 句有 379 个源 F0 值，时长只给出 378 帧。② 将存档的 8 句 44.1 kHz 成品按表重组，含尾部 6,174 个静音样本，与旧全曲逐样本相同。后一次只验证裁切和回填，没有重新生成整曲成品。

### 本地复核

打开 `.local/review/index.html` 可切换 9 段存档音频，查看声码器输入 F0 与逐组时刻。第 2 句对照未搬运 F0 的反例，第 3 句复核旧报告的 93.8% 覆盖率，第 4、8 句检查残余节奏偏差。9 段音频均已核对来源和 SHA-256，实际听审待做。

按旧成品全曲 TextGrid 的元音起点减去绝对拍点，逐项按毫秒取整，64 组的平均绝对误差 **10.46875 ms**，中位 0 ms，±20 ms 命中 57/64，±40 ms 命中 61/64。旧报告的 0.52 帧按每帧 20 ms 换算为 10.4 ms。超过 40 ms 的 3 处均偏晚。

| 句 / 发音组 | 目标句内时刻 | 旧成品复测 | 偏差 |
|---|---:|---:|---:|
| 4 / 2 | 0.70 s | 0.80 s | +100 ms |
| 8 / 3 | 3.15 s | 3.21 s | +60 ms |
| 8 / 7 | 5.49 s | 5.63 s | +140 ms |

## 中日测试入口与未完成项

- 中文以 Lianyu 第 2 句和 8 句全套为入口，东方栀子留作第二音源。真实宿主的词、音素、OTO、预发声与工程曲线尚未回放。
- 日语优先评估 syxppp 路线。旧本地 kit 的词表映射含 49 个新 token（2820–2868），本地两份权重为 soupB4_step_12000 与 soupC_step_16000。脚本对 Q/V 加载 LoRA，默认 Melody，含外部绝对路径。尚未核实这两份权重与社区发布包的版本对应或实际 Score 结果。FixedLlama `73b5619f8b9508e4f568847993553c041319d9c2` 的 JP 目录只有 note_text_encoder 与 preflow 两图，单独评估。样例为 NurseRobotTypeT、眠歌ユメ，未完成日语演唱验收。
- M1.1 先在原生 GGML F32 上用保存的 condition、prompt_mel、noise、两组时间与掩码对拍 positive_flow 和 negative_flow。再接条件图和 32 步调度，最后检查 Vocos。还需 DiT-only 导出与加载、资源峰值、CPU 回退和异常长度试验。M1.2 再纳入卡拍与声码器，保留旧时间轴与最终时间轴两种测试。

## 本机复跑与证据

以下脚本与模型仅在本机审计目录中，依赖旧资产及已构建的本地 tifa.exe。命令在 GAS 根目录运行，先激活研究用 Python 环境。只核对现有结果时运行最后一行。全量复跑会刷新本地对照数据和 profile，需先保存希望保留的旧结果。计时与 profile 文件名会改变 `ort/results.json` 的指纹，需先复核差异。只有确认建立新基线才使用 `verify.py --freeze`。代码仓库单独克隆无法重建用户夹具。

```powershell
$py = (Get-Command python.exe).Source
$env:PYTHONUTF8 = '1'
& $py -B .local/audit/adapters.py
& $py -B .local/audit/audit.py
& $py -B .local/audit/score.py 2
& $py -B .local/audit/allscore.py
& $py -B .local/audit/weights.py
& $py -B .local/audit/tifa_probe.py
& $py -B .local/audit/ortprobe.py
& $py -B .local/audit/rmprobe.py
& $py -B .local/audit/review.py
& $py -B .local/audit/verify.py
```

`verified.json` 保存原始资产核验与逐句时轴，`M0.lock.json` 追加 45 项指纹，`ort/results.json`、`ort/rmvpe_pt.json` 和 `tifa/compare.json` 保存对拍指标。11 份阶段清单共 220 个数组，已复核 NPY 文件及原始张量 SHA-256、形状和有限值。
