# GAS 设置程序

`Gas.Settings` 是独立的 Windows WPF 设置程序。它保存全局配置到
`%APPDATA%\GAS\settings.ini`。原生 CLI 默认读取同一文件，可以通过进程环境变量 `GAS_SETTINGS_FILE` 为测试指定独立配置。

## 设置项

- `steps` 控制 MeanFlow 渲染步数，可选 1、2、4、8，默认 4。
- `warp_alpha` 控制局部时序映射，取值为 (0, 2]，默认 1。
- `astraf0_threshold` 用于离线 AstraF0 分析，取值为 [0, 1]，默认 0.06。宿主最终音高由工程提供。

`gas draft` 可以用 `--steps N` 临时覆盖步数，不会改写全局文件。详见[配置契约](../docs/CONFIG_CONTRACT.md)。

CacheDIT（FnB0）已完全移除，不再作为用户设置或产品验收项；全局配置文件中的
旧 `cachedit` 键会被忽略，CLI 的 `--cachedit` 会报错，旧的 `--no-cachedit`
仅作为兼容空操作接受。MeanFlow 推理固定不支持 CFG 调节。

## 从仓库根目录构建

```powershell
dotnet build .\ui\Gas.Settings\Gas.Settings.csproj -c Release
```
