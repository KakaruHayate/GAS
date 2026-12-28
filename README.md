# GAS

GAS（GenAI-Sampler）是面向 Windows x64 和 OpenUtau CLASSIC 的整句离线采样器。它按宿主选择的录音构造参考，生成整句草稿，再按编辑后的辅音、元音位置和最终音高合成 44.1 kHz 音频。

**2026-12-28 · 开发暂停于 M2。** 本仓库保存 C++ 引擎、命令行工具、WPF 设置程序、核验脚本及研发记录。配套 OpenUtau 改动单独维护。此快照不含宿主、模型权重、音源、工程、音频或可直接安装的发行包。

## 已验证的范围

中文主线使用 MeanFlow，默认 4 步。宿主测试使用单独的 OpenUtau Fork，在 CLASSIC 下选择 GAS。宿主缓存键为 `gas-host-v19`，请求为 `schemaVersion 1`、`timingVersion 2`。仅克隆本仓库无法在原版 OpenUtau 中直接选择 GAS。

| 范围 | 本机结果 |
| --- | --- |
| [M1.2 离线八句](docs/M1_2_REVIEW.md) | CPU 和 GPU 对齐各 8/8，按绝对时间回填 50.96 秒，无累计漂移。新版八句尚未听审。 |
| [M2 中文实验模型](docs/M2_MANDARIN.md) | Lianyu 第一轨首个声部两轮严格渲染各 35/35 句。同版两轮 PCM 与最终 F0 均逐字节一致。 |
| 宿主与双层混合 | 十类宿主测试 96/96。另设副层的 008、029 通过录音回填、渐变和 DYN 核验。 |
| 历史对照 | v19 与 v18 的 PCM 相同 33/35 句，与 v17 相同 31/33 句。两组最终 F0 均相同。 |

M2 仍待 v19 可见卷帘操作和人工听审。无调嵌入、特殊元音和录音序列仍在实验中。Vulkan 分段重复核验会增加耗时和显存开销，底层漂移原因尚未确定。日语后端处于研究阶段。

## 构建与检查

先按 [Windows 构建说明](docs/BUILD_WINDOWS.md) 准备第三方依赖。在仓库根目录运行以下 PowerShell 命令即可编译引擎并完成两项无需模型的自检。

```powershell
cmake -S . -B .local/build -A x64
cmake --build .local/build --config Release
& .\.local\build\Release\gas_prediction_check.exe
& .\.local\build\Release\gas_warp_edge_check.exe
```

## 文档

- [进度、验收标准和恢复步骤](PLAN.md) · [产品设计](DESIGN.md)
- [设置程序](ui/README.md) · [参数契约](docs/CONFIG_CONTRACT.md) · [AstraF0 与 AeroSep](docs/ANALYSIS_BACKENDS.md)
- [宿主整句渲染](docs/M2_HOST_SCORE_PLAN_2026-12-26.md) · [显式声调与逐音复核](docs/M2_HOST_SCORE_PLAN_2026-12-26.md#v11-读音和显式声调)
- [宿主实机与无头测试](docs/M2_UI_SMOKE.md) · [宿主接入历史](docs/M2_KICKOFF.md) · [日语方案](docs/JP_DUAL_BACKEND_2026-12-26.md)

GAS 源码采用 [MPL-2.0](LICENSE)。依赖、模型和音源各自的许可需单独核对。
