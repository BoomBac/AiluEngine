# Progress — AiluEngine AI Native VFX

## Current Milestone

M1 — Asset / CPU Simulation / Authoring。Status: NOT STARTED。

## Progress

- [ ] M1 Asset + CPU Simulation + Agent Authoring
- [ ] M2 Scene + Render + Playback
- [ ] M3 Agent Preview / Capture / Diagnostics
- [ ] M4 Human Editor
- [ ] M5 Composition / Gameplay / End-to-end Acceptance

每个阶段记录子任务完成度、实际文件和验收结果；未通过不勾选阶段。

## Decision Log

| ID | 决策 | 原因 |
|---|---|---|
| D001 | CPU simulation only | 用户明确要求；保留 GPU 接入边界，不写空后端 |
| D002 | Emitter 固定阶段、固定顺序，参数化 | 易于 AI 编辑与验证、降低运行时与维护成本 |
| D003 | Agent 与 GUI 共享 Authoring | 消除 GUI-only 和两套编辑逻辑 |
| D004 | 使用现有 Asset revision、CommandManager、Automation Registry、Capture | 基线具备对应设施，避免重复建设 |
| D005 | M3 先完成 Agent 观察闭环，再制作人类专用编辑器 | AI Native 是目标而非事后适配 |
| D006 | GPU 自定义模拟、任意脚本和 VFX Graph 延后 | 当前 CPU 版本不需引入编译器/VM；复用已有材质 Shader 输出能力 |
| D007 | M2 采用独立透明粒子 Pass，暂不全局透明排序 | 限定侵入范围；局限需要明确文档与测试 |

## Surprises & Discoveries

初始源码核对：Asset 已有 revision，不需要独立版本字段；ViewCaptureService 当前只支持 Scene/Game/Camera，独立 VFX 预览要复用 ImageCaptureService 而非假设已有入口。WidgetAuthoring 仅提供创建与登记，不是完整 patch 设施。其他发现由执行 Agent 添加。

## Validation

未进行任何编译、运行、性能或视觉验收。基线为上传压缩包静态检查。执行时填写：日期 / milestone / checkout commit / 命令 / 结果 / 日志或证据路径 / 未通过原因。

## Blockers

当前无已知实现 blocker。计划编写环境仅有源码快照，无法验证完整 Windows/DX12 工程构建；执行 Agent 应在真实开发环境解决。

## Next Step

阅读 m1-asset-cpu-authoring.md，定位现有 asset handler / reflection generation / publish / undo 路径和 Automation 测试入口，先建立最小资产与独立模拟测试，再实现共享 authoring。

## Known Follow-ups

GPU 模拟、GPU stats/readback、GPU sorting、GPU buffer pooling、跨 Graph 同步、GPU 自定义 HLSL 模拟模块；可编程 CPU 模拟扩展（只有真实需求后）；VFX Graph、通用 procedural mesh/texture、Distortion、粒子碰撞/光照、TAA 运动矢量/Reactive Mask、跨类型透明全局排序、平台专项优化。详见 M5 结尾。不能用这些 follow-up 作为提前引入抽象的理由。

## Outcomes

当前仅完成执行计划与源码入口核对，没有修改引擎代码。阶段结束后补充：交付内容、实测数据、未达成能力、设计偏差、剩余风险、Agent 使用体验。

## Resume Protocol

从 README、此文件和当前 milestone 恢复；更新本文件后再退出会话或切换 milestone。不得将未完成测试标为通过。
