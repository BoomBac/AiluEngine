# M1 — Plugin Extension Points & Lifetime

## Purpose

将现有 `PluginManager` 扩展为 Agent 插件可使用、可卸载、无悬挂回调的 Editor Host，且不改变 `Engine -> Editor` 的依赖方向。

## Scope

- 定义版本化的 Editor Service 获取/注册接口。
- 支持插件按 Owner 注册/注销 Automation Method，并提供动态 Tool Discovery 更新。
- 明确 Editor 初始化顺序、热卸载规则和在途任务取消。
- 建立一个**不含模型能力**的测试 Editor 插件作为独立验收样例。

## Non-goals

不开发 Agent Dock，不做模型调用，不实现 Gameplay 或 Capture 新 API，不重写 PluginManager。

## Architecture Constraints

- `PluginApi.h` ABI v1 为已存在契约：跨 DLL 不传 STL、反射对象、Editor 内部实现指针，也不让跨 DLL 回调逃逸卸载生命周期。
- 宿主拥有注册元数据与生命周期；插件拥有执行回调的代码，必须在 FreeLibrary 前取消在途执行并注销。
- 插件管理依旧在 Editor Owner Thread 执行；禁止插件 Worker 直接修改 Scene/UI。
- Plugin 加载/卸载时 MCP ToolCatalog 必须正确更新，外部 Client 无动态支持时需重连或明确刷新。

## Baseline

- `PluginManager` 和 Manifest autoload 已存在；EditorPlugin 可按 `plugin.json` 扫描。
- `PluginApi.h` 提供 `IPluginHost` 日志/线程 API、生命周期和可选进度 Side Interface。
- `PluginRegistration.h` 有 Host Record/Owner Token，但还没有可管理的 Automation Handler 回调注册。
- `EditorApp.cpp` 当前先 autoload 插件，后 Initialize/Register Automation。
- `EditorAutomationRegistry` 用 `HashMap<String, MethodEntry>` 持有 `std::function`，没有 `Unregister()`。
- MCP Server 读取 `automation.list_methods` 后缓存列表。

## Target Outcome

测试插件能够在 `OnLoad()` 注册一个只读 Automation Method，MCP 发现并调用；卸载插件后方法消失、回调全部销毁、在途调用完成或取消，重复 100 次加载/卸载无悬空调用或泄漏。Editor 和 Player 在没有插件时行为不变。

## Relevant Files

- `Engine/Inc/Framework/Plugin/{PluginApi,PluginManager,PluginRegistration}.h` 与对应实现。
- `Doc/architecture/plugin-system.md`。
- `Editor/Src/EditorApp.cpp`、`Editor/{Inc,Src}/Automation/{AutomationRegistry,AutomationService}.*`。
- `Tools/AiluMcpServer/{ToolCatalog,McpServer,EditorConnection}.cs`。
- `Plugins/SmokePlugin/*`、`Test/Plugin{Manager,Registration,Manifest,Smoke}*.cpp`（依据实际文件确认）。

## Implementation Steps

1. 核查 Editor autoload 时机及插件任务/服务依赖；把**插件自动激活**调整到 Automation 基础服务准备完成之后，保留 PluginManager 自身的必要生命周期先后顺序。
2. 进行小规模 ABI Spike：比较在 v1 上使用受控 Side Interface 与正式 ABI v2（版本化 Service Query）的成本。选择可验证的方案，并记录为什么不暴露 `EditorApp*`。
3. 定义插件可用服务的最小集合：读取能力、注册/注销 Automation Method、投递受控请求、读取审计/任务进度。其余能力按需扩展，不开大而全 Service Locator。
4. 加入 `{owner_token, registration_handle}` 可注销注册；宿主拒绝同名覆盖，不持有插件 DLL 可释放后的函数地址。
5. 卸载：标记插件不可接受新请求 → 取消/等待在途调用 → 移除所有方法/订阅 → `OnUnload` / Destroy → `FreeLibrary`；如果任务无法取消，拒绝立即卸载并反馈原因。
6. Automation Method List 引入 `registry_revision`；MCP 可重建 ToolCatalog，并在能力允许时发送 Tool List Change 通知。测试 Host 不支持通知时的降级逻辑。
7. 用 DemoPlugin 注册 `agent_probe.echo`，验证调用、双实例隔离、重复卸载、失败注册、加载时序和编辑器退出。

## Acceptance Criteria

- [x] 无 AI 插件时 Editor/Player 和原 Automation 工具可正常运行。
- [x] 测试插件能注册、被 MCP 发现、被调用、被注销；卸载后调用返回 `method_not_found` 或等价错误。
- [x] 连续 100 次加载/调用/卸载无悬挂回调与在途任务丢失。
- [x] 失败 OnLoad、插件崩溃边缘情况（受控错误）、退出/重连路径有明确清理。
- [x] ABI 兼容性与侧接口方案有测试证据，相关架构文档已更新。
- [x] 最小测试与 Debug 构建通过；M1 `passed` 才允许进入 M2。

## Validation

`Test/Plugin*Smoke*`、新插件 MCP live smoke、工具列表刷新与重复卸载；证据目录 `F:\AiluEngine\TestArtifacts\ai-native-engine\m1\`。

结果（2026-11-14）：Debug 全量构建 exit=0；`PluginAutomationSmoke` PASS（side interface、echo、failed OnLoad 回滚、
100 次循环、卸载后模块不存在）；`M1.PluginAutomation` Editor batch PASS（注册、list_methods、调用、卸载、
`action_not_found`）；live MCP `tools/list` 发现 `agent_probe.echo`，`tools/call` echo PASS；既有 PluginSmoke /
PluginManagerSmoke / PluginRegistrationSmoke / PluginManifestSmoke / DynamicLibrarySmoke 全部 PASS；M0 自动化安全测试与
M0/Automation batch 无回归。

## Decision Log

- **D-004 定稿：采用 additive v1 Side Interface，不升级 ABI v2。** `IPluginAutomationHost` /
  `IPluginAutomationService` 仅增加接口类型，`PluginContext` 和 v1 vtable 布局不变，插件通过现有 RTTI side-interface
  方式发现；真实 DLL 注册/卸载与 100 次循环提供兼容性证据。没有暴露 `EditorApp*`、STL、反射对象或 Editor private type。
- 插件回调跨 DLL 只传 UTF-8 JSON 字符串和 POD handle/result；host 立即复制字符串，插件不能在回调返回后保留参数指针。
- Tool List 最低协议：当前 sidecar 每次 `tools/list` 重建；不要求动态通知。缓存客户端必须重连/刷新。后续若需要
  `notifications/tools/list_changed` 再扩展。

## Surprises & Discoveries

- 现有 Plugin Owner Registration 只管理 Host Record，无法证明执行回调在热卸载后安全；M1 为 Automation Method 增加 typed
  registration record（只存 service handle）并在 scope close 时先调用 host 注销。
- 独立 Engine PluginManager 必须通过 side interface 转发到 Editor，而不能 include EditorAutomationRegistry；实现落在
  `EditorPluginAutomationHost`。
- `EditorAutomationService` 原先在 Automation 完成前就 autoload 插件；M1 把 autoload 和显式 startup plugin load 移到
  Automation core/Editor services 完成之后、pipe/session 发布之前。
- 插件 OnLoad 失败但已注册 method 时，scope close 的注销路径已被 `PluginAutomationSmoke` 覆盖。
- 插件方法当前没有 schema 声明通道，MCP 显示空 input schema；不影响发现/调用，但模型需要按描述传参。

## Known Follow-ups

- Agent Dock 专属 UI Host 服务按 M5 的实际需求再扩展，不在本阶段为未来所有插件场景预先设计完整 Dock ABI。
- 插件 Automation Method 的输入 schema 声明、异步 handler/取消、Tool List Change 通知留给后续按需扩展。
- in-process plugin crash 不做进程内恢复；当前契约是 `noexcept` 回调 + 受控 false/error 返回，真实访问违例仍由宿主进程承担。
- AgentProbe 的 `agent_probe.echo` 只用于 ABI/lifetime 验收，不是最终 Agent 工具。

## Outcomes

M1 完成并通过验收。新增 additive v1 side interface、Editor-issued owner/handle 注册、卸载前注销、registry revision、
`agent_probe.echo` demo plugin、100 次生命周期 smoke、Editor batch live test 和真实 MCP `tools/list`/`tools/call` 证据。
详见 `progress.md` 与 `F:\AiluEngine\TestArtifacts\ai-native-engine\m1\`。

## Resume Protocol

仅在 M0 `passed` 后开启；读总纲/状态/本文件及 Plugin Architecture，先完成 ABI Spike，再进入实际注册扩展。
