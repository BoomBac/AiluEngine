# M6 — Asset System Diagnostics & Delivery Gate

> 前置：M5 PASS。A 阶段独立交付，不提前实现 Entity Streaming。完成后才允许 M7。

> 2026-12-08 最新授权：用户明确放行 M6，进入 M7 实现。状态为 USER RELEASED WITH GAPS，不将未通过项改写为 PASS。
> 原 M6 验证记录和 GBV device hung 问题保留；M7 仍只运行必要后台测试，禁止前台测试。
> B1 Light/Dark 原生输入、真实 GPU retirement 与完整交付回归若未运行，必须保持未验收，不能据此声明 A PHASE PASSED。

## Purpose / Scope / Non-goals

清除旧接口/适配，建立可观测且可自动化验收的 AssetSystem。复用现有 Editor UI/Automation/Memory Debug；不做新的性能分析器框架、图编辑器、全量重写 UI。

## Baseline / Relevant Files

M0 审计清单、M1–M5 已实现接口（先读 progress/源码）；EngineRuntime、AssetSystem、AssetDatabase、AssetRegistry、AssetLoader、AssetEditor、Editor AssetBrowser/AutomationContentService、Memory Debug、BuildPipeline、Player、Test。修改 UI 前读 `Doc/architecture/ui-design-system.md`、`ui-layout.md` 与 `Doc/editor-theme-visual-validation.md`。

## Design / Implementation

### 1. 最终公共接口与迁移收尾

最终运行时接口只保留实际必要的少量函数：`Find/Query` metadata；`GetHandle<T>`；`Acquire<T>(guid, options)`（nonblocking pin+request）；`Load<T>(guid)`（明确安全阻塞）；`Tick`；`Trim/EvictUnused`；`GetStats/QueryResident`。`LoadAsync` 如有调用方需求只作 Acquire + owner completion 的薄接口，无独立 pipeline；没有真实需求则删除。URI overload 转 canonical GUID。`AssetEditor` 提供 Create/Import/Save/Rename/Move/Delete/Reimport，既有 watcher enqueue 与编辑器任务/进度继续复用。对外统一 AssetSystem；`EngineRuntime` 仍为 owner，保留必要的既有静态访问便利但不新造服务定位器。

清除 ResourceMgr/ResourceSystem 旧别名、旧 `_p_obj`/pool/duplicate cache、RegisterResource、UnRegisterResource、Get/GetRef、LoadAssetRef、Release(Object*)/Release(path)、ResourceBegin/End/IterToRefPtr、RebuildResourceLookups、临时转发壳；不误删其他 subsystem 的同名函数。全仓库包括 Editor/Player/Test/automation/build/反射 generated 调用必须完成迁移；更新 reflection 通过正常生成。把 `GetMutableAssetRegistry` 等可绕开 commit 的 mutator 收回私有或受限内部接口；无 handler/Editor 直接 publish。统计改前改后核心公开入口与 owning cache 数量，列出新文件及为何需要，避免代码规模无控制膨胀。

### 2. 诊断数据 — 一个读快照

```cpp
struct AssetSystemStats
{
    u32 _registered_count = 0u;
    u32 _resident_count = 0u;
    u32 _in_flight_count = 0u;
    u32 _failed_count = 0u;
    u32 _evictable_count = 0u;
    u64 _cpu_live_payload_bytes = 0u;
    u64 _gpu_live_payload_bytes = 0u;
    u64 _evictable_payload_bytes = 0u;
    u64 _pending_retire_bytes = 0u;
};
```

实际内存数据来自现有 CPU asset payload / GPU allocator tracking；未覆盖的类别显示 unknown/untracked，不填 0 伪装完整。区分 logical asset current、retired versions、live payload、allocator reserved/committed、CPU process memory。子资产 owner group 统计物理 payload 一次，shared textures/shaders 不重复累计；单资产不能测量的 GPU shared heap/driver PSO 归对应 bucket。不为 debug 枚举而 acquire/resolve 全部资产。

`QueryResident/QueryAssets` 返回 GUID、URI、type、state、revision、owner GUID、pin counts by reason、load reason/last error、artifact hit/miss、last load duration、CPU/GPU payload（可空）、是否 evictable 与阻止原因。计数于现有加载/发布/驱逐边界更新；低频快照给 UI/Agent，禁止每 frame 扫描全 catalog 或为每 draw 记录字符串。详细 consumer 来源追踪非首版必需。

### 3. Asset Debugger UI（最小范围）

复用现有 Memory Debug 或 Editor dock/window：

```
Asset Debugger | Search GUID/URI/Type | Domain | State | Refresh
Registered | Resident | In-flight | Failed | Evictable | Pending retire
CPU live payload / GPU live payload / Evictable / Reserved (separate)
Asset             State       Pins      CPU/GPU       Rev    Last Error
Tree_Mesh         Ready       248       ...           3      ...
Bark_Normal       Evictable   0         ...           2      ...
[Details] identity / owner / dependency list / pin reason / load timing
[Trim unused] [Retry failed selected] (owner-thread, confirm explicit operations)
```

表格过滤/排序与选中；不加载或 pin 选中项，除非用户明确发起预览，此时有 preview pin，关闭释放；Trim 不允许强制驱逐有 pin/dirty 的资源。无需曲线图、截图复刻或新窗口框架。Light/Dark 共用控件及主题，显示真实数据和操作结果，不用模拟数据作为验收。

### 4. AI Native / CLI

复用现有 automation registry 和结构化响应：`asset.query`（metadata，无 IO/GPU）、`asset.inspect`（metadata+dependency origin+resident state）、`asset.residency.stats`、`asset.residency.trim`、`asset.load`/`asset.await_ready`（明确 request ID、状态、timeout；不得阻塞 owner tick）。已有同义命令就扩展而非重复。自动化 load 需求必须有 request/session owner 与释放操作（`asset.release` 或既有 session cleanup），不创建永久 pin。`await_ready` 通过既有异步 automation/poll，超时返回明确状态，不 spin 或等待 owner 自己。涉及 delete/save 使用已有 destructive/authoring 规则；只读 query 无 side effect。

### 5. 全面回归与基准

按 M0 同环境重跑：metadata no-project/CPU-only startup、mount/unmount、Editor startup、导入/保存/重命名/重导入/DDC cold/warm、hot reload、material shader update、子资产、Scene/Prefab/Play/physics/script/UI、BuildGraph、strict Release manifest 与 Development compatibility 的既有 package smoke（构建验证仍使用仓库允许的 build-debug；已有 package fixture 或既有合法测试流程，不新擅用 build-develop）。无旧池以后测 1k/10k register 计数、1000 同 GUID single-flight、20 次 acquire/evict、CPU/GPU retired drain；记录真实耗时/内存变化，不给无依据的加速百分比。

## Validation / Acceptance Criteria

- [ ] 全局接口审计：旧 owning pool/旧资产 runtime API/重复发布入口/临时 adapter 已退出，所有 M0 消费者完成迁移，无遗留持有导致 unload 失效。
- [ ] Asset Debugger 与 Agent 查询不引起 load/pin，状态/计数/unknown/retirement 信息与测试对象一致；Trim/Retry/await timeout/session cleanup 可自动化复现；B1 Light/Dark 基本交互通过。
- [ ] M0 关键基准及 M1–M5 回归全 PASS；性能退化须有同机证据与解释，明显 regression 未解决不得交付；GPU fence/actual live allocation 验收有真实证据。
- [ ] 更新 `Doc/architecture/asset-system.md`、`runtime-lifecycle.md`、`scene-ecs.md` 及涉及 build/automation 的必要文档，移除过时契约。build-debug PASS，git diff review，无 unrelated refactor。
- [ ] progress 记录 **A PHASE PASSED**、产物路径、实际接口/剩余非目标及可独立交付提交。

## Outcomes / Next

A 阶段完成后可以停在此处。若继续 M7，不能把资产系统尚未通过的驱逐/并发/Scene 缺陷转交 Streaming 层兜底。

## Current implementation — 2026-12-08

- 在 current master `058eebf9` 及原有 WIP 上实施，不覆盖原有修改；原始文件与本轮类型迁移前快照保存在
  `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M6_20261208_01/`。
- 唯一 facade 已迁为 `AssetSystem`，EngineRuntime 仍持有同一实例；旧 header/implementation 文件和 ResourceSystem 别名退出。
  Engine/Editor/Player/Plugins/Test 的旧 GetRef/raw Get/LoadAssetRef/GetAssetHandle 调用已迁移为显式 Handle/Ref 或 Load。
- 移除公共 mutable Registry accessor；生产订阅经 facade，故障注入测试经 Test-only friend。Registry current 仍是唯一当前版本 cache。
- 一个 AssetDiagnosticSnapshot 供 Agent 与 Memory Insights Assets tab 复用；metadata 查询无 IO/load/pin/GPU API。
  显式 payload capture 保留原 CPU-reader join 与 RHI retirement 边界；逐资产加载原因、端到端尝试耗时及真实 Asset DDC 查询计数已接入。
  没有实际 DDC 查询时仍显示 unavailable；子资产共享 canonical owner 统计，驱逐保留、注销重置。
- Agent load/await/release 有 caller/session/request ownership、有界数量、ExplicitKeep pin、timeout/TTL/project shutdown cleanup。
  面板只保留值快照和 GUID；Retry 有界 ticket 在完成/关闭时释放，Trim 沿用 pin/dirty 保护。
- 依赖字段来源保存在 Catalog 的 transient value metadata 中，保留同目标的多个字段、类型及未解析 URI；注册、加载和 Authoring 保存同步更新，
  alias 规范化与既有边一致。Agent inspect 和 Assets 详情只读取现有 metadata，不为补来源读取文档或加载 payload；尚未发现的来源保持 unknown。
- 显式重导入统一为 AssetEditor::Reimport；Editor 和 Automation 共用该入口，再进入原有强制 source import 的统一 loader。
  AssetSystem 不再公开 ReimportAsset，失败仍保留最后发布版本及其 exact readers。
- 当前验证状态、失败及复现命令维护于 m6-validation.md；未获得前台 UI/真实 GPU/完整交付回归证据时保持 M6 IN PROGRESS，不声明 A PHASE PASSED。

## Resume Protocol

读取 README.md、progress.md、本文件及 m6-validation.md，核对当前 HEAD/status 与最新 F-root 证据。
先处理当前实际失败，不重跑历史大套件或覆盖旧证据；只有源码修复/具体失败才追加必要编译和后台回归。
用户当前禁止前台测试；B1 Light/Dark 与未运行的 GPU/Player 交付门槛不得记为 PASS。M6 独立通过前不进入 M7。
