# Physics3D positive scale follow-up

## Purpose

允许使用 Transform 缩放普通物理对象，替代首版一律 unit scale 的限制。2026-11-07 开始；独立于已完成的 Jolt M0–M5。

## Task Size Assessment

小型任务，一个可独立验收的 Milestone；使用单文件，本文 Progress / Validation 承担执行状态记录。

## Scope

ECS 到 BodyDesc 的正数缩放转换、尺寸/center、编辑重建、真实 SDK 查询/动力学及资产回归。

## Non-goals

负缩放、剪切、带实际父变换的刚体、Mesh/Convex、连续变形求解；不修改 SDK、资产 schema 或 Editor 控件。

## Architecture Constraints

- Scene Physics3DSystem 继续拥有 World；转换发生在 Describe，不把 Transform Scale 暴露给底层 SDK pose。
- Collider 参数是未缩放局部尺寸，center 按 XYZ 缩放后随 body rotation 旋转；不写回作者数据。
- 正数有限 scale；局部与最终尺寸必须分别满足原数值边界；零/负/NaN/Inf 拒绝且可修复。
- Box half extents 按 XYZ 缩放。Sphere radius 乘 max(X,Y,Z)，保持球形。
- Capsule radius 乘两个横向 scale 的最大值；total half height=(local cylinder height/2+local radius)*axis scale；
  final cylinder half height=max(0,total half height-final radius)。横向过宽时成为球；不是椭球胶囊，也不承诺包围缩放网格。
  等比缩放直接缩放原圆柱段，保持单位缩放的精确旧配置。
- 保留无 parent / identity scene-root child 边界。总质量保持配置值，由实际形状重新计算惯量；同 motion 重建保留速度。
- Gizmo 读取 applied BodyDesc，不能再次乘 Scale；沿用现有实现。

## Baseline

- 当前 Describe 在创建 BodyDesc 前拒绝非 unit Scale；shape 和 center 直接复制作者参数。
- SameConfig 比较实际 shape 尺寸和 center；已有重建与 Dynamic pose/velocity writeback，只写 position/rotation。
- World CalculateInertia 使用配置总质量；PickPass 读取 applied config/current pose。
- 原 Jolt 计划 progress 已核实 M0–M5 Passed/completed；旧记忆 M5 NotStarted 已过期，不作为当前状态依据。
- 工作树包含既有大量未提交修改，全部保留。测试产物 `F:/AiluEngine/TestArtifacts/jolt-physics-scale-20261107-001/`。

## Target Outcome

普通正数缩放能够创建并更新实际碰撞体；查询与独立预期尺寸一致，惯量随尺寸更新，保存/加载不烘焙或重复缩放。

## Relevant Files

- `Engine/Src/Physics/3D/Physics3DSystem.cpp`
- `Engine/Src/Physics/3D/Physics3DWorld.cpp`（核对）
- `Editor/Src/Render/PickPass.cpp`（核对）
- `Test/Physics3DSceneSmoke.cpp`, `Test/Physics3DSerializationSmoke.cpp`
- `Doc/architecture/physics3d.md`

## Milestones

M1：实现上述转换；真实 SDK 表面 rays 覆盖旋转/偏心 Box、Sphere、Capsule 三轴/球退化；
缩放编辑/速度与质量惯量/非法输入修复；Scene 两轮存取与现有 World/Gameplay 回归；完整 build-debug。
Acceptance：关键正确性测试与 Debug 编译链接通过，记录原始失败和修复；未通过不宣告完成。
源码/Gizmo 读取链路核实与 SDK 几何数值验收分别记录，不把它们声称为实时视觉验收。

## Current Milestone

M1 — Passed（2026-11-07）；仅此阶段，验收后归档。

## Progress

- 已检查 Describe → SameConfig → World CreateBody/CalculateInertia → Dynamic writeback → PickPass。
- 已明确 Sphere/Capsule 的非均匀缩放规则，保持现有资产局部单位。
- 已完成 Describe 的正数缩放转换与局部配置验证；World、SDK 和 Editor 控件无需修改。
- 已完成 19 种几何/114 rays、固定质量与惯量、速度/位姿保留、19 个拒绝/修复、Scene 两轮存取回归。
- 最小 smoke、完整 Debug、显式 Player、Lua-OFF 源码编译均通过；未进入其他任务。

## Decision Log

- 2026-11-07：新 follow-up 单阶段；不重开已验收历史 Milestone。
- Sphere 采用最大轴包围球；Capsule 采用径向最大值与轴向总高度规则。两者不追求与非均匀渲染网格逐点一致。
- 保留作者参数边界，避免缩放把非法局部半径/长度掩盖成有效数据。

## Surprises & Discoveries

- 原 EditPreview/InvalidTransform 测试把正数缩放视为非法，需同步换成零/负缩放并增加实际 geometry oracle。
- 单位缩放 Capsule 直接保留原圆柱半高，避免总半高相减引入精度漂移和不必要的配置重建。
- Git HEAD 尚未跟踪早前 Jolt 新文件，普通 git diff 不显示其内容；已直接检查源码，并对涉及文件执行 no-index whitespace 检查。

## Validation

证据根：`F:/AiluEngine/TestArtifacts/jolt-physics-scale-20261107-001/`；全部进程自然退出，退出码 0。

| 验证 | 结果 / 日志 |
| --- | --- |
| 最小编译 | `cmake --build --preset build-debug --target Physics3DSerializationSmoke`；`build-minimal-01.log` |
| Scene/World/Gameplay target 编译 | `cmake --build --preset build-debug --target Physics3DSceneSmoke Physics3DWorldSmoke Physics3DGameplaySmoke`；`build-regression-01.log` |
| Scale 定向回归 | `Physics3DSceneSmoke scale`；`scale-01/output.log`，19 configs / 114 rays，误差门槛 0.001 m；19 invalid/repaired |
| Scene 全组 | `Physics3DSceneSmoke all`；`scene-01/output.log`，8/8，含 2D、edit preview、模式恢复 |
| World 全组 | `Physics3DWorldSmoke`；`world-01/output.log`，8/8，含 100 次双世界生命周期 |
| Gameplay 全组 | `Physics3DGameplaySmoke all`；`gameplay-01/output.log`，8/8，query/filter/events/CCD/control |
| 序列化全组 | `Physics3DSerializationSmoke all`；`serialization-01/output.log`，6/6；非均匀 Box 两轮 Save/Load、两次 SDK ray，局部参数不变 |
| 完整 Debug | `cmake --build --preset build-debug`；`build-debug-01.log`，Editor 编译/链接通过 |
| 显式 Player / OFF 源码 | `cmake --build --preset build-debug --target Player Physics3DNoLuaCompile`；`build-player-no-lua-01.log`；OFF 仅编译 |

定向动力学：相同质量 2 kg，相同力得到相同线速度；单位/2倍/3倍形状的 Z 角速度为
`0.0499583296 / 0.0124895824 / 0.00555092655 rad/s`，符合惯量按尺寸平方增长；门槛 `1e-5`。
各 CPU smoke 结束 worlds/Jolt-hook allocations/SDK errors 均 0。无运行失败需要修复。

Engine DLL SHA256：`EBEA5F827AE46118D1B36D3C9DA23AFA21F66A04449D23B5717AEE2D89B795B2`；
test 与 Editor 目录 DLL 相同。Editor EXE 沿用 `2556BD6005C67F57A8B18BC356E2C160F054F11E1C1FA713230F80836EBF6F9D`。
源码/二进制清单与 preservation 审计见证据根；既有 layout、两个材质、shader、RenderPipeline 5 项哈希均未改变。

源码检查确认 PickPass 的 applied config/current collision pose 不会二次缩放；本次未运行完整 Editor/Player，
未进行 capture 或实时视觉验收，不把数值测试视作该层证据。未更改 UI 几何、主题、输入或资产 schema。

## Known Follow-ups

带变换父级/剪切、负缩放，以及缩放导致重建时事件 End/Begin 的既有语义保持；本阶段不扩展层级支持。

## Outcomes

正数均匀/非均匀 Scale 已可直接用于基础物理体，Center、重建和惯量同步处理；作者 Collider 参数与 Scale 分开保存。
Sphere/Capsule 保持标准圆形形状；复杂父级/剪切、负数/零缩放仍明确拒绝。长期契约已更新 `physics3d.md`。

## Resume Protocol

读取 AGENTS.md、本文、physics3d.md，再检查当前源码和 F 盘日志。只完成 M1，验收后更新本文与原 progress 的 follow-up 链接并归档。
