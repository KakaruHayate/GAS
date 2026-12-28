# Windows x64 构建与自检

本文对应 2026-12-28 的 M2 源码。构建引擎和运行下方自检无需歌手、工程或推理权重。要复现整句渲染，还需要与协议匹配的宿主和本地素材。

## 依赖

使用 MSVC x64、C++20、CMake 3.24 或更高版本、Git 和 Vulkan SDK。以下命令在仓库根目录的 PowerShell 中执行。本次构建使用 Visual Studio 18 2026 生成器、CMake 4.4.3 和 Vulkan SDK 1.4.363.0。

| 依赖 | 本机基线 | [CMake 默认位置](../CMakeLists.txt) |
| --- | --- | --- |
| [tifa.cpp](https://github.com/KakaruHayate/tifa.cpp/tree/923c125bee88195868ace0364dbfa99ac5ee52fb) | `923c125bee88195868ace0364dbfa99ac5ee52fb` | `.local/deps/tifa.cpp` |
| [ggml](https://github.com/ggml-org/ggml/tree/30bf8685ed4eb0a47f2b06229543327749904150) | v0.19.0，`30bf8685ed4eb0a47f2b06229543327749904150` | `.local/deps/ggml` |
| [libastraf0](https://github.com/KakaruHayate/libastraf0/tree/a37947ab5b85b21d58a174355dad352944125396) | `a37947ab5b85b21d58a174355dad352944125396` | `.local/deps/libastraf0` |
| Microsoft.ML.OnnxRuntime.DirectML | 1.23.0 | `%USERPROFILE%\.nuget\packages\microsoft.ml.onnxruntime.directml\1.23.0` |
| Microsoft.AI.DirectML | 1.15.4 | `%USERPROFILE%\.nuget\packages\microsoft.ai.directml\1.15.4` |

将表中三个源码目录按指定版本放好，提前通过 NuGet 还原两个包。若使用已有依赖，可在配置 GAS 时分别指定 `-DTIFA_SOURCE=...`、`-DGGML_SOURCE=...`、`-DASTRAF0_SOURCE_DIR=...`、`-DORT_DIR=...` 和 `-DDML_DIR=...`。后两项指向含版本号的包根目录。

## 原生引擎

先构建 tifa.cpp。使用独立的 ggml 源码副本，tifa.cpp 的配置过程会应用自带补丁，并获取指定版本的 pocketfft 和 dr_libs。首次配置需要能访问依赖源或已有依赖缓存。

```powershell
$ggml = (Resolve-Path -LiteralPath .local/deps/ggml).Path
cmake -S .local/deps/tifa.cpp -B .local/tifa-build -A x64 -DTIFA_GGML_VULKAN=ON -DBUILD_SHARED_LIBS=ON "-DFETCHCONTENT_SOURCE_DIR_GGML=$ggml"
cmake --build .local/tifa-build --config Release
```

确认 `.local/tifa-build/lib` 下有 `tifa_ggml.lib`、`ggml-base.lib`、`ggml-cpu.lib` 和 `ggml-vulkan.lib`，`bin` 下有相应的 ggml DLL。引擎会使用同一构建目录中的 `_deps/pocketfft-src` 和 `_deps/dr_libs-src`。位置不同时可设置 `TIFA_BUILD`、`POCKETFFT_DIR` 和 `DR_LIBS_DIR`。

```powershell
cmake -S . -B .local/build -A x64
cmake --build .local/build --config Release
& .\.local\build\Release\gas_prediction_check.exe
& .\.local\build\Release\gas_warp_edge_check.exe
& .\.local\build\Release\gas.exe params
```

前两项分别应输出 `prediction_check=PASS` 和 `warp_edge_check=PASS`。预测自检会主动模拟不一致结果，期间可能输出重试诊断。`params` 读取当前配置并输出 JSON。未指定配置时，默认步数为 4、`warp_alpha` 为 1、`astraf0_threshold` 为 0.06。详见[配置契约](CONFIG_CONTRACT.md)。

## 设置程序与测试

WPF 程序面向 `net8.0-windows`。离线对齐测试需要 Python、NumPy 和 SciPy。下方两项可独立运行。

```powershell
dotnet build ui/Gas.Settings/Gas.Settings.csproj -c Release
python -B tools/test_m12_alignment.py
```

可选的 `tools/host_roll` 面向 `net10.0-windows`。它引用配套 Fork 的 `OpenUtau.UiTest/HeadlessUi.cs` 和 `OpenUtau.Test` 的 Debug 输出。有相应宿主源码时，将 `$fork` 指向其根目录。

```powershell
$fork = (Resolve-Path -LiteralPath ..\OpenUtau-GAS).Path
dotnet build "$fork/OpenUtau.Test/OpenUtau.Test.csproj" -c Debug
dotnet build tools/host_roll/HostRoll.csproj -c Release "-p:ForkRoot=$fork"
```

## 复测边界

本次从待提交文件单独构建了原生目标、WPF 和卷帘测试工具，复用了本机已编译的 tifa.cpp、已还原的 NuGet 包和宿主 Debug 输出。尚未在空白机器上验证完整依赖安装。

本地整句测试使用单独维护的 `gas-host-v19` 宿主、中文实验模型、TIFA 与 pc-nsf 权重、音源及工程副本。参见[中文实验与核验命令](M2_MANDARIN.md)、[分析工具](ANALYSIS_BACKENDS.md)和[宿主测试记录](M2_UI_SMOKE.md)。历史报告中的 `.local/` 路径均指本机样本或输出，仓库不提供这些文件。
