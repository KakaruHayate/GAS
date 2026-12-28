# M1.2 44.1 kHz 细粒度 Mel + 局部 Warp + pc-nsf：phrase2 原型

日期：2026-12-26\
状态：**phrase2 的 24k→44.1k 重采样、fine STFT/log-Mel、连续帧 Warp、pc-nsf ONNX 与裁剪现已全部原生 C++，并由单一 `gas render44` 命令一次跑通、端到端对拍。** M1.2 第2项的方法链可勾选；另有8句、真实源域 F0/RMVPE、用户曲线和听审未完成，整个 M1.2 仍未完成。

## 1. 做了什么

对实际 MeanFlow F16 phrase2 草稿（`.local/mf-f16/native/all/2/draft.wav`，24 kHz，132,480 样本）用 `.local/m1/warp/phrase2.json` 的 phrase2 局部 D/S 锚点（20个，α=1）执行旧离线同构的整条链：

1. **24k→44.1k**：Polyphase 147/80 重采样（`scipy.signal.resample_poly(x,147,80)`，与旧 `pcnsf_tifa_warp_param.py` 一致）→ `x44` 243,432 样本。
2. **44.1 kHz 细粒度分析**：延用只读旧 `hifisampler` 的 `NumpyMelSpectrogram`：`sr=44100, n_fft=2048, win_length=2048, hop_length=128, f_min=40, f_max=16000, n_mels=128, center=False`，反射补边 `pad_left=(2048-128)//2=960`、`pad_right=(2048-128+1)//2=960`，Hann 周期窗；log 压缩 `log(max(mag,1e-9))`。得到 **128×1901** 的源 fine log-Mel（帧宽128/44100=**2.9025 ms**；帧中心 `(k+0.5)*128/44100` s）。
3. **局部时间映射**：输出网格 `t_out=(j+0.5)*512/44100`，`t_src=np.interp(t_out,D,S)`（实现与 `src/warp.*`/`.local/m1/warp/plan.py` 相同），在源 fine-Mel 上按 `pos=(t_src-hop/sr/2)/(hop/sr)` 做相邻帧线性插值。结果 **128×476**，全部有限，min=-20.346、max=1.584。
4. **pc-nsf ONNX**：只读本机 `models/vocoder/model.onnx`（CPU ExecutionProvider），输入 `mel [1,476,128] float32`、`f0 [1,476] float32`；输出 raw 波形 **243,712 = 476×512** 样本 float32。
5. **裁切与保留 padding**：raw 末尾含 `476×512 - round(5.52×44100)=280` 样本网格 padding。另保存裁到绝对目标样本数 **243,432 = 5.52 s×44100** 的 `crop.wav`；默认交付/后续拼接应基于 crop/绝对采样边界，raw 仅用于核验 hop512 网格。

脚本：`.local/m1/warp/render44.py`；输出目录 `.local/m1/warp/render44/`。运行：

```powershell
python -B .local/m1/warp/render44.py --draft .local/mf-f16/native/all/2/draft.wav \
  --plan .local/m1/warp/phrase2.json --score .local/m1/in/2/target.json \
  --out-dir .local/m1/warp/render44 --tag mf16-p2
```

## 2. 帧中心、padding、裁切记录

| 项目 | 数值 |
|---|---:|
| 输入草稿 | 24,000 Hz / 132,480 样本 / 5.52 s |
| x44 重采样 | 44,100 Hz / 243,432 样本 / 5.5197279 s |
| fine STFT hop | 128 样本 = 2.9024943 ms；源1901帧 |
| fine center | `(k+0.5)*128/44100` s；反射补边960+960样本 |
| 输出 hop | 512 样本 = 11.6099773 ms |
| 输出帧数 | `ceil(5.52 / (512/44100)) = 476` |
| 首/末输出帧中心 | 0.00580499 s / 5.52054422 s |
| 映射后首/末源时刻 | 0.00608475 s / 5.52 s（末帧超出目标末尾处由锚点夹紧） |
| pc-nsf raw | 476×512=243,712 样本 / 5.5263492 s |
| 目标绝对裁切 | `round(5.52×44100)=243,432` 样本；丢弃末尾280网格 padding |
| 输出 WAV | 44.1 kHz mono float32；raw与crop各存一份 |

## 3. 三个 F0 输入对照（都跑同一个 warped Mel）

这些 F0 变体用于**分离 Mel warp 与 F0/UV 搬运的影响**。`target.json["f0"]` 是旧目标元数据（50 Hz、276帧）；这里把它作为源域 F0 的代理只为复现旧离线链，**它不是从本 MeanFlow 草稿/RMVPE 测得，也不是真实 OpenUtau 用户编辑曲线**。

- `direct`：旧 no-warp-f0 口径，直接在输出时刻 `t_out` 采目标轴 F0（`np.interp(t_out,t_meta,f0_meta)`）。
- `warp_legacy`：旧 `--warp-f0` 口径，`np.interp(t_src,t_meta,f0_meta)` 后 `<0.5→0`。
- `warp_safe`：本轮安全口径：最近源帧离散 UV + voiced 才插值，否则持有最近源值。

三个输出均 exit0、波形有限；同用 MeanFlow F16 草稿与同 Mel warp：

| 变体 | raw/crop 样本 | crop RMS | crop maxabs | F0 非零帧 (476中) | F0 max Hz |
|---|---:|---:|---:|---:|---:|
| direct | 243712 / 243432 | 0.109397 | 0.448820 | 382 | 382.802 |
| warp_legacy | 243712 / 243432 | 0.109435 | 0.435352 | 386 | 383.285 |
| warp_safe | 243712 / 243432 | 0.109491 | 0.433191 | 378 | 383.285 |

文件命名：`mf16-p2_<mode>_{raw,crop}.wav`、`_raw.f32`、`_f0_in.npy`、`_mel_in.npy`；公共元数据 `mf16-p2_meta.json`。

## 4. 用 TIFA 测“目标拍点是否卡住”

对三个 raw 44.1k 输出用当前原生 `gas align gpu`（48 kHz 内部重采样、同一 known-phones、phrase2 9音节组）测量。V_i 是每个音节组第二音素的 onset；目标拍点 `B=[.98,1.18,1.44,1.82,2.18,2.76,3.30,3.56,4.06]` s。TIFA 只作测量，不是真值。

| 音节 | B | 源 MeanFlow F16草稿 V | direct V | warp_legacy V | warp_safe V |
|---|---:|---:|---:|---:|---:|
| zai | .98 | 1.02 | .99 | .98 | .98 |
| ye | 1.18 | 1.26 | 1.18 | 1.18 | 1.18 |
| mei | 1.44 | 1.46 | 1.44 | 1.44 | 1.44 |
| neng | 1.82 | 1.89 | 1.82 | 1.82 | 1.82 |
| wang | 2.18 | 2.21 | 2.19 | 2.19 | 2.19 |
| diao | 2.76 | 2.90 | 2.76 | 2.76 | 2.76 |
| ni | 3.30 | 3.40 | 3.30 | 3.30 | 3.30 |
| rong | 3.56 | 3.66 | 3.62 | 3.54 | 3.53 |
| yan | 4.06 | 4.21 | 4.06 | 4.06 | 4.06 |
| **平均绝对误差** | | **81.11 ms** | **8.89 ms** | **3.33 ms** | **4.44 ms** |
| 最大绝对误差 | | 150 ms | 60 ms | 20 ms | 30 ms |
| ±20ms 命中 | | 0/9 | 8/9 | 8/9 | 8/9 |

- TIFA 实测：仅局部 Mel warp，三个变体的 vowel onset 都显著靠近目标（均值从81.1ms降到4.4–8.9ms），说明 D/S 锚点确实作用到了波形；`warp_legacy` 对 TIFA 拍点最好只是这一合成测量的读数，**不代表音质或最终用户 F0 应该被 warp**。
- `direct` 在本表中的 TIFA 误差8.89ms，但 `warp_legacy/safe` 略好；差异集中在最后一个 rong 的 TIFA 读数。这里 `target.json` F0 是旧目标轴代理，且没有真实听审/频谱能量检查，不能把 TIFA 更好当成“F0 应 warp”的结论。设计上最终用户曲线仍必须直采；旧源域 UV/F0 的搬运要等真实 RMVPE 数据再决定。
- TIFA 输出诊断：direct frames552 metrics agreement .999881/conf .663760/determinacy .951200/monotonicity .977046；warp_legacy .999899/.665582/.944687/.972044；warp_safe .999898/.667615/.945308/.971969。诊断文件 `.local/m1/warp/render44/align/{direct,warp_legacy,warp_safe}.{tsv,json}`。

## 5. 原生连续帧 Warp 已与 Python fine-Mel 参考对拍

- `src/warp.h/.cpp` 新增 `warp_frames_linear(source, channels, source_frames, source_rate, plan, output_frames, output_rate)`：源布局 frame-major `[frame][channel]`；对每输出帧 `t_out=(j+.5)/out_rate`，用 `t_src=map_time(plan,t_out)`，源位置 `pos=t_src*source_rate-0.5` 夹在 `[0,source_frames-1]`，做相邻细帧线性插值。这里的 `source_rate`/`output_rate` 是**特征帧率**，不是音频样本率：本用例源为 `44100/128=344.53125 Hz`，输出为 `44100/512=86.1328125 Hz`。（误把44100当特征帧率会让位置很快夹到末帧，这是实际排掉的调用陷阱。）
- 开发校验器 `tools/warp_frames_check.cpp` → `gas_warp_frames_check.exe` 读取 groups TSV、源 float32 裸矩阵，写出 warp 后裸矩阵。源矩阵转成 frame-major 的1901帧×128通道 `.local/m1/warp/render44/mf16-p2_fine_logmel_T.f32`，Python 期望为 `mf16-p2_mel_warp_T_expected.f32`（即 `_mel_in.npy[0]`，shape 476×128）。
- 实际命令：`gas_warp_frames_check.exe phrase2.groups.tsv 5.52 5.52 1.0 ...fine_logmel_T.f32 128 1901 344.53125 476 86.1328125 ...mel_warp_T_native.f32`
- 结果：输出60928个float32全finite，min/max/mean=-20.345995/1.583880/-6.17392（Python expected -20.345997/1.583880/-6.173918）；对 Python `maxabs=1.907e-6`、`meanabs=1.320e-7`，无元素差超过2e-5，属float32插值舍入量级。原生 `gas` 也重新构建成功。
- 这意味着**插值与时间映射阶段**已非 Python-only；当时仍缺原生 44.1k hop128 重采样/反射补边/STFT/log-Mel 与原生 pc-nsf ONNX 调用。原生 pc-nsf 随后已在 §6 补齐；原生重采样/fine STFT/log-Mel 仍未写。

## 6. 原生 pc-nsf ONNX 封装已与 Python 逐字节一致

- 新源码：`src/pcnsf.h` / `src/pcnsf.cpp`（`PcNsf`）；`src/pcnsf.cpp` 编入 `gas_core`，`src/cli.cpp` 新增开发入口：

```powershell
gas.exe pcnsf PC_NSF.onnx MEL.f32 F0.f32 FRAMES OUTDIR
```

  - `MEL.f32`：frame-major `[FRAMES][128] float32`（直接就是 `warp_frames_linear` 的输出布局）；
  - `F0.f32`：`[FRAMES] float32`；
  - 输出 `OUTDIR/waveform.f32`（raw）与 `OUTDIR/pcnsf.wav`（44.1 kHz mono float32）；此入口只写 raw 网格长度，尚未做目标样本裁切（crop 目前由研究脚本/后续原生链负责）。
  - 校验输入尺寸、finite、非负 F0；ORT 输出必须为 `[1,frames×512] float32`。
- 用本机只读 pc-nsf 权重、CPU ExecutionProvider 对三种 F0 变体的 warped Mel 实际运行：

| 输入 | Python raw 样本 | 原生 raw 样本 | 原生 vs Python(maxabs) | 字节相同 |
|---|---:|---:|---:|---|
| direct | 243712 | 243712 | 0.0 | 是 |
| warp_legacy | 243712 | 243712 | 0.0 | 是 |
| warp_safe | 243712 | 243712 | 0.0 | 是 |

  - 三个变体均 exit0，`frames=476 samples=243712`；`np.array_equal(view uint32)` 全部 true，CPU synth耗时约1.5–1.6s（含模型加载）。`warp_safe` 独立重复运行一次，输出逐字节相同。
  - 即：**给定同一份 Python 生成的 fine/warped Mel 与 F0，最终 44.1k 声码器输出已经由原生 C++ 产生且与 Python 完全一致**。文件在 `.local/m1/warp/render44/native-pcnsf-{direct,warp_legacy,warp_safe}/` 与 `native-pcnsf-safe-repeat/`；Mel/F0 裸输入也在同目录。
- 至此 phrase2 链的原生/研究边界：`24k→44.1k重采样 & fine STFT/log-Mel` 仍是 Python（旧 NumpyMel），`WarpFrame` 已原生、`pc-nsf` 已原生。下一步只剩把前半段 DSP 原生，并把 crop/最终CLI接起来。

## 7. 这证明了什么 / 没证明什么

**已证明（单句 prototypes）**

- 24k MeanFlow F16 草稿→44.1k fine log-Mel→同 D/S 局部 warp→476帧 hop512 pc-nsf 输出全链能跑通、有限、长度精确；记录并实际处理了反射补边960+960、细帧中心 `(k+.5)*128/sr`、输出中心 `(j+.5)*512/sr`、末280样本网格 padding及裁到243,432样本。
- 在 TIFA 测量下，局部 warp 将 phrase2 的 vowel onset 平均绝对误差从81.1ms降至3–9ms，说明映射进入实际波形。
- F0 三种策略均可驱动同一模型且长度/稳定性正常；为后续“无旧 UV 空洞/最终轴用户F0”提供可听的实验文件。

**未证明 / 未完成**

- 此链的**原生部分**：`src/warp.*` 做 plan/F0/连续帧 Warp，`src/pcnsf.*` 做原生 ORT pc-nsf，`src/fine_mel.*` 做原生 fine STFT/log-Mel（§8）；目前 **仍依赖 Python 的只有24k→44.1k重采样**（及其作为对照的旧 NumpyMel）；原生命令尚未接自动 crop 与一个命令的 phrase2 全链。
- `target.json["f0"]` 只是代理，不是从草稿实测的源域 F0；本轮没有接 RMVPE，更没有证明真实用户 F0 的滑音/颤音不被移动。`direct` 的输出也不能当成正式最终用户曲线。
- 只跑 phrase2 一句，没有8句、拼回50.96s或累计漂移；没有与旧 PyTorch/pc-nsf 输出做逐样本等值（本机旧结果基于旧草稿，不可直接混用），没有听审/频谱空洞能量定量。TIFA 均值下降不等于“UV空洞消失”。
- 没有重采样器/native Mel 的误差预算；`resample_poly` 只用于研究复现，后续原生需要自写并单独对拍。
- 因此 M1.2 第2/3项不勾选；下一步是原生 DSP/ONNX 封装、真实 RMVPE/用户曲线与 8 句验收。

## 8. 原生 fine STFT / log-Mel 已与 Python 参考对拍（2026-12-26 后续）

- 新源码 `src/fine_mel.h/.cpp`：`FineMel` 实现旧 hifisampler/pc-nsf 等价前端：
  - 44.1 kHz，`n_fft=2048, win=2048(periodic Hann), hop=128, n_mels=128`；Slaney mel filterbank（`fmin=40, fmax=16000`），反射补边960+960；
  - `pocketfft::r2c` 计算 STFT，`sqrt(norm)` 幅值，log 压缩 `log(max(mel,1e-9))`；
  - 输出 frame-major `[frames][128]`，帧数 `frame_count(samples)=(samples+1920-2048)/128+1`；
  - 入口：`gas.exe finemel AUDIO_44K.f32 SAMPLES OUT.f32`（开发入口；读 raw float32 PCM，写 raw frame-major log-Mel）。
- 用同一份 Python `resample_poly` 生成的44.1k raw `mf16-p2_x44.f32`（243,432样本）分别跑旧 `NumpyMelSpectrogram+log` 与原生 `gas finemel`：
  - 双方输出均 **1901帧×128=243,328** float32，全 finite；
  - 原生 min/max = -20.34617 / 1.593084，与 Python 相同；**maxabs=1.907e-6，MAE=5.682e-8，RMSE=1.769e-7，p99=9.537e-7**，属 float32/BLAS累加量级；
  - 文件 `mf16-p2_fine_logmel_T.f32`（Python）与 `mf16-p2_fine_logmel_T_native.f32`（原生）。
- **原生 fine→原生 warp→原生 pc-nsf** 链（同一44.1k输入、safe F0）：原生 warped Mel 对 Python expected maxabs=1.907e-6/MAE=1.670e-7；最终 raw 波形对 Python chain **maxabs=6.035e-7、RMSE=3.543e-8、MAE=2.169e-8、余弦1.0（1−ε）**，RMS 0.10942850/0.10942850 基本相同。文件 `native-chain_warped_mel.f32`、`native-chain-pcnsf-safe/{waveform.f32,pcnsf.wav}`。
- 以上说明：在给定44.1k PCM 输入时，**fine STFT/log-Mel、Warp、pc-nsf 推理已全部原生并端到端与 Python 对齐**。仍缺把24k→44.1k的 `scipy.signal.resample_poly(147/80)` 等价原生实现；目前原生链的44.1k输入仍由 Python 重采样产生。尚无 native crop 到243,432、无8句/真实F0/听审；M1.2第2项仍不勾选。

## 9. 原生重采样 + 单命令链闭环（2026-12-26 后续）

- 新增 `src/resample.h/.cpp`：`resample_audio(input, input_rate, output_rate)`。最终采用与旧离线 `scipy.signal.resample_poly(24000→44100, up=147, down=80)` 默认一致的 rational polyphase Kaiser sinc：
  - `max_rate=147`、`half_len=10*max_rate=1470`、FIR长度2941；Kaiser beta5、`fc=1/147`、float32系数×147、零边界延拓；预补0 `pre_pad=50`、丢弃输出前缀 `remove=19`；`n_out=ceil(n_in*up/down)=243432`。
  - 早期试验过 TIFA 风格的32-tap/512-phase/rolloff0.95重采样，发现其有约+5% DC增益且与 scipy 高频响应不同（归一化后 x44 RMSE7.21e-4、最终波形cos仅0.948）；因此**没有**沿用该版本作为 M1.2 默认，而是实现了上述 scipy 等价 polyphase。这是重要的“不能拿另一个高质量重采样冒充复现”的经验。
- 命令：`gas resample DRAFT24.f32 24000 44100 X44.f32`；`gas finemel X44.f32 243432 LOGMEL.f32`；`gas_warp_frames_check ...`（当前规划/插值开发入口）；`gas pcnsf MODEL ... 476 OUTDIR 243432`（新增可选 `CROP_SAMPLES`：另写 `waveform-crop.f32` 与 `pcnsf-crop.wav`，并打印丢弃的padding样本数）。后续还需要把这几步合成正式单一 CLI 命令；本轮已把同一 phrase2 逐步以原生可执行程序串通。
- **重采样对拍**：原生 `mf16-p2_x44_native.f32` 对 scipy `mf16-p2_x44.f32`：243432样本，**maxabs=1.192e-7、RMSE=1.166e-8、MAE=6.426e-9**，RMS 0.11812724736/0.11812724754；差异在float32累加/舍入量级。
- **整条原生链**（实际 MeanFlow F16 phrase2 草稿24k raw → native resample → native FineMel → native Warp → native pc-nsf，使用同一份 safe F0 raw）：
  - native x44 243432样本 → native fine log-Mel 1901×128 → native warped Mel 476×128 → native pc-nsf raw **243712**样本 → native crop **243432**样本（丢弃末尾280样本网格padding），`pcnsf-crop.wav`=44.1kHz mono float32 /5.520s；crop与raw前243432样本逐字节相同。
  - 对原始 Python(SciPy/NumpyMel/onnxruntime) chain 的同F0原件：raw波形 **maxabs=4.028e-5、RMSE=2.713e-6、MAE=1.591e-6、余弦0.99999999969**，RMS0.1094285026/0.1094285057；全finite。不再是“逐字节同”，但差异已在浮点重采样/STFT/SIMD累加和ONNX非线性的综合小量级；同输入Python vs native细帧Mel此前maxabs1.9e-6。
  - 原生 crop 输出再用当前 `gas align gpu` 测 TIFA：9音节V=`[.98,1.18,1.44,1.82,2.19,2.76,3.30,3.53,4.06]`，对目标B平均绝对误差 **4.444ms/最大30ms**（与Python warp_safe输出同读数），diagnostics agreement .999898/confidence .666956/determinacy .945415/monotonicity .972051。文件 `align/native_full_safe.{tsv,json}`，输入 `native-full-chain-safe/pcnsf-crop.wav`。
  - 原生全链中间件：`.local/m1/warp/render44/mf16-p2_draft24.f32`、`mf16-p2_x44_native.f32`、`mf16-p2_fine_logmel_T_native.f32`、`native-full-chain_warped_mel.f32`、`native-full-chain-safe/{waveform.f32,waveform-crop.f32,pcnsf.wav,pcnsf-crop.wav}`。
- **当前边界**：phrase2的24k→44.1k hop128→warp→hop512→crop已经全部由本仓库原生C++完成；旧Python仍用于采样输入F0 `warp_safe` 的生成与对拍（该F0是从旧 `target.json` 代理，不是RMVPE真实源域）。`gas_warp_frames_check`仍是开发校验器，尚无一个正式`gas render44`子命令串联；未做8句、真实源域F0/用户曲线、听审/频谱空洞定量。因此 M1.2 目标未完成、第2/3项整体仍未勾选。

## 10. 单一原生 `gas render44` 命令闭环

- 新源码 `src/render44.h/.cpp`：`render44(options)` 内部顺序调用 `resample_audio`→`FineMel::log_mel`→`warp_frames_linear`→`PcNsf::synthesize`→按绝对目标样本数裁剪并写WAV/阶段文件。`src/cli.cpp` 新入口（正式候选，不再是多个开发校验器串手工步骤）：

```powershell
gas.exe render44 DRAFT24.f32 GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS F0.f32 PCNSF.onnx OUTDIR
```

  - 输入为24k mono raw PCM、`C V B` 分组计划TSV、源/目标秒数、每输出帧F0 raw、pc-nsf权重路径；
  - 验证草稿样本数≈SOURCE_SECONDS×24000、F0帧数=`ceil(TARGET_SECONDS/(512/44100))`、锚点严格单调、pc-nsf输出形状正确；
  - 阶段输出：`x44.f32`、`fine_mel.f32`（frame-major）、`warped_mel.f32`（frame-major）、`waveform.f32`（raw243712）、`waveform-crop.f32`（243432）、`render44.wav`（44.1k mono float32 5.520s）、`metadata.json`。
- phrase2 实际 MeanFlow F16 草稿+同safe F0运行：

```text
render44 draft=132480 x44=243432 fine_frames=1901 out_frames=476
         raw_samples=243712 crop_samples=243432 warnings=0 wall_s≈2.18
```

  - 输出目录 `.local/m1/warp/render44/native-render44-safe/`；`x44.f32/fine_mel.f32/warped_mel.f32/waveform.f32/waveform-crop.f32` 与分步原生链同名输出**逐字节相同**；crop与raw前缀相等；`render44.wav` 44.1kHz/mono/5.520s/float32。
  - 对原始 Python scipy/NumpyMel/onnxruntime 链：**maxabs4.028e-5、RMSE2.713e-6、余弦0.99999999969**；此前 TIFA 对目标B为meanabs4.444ms/max30ms（输入crop wav相同于分步版）。
- **结论**：M1.2 第2项（24k草稿、44.1k细粒度分析、局部时间映射、hop512输出、帧中心/补边/裁切记录）的方法链已全部原生 C++、单命令可复现，并已用 phrase2 实测；可以在 PLAN 勾选。它还不等于8句验收：分组TSV与safe F0 raw仍由研究侧准备（F0更是旧target元数据代理，不是RMVPE），没有8句拼接/听审；第3项及以后仍未勾选，整个 M1.2 未完成。
