# M5 Player Continuation — 2026-11-06

**状态：按用户要求保留证据，稍后继续采样。完整三轮集成比较仍待验收。**

用户先要求“继续Player 合法三轮集成比较”，在CPU空闲门禁连续阻塞后明确选择“先保留证据，稍后再采样”。后续采样已停止。
本轮没有修改项目采样源码、原生工作量或验收阈值；证据根为 `F:/AiluEngine/TestArtifacts/p5-1106-150806/`。

## 运行结果

| 尝试 | 结果 | 保留证据 |
| --- | --- | --- |
| 新Debug参照 | exit3，无完整native.csv，INVALID；同期有Display4101驱动恢复及LiveKernelEvent141 | debug/20261106-150849-e2e-ecde9c99/player.debug.raster/01；driver-events.json |
| Release 01 | 首轮CPU空闲BLOCKED，native未启动 | release-01-baseline/20261106-151350-e2e-0f8cf7ce/player.raster/01 |
| Release 02 | 第1、2轮PASS；第3轮CPU空闲BLOCKED，整组未完成 | release-02-baseline/20261106-151514-e2e-1534a83c/player.raster |
| Release 03 | staging后固定静置15秒；第1轮PASS，第2轮CPU空闲BLOCKED，整组未完成 | release-03-baseline；每轮prelaunch-settle.json |

Release继续使用原来连续3×0.5秒CPU忙碌率≤10%、最长20秒的门禁；15秒静置位于该门禁之前、原生进程启动之前。
图像仍按D040每通道≤1 ULP，尺寸/格式/有限值、前台、真实帧号/Fence、正常退出检查均保留；DRED关闭。

旧Debug参照的Player/Engine二进制hash与当前构建完全一致，所有原生渲染源码一致；仅已记录的Python采样/测试和case policy发生变化。
因此复用该独立合法参照进行Release正确性检查，依据在reference-reuse.json；旧参照及本次Debug失败均未改写。
驱动事件只证明本次Debug中止同期存在驱动恢复，不宣称已定位触发根因或修复设备移除。

## 独立审计与交付边界

三个单轮均通过独立审计：共1,260原始帧、900 sample，无删慢帧；真实逻辑/GPU/提交/Fence、启动空闲、逐帧前台、场景轨迹、图像ULP与所有可用指标分布检查通过。
逐轮重算normalized CSV/summary/validation与原文件字节一致，native.csv保持不变。详见individual-audit.json。

这些单轮来自未完成的组，且Release03增加了采样前静置；**未将它们拼接、冻结为三轮基线，也没有输出性能比较结论**。
完整三轮组数为0，独立候选组未启动。现有合法单轮不能替代本次要求的完整组集成比较。

validation.json记录用户暂缓决定、9份保护文件与所有采样源码hash一致、原有tracked diff字节一致；processes-final.json记录测试进程清理状态。
旧M5基线与RHI冻结值未改动，先前66项测试及CPU A/B/A结果仍为其原始验收证据；本轮不重复扩大测试。

## 恢复方式

用户明确继续后，先核对Player/Engine及原生源码、Debug参照、前台与CPU空闲条件，再使用新目录执行完整三轮组。
统一采用同一采样前准备方式；不合并之前的不完整组、不按耗时选轮、不覆盖CPU BLOCKED或Debug失败记录。
完整组通过后再显式freeze/import并执行集成比较，记录新的baseline_id和实际结论；总计划保持active。
