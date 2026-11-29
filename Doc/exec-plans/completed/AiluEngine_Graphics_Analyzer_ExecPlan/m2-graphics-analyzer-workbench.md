# M2 — Native Graphics Analyzer Workbench

## Purpose

将 FrameDebuggerWindow 与 RenderGraphTextureWindow 的主要工作流迁移到一个原生 DockWindow：`GraphicsAnalyzerWindow`。

M2 只做工作台和交互整合；RenderGraph DAG Canvas 在 M3 实现。

## Scope

- 新建统一 Graphics Analyzer DockWindow。
- 统一 Capture / Live / Captured 状态入口。
- 统一 View / Graph Execution 来源选择。
- 迁移 Frame Debugger 的 Event Tree、Filters、Inspector 和 Binding 诊断。
- 迁移 RenderGraph Texture Window 的 Resource List、Pass Access、Preview 和 Thumbnail 控件。
- 建立共享 `FrameAnalysisSelection`。
- Pass、Event、Resource、Access 和 Texture Preview 之间双向联动。
- 保留旧窗口的原有功能，直到新窗口完成回归。

## Non-goals

- 不在 M2 实现 Graph DAG Canvas。
- 不改变 FrameCapture / RenderGraph 数据模型。
- 不实现 Captured Texture 历史留存。
- 不重写现有 GPU Preview Pass。
- 不重新设计整个 DockManager、UI Framework 或主题系统。

## Architecture Constraints

### 1. UI Ownership

Graphics Analyzer Window 只拥有 Editor UI 状态：

- 当前 Frame / Capture Revision。
- 当前 View / Graph Execution。
- 当前 Event / Pass / Resource 选择。
- 搜索、过滤、Inspector Tab 和布局状态。
- Live Preview 请求参数。

Engine 仍拥有 FrameCaptureService 和 RenderGraphTextureDebugger。

### 2. Selection Context

候选 Editor-side Selection：

```cpp
struct FrameAnalysisSelection
{
    u64 _capture_revision = 0u;
    u64 _frame_index = 0u;
    u64 _view_id = 0u;
    u64 _graph_execution_id = 0u;

    u32 _event_id = ~0u;
    u32 _pass_record_index = ~0u;

    RGHandle _resource_handle{};
    u32 _access_index = ~0u;
    bool _is_output = false;

    u32 _mip_level = 0u;
    u32 _array_slice = 0u;
};
```

此结构是候选形状。实际字段按 M1 最终数据模型确定。

任何面板选择变化都必须通过统一 Selection Context 更新，不得各自保存互相矛盾的 Pass / Resource 状态。

### 3. UI Composition

建议布局：

```text
Graphics Analyzer
┌───────────────────────────────────────────────────────────┐
│ Capture | Live/Freeze | Frame | View | Search              │
├──────────────┬──────────────────────────┬─────────────────┤
│ Navigator    │ Main View                │ Inspector       │
│              │                          │                 │
│ Views        │ Events / Resources       │ Pass Summary    │
│ Events       │                          │ Pipeline State  │
│ Resources    │                          │ Geometry        │
│              │                          │ Bindings        │
├──────────────┴──────────────────────────┴─────────────────┤
│ Texture Preview / Thumbnail Strip                         │
└───────────────────────────────────────────────────────────┘
```

M2 Main View 暂时提供 Events 和 Resources 两种模式；Graph 模式在 M3 接入。

### 4. Existing Feature Preservation

FrameDebugger 原有功能必须保留：

- Capture 下一帧。
- Event Tree 层级和过滤。
- Draw / Dispatch / Barrier 详情。
- Pipeline State、Geometry。
- Resource Bindings、Binding Cache、Invalidation Reasons。
- Statistics 和 skipped / executed 状态。

Texture Window 原有功能必须保留：

- View Source 选择。
- Resource 搜索和列表。
- Pass Access Sequence。
- Before / After 选择。
- Mip / Array Slice。
- Display Mode、Exposure、Color Space。
- Fit / 1:1、缩放和平移。
- Freeze / Live。
- Thumbnail、All Live、Capture All、Pin。

某项功能若实际没有完成，必须在 M2 Baseline 中标明，不得因迁移而将未实现功能写成已完成。

### 5. Legacy Window Migration

- 不允许在新窗口中复制两套独立的 Engine 请求状态。
- 先抽取可复用的 Editor Panel / DataSource / Inspector 组件。
- 旧窗口在新窗口验收前保留，作为回归对照。
- 新窗口通过验收后，由集成者决定移除旧菜单入口、保留兼容入口或让旧入口跳转到新窗口。
- 不进行大规模 Dock Persistence 兼容重写。

### 6. UI Style

- 使用现有原生 DockWindow、SplitView、TreeView、UITableElement、Image、ScrollView。
- 不引入 ImGui 作为 Graphics Analyzer 主 UI。
- 遵循 `Doc/architecture/ui-design-system.md`、`ui-layout.md` 和 `Doc/editor-theme-visual-validation.md`。
- B1 Light / Dark 使用相同布局和交互契约。
- 隐藏窗口必须停止无意义的 Preview / Thumbnail 请求。

## Baseline

当前两个窗口是独立 DockWindow：

- `FrameDebuggerWindow` 直接读取 `FrameCaptureService::LatestCapture()`。
- `RenderGraphTextureWindow` 直接读取 Renderer 的 `RenderGraphDebugSnapshot` 和 Texture Debugger 请求 API。
- 两个窗口没有统一 Selection Context。
- FrameDebugger 的内部 EventTree / Binding DataSource 当前是窗口私有实现。
- Texture Window 的资源表和 Pass Access DataSource 当前也是窗口私有实现。

实施后的源码对照：旧两个 Dock 入口保留并包装共用 Panel，工作台没有另造一份 Engine capture/preview service。
原 DTO 未保存 native blend/raster PSO descriptor；Pipeline 页保留可用数据，缺失描述明确 unavailable，不把此能力算作迁移交付。
Barrier 保留 native resource 诊断身份、状态和所属 Pass；M1 已记录的 native/wrapper identity 空间差异仍使自动 RG resource handle 关联不可用，不能按名称猜测。
Buffer 仅显示真实 metadata/access，不伪造 texture descriptor；Captured 资源明确无历史像素。
旧 Thumbnail backend 按显示名称索引；同名不同 handle 的缩略图明确不可用，单资源可通过精确 access 选择。
上述为保留的源码基线/限制；已完成的原生回归不把这些缺失能力改写为可用。

## Target Outcome

用户只需打开 Graphics Analyzer：

1. 点击 Capture 捕获下一帧。
2. 选择 View。
3. 查看 Events 或 Resources。
4. 选择 Pass 后 Inspector 和 Resource Access 自动同步。
5. 选择 Texture Access 后底部 Preview 显示正确边界。
6. 选择 Draw 后 Inspector 显示原 FrameDebugger 的详细信息。
7. Live / Freeze / Capture 请求不会在多个窗口间互相覆盖。

## Relevant Files

- `Editor/Inc/Widgets/FrameDebuggerWindow.h`
- `Editor/Src/Widgets/FrameDebuggerWindow.cpp`
- `Editor/Inc/Widgets/RenderGraphTextureWindow.h`
- `Editor/Src/Widgets/RenderGraphTextureWindow.cpp`
- `Editor/Inc/Editors/TexturePreviewWidget.h`
- `Editor/Src/Editors/TexturePreviewWidget.cpp`
- `Editor/Src/Widgets/EditorLayer.cpp`
- GraphicsAnalyzerWindow / GraphicsAnalyzerModel / GraphicsAnalyzerPreviewState、FrameDebuggerPanel / RenderGraphTexturePanel。
- Test/GraphicsAnalyzerModelSmoke.cpp、GraphicsAnalyzerAcceptance.py、GraphicsAnalyzerFixture.py、GraphicsAnalyzerSubresourceFixture.py。
- `Editor/Inc/Dock/DockWindow.h`
- UI TreeView / UITableElement / SplitView / Image / ScrollView
- M1 交付的 Capture / Selection DTO

## Milestones

M2 依赖 M1 的稳定身份和 Capture Snapshot。M2 通过后 M3 才能接入 DAG Canvas。

## Current Milestone

M2 — Native Graphics Analyzer Workbench，ACCEPTED；本轮停止，不进入 M3。

## Implementation

### Step 1 — 建立 Editor Data Model

创建轻量 Editor-side Model / Controller：

- `GraphicsAnalyzerModel`：持有当前不可变 FrameCapture 和 Graph Snapshot 引用。
- `GraphicsAnalyzerSelection`：统一选择状态。
- `GraphicsAnalyzerController`：负责 Capture 状态轮询、View 切换和选择联动。

不要把 Renderer、RenderGraph 或 FrameCaptureService 的全局访问散落在每个 Widget 回调中。

### Step 2 — 抽取 Frame Event Panel

将当前 FrameDebuggerWindow 中可复用部分拆成 Panel：

- EventTree DataSource。
- Filter State。
- Event Detail Inspector。
- Binding Cache / Invalidation Table。
- Draw / Dispatch / Barrier Detail Builder。

Panel 接收 `Ref<const FrameCapture>` 和 Selection Callback，不自己创建第二套 Capture Session。

### Step 3 — 抽取 Resource / Preview Panel

将 Texture Window 中可复用部分拆成 Panel：

- Resource Table DataSource。
- Pass Access Table DataSource。
- Preview Toolbar。
- TexturePreviewWidget。
- Thumbnail Strip。
- Preview Request / Freeze / Thumbnail Controller。

保留 Renderer 现有 Preview API，不在 Editor 新增 GPU 复制路径。

### Step 4 — 新建 GraphicsAnalyzerWindow

1. 建立 Toolbar。
2. 建立 View / Graph Execution 选择。
3. 建立 Navigator。
4. 建立 Events / Resources Main View。
5. 建立 Inspector。
6. 建立底部 Preview。
7. 建立统一 Selection Context。
8. 将旧窗口的功能迁移到对应 Panel。

### Step 5 — 联动

- 选 Event：如果它属于 RenderGraph Pass，则选择对应 Pass。
- 选 Pass：刷新其 Input / Output Access。
- 选 Resource Access：更新 Resource Inspector 和 Preview Request。
- 选 Texture：刷新资源信息、Mip / Slice 和显示参数。
- 选 Draw / Dispatch：更新 Pipeline State / Geometry / Bindings。
- 选 Barrier：更新资源状态详情和关联 Resource。
- View / Graph Execution 改变时清理旧 Selection，拒绝过期 Preview Result。

### Step 6 — Dock / Menu Integration

公共菜单、Dock 注册、反射生成和 CMake 文件属于共享集成范围。

实现 Agent 先提交精确 `integration-request.md`；由集成者串行应用注册修改。不要直接覆盖 `EditorLayer.cpp` 或共享 CMake 文件。

### Step 7 — Legacy Retirement

只有 M2 Acceptance 全部通过后，才决定旧窗口入口的处理。不能在新窗口仍缺功能时提前删除旧窗口。

## Progress

2026-11-28：M2 工作台、共用 Panel、EditorApp-owned preview arbitration、菜单/反射和独立 CPU smoke 已完成。
160 项 CPU smoke、完整 build-debug（含 D014 Live 每帧 handle 重绑定修复）均 exit 0。
取得统一 GPU/Desktop lease 后，在私有源码/资源/build/project/runtime 运行原生回归；多 View、旧新窗口、双主题、Dock、
Mip/Slice/显示参数/Freeze/Thumbnails/单 mip未来图像序列均通过。私有宿主 exit 0、lease 释放、原空 Main 场景 hash 不变。
详细证据、失败尝试与保留限制见 progress.md 和 E2/native-acceptance-report.md；M1 性能 A/B 保持待验收。

## Decision Log

- D2.1：Graphics Analyzer 是统一 UI，不是统一 Engine Service。
- D2.2：所有跨面板联动通过一个 Selection Context。
- D2.3：旧窗口在新工作台验收前保留。
- D2.4：显式用户意图获得唯一 preview owner，自动刷新和注入选择不得抢占；失主清本地、只有当前 owner 可清 Engine 请求。
- D2.5：Freeze 暂停工作台 Live DTO 刷新并禁用 Pass/Access navigator，保证 selection、metadata 和 frozen image 的上下文一致。
- D2.6：旧图像序列动作（默认原生 DDS）标为未来 8 live frames；对同 View 多 execution 歧义明确拒绝，历史像素仍留 M4。

## Surprises & Discoveries

- 父 Border 的 AddChild 重建 LinearSlot，不继承 Panel 根 Fill 策略，嵌入工作台时需要显式 Fill/Fill。
- 旧反射生成器不识别 compact namespace 和 `final` 基类声明；新 reflected header 使用受支持写法，正常生成 namespace/base/constructor。
- Live access 重绑定会重置用户 mip/slice，现已保存并按新 descriptor clamp；CPU smoke 覆盖刷新和尺寸缩小。
- 选 Pass/清空选择必须清资源 Panel 的旧 access；失去 preview owner 后必须先清本地 frozen 状态，再接受新 selection。
- 普通 checkout Editor 退出会保存源码 Editor/Res/UI/main_widget.json，单改 cwd/dock-layout 不构成资源隔离。原生验收需私有源码/资源 runtime，不能盲目备份回写用户 dirty 文件。

## Validation

### Build / CPU

- [x] GraphicsAnalyzerModelSmoke：160 checks，CPU metadata/navigation/ownership only，exit 0。
- [x] 完整 build-debug：主 build-debug-02、私有 Editor build-editor-02 均 exit 0；正常 AiluHeadTool 生成。
- [x] 源码审计和 git diff --check；原 Inspector/filters/bindings/invalidation/statistics 保留，旧窗口复用同一 Panel。

### Functional

- [x] 下一帧 Capture / revision；七个同帧 View/execution 的非空选择切换和清理，历史 metadata 在源 scene 卸载后仍有效。
- [x] Event Tree 层级和 filters；真实 graph-owned Draw/Dispatch/Barrier 的 EventID、Pass 和详情字段一致。
- [x] 真实 Draw Geometry/Pipeline、Dispatch compute/groups、Barrier before/after/subresource；原六 Inspector tabs 和 bindings。
- [x] Resource/version、buffer metadata 与 Pass Access；LUT Before 和 Motion/Shadow After 真实预览。
- [x] Mip 1、array Slice 3、Depth Linear；RGBA 通道、曝光、色彩空间；Fit/1:1/缩放/平移像素变化与复原。
- [x] Freeze selection/metadata 不推进、冻结像素一致，恢复 Live 帧号推进。
- [x] Pin / Thumbnail / AllLive；64 MiB 超预算明确拒绝，以及低预算现有 PathTracing 图的六个同帧 CaptureAll 结果。
- [x] 原未来 8 帧按钮：单 mip input0 Completed 8/8、连续 source frame、有效默认 DDS 文件和 manifest。
- [x] 旧新窗口都可取得真实 preview；失主显示 not owned，关闭失主不清当前 owner，连续 Live 更新。
- [x] owner 隐藏/关闭、重开后清旧选择，再选资源恢复实际 Live/Freeze；正常 Editor shutdown 与 lease 释放。

### UI / observed lifetime

- [x] 最终私有二进制 Light/Dark 实际交互与截图检查；相同控件几何，测试 content_scale=1（96 DPI）。
- [x] 小尺寸 1100×760 Dock、原生滚动、分栏拖动、位置/尺寸恢复和隐藏/重开；未改 DockManager。
- [x] 旧 FrameDebugger 实际捕获/六页/筛选/缩放/关闭；旧 Texture 窗口实际 Live 图像和 ownership 回归。
- [x] 活动 preview 的窗口关闭/宿主正常 exit 0；未观察到本任务正常流程的 crash，不宣称 GBV、零 DebugLayer message 或多 DPI 认证。

### Acceptance Criteria

M2 已验收，限定为现有可用字段/格式/操作迁移无回归。图像 transport、自动数值/像素断言和代理实际截图检查分别留证。
不把 native blend/raster descriptor、barrier native↔RG identity 自动联结或历史像素当作本阶段交付。
保留的多 mip DDS backend 失败见 Known Follow-ups；单 mip 正向不替代其失败，也不因旧实现缺陷扩大本轮修改范围。

## Known Follow-ups

- Graph Tab 在 M3 加入；Captured Texture 在 M4 加入；GPU Timeline 不属于 M2。
- 原 generic DX12 ReadBackTexture 的多 mip footprint 路径：LUT native export 命中正确 selector 后失败 GetCopyableFootprints；
  HEAD 同一 footprint 循环未被本任务修改。单 mip FinalBlit 八帧 DDS 成功，不据此宣称多 mip 导出正常。
- 旧 Preview 格式只支持 RGBA8/RGBA16F 和现有 depth；R11G11B10、R32F 等仍明确 unavailable。
- 原 Wireframe 图的 read-before-first-write 和首次 PathTracer 编译主线程阻塞属于现有 renderer/compile 路径；测试失败留档、运行设置已恢复。
- 旧 Dock 菜单继续保留；是否日后移除由后续明确任务决定。M1 性能仍待验收。

## Outcomes

M2 ACCEPTED，所有本阶段可用功能的迁移/原生 Gate 通过；具体限制和原失败保留。
私有 Editor PID 30048 已正常 exit 0，lease 可独占打开；Main.almap 与原空模板 hash 相同，未保存测试实体。
代码未提交、未 push；本轮停在 M2，M3 未启动。

## Resume Protocol

读取 README/progress 与本文确认已完成范围。不要重复本轮原生输入或复用已退出 PID；新验证取得新 lease/私有宿主并独立输出证据。
M1 保持 USER_RELEASED_FOR_M2 / PERFORMANCE_PENDING。仅在明确请求继续时实施 M3；不把旧 baseline 问题静默算成 PASS。
