# GAS 渲染参数契约 v1

**现行配置更新（2026-12-27）** 见[分析工具](ANALYSIS_BACKENDS.md)。配置仍为 v1，steps 与 warp_alpha 不变。源域诊断键改为 astraf0_threshold，默认 0.06，范围 [0,1]。旧文件中的 rmvpe_threshold 只校验后忽略。命令行只接受新键。


日期：2026-12-27
状态：**M1.2 第 5 项按离线 CLI 范围保留勾选。** WPF 保存三个字段，原生 MeanFlow 草稿和 render44 各入口共享 v1 读取逻辑。对拍由阶段文件回放及校验工具完成。工程级设置与统一报告仍待实现。见[独立复核](M1_2_REVIEW.md)。

## 1. 版本与默认值

- `config_version = 1`（C++ 常量 `render_settings_version`，`src/render_params.h`）。
- 现有 WPF `settings.ini` 已使用 `version=1`、`steps=1|2|4|8`；v1 保持该键名/取值，默认 `steps=4`。
- 新共享结构 `RenderParams`（`src/render_params.h/.cpp`）：

| 键 | 类型 | 默认 | 有效范围/取值 | 说明 |
|---|---|---:|---|---|
| `steps` | int | 4 | 1, 2, 4, 8 | MeanFlow 推理步数；CFM 固定回归不走此字段；不接受其它整数 |
| `warp_alpha` | double | 1.0 | finite 且 `0 < α ≤ 2` | 局部 C/V 映射 α，默认1保留辅音时长 |
| `astraf0_threshold` | double | 0.06 | finite 且 `0 ≤ t ≤ 1` | AstraF0 诊断置信度阈值，仅用于离线分析 |

- 均只用 ASCII `key=value`，不接受未知键、空值、非数字、无穷/NaN。失败返回错误且**不修改**原 `RenderParams`（`apply_render_override`临时副本成功后才提交）。
- `cfg` 不属于 v1 可编辑字段：MeanFlow 产品配置固定 cfg=0（无负分支）；旧 CFM `--cfg 3` 只用于冻结回归，不能通过 UI 设置误用。
- `MEL`/audio sample rates（24k drafts、44.1k final、hop128/512）与 fine-Mel 参数目前是模型/DSP实现固定，不在此开放编辑。

## 2. 单次覆盖与持久化边界

- **默认值**：内置 `RenderParams{}`（上表）。
WPF 在 %APPDATA%/GAS/settings.ini 保存 version、steps、warp_alpha、astraf0_threshold。原生引擎优先读取 GAS_SETTINGS_FILE 指定的文件，未指定时读取上述用户文件。文件缺失时使用默认值。缺少版本、版本不支持或值非法时原生入口报错。旧版 rmvpe_threshold 值无法换算成 AstraF0 置信度，原生读取旧文件时只校验范围，WPF 再次保存时只写新字段。

命令行按从左到右覆盖本次调用的设置。gas params 仅预览或校验，不修改持久文件。例如

~~~text
gas params steps=8 warp_alpha=0.9 astraf0_threshold=0.04
~~~

## 3. 各入口的适用范围

| 入口 | 允许覆盖 | TSV 必需列 |
|---|---|---|
| render44 与 render44-batch | warp_alpha | id、draft24、groups、source_seconds、target_seconds、f0、outdir |
| render44-astraf0 与 render44-astraf0-batch | warp_alpha、astraf0_threshold | id、draft24、groups、source_seconds、target_seconds、outdir |

单句通过位置参数传入文件和时长。批处理以 Tab 分列，覆盖键追加在必需列后，报告写到清单路径加 .report.csv。已有草稿不接受 steps。render44 接收最终轴逐帧 F0，render44-astraf0 从草稿估计源域 F0。两个入口默认拒绝锚点跳过或压缩。旧诊断开关 allow_degraded 仅用于历史实验，宿主和现行八句复核均未开启。

check-model-core 检查主链七项。check-model 另载入 AstraF0 模型并运行 AeroSep 掩码推理。检查涵盖前端资源、ORT 会话和 GGUF 文件头及大小。发布前仍需核对实际权重哈希、来源和许可。

## 4. 2026-12-26 历史验证记录

以下保留早期命令和实测数字。请按上文及[分析工具](ANALYSIS_BACKENDS.md)运行当前版本。

- **已接线（后续补充）**：`gas render44 ... OUTDIR [warp_alpha=N] [allow_degraded=1]` 只接受 `warp_alpha` 和历史诊断开关；`gas render44-rmvpe ... OUTDIR [warp_alpha=N] [rmvpe_threshold=F] [allow_degraded=1]` 接受两者及该开关。生产默认拒绝跳过或压缩锚点的输入。`steps` 对这两个入口报错（草稿已预先渲染，改步数不能追溯生效）。`gas params` 仍是纯预览/校验，不落盘也不自动传给渲染命令。
  - 实测 `render44 ... warp_alpha=0.9` exit0，metadata.json `warp_alpha=.9`；`render44-rmvpe ... rmvpe_threshold=0.05` exit0，rmvpe_meta threshold .05/out_voiced392（与阈值.03同voiced计数，实际f0值略有变化）；给 `render44-rmvpe` 传 `steps=8` exit1。产物 `.local/m1/warp/render44/native-render44-alpha090/`、`native-render44-rmvpe-thr005/`。
- `render44` 尚不能接收 `rmvpe_threshold`（不调用RMVPE）；`render44-rmvpe` 尚不接受外部最终用户F0直采模式与alpha/threshold的持久化组合，本次覆盖仍不写盘。
- `gas params` 读设置并预览，不写盘。MeanFlow 的 `gas draft` 使用同一读取器，显式 `--steps N` 只覆盖本次。旧 CFM 回归独立。临时 v1 文件中 steps=2 实跑 min2 得 2 步，覆盖 1 得 1 步，再读仍为 2。v2 被拒绝。WPF 加载端仍会忽略未知字段和版本，此处的严格拒绝指 C++。
- **批量与性能 CSV 已补（后续）**：`gas render44-batch PCNSF.onnx MANIFEST.tsv`。manifest 为 Tab 分隔，`#` 注释/空行跳过，行格式：

```text
id<TAB>draft24.f32<TAB>groups.tsv<TAB>source_seconds<TAB>target_seconds<TAB>f0_raw<TAB>outdir[<TAB>warp_alpha=N]
```

  每行调用同一原生 `render44`，串行处理；输出每个 outdir 的完整 stages，并写 `MANIFEST.tsv.report.csv`（列 `id,draft_samples,x44_samples,fine_frames,out_frames,raw_samples,crop_samples,warnings,wall_s`）。批处理只对已准备F0的 `render44`，不含自动RMVPE批次；alpha可按行覆盖，其它键/steps拒绝。
  - 实测 `.local/m1/warp/render44/batch-check.tsv` 两行（安全F0 alpha1、alpha.95）：exit0，分别 crop243432、warnings0、wall2.73/2.12s；report.csv 两行记录正确，两个outdir WAV/metadata存在。输出 `batch-safe2/`、`batch-alpha095/`。
- 批处理统计每句渲染总时长。项目级统一性能聚合仍待实现。
- **模型检查入口已补（后续）**：`gas check-model-core MODELS_DIR DIT.gguf PCNSF.onnx TIFA.gguf` 检查主链必需模型。旧的 `gas check-model MODELS_DIR DIT.gguf PCNSF.onnx RMVPE.onnx TIFA.gguf` 保留为包含可选 RMVPE 的完整诊断检查。检查：
  - models 目录存在；`Frontend` 实际载入 `mel_basis.f32/hann_window.f32/phone_set.json`；
  - `condition.onnx`/`vocos.onnx` 创建真实 ORT session；
  - DIT/TIFA GGUF 文件存在、magic `GGUF`、大小>1MiB；
  - `PcNsf` 原生ORT session真实创建。完整诊断命令额外创建 `Rmvpe` session。
  - 每项打印 `[ok]/[FAIL] name: detail` 与 `check_model=PASS|FAIL items=N`；任一失败 exit1。核心命令输出 `check_model_core`。
  - 有效 bundle 的核心检查为 7 项，包含 RMVPE 的完整诊断检查为 8 项。故意传不存在 models/dit 时相应项 FAIL、exit1，其它检查仍继续并报告。
  - **边界**：这是格式/可加载性的 smoke check，不做SHA256/来源审计、不检查 DIT与condition checkpoint哈希一致性、不验证GGUF内部全部tensor或ONNX算子在所有设备上的运行；不是模型发布版验证。已存在render44仍需独立模型路径参数，未由check-model自动配置。
- **RMVPE 自动批处理已补（后续）**：`gas render44-rmvpe-batch RMVPE.onnx PCNSF.onnx MANIFEST.tsv`。manifest 可加 `allow_degraded=1` 仅用于历史诊断。manifest Tab 行：`id<TAB>draft24.f32<TAB>groups.tsv<TAB>source_seconds<TAB>target_seconds<TAB>outdir[<TAB>warp_alpha=N][<TAB>rmvpe_threshold=F]`；每行走完整 `render44_rmvpe` 并写同一 `.report.csv` 列。实测两行：`rmvbatch-safe`(α1,thr.03) 与 `rmvbatch-thr005-a095`(α.95,thr.05) 均 exit0/warnings0/crop243432、wall10.93/10.33s；metadata/rmvpe_meta alpha/threshold正确，WAV存在。产物 `.local/m1/warp/render44/rmvpe-batch-check.tsv*`、`rmvbatch-safe/`、`rmvbatch-thr005-a095/`。
- 未实现正式工程级设置、优先级落盘、单次覆盖审计记录；未做端到端设置变更后缓存失效测试（属宿主阶段）。
