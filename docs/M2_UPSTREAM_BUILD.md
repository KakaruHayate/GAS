# M2 双宿主构建：未修改 upstream 基线 + GAS Fork

日期：2026-12-26\
目的：为两类测试提供**同提交、同 SDK、同运行方式**的两个可执行 OpenUtau：干净 upstream 基线与带 GAS M2 骨架的 Fork。用于区分“既有 OpenUtau 行为”与“GAS 分支改动造成的行为”。

## 1. 未修改 upstream

- 目录：`..\OpenUtau-upstream`（新建独立 clone，`origin=https://github.com/openutau/OpenUtau.git`，只 clone `master`）。
- HEAD：`edd6c4aa43b6810228d7ef8b420c3de1c81fa0f1`（`Fix RMVPE pitch gaps at consonant-vowel boundaries (#2672)`）。
- 工作区：`git status --short` **空**；未改源码、未应用 GAS patch、未提交。
- 发布（按 upstream `.github/workflows/build.yml` Windows matrix）：

```powershell
dotnet publish OpenUtau -c Release -r win-x64 --self-contained true -p:OnnxRuntimeProvider=DirectML -o bin/win-x64/
```

  工作目录 `..\OpenUtau-upstream`；退出 **0**，日志 `.local/m2-upstream-publish.log`。
- 产物目录 `..\OpenUtau-upstream\bin\win-x64\`：334+文件、约 **436,130,016 bytes**；`OpenUtau.exe` 283,136 bytes。
- 关键校验：
  - `OpenUtau.exe` SHA256 `D3A1840334B3897C824CC8EA062E961C872E8FF2374CCEA30513F036C9EC1B6D`（apphost stub）
  - `OpenUtau.dll` SHA256 `C1C31BD903BAFE523667DD94D7740C294CF69476C6BABF9552B8C76BCB6F49B9`
  - `OpenUtau.Core.dll` SHA256 `2868D5EC1241F68E7171F1AD53B27DE1CCD11B5A40E369C1A00E55C3F6984A94`

## 2. GAS Fork

- 目录：`..\OpenUtau-GAS`，分支 `gas`，HEAD 同 `edd6c4aa43b6810228d7ef8b420c3de1c81fa0f1` + 未提交的 M2 骨架/请求预检改动（2 modified + 5 untracked，见 git status）。
- 发布命令同上、输出到 `.local\m2\fork-publish-win-x64\`（不改 upstream 目录）：

```powershell
dotnet publish '..\OpenUtau-GAS\OpenUtau\OpenUtau.csproj' -c Release -r win-x64 --self-contained true -p:OnnxRuntimeProvider=DirectML -o '.local\m2\fork-publish-win-x64' --nologo -v minimal
```

  退出 **0**，日志 `.local/m2-fork-publish.log`。
- 产物：约 **436,162,784 bytes**，`OpenUtau.exe` 283,136 bytes。
- 关键校验：
  - `OpenUtau.exe` hash同上（apphost stub相同）
  - `OpenUtau.dll` `3B8F7266DA0E767C5518790216384052D530C43F82449FB43AEC72567374AD0A`
  - `OpenUtau.Core.dll` `22F11AA5C32CF4CCCCCB0B791707AB9A7F2C8FD2D5EA7C17D059A341B2AA78AD`（与 upstream 不同，反映 M2 骨架）
- Fork C# 发布产物仍含预期未完成行为：`GAS` resampler可发现、GAS整句分支会预检并抛 `NotSupportedException`，不产GAS音频。

## 3. 两类测试所用基线

1. **upstream 基线**：使用 `..\OpenUtau-upstream\bin\win-x64\OpenUtau.exe` 的干净构建检查普通 CLASSIC/工具发现/存档/播放等既有行为，确保 Fork 改动没有使传统采样器依赖 GAS、或依赖未装 GAS 时失败。
2. **GAS Fork**：使用 `.local\m2\fork-publish-win-x64\OpenUtau.exe` 检查 GAS 选择器发现、分流/冲突诊断、真实 RenderPhrase 请求预检；目前仍不能返回GAS音频，因此“GAS可渲染”不能作为通过记录。

- 两套输出均为自包含 Windows x64、DirectML 默认、.NET10同机SDK构建。
- 目前只完成构建与哈希留存；**尚未启动 GUI/工程做上述两类实机测试**。GUI试运行前应避免同时修改 `..\OpenUtau-upstream`（保持零diff）；所有检查与日志写本工作区 `.local`。
- 未修改 `..\OpenUtau-GAS` 的既有未提交改动，也未提交/推送两个仓库。


## 4. 基线对照测试首轮（2026-12-26）

- `..\OpenUtau-upstream\OpenUtau.Test` Debug构建：exit0、0个错误（1798原警告）；仅生成ignored bin/obj，upstream `git status --short`仍为0项。
- 同一xunit v3直接运行、同一测试类在两套构建上对照：
  - `OpenUtau.Core.Pipeline.PhraseSourceHashTest`：upstream `Total1 Failed0 Errors0`（1.48s）；fork `Total1 Failed0 Errors0`（0.96s）。
  - `OpenUtau.Classic.ClassicSingerTest`：upstream `Total1 Failed0 Errors0`（1.44s）；fork `Total1 Failed0 Errors0`（1.51s）。
- 这是普通共享测试的小范围回归基线，不等同于经典完整渲染/真实工程筛选。Fork独有 `GasPhraseRequestTest` 仍为Total3 pass（需要`GAS_ENGINE_PATH`做原生预检的真实集成用例；外部unset时跳过预检断言仅return）。上游未含GAS skeleton，因此不运行该Fork测试。
- 还没有通过GUI/真实工程的两类测试；M2验收未勾。
