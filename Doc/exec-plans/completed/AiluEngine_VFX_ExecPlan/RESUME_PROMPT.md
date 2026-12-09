# VFX 接续提示词 — 从已验收 M4 进入 M5


## Final user release — 2026-12-09

**USER_RELEASED_FUNCTIONAL_PERFORMANCE_SKIPPED.** The user explicitly said “性能检测可以跳过”.
M1–M4 and M5 B1–B5 retain their recorded functional acceptance; the remaining optimized performance check is **USER_SKIPPED_NOT_VALIDATED**, not PASS.
No Release configure/build, new performance native run, GPU simulation or new milestone was started. The actual local CMakePresets.json is unchanged.
This final decision supersedes older NOT_ACCEPTED / PERFORMANCE_GATE_PENDING, NOT_STARTED and active-coordination wording retained below as history.
Original thresholds, failed attempts and experiment/physical-input/art/platform/allocator limitations remain in the existing evidence.
See [final outcome](m5-outcome.md) and [user-release receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261209-performance-prepare-01/user-release-decision.json). The plan is archived under `Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan`.
Do not automatically resume skipped tests or infer authorization for optimized builds. No commit/push/merge.

将下面文本用于下次继续；本提示词的整理不表示本次已启动 M5。

```text
继续 AiluEngine AI Native VFX ExecPlan，基于现有 M4 成果推进 M5。

必须使用已有独立工作区：
C:/Users/BoomBac/.codex/worktrees/vfx-m4/AiluEngine
分支 codex/vfx-m4，当前基线 HEAD c8fcde32b8116a4b1dc1b70ee9de954b07d67875。
M4 实现在 HEAD 之上的未提交差异中；该 HEAD 本身不是 M4 交付提交。
先检查实际 branch/status/diff，不 reset/checkout，不从旧 HEAD 或主树另建空白基线覆盖成果。
保留他方与基线改动；CMakePresets.json 是本地隔离配置，FileAppender_log.txt 不属于任务交付。

先只读取以下计划文件：
Doc/exec-plans/active/AiluEngine_VFX_ExecPlan/README.md
Doc/exec-plans/active/AiluEngine_VFX_ExecPlan/progress.md
Doc/exec-plans/active/AiluEngine_VFX_ExecPlan/HANDOFF.md
Doc/exec-plans/active/AiluEngine_VFX_ExecPlan/m5-composition-acceptance.md
需要复核 M4 时按 HANDOFF 指针读报告，不加载所有历史 milestone。

状态：M1–M4 已按记录范围验收；M4 PASS_FUNCTIONAL，M5 NOT_STARTED。
证据根目录 F:/AiluEngine/TestArtifacts/VFX/M4-20261207。
build18 exit0、控件/生命周期 PASS120、GUI/Agent parity PASS12、native09 后台流程通过。
原生证据是 PostMessage synthetic routing，不是物理输入认证；没有艺术/性能/平台结论。
此前“灰板/交替丢图”判断已由原图哈希/像素复算撤回，不重开为缺陷，不恢复已撤销的猜测性渲染或 prepared_ui 诊断。
Capture pending 自身 resize/cancel 的独立真实缺陷已修复，保留固定反馈区几何。

先读 Doc/architecture/index.md 及当前 subsystem 的 architecture 与实际源码。
修改 Editor UI 前读 ui-design-system.md、ui-layout.md；涉及图像/时序按 render-frame-validation skill。
确认 ownership/lifetime/threading/serialization、资产兼容和 GPU frame/fence，再修改代码。
复用 shared Authoring、Asset revision、CommandManager、独立 Preview 与 runtime evaluator；无 GUI-only 写资产捷径。
Preview 的 GPU 资源分配/推进留在 UIRenderer frontend upload；业务 Update 只排队。

M5 完整范围以原 milestone 为准：Mesh/有限 Trail、多 emitter/child 事件、typed 实例参数、Lua gameplay、
GUI/Agent/Preview 等价创作、T1–T7、T2/T4/T5 至少三组受控 A/B、CPU/多 View/释放/Player 检查、future GPU note。
先核实现有 Mesh/动态几何/脚本/依赖设施，记录能力盘点和可独立验收批次，再实施。
建议从 Mesh output 的资产/schema/runtime/render/GUI/Agent 贯通和单 emitter 多 output 不重复 simulation 验收开始。
保留 M5 总门槛；子批次通过不等于整个 M5 通过。缺口如实归因，不以占位或静默减项完成验收。
不启动 GPU simulation、VFX Graph 或通用建模器；材质参数不写共享 Material，child 生命周期有明确 owner/预算/环检测。

集中修改后执行最小充分验证，尽量少中间编译；默认构建只能：
cmake --build --preset build-debug
检查 presets/cache 的源与输出归属，保留隔离输出，不使用 build-develop 或共享 player preset。
M5 Release/Development 性能项受当前 Debug-only 构建规则约束，未满足时明确未验证，不冒充通过。
验收使用后台/隐藏进程，不抢前台、不关闭他方 Editor；所有临时测试产物写 F:/AiluEngine/TestArtifacts/ 下新任务目录。
不重复未受影响的 M1–M4 已通过测试；只重跑变更影响范围与必要集成门槛。
遵守仓库代码风格和当前 AGENTS.md，源码与生成代码边界不变。

当前没有本任务运行中的 Editor/build 或待释放协调窗口；启动前仍核实现时进程状态。
每批结束更新 progress、具体实现/验证、失败及证据、风险和下一步，检查 git diff；不自行提交、推送或合并。
先完成当前可独立验收批次，再进入依赖它的下一批；M5 全门槛通过才宣告完成。
```
