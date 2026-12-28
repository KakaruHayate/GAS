# M1.2 异常输入：局部锚点规划器回归与严格失败策略

日期：2026-12-26\
状态：**规划器用例已通过。生产 `render44` 默认拒绝会跳过或压缩锚点的输入，只有显式 `allow_degraded=1` 才允许历史诊断继续生成。完整音素/TIFA、宿主和 UI 回归仍待补。**

## 1. 本轮修掉的具体问题

`short_consonant_conflict` 原实现把辅音目标长度压到 `available - eps`，得到 `C'=D_prev+eps`，随后又要求 `C'>D_prev+eps` 严格成立，结果会“声称压缩了辅音但实际不加辅音锚点”。已改为：

- 当 `C'=B-α(V-C) ≤ D_prev` 且源辅音起点 `C` 仍晚于前一源锚点时，把辅音目标长度压到 `min(目标长度, 0.8×(B-D_prev))`，保留至少约20%拍前空间给元音核；
- 如果源锚点本身冲突/无空间，仍跳过不可信辅音锚点并写 warning；beat锚点不满足严格单调时也跳过写 warning；
- C++ `src/warp.cpp` 与研究 `plan.py` 同步。

## 2. 测试与结果

测试目标：`tools/warp_edge_check.cpp` → `.local/build/Release/gas_warp_edge_check.exe`（纯函数回归，不是正式CLI；CMake目标 `gas_warp_edge_check`）。\
命令：`gas_warp_edge_check.exe`，全部断言通过，输出 `warp_edge_check=PASS`，返回0。

| 用例 | 输入(秒/标记) | 输出锚点 D / S | 结果 |
|---|---|---|---|
| 零声母 `zero_onset` | C=.10 V=.10 B=.20 | D=[0,.20,1] S=[0,.10,1] | 无重复辅音锚点，beat锚点对齐V；warnings0 |
| 句首负 leading `negative_leading` | C=−.05 V=.03 B=.10 | D=[0,.10,1] S=[0,.03,1] | 负源时刻不能作单调源锚点→跳过辅音，保留beat；warning=`unreliable_consonant_anchor: skip_consonant_anchor`；仍单调、有限 |
| 短音长辅音冲突 `short_consonant_conflict` | C=.02 V=.27 B=.10（原辅音.25s，目标仅约.10s空间） | D=[0,.02,.10,1] S=[0,.02,.27,1] | 辅音压缩至目标 **.08 s**（0.8×available），C'=.02；保留beat .10→V.27；warning=`short_consonant_conflict: compress_consonant` |
| 连续休止间隔 `consecutive_rest_gap` | 组1 C=.2 V=.3 B=.4；组2 C=.8 V=.9 B=1.2；总2s | D=[0,.3,.4,1.1,1.2,2] S=[0,.2,.3,.8,.9,2] | 休止间隔在V→下一C/ beat→下一C'间线性延展，无额外假锚点、无warning |
| 缺失元音 `missing_vowel` | 组1 C=.1 V=.2 B=.3 has_vowel=false；组2 C=.4 V=.5 B=.6 | D=[0,.5,.6,1] S=[0,.4,.5,1] | 组1整组跳过、不造元音，warning=`no_vowel_span: skip_anchor`；组2正常 |
| 非单调/重复拍点 `nonmonotone_group_skipped` | 组1 C=.1 V=.2 B=.5；组2 C=.15 V=.3 B=.5 | D=[0,.4,.5,1] S=[0,.1,.2,1] | 组2辅音与beat都不可信→跳过两个锚点，warnings=`unreliable_consonant_anchor`、`beat_anchor_nonmonotone`；整张映射仍严格单调 |
| 非法α | α=0.0 | 抛出 invalid_argument | 明确拒绝，返回失败（测试捕获） |

- 所有零声母/负leading/压缩/缺失元音/重复拍点用例的 **D、S 均严格单调、无NaN**。每个降级都留下 warning 字符串。生产渲染把这些降级视为错误，避免输出不可追溯的音频。
- 这次只验证锚点规划器输出，不证明这些映射在模型/声码器上听感正确，也没有端到端音频。

## 3. 还未覆盖（第6项保持未勾选）

- 零声母、短音长辅音等真实 Score/TIFA token生成与音素时长单位、end-of-word/连续休止的端到端 pipeline；连续休止目前仅测“规划器的组间间隔”，不等于完整休止 token 语义。
- 延续音（type 3 / 同音重复 / 一个音节跨音符）如何合并为发音组、TIFA没有元音核的特殊拍、缺失音素/OOV、句首负时间在 full CLI 的规范化与UI显示，尚未实现/回归。
- 合法的 SP/AP/EP/GS、明确延续音和可验证的零声母仍可正常处理。无法可靠解释的缺失元音、非单调拍点和锚点冲突应直接报错。`allow_degraded=1` 只服务历史诊断，不属于产品默认路径。完整音素/TIFA、宿主和 UI 回归，以及 8 句端到端听审仍待完成。
