# M1.2 RMVPE ONNX 原生接入（首步）

日期：2026-12-26\
状态：**RMVPE ONNX 原生封装已实现并对审计参考通过；已在本机实际 MeanFlow F16 phrase2 草稿上跑出 F0/UV。它是可选诊断和旧草稿实验入口，不属于最终用户 F0 主链。TIFA 融合、空洞/气声听审不再作为主链阻塞项，真实用户曲线仍由 `render44` 直接传入 pc-nsf。**

## 1. 接口与实现

- 模型：`.local/deps/rmvpe-230917.onnx`（只读本机，输入 `waveform [batch,n_samples] float32`、标量 `threshold float32`；输出 `f0 [batch,n_frames] float32`、`uv [batch,n_frames] bool`）。本机审计 probe 认为它是 SoulX-Singer 的 RMVPE 230917（不是裸 rmvpe.oudep），见 `.local/audit/rmprobe.py/.log` 与 `.local/audit/ort/results.json`。
- 新源码 `src/rmvpe.h/.cpp`：`Rmvpe` 用原生 ORT C++ CPU ExecutionProvider 运行，`infer(waveform16k, threshold=0.03f)` 校验输入有限、输出形状 `[1,T]` 同长、f0 非负有限；返回 `f0` 与 `uv`（1=unvoiced，与 ONNX 原义一致）。
- CLI 开发入口（已编入正式 `gas` 可执行文件）：

```powershell
gas.exe rmvpe RMVPE.onnx WAVE_16K.f32 THRESHOLD OUTDIR
```

写入 `f0.f32`（float32 Hz）、`uv.u8`（0/1，1=UV），stdout 打印 samples/frames/unvoiced/wall_s。`WAVE_16K.f32` 是 mono 16 kHz raw PCM；24k草稿→16k用已实现的原生 `gas resample DRAFT24.f32 24000 16000 WAVE16.f32`（与 scipy `resample_poly(2,3)` 等价）。

## 2. 对审计参考输入的逐值验证

- 输入：`.local/audit/ort/rmvpe_input.npy`（1×88,320 float32，shape完全同 probe；已转 raw `.local/m1/rmvpe/probe-wave16.f32`），threshold=0.03。
- 参考：`.local/audit/ort/rmvpe_230917_cpu_{0,1}.npy`（旧 probe 的 CPU ORT 输出）。
- 原生 `gas rmvpe` 输出 `.local/m1/rmvpe/probe-native/{f0.f32,uv.u8}`：
  - frames 553/553；UV **553值完全相同**，unvoiced 101/101；f0 零值 101/101；范围一致（0–373.6774 Hz）
  - f0 **maxabs=0.00036621 Hz、MAE=4.346e-5 Hz**（不是逐字节相同，差异在 ORT 执行/SIMD/reduce顺序的浮点尾数，远低于音高分辨率）；wall≈0.20 s。
- 这说明原生封装的输入布局、阈值标量、输出 bool/float 类型解包、UV语义正确；不是只跑了“shape看起来对”。

## 3. 实际 MeanFlow F16 phrase2 草稿测量

- 用本机实际 `.local/mf-f16/native/all/2/draft.wav` 的24k raw（132,480样本）经原生重采样→**88,320样本 @16k**（精确2/3长度），原生 RMVPE threshold.03：
  - frames **553**，unvoiced **102**（18.4%）、voiced **451**，f0 零值102；
  - voiced f0范围 **203.481–374.115 Hz**，wall≈0.19 s；
  - 输出 `.local/m1/rmvpe/mf16-p2-native/{f0.f32,uv.u8}`，resample输入 `.local/m1/rmvpe/mf16-p2-wave16.f32`。
- 与旧 `target.json["f0"]`（50Hz×276帧，只是旧目标轴代理，不是本稿真实源域真值）做粗最近帧UV对照：代理UV 58帧、RMVPE最近帧UV51帧；一致267/276；两边都voiced217帧；代理UV但RMVPE voiced8帧；代理voiced但RMVPE UV1帧。该表只说明两者不等价，不能把代理的 UV 空洞算成 RMVPE 的错，也不能将 RMVPE 当作最终用户 F0。

## 4. 与后续的边界

- 本轮完成了可选 RMVPE 诊断入口。它不参与最终用户 F0 决策，也不替换用户曲线。已知 UV、清辅音漏声、元音头部空洞和气声对照仍可作为离线研究，但不再是主链通过条件。
- `render44` 目前仍接收外部准备的每输出帧 F0 raw；尚未把 `gas rmvpe` 结果+安全 UV 搬运自动接到 `render44` 的 F0 输入（下一步）。
- 输出 UV 1=unvoiced；在送入 pc-nsf 前必须转成 `voiced=!uv` 并采用离散搬运，不可把 uv 与 f0 混写；最终用户F0直采路径仍优先于任何估计。
- 未做8句/听审，M1.2第4项仍未勾选，目标整体仍未完成。

## 5. RMVPE 源域 F0/UV 自动接入 `render44-rmvpe`

- 新增 `render44_rmvpe`（`src/render44.h/.cpp`）和命令：

```powershell
gas.exe render44-rmvpe DRAFT24.f32 GROUPS.tsv SOURCE_SECONDS TARGET_SECONDS RMVPE.onnx PCNSF.onnx OUTDIR
```

流程：实际24k草稿→原生 `resample_audio(24000→16000)`（88,320样本）→原生 `Rmvpe.infer(threshold=.03)`（553帧、100Hz网格）→`voiced=!uv`（1=unvoiced转0/1 voiced）→`warp_f0_uv_safe(..., source_rate=100, out_frames=476, out_rate=44100/512)`，即同一 `WarpPlan` 离散搬运UV/安全插值F0→作为 `render44` 的 F0 输入→原生 fine-Mel/Warp/pc-nsf/crop 输出。

实际 F16 phrase2 运行：

```text
render44-rmvpe draft=132480 x44=243432 fine_frames=1901 out_frames=476
                 raw_samples=243712 crop_samples=243432 warnings=0 wall_s≈4.34
rmvpe_frames=553 rmvpe_unvoiced=102   (源 voiced=451)
out_voiced=392 out_nonzero_f0=392     (目标476帧；voiced/f0>0 0个不一致)
out f0 voiced范围 203.487–373.956 Hz
```

- 产物在 `.local/m1/warp/render44/native-render44-rmvpe/`：`rmvpe_f0_source.f32`、`rmvpe_uv_source.u8`（1=UV）、`f0.f32`（目标轴476帧 Hz）、`warped_voiced.u8`（1=voiced）、`rmvpe_meta.json`，以及 render44 的 `x44/fine_mel/warped_mel/waveform*/render44.wav/metadata.json`。
- 最终 crop 波形全 finite，243,432样本，RMS0.110922、maxabs0.446284。用 `gas align gpu` 测输出 `render44.wav` 的 TIFA 9个V：`[.98,1.18,1.44,1.82,2.19,2.76,3.29,3.57,4.07]`；对目标B平均绝对误差 **4.444ms、最大10.0ms、±20ms命中9/9**，agreement .999897/confidence .667575/determinacy .942354/monotonicity .970682。文件 `align/native_rmvpe.{tsv,json}`。
  - 相比之前用旧target F0代理的 `render44` safe 版本（mean4.444ms/max30ms、±20ms 8/9），这次是**本草稿 RMVPE 实测源F0/UV**经同一W自动搬运后有9/9拍点命中；但这是 TIFA 对时/对位读数，不是音质、UV空洞或“气声/漏声”听审证据，不能宣称目标最终F0应被覆盖。
  - 若将来给 OpenUtau 最终用户F0，仍应走 `render44` 的外部F0直采路径或 native函数 `sample_final_f0`，不能被本RMVPE估计替换；该实际用户曲线对拍未做。

### 仍未完成（本轮后）

- RMVPE与TIFA边界的融合规则、已知UV逐句定量、元音头部空洞/清辅音漏声/气声能量和听审；
- 最终用户F0真实曲线直采、8句/整曲/累计漂移、正式CLI参数契约与异常样例；
- 本轮完成了“实际草稿RMVPE→同一W→原生声码器”的端到端接线，M1.2第4项仍未整体勾选，整个目标未完成。
