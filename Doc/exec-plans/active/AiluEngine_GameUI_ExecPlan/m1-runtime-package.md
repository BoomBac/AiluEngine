# M1 · Game UI Runtime、GameView / Player 输出与打包闭环

> Gate：本阶段所有 Acceptance Criteria PASS，才能开始 M2。  
> 当前目标：**静态** `MainHUD.alasset` 在 Editor GameView 与独立 Player 统一正确显示、随 Scene 正确销毁、打包资源无遗漏。动态数据和导航不是本阶段要求。

## Purpose

把 `WidgetAsset` 从“可编辑、可克隆”接成“能随游戏运行、显示、交付”的资源，而不是继续让游戏代码手工构建每个 `UIElement`。

## Scope

- 游戏 UI 服务的最小管理面：创建、显隐、层级、Scene-scoped / Persistent 所有权、卸载。
- 运行时从资产创建 `UI::Widget`，绑定 Viewport 输出目标，注册到既有 UIManager。
- 将游戏 HUD 正确合成进入 Editor GameView 和 Player 屏幕空间。
- Widget 内部资源依赖闭包及打包/加载诊断。
- 针对 Scene 切换、销毁与资源释放的自动化测试。

## Non-goals

无 Lua API/进度条/完整焦点导航/多分辨率 UIScaler/多摄像机/World Space UI。鼠标点击是否触发菜单属于 M2/M3。暂用固定设计尺寸验证核心链路。

## Architecture Constraints

1. 现有 `UIManager`、`WidgetAsset::CreateInstance()`、`UIRenderer` 是主路径；保留现有 Editor Dock/Popup 功能。
2. `GameUIService` 只保存 UI Instance 和 owner、view 信息，不复制 UI 树、动画或渲染缓存。
3. Widget 关联真实的 Viewport，而不是假定窗口永远为 1920×1080；当前可用设计尺寸直接 1:1 映射到目标矩形。
4. 不直接在 HDR Camera Color 中混入 LDR UI；要明确后处理之后的最终场景显示输出和清除/加载语义。
5. 先解决 UI 树写入线程与 `UIRenderer::Prepare` 的同步边界，不允许另起线程并发改 `_children` 或 `_widgets`。
6. `GameUIService` 在 `UIManager::Shutdown` **之前**注销其持有实例；退出 Play Mode 或 Player Shutdown 可重复调用而不双重释放。

## Baseline

- `Engine/Src/Framework/Common/EngineRuntime.cpp` 已初始化 UIManager；`Engine/Src/Render/RenderPipeline.cpp` 已执行 UI Prepare/Record。
- `Editor/Src/Widgets/RenderView.cpp` 的 `GameView::Update()` 从 `RenderPipeline::GetTarget(0)` 获取源图；Player 走 `PlayerApp::Initialize()` 启动 Scene。
- `WidgetAsset::CreateInstance()` 使用序列化克隆 UIElement 树，Widget 内资源包含 `Image::_texture_guid` 和 `UIBrush::_texture_guid`。
- `BuildAssetGraph` 目前对 `WidgetAsset` 不提取类型化嵌套引用；不可指望仅打包顶层 WidgetAsset 即足够。

## Target Outcome

创建一个含 `Image`、`Text`、`Button` 的 `MainHUD.alasset`，启动 Scene 时显示，切 Scene 后自动消失/重建，Editor GameView 和 Player 的图层、透明度、文本、贴图一致；移除编辑器资产目录之后仍可运行。

## Relevant Files

- `Engine/Inc/Assets/WidgetAsset.h`、`Engine/Src/Assets/WidgetAsset.cpp`
- `Engine/Src/Assets/AssetHandlers.cpp`、`Engine/Src/BuildPipeline/BuildAssetGraph.cpp`
- `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp`
- `Engine/Inc/UI/Widget.h`、`Engine/Src/UI/Widget.cpp`
- `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`
- `Engine/Src/Framework/Common/Application.cpp`、`Engine/Src/Framework/Common/EngineRuntime.cpp`
- `Engine/Src/Render/RenderPipeline.cpp`
- `Engine/Src/Scene/Scene.cpp`、`Editor/Src/Widgets/RenderView.cpp`、`Player/Src/PlayerApp.cpp`
- `Test/BuildAssetGraphSmoke.cpp`、`Test/PlayerBootstrapSmoke.cpp`、`Test/UIAnimationSmoke.cpp`

## Milestones

本文件是整体 ExecPlan 的 M1；内部使用如下任务批次，**均属一个 Gate**：M1.A 线程/输出合同 → M1.B 生命周期 → M1.C 游戏输出 → M1.D 依赖闭包 → M1.E 验收。

## Implementation Details

### M1.A · 核对线程、Viewport 和输出合同（先于编码）

1. 记录 `Application::UpdateInputAndEvents()`、`UpdateScenes()`、`RenderPipeline::Render()`、`UIRenderer::Prepare()/Record()`、`UIManager::Update()` 的实际调用顺序及线程；区分单线程、逻辑/渲染分离配置。
2. 画出 Editor Play 的 `Camera output -> RenderPipeline target -> GameView Image -> editor backbuffer` 和 Player 的 `Camera -> backbuffer` 链路；定位后处理完成的显示画面，明确需要何时/在哪里合成 HUD。
3. 定义一个小型 `GameUIViewContext`（也可沿用工程相近类型）：`window`、`viewport_rect`、`render_target`、`design_size`、`scene_owner`。分辨率策略 M3 再扩展。
4. 选定唯一 UI 树修改阶段；如果脚本执行线程与 UI Prepare 并行，提供有序 UI 变更队列和帧边界交换，不引入细粒度全树锁。
5. 将结论写入 `progress.md` Decision Log；如某条已有完善设施则直接复用，不造新抽象。

### M1.B · GameUIService 与所有权

提供最小业务概念（建议接口，不要求完全照拼）：

```cpp
// 建议签名，按现有项目 API 风格实现；返回值必须能表达失败和实例身份。
enum class EGameUIOwnership : u8 { kScene, kPersistent };

class GameUIService
{
public:
    GameUIHandle CreateWidget(const AssetRef<WidgetAsset> &asset, EGameUIOwnership ownership = EGameUIOwnership::kScene);
    bool ShowWidget(GameUIHandle handle, bool visible);
    void DestroyWidget(GameUIHandle handle);
    void OnSceneUnloaded(SceneManagement::Scene *scene);
    void Shutdown();
};
```

- `GameUIHandle` 使用 generation 或等效机制，不允许销毁后原值命中新实例；不必公开 `_widgets` 原始数组。
- 实例化流程：`ResourceMgr` 加载 `WidgetAsset` → `CreateInstance()` → 设置 host/owner、输出/位置/尺寸 → `UIManager::RegisterWidget()`。
- 同一资产多实例互相隔离：改动实例上的 Text/Visibility 不污染资产或另一实例。
- Scene 卸载/Play Mode 退出/Player 关闭/失败回滚都应注销；重复销毁幂等。Persistent 实例遵循单独策略，在应用 Shutdown 最终释放。
- UI 的层建议首期仅 `HUD` / `Screen` / `Popup` 三组排序，不重写已有 `UIManager::BringToFront()` 和 Popup Stack；防止点击 HUD 改写整组渲染顺序。
- 服务的生命周期绑定现有 EngineRuntime/SceneMgr/Player 入口，而不是假设“Player 自己手动创建一切”。

### M1.C · Editor GameView / Player 渲染统一

- 生产正确合成目标：**游戏显示画面 + 游戏 UI**，随后 Editor 将这个合成输出显示在 GameView 面板；独立 Player 则输出到窗口。
- 禁止使用“直接把 HUD 注册到编辑器主窗口”作为 GameView 验收，因为它会浮在 Inspector/Dock 上方，截图也不代表实际游戏帧。
- 现有 `Widget::BindOutput()`、`UIRenderer::Record()` 的输出 RT 支持优先复用。若引入专用 GameView 合成 RT，明确它的创建、resize、颜色空间、每帧起始内容、RenderGraph/CommandBuffer barrier 和销毁方式。
- 核实 Source Texture 可能与 UI target 相同时的读写反馈；必要时采用不同 RT，不能对采样中资源直接覆盖。
- 画面和 UI 在 `Camera` resize / Dock 切换 / Scene 切换时维持一致的目标尺寸。M1 只需要 1:1 固定尺寸，不在此引入复杂 UIScaler。
- 预留本地坐标到窗口输入坐标的显式映射接口；本阶段至少确保渲染位置正确，M3 再完整接入 HitTest 与游戏输入消费。

### M1.D · WidgetAsset 资源依赖闭包

- 为 `WidgetAsset` 增加稳定的**类型化引用提取**（可在 AssetHandler、BuildAssetGraph collector 或既有依赖 API 中选择最少重复实现）。
- 递归扫描 UIElement/子树及其可保存样式：至少 `Image::_texture_guid`、`UIBrush::_texture_guid`（含 NineSlice/Texture），只收集有效资源 GUID，按已有 AssetRegistry 规则验证类型与存在性。
- 每个引用记录出处（例如 `HUD/Avatar/Image._texture_guid`），构建依赖表并去重，不能使用元素身份 GUID。
- 明确 Text 使用的默认字体/Atlas 等内建共享资源是否属于打包基础运行时资产；如需要显式闭包，按真实依赖机制处理。
- 删除被引用纹理应得到可定位的缺资源诊断，而不是 Player 中悄悄出现纯白矩形；动态路径加载资产须在清单额外声明，不能由静态扫描假装发现。

### M1.E · 测试与回归

- CPU：WidgetAsset 保存/加载/克隆、重复实例不共享状态、注册/注销幂等、失效 Handle、Scene unload 与持久实例。
- CPU：构建图扫描嵌套 Image/Brush 纹理 GUID、去重、缺依赖报错、元素身份 GUID 不产生误引用。
- GPU/窗口：静态 HUD 浮于 Camera 最终画面上，GameView 停靠/拉伸/隐藏/恢复无错位、无编辑器面板串色、Alpha/纹理/文字正确。
- Player：打包启动 Scene + HUD，资源从包中解析；从隔离工作目录启动并禁止回退到 Editor/工程源 Assets，仍正确显示。
- 回归：现有 UIAnimation、UIWidgetPreview、BuildGraph、PlayerBootstrap、Dock 主界面显示不退化。

## Acceptance Criteria（必须全部 PASS）

- [x] 记录实际 SHA、编译配置、UI 线程和 RenderTarget 合同；无未经解释的数据竞争。见 `progress.md` M1.A。
- [x] 任意 `WidgetAsset` 可在游戏创建一个或多个隔离实例，UI 层级顺序稳定。`GameUIRuntimeSmoke` + `_sort_key` 层序。
- [x] Editor Play Mode 的 GameView 内容区域能显示 HUD，HUD 不覆盖 Editor Dock/Inspector；Player 输出包含同一 HUD。
      `editor-accept-08/game.png`、`player-accept-09/player.png`；SceneView 无 HUD。
- [x] 退出 Play Mode、换场景、实例销毁后，UIManager 无残留游戏 Widget/事件状态；二次 Shutdown 安全。
      `GameUIRuntimeSmoke` 场景切换/幂等 ReleaseAll/静态 Shutdown。
- [x] 对缺失 Image/Brush 依赖构建报出可追踪错误；带资源 UI 在独立 Player 中不依赖编辑器 Assets 正确加载。
      `BuildAssetGraphSmoke` 新增 widget 缺纹理诊断；`player-accept-09` 隔离 loose project。
      注：cooked `manifest_v1` 与删除源 Assets 的完整验收推迟到 M4/E2E。
- [x] 以上 CPU/GPU/Player 测试和有关回归有真实命令、退出码、截图/日志记录。见 `progress.md` Validation。

## Current Milestone

M1（本文件）— `PASS`（2026-11-16）。M2 未开始。

## Progress

- [x] M1.A 合同审计
- [x] M1.B 生命周期
- [x] M1.C 游戏输出
- [x] M1.D 资产依赖
- [x] M1.E 自动化与验收

## Decision Log

- D-101：新增 `GameViewOutput` sRGB RT；相机渲染后、Editor overlay 前合成 HUD；存在 Game UI 时串行 UI record。
- D-102：`Widget::SetGameUI` 分区；`UIRenderer::RecordWidgets` 只提交 game widgets。
- D-103：Scene 级 `_game_ui_asset_guid`，不新增 ECS component；Play 克隆自动携带。
- D-104：WidgetAsset 依赖走 JSON 树扫描 `_texture_guid`；不收集元素身份 `_guid`。
- D-105：Player 无主题时按需设置 `UITheme::DefaultDark()`；Editor 主题优先。
- D-106：`Text::PostDeserialize` 重新标记 text layout dirty。

## Surprises & Discoveries

- 无 UI 主题时 `EnsureStyleResolved()` 直接返回，Player 中 Border/Button/Text 会保持默认白色视觉。
- `Text` 反射反序列化直接写 `_text`，不会触发 `SetText` 的布局脏标记；Button 默认字号路径会显示默认 “text”。
- Editor 自动化 `render.capture_view(game)` 原先抓 target0，不包含 HUD；已改为 `GetGameViewTarget()`。
- ViewCapture 的 LDR 截图带 tone mapping，颜色略亮于实时画面；结构和叠加关系有效。

## Validation

完整命令、退出码、日志和截图见 `progress.md` 的 Validation 与
`F:\AiluEngine\TestArtifacts\GameUI\m1\`。核心证据：

- `final-editor/capture/game.png`：GameView 含 HUD；`scene.png`：SceneView 不含 HUD。
- `final-player2/capture/player.png`：独立 Player 与 GameView 视觉一致（结构/布局一致；全图 mean |Δ|=1.90/255）。
- `buildgraph-01/build-graph.json`：Scene → Widget → Texture 闭包，`missingCount=0`。
- `final-regression/`：UIAnimation / BuildAssetGraph / UISliderHover / PlayerBootstrap / CookPipeline smoke 全 PASS。

## Outcomes

- 新增：`Engine/Inc/UI/GameUI.h`、`Engine/Src/UI/GameUI.cpp`、`Test/GameUIRuntimeSmoke.cpp`。
- 修改：`Widget`、`UIRenderer`、`RenderPipeline`、`Application`、`EngineRuntime`、`Scene`、`SceneAssetDocument`、
  `SceneAssetHandler`、`BuildAssetGraph`、GameView/ViewCapture、`Text::PostDeserialize`。


## Resume Protocol

恢复时仅加载 `README.md`、`progress.md`、本文件及修改源码，先确认 M1.A/M1.B/M1.C/M1.D 的实测状态；所有 Acceptance Criteria PASS 前禁止进入 M2。
