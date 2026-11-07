# M5 — Editor Workflow and Delivery Closure

## Purpose / Entry Gate

M4 Passed。完成用户可操作的最小编辑工作流，并验证 Editor 与 Player 的实际交付。

## Scope / Relevant Files

Inspector 中现有 RigidBody/Collider editors、组件注册、必要 Gizmo、验证场景及说明。
开始 UI 修改前读 ui-design-system、ui-layout、editor-theme-visual-validation；采用 render-frame-validation skill。

## Implementation

1. 在现有原生 Inspector 增加 M3 配置字段、合法范围提示和不支持层级/缩放的诊断；支持 Undo/Redo、多选及 Prefab override。
2. Debug draw 从已同步物理形状生成 Box/Sphere/Capsule 和 center，编辑态与运行态一致；不得用占位覆盖层冒充实际形状。
3. 创建隔离演示场景：地面、基本形状堆叠、运动学平台、trigger、过滤对、CCD 薄墙及查询可观察结果。
4. 验证 Play/Stop/Simulate、暂停、单步和重新加载；Editor/Player 用同一资产/config；确认 Player 依赖打包与自然退出。
5. 清点旧求解器调用者，仅清理已确认被替代的路径；通用 Collision API 不因名称类似而删除。
6. 沿用并补充已有 `Doc/architecture/physics3d.md` 及 index 链接（不另建重复的 physics-3d.md），记录 ownership、时序、迁移、线程与限制；同步相关现有架构文档。

## Execution Checklist

### M5.1 — 先找编辑事务模式

- 读取 `ComponentEditorHelpers.h`、`MultiComponentEditor.cpp`、`ReflectedPropertyPanel.cpp`、
  `TransformPropertyCommand.cpp` 及当前项目已有的 Undo/Redo 属性路径。
- 旧 RigidBodyComponentEditor 捕获 component 指针直接写字段并 MarkCurSceneDirty，不能直接复制这种模式扩展所有新字段。
  回调按 Scene/Entity 身份重新取得组件，防止多选、删除或组件存储移动后指针失效。
- 所有持久配置修改走同一事务：校验 → 保存旧值 → 应用新值 → 标记 edit/dirty → 通知下一同步点。
  多选一次操作只生成一个可撤销操作组；不每次键入字符都重建物理 body。
- 查证已有 helper 能力再复用，缺少通用能力时只补本任务必要接口，不能把 M5 变成 Inspector 框架重构。

### M5.2 — 控件与字段分组

| 面板 | 可编辑配置 | 运行显示 |
| --- | --- | --- |
| Rigidbody | Motion、Mass、Gravity Scale、Sleep、CCD | Linear/Angular Velocity 只读 |
| Collider | Shape、Center、对应尺寸/Axis、Friction、Restitution、Trigger、Layer、Mask | 无效配置/未创建原因 |

- 默认不编辑 Force/Torque/Inertia 这些旧运行缓存；删除旧控件前检查调用者，运行调试控制通过 M4 接口。
- Motion=Static/Kinematic 时 mass 控件禁用但配置保留；Sphere 不显示无意义 Y/Z，Capsule axis 用枚举控件。
- UI 标签明确 Half Extents 和 Capsule Cylinder Height 的含义；如显示全尺寸，转换集中在 UI 适配处且做往返测试。
- 运行时速度只读刷新不能把 scene 标记 dirty；输入错误保留错误提示，不提交非法值。
- B1 Light/Dark 共用几何和行为，采用语义颜色/字体角色；不硬编码只适合深色背景的文本。

### M5.3 — Debug draw 与测试场景

- 复用 Gizmo 基础形状绘制；shape geometry 取自已应用配置/World pose，不用未经转换的 `_param` 再猜一次尺寸。
- 绘制 collision center、朝向及实际半尺寸，区分 sensor/solid/invalid；暂停时也能观察。
  无效 shape 只画诊断标记，不能画一个正常盒子暗示物理体已创建。
- 建议准备隔离测试项目和 fixture 生成脚本，所有资产输出到本阶段 F 盘目录，禁止写用户当前打开的场景。
- 基础 fixture：10×10 m 地面，5 个 1 m 立方体竖直堆叠（初始相隔 0.02 m），独立 sphere/capsule 区域。
- gameplay fixture：沿 X 方向往返的平台、sensor 通道、两组过滤层、CCD 薄墙；与堆叠区空间分离。
- camera/光照固定，debug draw 可开关；不要依赖现有复杂场景才能看见物理效果。

### M5.4 — 原生 UI 操作脚本

对 Light/Dark 分别执行并记录以下顺序，自动化必须能证明发生了真实原生输入。

1. 添加 Collider/Rigidbody，修改 motion、mass、shape、center；检查 Inspector 回读及 body 数。
2. 改 shape 后 Undo/Redo，检查尺寸/类型和世界同步；删除组件后 Undo，检查重新生成合法 body。
3. 多选两个实体修改 friction，只撤销一次恢复两者；不同值状态不能误写为默认值。
4. 保存隔离场景后重新加载；Prefab 实例改 mass，执行 revert/apply，检查持久数据与实际模拟一致。
5. Play→Pause→单步→Stop，再 Simulate→修改/增删实体→Exit；核对 M2 恢复契约。
6. 启用 debug draw，调整 center/axis，检查与模拟形状重合；界面切主题后不丢输入状态。

### M5.5 — 数值、画面与 Player 分层验收

- 堆叠 fixture 600 步后，所有 body 数值有限、未穿地，底层中心 y >=0.47 m；
  最后 120 步每个 box 高度峰峰值 <0.03 m、末线速度 <0.05 m/s。阈值先写入测试，不失败后临时放宽。
- 同时检查总高度合理及 body 数正确，避免“删掉不稳定物体”也通过静止断言。
- 按 render-frame-validation skill 采集连续帧和 debug draw 对照；记录帧号、相机和目标 RenderGraph 输出。
  teleport 的正确跳变不能误算为时序故障，常规运动不得倒退到 previous pose。
- Player 用同一 fixture/config 跑固定步并输出相同数值摘要，允许预先声明的浮点容差；不以画面相似替代比对。
- 核对 Player shader/asset/runtime dependencies 和 executable 来源，沿现有打包入口生成隔离输出；不手拼未验证 DLL。
- 运行自然退出并验证无残留进程/世界；启动或退出失败必须保留日志和当前阶段状态，不能只报告 Editor 通过。

### M5.6 — 收尾交接

- 运行 M0–M4 已定义的相关回归，不重新发明一套仅验证 UI 的验收标准。
- `m5-validation.md` 提供每项用例结果、实际命令、截图/数值路径、二进制 hash 和未验内容。
- 架构文档列明 world owner、线程约束、固定步顺序、组件迁移、API 语义及父变换/缩放限制。
- 检查 README/progress 的最终状态与报告一致；只有全绿才整体移入 completed。

## Failure Boundaries

- 缺少 native input、实际 Player 或视觉证据时列为未验收，不用截图 transport 成功替代。
- 若无暂停/单步的现成 UI，先记录现有入口并补最小原生接入；不能画无功能按钮通过用例。
- 同时出现与本任务无关的 renderer/package 问题，先定位并记录影响；不得扩大为无边界渲染重构。

## Tests

- B1 Light/Dark 都做原生输入验证：组件添加/编辑、Undo/Redo、多选、保存加载、Prefab override。
- 捕获静态尺寸/center 对齐及运动连续帧；运输完成、图像分析和实际视觉验收分别记录。
- 演示场景运行 600 步以上；基础堆叠无明显爆炸/持续沉降，有限数值；按固定 fixture 预设并记录位置/速度阈值。
- Editor/Player 分别执行启动→模拟→自然退出，核实二进制/资产来源；重复切场景、Play/Stop 与多线程渲染路径。
- 仅运行与改动相关的 2D、资产/Prefab 回归及 Debug 构建；性能记录只是基线，不声称收益。

## Acceptance Criteria

- [x] 原生 UI、两主题、Undo/Redo、Prefab 和 debug draw 验证通过。
- [x] Editor/Player 实际运行、自然退出、生命周期和数值验收通过；截图不替代模拟结果。
- [x] 实际视觉验收有明确结论；若需用户验收尚未完成，保持 M5 InProgress，列清证据与待验项。
- [x] M0–M4 无未解决失败，文档/迁移/已知限制完整，diff 无无关清理。

## Outcomes / Archive Gate

写 `m5-validation.md`；progress 汇总实现、证据及 Known Follow-ups。全部门槛满足才将所有 milestone 置 Passed，
更新长期架构，将整个目录移入 `Doc/exec-plans/completed/`。不能以“基本可用”替代最终验收。

最终执行与证据见 [m5-validation.md](m5-validation.md)。原生模式入口落在 Toolbar：Pause / Step / Simulate-Exit Sim / Stop；
保留 selected/Pick 的碰撞体绘制范围，不把本阶段验收扩大为全 Editor 主题、全部绘制状态或性能验收。
