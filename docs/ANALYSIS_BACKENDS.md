# GAS 音高分析与谐噪分离

2026-12-27。仅在离线分析和相应诊断入口使用。CLASSIC 的最终 F0 直接取宿主编辑曲线。以下 CPU 分析工具不影响用户音高、默认生成步数或宿主请求格式。

## 构建与模型

- 将 [libastraf0](https://github.com/KakaruHayate/libastraf0/tree/a37947ab5b85b21d58a174355dad352944125396) 源码放在 .local/deps/libastraf0，或设置 CMake 的 ASTRAF0_SOURCE_DIR。静态编译 C API。默认验证 models/astraf0.onnx，SHA-256 为 679CDB0A963515BFCE89A607D77DC8FF1BB0CBA4CE1BEFE736A86CB88D98D062。模型由库直接加载。
- [AeroSep v1.0.0](https://github.com/KCKT0112/AeroSep/releases/tag/v1.0.0) 的 AeroSep-48k-v1.0-onnx.zip 校验值为 a13ad0e53232a2886c09b31f421b596401814300f4693ba9f96063481fb292fe。解压出的 aerosep_48k.onnx 的 SHA-256 为 8DCC2AFF3E27D5A59FDB55E13253A6A05BD7685F8A7871F9158D3F04F4FF0473。仅加载权重，使用 ORT CPU。参考[官方实现](https://github.com/KCKT0112/AeroSep/tree/65f496c3086c8de4eba6d40af306ab3470ce192a/src)。
- [libastraf0 的许可说明](https://github.com/KakaruHayate/libastraf0/blob/a37947ab5b85b21d58a174355dad352944125396/README.zh-CN.md)列明原生库采用 MPL-2.0，转换模型的 MIT 文本见 models/LICENSE。按 [AeroSep 上游说明](https://github.com/KCKT0112/AeroSep#7-license)，代码采用 MIT，预训练权重受 GTSinger 非商业研究条款约束。权重保留在本机，随包分发须另行确认。
- check-model-core 的七项不变。完整检查九项，额外加载 AstraF0 并执行 AeroSep 掩码推理。

## 入口

~~~text
gas check-model MODELS_DIR DIT.gguf PCNSF.onnx ASTRAF0.onnx TIFA.gguf AEROSEP.onnx
gas astraf0 MODEL WAVE16K.f32 THRESHOLD OUTDIR
gas render44-astraf0 DRAFT24.f32 GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS ASTRAF0.onnx PCNSF.onnx OUTDIR [warp_alpha=N] [astraf0_threshold=F]
gas render44-astraf0-batch ASTRAF0.onnx PCNSF.onnx MANIFEST.tsv
gas aerosep MODEL WAVE.f32 RATE OUTDIR [F0_100HZ.f32 | --astraf0 F0.f32]
~~~

单声道原始 float32。AstraF0 使用 16 kHz、1024 点居中反射补边的周期 Hann 窗、步长 160、128 维 Slaney 滤波器 20–8000 Hz、幅度平方加 1e-6 后开方，取自然对数前下限 1e-5。输入必须非空。短于半窗时重复反射，单样本沿用自身。短片段的帧数可核对，音高估计仍受有效信号长度限制。输出 f0.f32、confidence.f32、uv.u8，从零时刻起每 10 ms 一帧，置信度不超过阈值时频率为零且 uv 为 1。render44-astraf0 仅用于从草稿估计音高并沿原映射搬运的诊断。批处理沿用原六列布局，阈值键改为 astraf0_threshold，配置 v1 默认 0.06。旧 rmvpe_threshold 仅在读取旧文件时校验并忽略。

AeroSep 输入采样率支持 16000、24000、44100 和 48000。内部重采样为 48 kHz，2048 点 FFT、1920 点周期 Hann 窗、480 点步长，居中反射补边。模型取前 1024 个频点，时间轴补到四的倍数，按复数掩码恢复谐波。可选 F0 为从零开始的 Hz 数组，长度必须等于 1 + floor(重采样样本数 / 480)，缺省为全零。harmonic.f32 和 noise.f32 与输入等长、同采样率，残差在原采样网格计算。Hb/Hv 的实际表情控制仍属 M3。

超过 4 秒时，以 192000 样本分块，在相邻块重叠的 12000 样本上线性交叉淡化。每次前进 375 帧，复用同一 ORT 会话，按原帧索引切引导，最后一次统一重采样回原速。此处限制推理张量规模，整句 PCM 仍驻留内存。

对相同原音频运行 gas resample 到 16 kHz 并提取 AstraF0 后，可在引导文件前加 --astraf0。输入 N 个样本、采样率 R 时，此模式要求 1 + floor(ceil(N × 16000 / R) / 160) 帧。若末端取整使 16 kHz 网格恰好多一帧，校验整列后仅取 48 kHz 网格内的共同帧。没有插值、补调或整体平移。未加此选项的引导仍按 48 kHz 网格严格校验。

例如 2399 个 24 kHz 样本转换后得到 1600 个 16 kHz 样本和 4798 个 48 kHz 样本，两个网格各有 11 和 10 帧。

~~~text
gas resample clip.f32 24000 16000 clip16.f32
gas astraf0 ASTRAF0.onnx clip16.f32 0.06 pitch
gas aerosep AEROSEP.onnx clip.f32 24000 stems --astraf0 pitch/f0.f32
~~~

## 复核

tools/check_analysis.py 依次接受 gas、AstraF0 模型、libastraf0 上游 CLI、AeroSep 模型。使用独立计算的 Mel 与上游 CLI 比对音高、置信度和清浊，再用独立 STFT 和 Python ORT 比对有、无引导的分离结果。另检查阈值、错误模型、时长与错误 F0 帧数。需要 NumPy、SciPy 和 onnxruntime。成品的最终 F0 仍由 tools/check_host_render.py 独立核对。


2026-12-27 默认 Release 引擎通过 1、2、159、160、161、511、512、513 样本及 24/44.1/48 kHz 的 100 ms 前后各一采样点。三块合计 372001 样本，含最短末块。盲分离和有引导的谐波与独立 Python 结果最大绝对差分别为 6.62e−8、6.49e−8 以内，重构差均小于 4e−9。306 秒 44.1 ↔ 48 kHz 尾部信号与 SciPy 比较最大差小于 9e−8。

tools/check_analysis_render.py 依次接受 gas、AstraF0、pc-nsf 模型路径。单句和批处理在 91 × 512 样本处逐文件一致，少一、恰好和多一样本的输出控制分别为 91、91、92 帧。复用相同最终 F0 的直接渲染 WAV 一致。拒绝负数、非有限值和多一或少一帧的直接 F0。两条命令都以实际裁切点计算控制帧数。
