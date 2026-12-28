# MeanFlow 原生推理接入报告

日期：2026-12-25\
参考：`mureka-sampler\out\analysis\meanflow\REPORT.md`（权重对比、4 步实测）\
权重：`..\SoulX-Singer\pretrained_models\SoulX-Singer\model-mf.pt`，SHA-256 `99a8e26efce24b75bca9dcebe3455841d478643da7da0290a903c3cca5fa5d61`

## 1. 结论

- GGML SoulX-Singer 现在能加载 **MeanFlow checkpoint**（GGUF v2）并做原生推理。F32 原型在短语 2 上逐值对过 Loxi Studio engine 的 PyTorch MeanFlow 参考：1/2/4/8 步、CPU 与 Vulkan/DirectML 全部通过；另对全部 8 句（183–391 帧）做了 4 步核对。最终 Mel 最大绝对误差 ≤ 7.5e-5，首步 velocity ≤ 2.4e-5（DiT-only replay 口径）。
- MeanFlow 推理按蒸馏定义工作：`cfg` 必须为 0，只有一个带条件的分支，步数只允许 1/2/4/8；默认 4 步。没有负分支、CFG rescale 或 CacheDIT。
- **CacheDIT（FnB0）已从推理代码删除**：`src/dit.cpp` 不再有缓存分支/residual/`cachedit` 参数，`--cachedit` 直接报错；`--no-cachedit` 仅作为旧脚本的兼容空操作保留。旧 CFM 原型路径仍可用于冻结夹具回归（`--steps 32 --cfg 3`），不是产品路线。
- 设置 UI 原型的默认步数改为 4，只接受 1/2/4/8；旧 `cachedit` 键仍被忽略。

## 2. 模型导出

工具：`tools/export_score.py`。对含 `cfm_decoder.model.diff_estimator.interval.weight` 的 state_dict 自动写 GGUF v2，并把 `interval.weight` 作为 `dit.interval.weight` 导出；旧 checkpoint 保持 v1。

| 文件（`.local/mf/models`） | 大小（字节） | SHA-256 | 说明 |
|---|---:|---|---|
| `dit-f32.gguf` | 1,774,469,024 | `78d6736faa0e709420cf49e217c568d5f578d766de14aa3d9b2460f18390f715` | `gas-dit.version=2`，195 个 F32 tensor |
| `condition.onnx` | 26,230,782 | `6dc7e244f1a2f4917b571de863a512102efd8cdee43758f08545df2d506fe3e0` | 重导出；metadata digest = model-mf 的 SHA-256 |
| `vocos.onnx` | 1,020,288,025 | `2976bb8f05a6216e72de8bf31ba9af6ab50e397097a499e773a0932c19cd53bf` | 与旧模型目录的 Vocos 逐字节相同 |
| `mel_basis.f32` / `hann_window.f32` | 492,032 / 7,680 | `6727689c…` / `3a8d9fac…` | 与源 checkpoint 一致 |
| `phone_set.json` | 44,629 | — | `..\SoulX-Singer` 的版本（与 Loxi engine 同哈希）；解析后的 2,820 项列表与 `_soulx_research/SoulX-Singer-latest` 逐项相同，仅文件格式不同 |

导出后独立回读核对（`gguf.GGUFReader`）：

- 195 个 tensor：194 个原 DiT tensor 全部与旧 CFM GGUF 不同（最大差 0.04564），`dit.interval.weight` (1024,1024, F32) 与 `model-mf.pt` state_dict **逐值相等**、无 bias；
- `condition.onnx` 的 `gas-dit.checkpoint_sha256` 为 model-mf 的 digest，满足 `Score` 的配对检查；
- `vocos.onnx` 未改。

导出命令（在本机执行）：

```powershell
python -B tools\export_score.py `
  ..\SoulX-Singer\pretrained_models\SoulX-Singer\model-mf.pt `
  .local\mf\models --soulx ..\SoulX-Singer
```

旧 CFM 模型目录 `.local/m1/models` 未覆盖，保留作冻结回归。

## 3. 推理实现

`src/model.cpp`：GGUF v1/v2 都接受；v2 必须有 195 个 tensor 并校验 `interval.weight` 形状。`Model::meanflow()` 标识变体。

`src/dit.cpp` 的 MeanFlow 分支：

1. `emb = SinusoidalPosEmb(hidden=1024)`（与 Loxi `DiffLlama.diff_step_embedding` 相同）。每个块的自适应 norm 使用
   `step = diff_step_mlp(emb(t)) + interval(emb(h) - emb(0))`。`emb(0)` 的 sin 半区为 0、cos 半区为 1；`interval` 是无 bias 的 1024×1024 线性层（`ggml_mul_mat` + F32 精度）。
2. 只建一个正分支（prompt + target 联合，`condition` 由 ONNX 条件图给出）。`prompt_mel` 帧不更新。
3. 设 `h = 1/N`，对 `i=0..N-1`：`t = i*h`，把 `(t,h)` 送入估计器，得到 `v` 后
   `x_target += v_target * h`（FP32）。这与 Loxi `FlowMatchingTransformer.reverse_diffusion` 的 MeanFlow 分支逐运算对应。
4. 合法步数仅 `1,2,4,8`，`cfg` 仅 `0`；其他值报错。无负分支、无 `negative_flow.f32` 输出。

`src/cli.cpp`：

- `draft/score/first/replay` 均接受 `--steps/--cfg/--seed`。
- MeanFlow 模型下未显式指定时默认 `steps=4`、`cfg=0`；旧 CFM 模型默认仍是 32/3。
- `--cachedit` → `gas: CacheDIT has been removed`；`--no-cachedit` 被接受但只打印失用提示，从未开启任何缓存路径。
- stdout 增加 `variant=meanflow|cfm` 与 `dit_steps=`，删除 `cache_full/cache_cached`。
- MeanFlow 下 `positive_flow.f32` 是第一步的完整序列 velocity（形状同旧 CFM 的 positive_flow，包含 prompt 帧）；不写 `negative_flow.f32`。

`ui/Gas.Settings`：默认 Steps=4，合法值 1/2/4/8；`ui/README.md` 同步。旧 `settings.ini` 中的 `cachedit` 键不会被读取；若旧步骤不在 1/2/4/8，CLI 会报错提示。

## 4. 对拍方法与结果

参考脚本 `.local/mf/reference.py`：在 CPU、FP32 下加载 Loxi engine 的 `model-mf.pt`（`torch 2.12.1+cu130`），直接用 `.local/m1/in/2` 中冻结的 `prompt_mel.f32`、`condition.f32`、`noise.f32`：

- DiT 参考：手写 MeanFlow 循环逐值等于引擎公开方法 `reverse_diffusion(..., cfg=0)`（1/2/4/8 步 `maxabs = 0.0`），且引擎对 `(32,3)`、`(3,0)`、`(4,1)` 正确拒绝。
- 完整参考：Loxi `model.infer(control="score")`，把 `torch.randn` 替换为冻结的官方 phrase2 噪声，记录首步 velocity、prompt Mel、condition、最终 Mel 与 PCM。
- 产物：`.local/mf/golden/phrase2/manifest.json`（含所有数组 SHA-256）。

原生侧用 `.local/mf/validate.py` 跑 `replay`（DiT-only，直接读存档 `condition/prompt_mel/noise`）和 `draft`（完整前端 + 条件 + DiT + Vocos，输入目录的 `noise.f32` 生效）。结果在 `.local/mf/validation.json`、各日志在 `.local/mf/native/`。

### 4.1 DiT-only replay 对 PyTorch MeanFlow（最大绝对误差）

| 设备 / 步数 | 1 | 2 | 4 | 8 |
|---|---:|---:|---:|---:|
| CPU 终 Mel | 1.74e-5 | 1.68e-5 | 1.96e-5 | 1.92e-5 |
| CPU 首步 velocity | 1.74e-5 | 1.82e-5 | 1.96e-5 | 2.39e-5 |
| GPU 终 Mel | 1.41e-5 | 2.51e-5 | 6.46e-5 | 1.60e-5 |
| GPU 首步 velocity | 1.41e-5 | 1.19e-5 | 1.19e-5 | 1.14e-5 |

CPU = GGML CPU；GPU = Vulkan DiT + DirectML condition/Vocos（RTX 2070）。所有数组有限，余弦 1.000000000。Mel 的平均绝对误差约 1.0e-6。

### 4.2 完整 `draft` 对 PyTorch 完整参考（最大绝对误差）

| 设备 / 步数 | 终 Mel | PCM | 首步 velocity | prompt Mel | condition |
|---|---:|---:|---:|---:|---:|
| CPU 1 | 1.82e-5 | 1.87e-3 | 1.82e-5 | 2.67e-5 | 1.43e-6 |
| CPU 2 | 1.79e-5 | 9.88e-4 | 1.86e-5 | 2.67e-5 | 1.43e-6 |
| CPU 4 | 1.89e-5 | 1.62e-3 | 2.24e-5 | 2.67e-5 | 1.43e-6 |
| CPU 8 | 2.03e-5 | 7.58e-4 | 2.35e-5 | 2.67e-5 | 1.43e-6 |
| GPU 1 | 1.31e-5 | 1.02e-3 | 1.31e-5 | 2.67e-5 | 1.91e-6 |
| GPU 2 | 2.92e-5 | 9.15e-4 | 1.29e-5 | 2.67e-5 | 1.91e-6 |
| GPU 4 | 7.48e-5 | 1.13e-3 | 1.01e-5 | 2.67e-5 | 1.91e-6 |
| GPU 8 | 1.55e-5 | 3.01e-3 | 1.01e-5 | 2.67e-5 | 1.91e-6 |

完整链路的 prompt Mel 来自原生前端，与 Loxi `DataProcessor` 有约 2.7e-5 的差异；该差异经 DiT 与 Vocos 放大后是 PCM 最大 1e-3 量级（PCM 峰值约 0.47–0.49，PCM 平均绝对误差约 1–3e-5）的主因。DiT-only 表已经把权重/调度误差单独隔离出来。

### 4.3 旧 CFM 回归与拒绝用例

- `replay cpu .local/m1/models --steps 32 --cfg 3 --no-cachedit` 对 `.local/golden/phrase2/official-fp32`：Mel 5.70e-5、PCM 2.96e-4、positive_flow 8.64e-6、negative_flow 4.77e-6。**CPU 上**旧 CFM 数值路径未被 MeanFlow 改动破坏。
- **GPU 旧 CFM 重复性（限制项，非 MeanFlow 回归）**：最终构建的 8 句 + repeat 复测（`.local/mf/cfm-recheck.json`）仍有 `all_identical:false`：句 1/3/4/5/6/7/8 与 repeat 逐字节等于旧 `mainline-recheck`，同进程第一次调用（句 2）相对旧版 Mel maxabs 2.40e-4、PCM maxabs 1.07e-4，而条件与首步正负 flow 完全一致。把时间特征计算改回原 CFM 的内联循环后，4 步 `cfg=3` 连续 6 次、以及 32 步单次，均与原 CFM 二进制的输出逐字节相同，但 8 句同进程首句仍有上述余差，完全确定性未达成。**关键证据：该缺陷在 MeanFlow 改动之前就存在**——16:58 的旧二进制 `.local/m1/run/gas.exe` 对同一输入 32 步同进程两次，Mel maxabs 达 0.88759（`.local/m1/legacy-bin-test/{a,b}`）。因此这是旧 CFM GPU/Vulkan 路径原有的时序敏感限制，不是 MeanFlow 接入引入的回归。CPU CFM 重复逐字节相同且对 golden 通过；GPU MeanFlow 的 `replay-gpu-4` 与 `mffinal-1..5` 共 6 次 Mel 哈希全部相同。旧 CFM 只是冻结夹具回归路径，MeanFlow 主线（F32、CPU/Vulkan、1/2/4/8 步与八句 4 步）不受影响。详见 `.local/mf/STATUS.md`。
- MeanFlow 模型上 `cfg=3`、`steps=32`、`steps=3` 均报错退出；`--cachedit` 报 `CacheDIT has been removed`（见 `.local/mf/native/reject-*.log`）。

### 4.4 耗时（单轮实测，含并行会话负载噪声）

`dit_s`（不含模型加载与 Vocos 解码），短语 2、130+276 帧：

| 设备 / 步数 | 1 | 2 | 4 | 8 |
|---|---:|---:|---:|---:|
| CPU | 1.62 s | 2.71 s | 5.64 s | 11.18 s |
| GPU | 0.37 s | 0.50 s | 0.86 s | 1.58 s |

对比 `mureka-sampler\out\analysis\meanflow\REPORT.md` 的 PyTorch CPU：2.2 / 3.7 / 6.9 / 12.9 s。原生 CPU 同量级，Vulkan 明显更快。进程级耗时还包含权重加载（热缓存约 4.4–6.5 s，偶发 19–25 s，受同时运行的构建/参考脚本影响）与 Vocos 解码（约 0.2–1.5 s）。这些不是性能承诺。

### 4.5 八句短/长句覆盖

`.local/mf/all_phrases.py`：全部 8 句固定夹具（`.local/m1/in/1..8`，183–391 帧，各自带冻结 `noise.f32`）用 4 步、`cfg=0`。参考仍是 Loxi engine CPU FP32（`torch.randn` 注入各自噪声，`model.infer(control="score")`），原生用 `.local/build-mf/Release/gas.exe draft gpu .local/mf/models --steps 4 --cfg 0`。表内是最大绝对误差。

| 句 | 帧 | 终 Mel | PCM | PCM 平均绝对误差 | PCM 余弦 |
|---|---:|---:|---:|---:|---:|
| 1 | 335 | 2.81e-5 | 8.68e-4 | 1.59e-5 | 0.999999949 |
| 2 | 276 | 7.48e-5 | 1.13e-3 | 1.25e-5 | 0.999999950 |
| 3 | 297 | 2.98e-5 | 1.10e-4 | 6.58e-6 | 0.999999997 |
| 4 | 183 | 3.42e-5 | 1.38e-4 | 8.04e-6 | 0.999999995 |
| 5 | 290 | 1.50e-5 | 3.35e-4 | 1.02e-5 | 0.999999985 |
| 6 | 378 | 5.39e-5 | 1.55e-3 | 1.98e-5 | 0.999999885 |
| 7 | 387 | 2.51e-5 | 2.78e-4 | 6.92e-6 | 0.999999994 |
| 8 | 391 | 3.05e-5 | 1.50e-4 | 8.25e-6 | 0.999999992 |

8 句全部退出 0、数组有限、长度等于各自目标帧数；最大 Mel 绝对误差 7.48e-5、最大 PCM 绝对误差 1.55e-3（PCM 峰值约 0.47–0.49）。与短语 2 一样，PCM 差异主要来自原生前端与 Loxi `DataProcessor` 的 prompt Mel 差（约 2.7e-5）；DiT-only replay 的 1/2/4/8 步误差表见 4.1。单句 `all_phrases.py` 原生耗时含进程启动、权重加载与并行负载，仅作参考（12–34 s/句）。

## 5. 改动文件

- `src/model.h/.cpp`：GGUF v2 / `interval.weight` / `Model::meanflow()`。
- `src/dit.h/.cpp`：删除 CacheDIT/FnB0 的 residual 图与 `cachedit/cached_steps`；MeanFlow 图、调度、校验；保留旧 CFM 分支。
- `src/cli.cpp`：选项解析、MeanFlow 默认值、`--cachedit` 移除、`variant/dit_steps` 输出、MeanFlow 不写 negative_flow。
- `tools/export_score.py`：v2 GGUF + interval 导出。
- `ui/Gas.Settings/SettingsWindow.xaml{,.cs}`、`ui/README.md`：默认 4，合法 1/2/4/8，CacheDIT 说明。
- `DESIGN.md`、`PLAN.md`、`HANDOFF.md`：状态与下一步。
- 本会话独立构建目录 `.local/build-mf`（没有碰并行会话的 `.local/build`）；新产物在 `.local/mf`。

## 6. 未做 / 限制

- 仅验证了 F32。量化候选、其他精度和最终模型包选型仍未定；`model-mf.pt` 的 2.82 GB 与导出的 F32 GGUF 只作本地验证资产。
- MeanFlow 只支持 1/2/4/8 步与 `cfg=0`；不支持局部时间映射、Melody 或 8 句之外的语言/边界；尚未重新做 TIFA/主观听审对比。
- `--seed` 仍是原有 C++ `mt19937` 噪声，未与 PyTorch CUDA/CPU RNG 对拍；本次所有参考使用冻结噪声 `noise.f32`。
- 旧 CFM 分支保留是回归兼容手段，不构成产品继续使用 CFG 的承诺。
