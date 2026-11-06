# M5 Release Player Retry — 2026-11-06

**结果：INVALID / 完整三轮集成比较仍被运行期故障阻塞。**

用户明确要求“重试release player”，恢复此前暂缓的采样。证据根：`F:/AiluEngine/TestArtifacts/p5r-1106-153321/`。
本轮复核了Player/Engine二进制、全部采样源码和旧合法Debug参照的原生部分；与前轮一致，没有修改项目源码或重建产物。
采用同一正常Release配置，DRED关闭、staging后静置15秒，再执行原来的连续3×0.5秒CPU忙碌率≤10%门禁。

## 实际结果

- CPU空闲门禁PASS，原生Player实际启动并获得前台。
- 第一轮异常退出，退出码3221226505（`0xC0000409`），无完整native.csv；accepted raw/sample均0。
- Windows于15:34:54记录Display4101：NVIDIA驱动停止响应后恢复；15:34:55的Application Error指向本轮Player路径/PID，模块ucrtbase.dll，异常码0xC0000409。
- Windows还记录同时间的BEX64与LiveKernelEvent141。事件在runtime-events.json；可保留的本轮Player用户态崩溃报告文件及hash列在validation.json。
- 整组已停止，后两轮和独立候选组未启动；没有生成基线或性能比较结论，没有拼接此前不完整组。

本次拒收发生于原生运行期，CPU空闲门禁已经通过。上述事件证明异常退出与驱动恢复同期发生，尚未证明触发根因，
也不将0xC0000409直接解释为已定位的内存越界。图像、Fence与正常退出门禁保持，未以诊断配置替代正式结果。

## 状态与恢复

validation.json记录9份保护文件、全部采样源码hash及原有tracked diff保持，processes-final.json记录测试进程已退出。
旧M5/历史RHI冻结基线与失败证据未变；本轮不重复执行与重试无关的构建或66项离线测试。

M5实现和独立比较器验证结果保留，Player完整三轮集成仍待验收，总计划active。
后续应先利用本轮Player崩溃报告、Windows事件和已有DRED对照定位运行期故障；诊断结果单独保存，修复后重新核对源码/二进制及Debug参照，
再以新目录采集正常低扰动配置的完整三轮。先前“稍后采样”的暂停已由本次用户指令解除，当前为实际运行故障阻塞。
