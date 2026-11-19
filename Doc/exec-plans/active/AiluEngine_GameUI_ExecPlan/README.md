# AiluEngine · Game HUD & Widget Runtime ExecPlan

> 状态：M1、M2、M3 PASS（2026-11-16）；M4.A 实现已落地，M4.B/C 实现进行中，验收按用户要求稍后统一执行。  
> 范围：以 2026-11-16 查看 `BoomBac/AiluEngine` 的 `master` 分支所得代码结构为基线；执行时必须重新记录 `git rev-parse HEAD`。  
> 原则：**先实现一条游戏 HUD 的最小发布闭环，再优化通用性。每个 Milestone 独立验收，未通过不得进入下一个。**

## Purpose

把现有面向编辑器已经相对成熟的 `UI::Widget / UIElement / UIRenderer / WidgetAsset / WidgetEditor` 贯通至**游戏运行时**：能够在编辑器创建 HUD 资产，在 Play Mode 的 GameView 中正确呈现，响应游戏逻辑，在打包后的独立 Player 中按相同语义工作。重点是连接缺失的运行时服务和资源流程，而不是重写 UI Framework。

## Scope

1. 游戏 UI 服务：资源实例化、分层、场景/跨场景所有权、显隐、销毁、窗口/Viewport 绑定。
2. 统一 Editor GameView / Standalone Player 游戏 UI 输出、坐标与输入范围。
3. `WidgetAsset` 内部纹理等资源的静态依赖收集和 Player 打包闭包。
4. C++ / Lua 最小运行时 UI 接口，安全的元素引用、更新、事件订阅与清理。
5. HUD 分辨率缩放、输入消费、焦点和基础键盘/手柄导航。
6. Widget Editor 游戏预览及端到端验证；补充最小 ProgressBar。

## Non-goals

- 不重写 `UIElement`、现有布局容器、`UIRenderer`、`DockManager` 或整个 RenderPipeline；允许为正确提交和输出目标做**局部接入修改**。
- 不引入完整 MVVM、反应式 Binding、Blueprint/可视化 UI 脚本、独立 UI Animation Asset 系统。
- 不强制支持世界空间 UI、VR、多摄像机 UI、多人分屏、跨窗口拖拽 UI、完整移动端触摸/安全区或 Localization。
- 不为 HUD 开发第二套独立 Renderer，不将 Unity/UE 架构照搬到引擎。
- 不把 E2E 测试中现有的世界空间 Sprite HUD 当作真实 Widget HUD 验收通过。

## Architecture Constraints

1. **保持职责边界**：`UIManager` 管理底层注册、绘制顺序、焦点、Popup、动画；新增轻量游戏服务负责资产、Scene 生命周期、可见层、逻辑接口和 Viewport；不要让业务脚本直接注册/注销底层 Widget。
2. **避免双份 UI 实现**：`WidgetAsset::CreateInstance()`、`Widget::BindOutput()`、`UIRenderer::Prepare()/Record()`、现有缓存/Dirty Invalidation 是优先复用点。
3. **窗口与视口不等价**：编辑器 GameView 是 Dock 内容矩形；Player 为窗口内容矩形。渲染本地坐标、输入窗口坐标、设计坐标应有明确转换，不能简单共用 `Widget::_position` 做所有转换。
4. **颜色/合成正确**：HUD 应出现在经过最终后处理、正确呈现到 GameView/窗口的游戏画面之上；核实 LDR/sRGB、Alpha、输出 RT 生命周期及清除/加载语义。禁止把 Editor UI 误写进游戏截图/场景纹理。
5. **线程与阶段**：先审查 `Application::UpdateInputAndEvents/UpdateScenes`、`UIRenderer::Prepare`、渲染线程提交与脚本回调的实际线程。所有 UI 树修改必须有确定的 UI owner thread 和安全阶段；其他线程写入需排队，不能让渲染录制与游戏逻辑并发修改同一棵树。
6. **引用安全**：UI 实例采用可失效句柄或弱引用；离开场景、控件删除、Asset Reload、Popup 关闭后不能悬挂；事件订阅必须可撤销；保留现有 `UIElement` 的稳定 GUID。
7. **资产依赖闭包**：按字段和资产类型收集引用，**不可**把 `UIElement::_guid` 等实例身份 GUID 当成资源 GUID；缺资源产生确定诊断。
8. **编码风格**：C++17/20 现有项目标准，局部变量 `lower_snake_case`、成员 `_lower_snake_case`、静态变量 `s...`、常量 `kCamelCase`、类/结构体和函数驼峰；尽量保持 160 列，遵守 `.clang-format` 和既有模块接口。
9. **最小改动可回退**：不为测试添加隐形生产环境开关；每阶段的新增接口与数据均有明显所有权；不破坏编辑器 Dock UI 与现有 UI Animation/缓存回归。

## Baseline（已查阅的代码证据；不是测试通过声明）

| 设施 | 当前状态 / 问题 | Relevant Files |
|---|---|---|
| UI 初始化 | `EngineRuntime` 初始化 `UIManager`，`RenderPipeline` 已调用 `UIRenderer::Prepare/Record` | `Engine/Src/Framework/Common/EngineRuntime.cpp`、`Engine/Src/Render/RenderPipeline.cpp` |
| Widget / Asset | Widget 树、Clone、序列化、WidgetAssetHandler 存在 | `Engine/Inc/UI/Widget.h`、`Engine/Src/Assets/WidgetAsset.cpp`、`Engine/Src/Assets/AssetHandlers.cpp` |
| GameView | 当前 GameView 将 `RenderPipeline::GetTarget(0)` 作为 Editor Image 显示；需定义游戏 HUD 的独立输出层 | `Editor/Src/Widgets/RenderView.cpp` |
| Player | 已加载启动 Scene 并进入 Play Mode；未查到相应游戏 HUD 资产实例化入口 | `Player/Src/PlayerApp.cpp` |
| 资产闭包 | `BuildAssetGraph` 将 WidgetAsset 视为无额外类型化运行时依赖；Image/Brush 可包含纹理 GUID | `Engine/Src/BuildPipeline/BuildAssetGraph.cpp`、`Engine/Inc/UI/Basic.h`、`Engine/Inc/UI/Style/UIStyleBasic.h` |
| 逻辑接口 | 现有 Text/Image/Slider/Button 有 C++ 控制能力；未发现游戏级 Widget/Lua API | `Engine/Inc/UI/Basic.h`、`Engine/Src/Framework/Script/ScriptSystem.cpp` |
| UI 输入 | `UILayer` 路由鼠标、键盘、文本；底层 InputAction/Gamepad 存在，但 UI Navigation 尚待补齐 | `Engine/Src/UI/UILayer.cpp`、`Engine/Inc/UI/UIElement.h`、`Engine/Inc/Input` |
| 端到端已有样例 | 现有 Mario/Space Shooter 以 Sprite HUD 绕行；仓库文档明确记录 Lua UI/Text binding 缺口 | `Doc/architecture/e2e-game-acceptance.md` |

> **执行前基线步骤**：记录提交 SHA、Debug/Release 可用 preset、既有 `UIAnimationSmoke`、`UISliderHoverSmoke`、`UIWidgetPreviewRegression`、`BuildAssetGraphSmoke`、`PlayerBootstrapSmoke`、`CookPipelineSmoke` 的实测结果。已有失败记为 Baseline Fail，不得误标为本计划造成的回归或擅自修改断言阈值。

## Target Outcome

使用 Widget Editor 创建 `MainHUD.alasset`：血量数值/进度条、弹药数量、技能图标、暂停按钮；游戏 C++ 或 Lua 在角色状态变化时更新 UI；暂停菜单接受鼠标和键盘/手柄；GameView 与打包 Player 显示/交互一致，切换场景和关闭菜单后没有残留注册、事件或资源，打包后不依赖编辑器 Assets。

### Architecture Sketch

```text
Game Scene / Gameplay Scripts
          |
          v
GameUIService  (instances, ownership, layers, safe handles, UI commands)
          |
          +---- WidgetAsset -> CreateInstance() -> UI::Widget/UIElement
          |
          +---- GameUIViewContext (design/viewport/target/input transform)
                       |
                       v
             existing UIManager + UIRenderer
                 /                 \
     Editor GameView output      Player backbuffer
```

`GameUIService` 是建议名称，最终可依照现有命名约定调整；不要为它再套一套 Manager / Subsystem / Controller / Factory 的深层抽象。

## Relevant Files

- `Doc/game-ui-workflow.md`
- `Engine/Inc/UI/Widget.h`、`Engine/Src/UI/Widget.cpp`
- `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp`
- `Engine/Inc/UI/UILayer.h`、`Engine/Src/UI/UILayer.cpp`
- `Engine/Inc/UI/UIElement.h`、`Engine/Src/UI/UIElement.cpp`
- `Engine/Inc/UI/UISlot.h`、`Engine/Src/UI/Container.cpp`
- `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`
- `Engine/Inc/Assets/WidgetAsset.h`、`Engine/Src/Assets/WidgetAsset.cpp`
- `Engine/Src/Assets/AssetHandlers.cpp`、`Engine/Src/BuildPipeline/BuildAssetGraph.cpp`
- `Engine/Src/Framework/Common/Application.cpp`、`Engine/Src/Framework/Common/EngineRuntime.cpp`
- `Engine/Src/Scene/Scene.cpp`、`Engine/Inc/Scene/Scene.h`
- `Engine/Src/Framework/Script/ScriptSystem.cpp`、`Engine/Src/Framework/Script/ScriptInput.cpp`
- `Engine/Src/Render/RenderPipeline.cpp`
- `Editor/Src/Widgets/RenderView.cpp`、`Editor/Src/Editors/Widget/WidgetEditor.cpp`
- `Player/Src/PlayerApp.cpp`
- `Test/`（新增/扩展最小自动化与回归）

## Milestones

| 阶段 | 任务详情 | 独立交付与验收 |
|---|---|---|
| **M1** Game UI Runtime + Package | [m1-runtime-package.md](m1-runtime-package.md) | 静态 MainHUD 资产在 Editor GameView 和独立 Player 正确绘制；Scene 切换无残留；资源闭包正确 |
| **M2** Gameplay Bindings | [m2-gameplay-bindings.md](m2-gameplay-bindings.md) | C++/Lua 更新血量/弹药，暂停按钮事件与资源释放可靠 |
| **M3** Input + Resolution | [m3-input-scaling.md](m3-input-scaling.md) | 多比例适配、游戏/UI 输入隔离、键盘/手柄导航与焦点恢复 |
| **M4** Authoring + E2E | [m4-authoring-acceptance.md](m4-authoring-acceptance.md) | 编辑器完成一套 HUD、重新打开/打包运行、自动化回归及有依据的性能检查 |

## Current Milestone

**M4 · Authoring + E2E**（M4.B Cooked `manifest_v1` E2E、M4.C Reload/自毁安全/500×3 压力与诊断、M4.D 1920×1080 性能基线均已 PASS；M4.A Editor 交互与物理手柄保持 `USER_SKIPPED`，待用户最终确认）。
其他 Milestone 文件按需再读。

## Progress

- [x] M1：静态 HUD 运行时、GameView/Player 输出及依赖闭包。
- [x] M2：C++ / Lua 安全控制接口与动态数据。
- [x] M3：UIScaler、Input Routing、Navigation。
- [ ] M4：Widget Editor 体验和 E2E / 性能验收。

M1 实施细节、证据与遗留项见 `progress.md` 和 `m1-runtime-package.md`。

## Decision Log

- D-001：保留现有 Retained Mode UI 框架，新增薄 GameUIService；**预设决策**，M1 可根据代码实证微调名称，不可无依据扩张架构。
- D-002：仅首期支持 Screen Space、单 GameView、单 Player 主窗口；其他模式列入 follow-up。
- D-003：M2 优先显式 Controller / Setter / 事件回调；暂缓数据绑定框架。
- D-004：M1 先解决资源/输出闭环；缩放与 Navigation 延至 M3，避免同一里程碑跨太多面。
- D-005（M1 实施）：Game HUD 统一合成到 `RenderPipeline::GameViewOutput`（sRGB LDR），Editor GameView 与 Player 共用；
  game widgets 通过 `Widget::SetGameUI` 与 Editor overlay 分区提交，存在 Game UI 时 UI record 串行执行。
- D-006（M1 实施）：Scene 通过 `SceneAssetDocument._game_ui_asset_guid` 声明 HUD，不新增 ECS component；
  Play-mode Scene 克隆自动携带该引用。
- D-401（M4 实施）：GameUI Button/Cancel channels 由 Widget 实例拥有；`Delegate::EventView` 使用 weak state，释放后安全失效；
  不使用 service-lifetime channel 列表，避免动态菜单 churn 时持续累积空 Delegate。

## Surprises & Discoveries

- `WidgetAsset` 已有真正的反射序列化和克隆机制，勿再定义重复的 HUD 数据文件格式。
- UI 几何缓存与纹理缓存已有独立机制；无证据不得直接增加“每 Widget 一个 RT”的默认渲染路径。
- 现有 E2E Sprite HUD 成功不代表 Retained Widget 已支持游戏运行时。
- 如执行时发现 `master` 已发生功能变化，先更新此处的 Baseline/Decision Log，再局部调整当前 Milestone，不能默默覆盖新实现。
- M1 发现：无 UI 主题时 `EnsureStyleResolved()` 直接返回，Player 中 Border/Button/Text 保持默认白色视觉；
  GameUIService 仅在无主题时补 `DefaultDark`。
- M1 发现：`Text` 反射反序列化直接写 `_text`，默认构造的文本布局需要 `PostDeserialize` 重新置脏。

## Validation（全局规则）

1. 每个 Milestone 先完成其文件内的测试，再回归既有 UI/Player/Build 测试；**不通过则标记 BLOCKED 或 IN_PROGRESS，不开始下一阶段**。
2. 给出 Debug 和适用时 Release 的构建/测试命令、退出码、日志路径、可复现步骤；未运行写 `NOT RUN`，不可猜测 PASS。
3. 同时验证 Editor Play 与独立 Player。只有 Editor GameView 截图不足以证明部署成功。
4. 视觉必须核查：透明叠加、文字可读、控件顺序、窗口缩放、内容区域裁切、HUD 与编辑器 UI 不互相污染。
5. 保留已存在的 UI Animation、缓存、Dock、输入等回归，不得靠关闭现有能力让新增测试通过。
6. 性能阈值需从本机同配置稳定基线推导，拒绝凭空设定绝对耗时或吞吐要求。

## Known Follow-ups

World Space UI、多人分屏、移动端触摸/全面 Safe Area、完整本地化、富文本、复杂可虚拟化清单、UI Animation Asset、声明式数据绑定、UI 主题资产化和无障碍支持。仅在目标游戏明确需要时开独立计划。

## Outcomes

M1 已交付：

- `GameUIService`：WidgetAsset 实例化、Scene/Persistent 所有权、generation handle、显隐、层序、ViewContext。
- `RenderPipeline::GameViewOutput`：Editor GameView 与 Player 共用的 sRGB HUD 合成面。
- `SceneAssetDocument._game_ui_asset_guid`：Scene 级 HUD 声明；Play-mode 克隆/切换自动创建/释放。
- `BuildAssetGraph`：Scene → WidgetAsset → Image/Brush 纹理闭包、origin 诊断、身份 GUID 排除。
- 默认 Game UI 主题与 `Text::PostDeserialize` 布局修复。
- 自动化：`GameUIRuntimeSmoke`、`BuildAssetGraphSmoke` 扩展、Editor/Player 截图驱动与证据目录。

M2 期望：C++/Lua 安全控制面与动态数据；M3：缩放/输入/导航；M4：Editor authoring 与完整 cooked E2E/性能。

## Resume Protocol

1. 先读本 `README.md` 与 `progress.md`，确认 `Current Milestone` 与其 Gate。
2. 只打开当前的 `mX-*.md`，检查 `git status`、当前 SHA、既有变更和当前验证记录。
3. 从 `progress.md` 的 `Next Step` 开始；不重做已验证任务，不回滚其他人的工作。
4. 每一个实现批次及时记录 Decision Log / Surprises / Validation 与关键文件。
5. 当前 Milestone 的 **Acceptance Criteria 全部 PASS** 后才在 `progress.md` 标记通过、切换下一阶段。
6. 上下文压缩/会话结束前写清本阶段实际结果、失败复现、未完成项及下一条可执行命令。
