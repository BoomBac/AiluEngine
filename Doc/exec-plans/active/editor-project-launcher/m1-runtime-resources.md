# M1 — 基础生命周期与内置资源分层

## Purpose / Scope

建立不依赖工程的基础服务和 Engine/Editor 资源环境，为 M2 原生 UI 提供真实依赖。
本阶段不交付浏览器 UI；专用最小宿主完成资源加载、GPU 使用与退出验证。
前置：读取 README、progress 和 runtime-lifecycle/asset-system；开始前复查本文件引用源码。

## Baseline / Target Outcome

当前 Application 在窗口前打开工程，Runtime 一次创建全部服务，ResourceMgr 初始化默认添加项目域与项目 DDC。
目标：内置资源可无工程加载、释放，项目配置与服务可以随后独立初始化；完整入口仍保持原行为。

## Relevant Files

Application.*、EngineRuntime.*、ResourceMgr.*、AssetRegistry/DerivedDataCache、GraphicsContext、ProjectManager。
最小 fixture/runner 放 Test；资源实际依赖入口按源码补充，不新增第二个 ResourceSystem。

## Implementation

### 1. 建立实际依赖表

- 记录 ObjectRegister/Enum/Allocator/Time/Log、jobs、窗口/输入、图形、默认资源、UI、场景运行服务的 init/tick/shutdown。
- 标记 static/global 指针、LayerStack 注册者、资源回调与 resolver、资源保存点、渲染线程和任务 drain 点。
- 查明默认纹理、字体、Shader 编译、PSO/材质、UI 阴影/模糊和 FrameResourceManager 的最早初始化位置。
- 区分“UI 构造立即需要”和“按需可延迟”；不得为了 UI 导入全场景资源或初始化物理。
- 将结果写成 progress 的简表或本阶段附录，内容要能指导反向清理，不只罗列类名。

### 2. 拆生命周期 API

建议在现有 owner 中提供基础初始化、工程服务初始化、工程服务清理、最终关闭四个边界。
名字由实现收敛；已有 Initialize 继续按原语义编排，以免调用方全面迁移。
使用显式完成状态记录实际已创建阶段；Shutdown/失败清理对未完成对象安全，不从布尔模式组合推断对象存在。

基础阶段包括：日志/反射/分配器/时间、必要任务设施、窗口/输入、图形及资源基础。
工程阶段包括：工程挂载、项目缓存、脚本/物理/音频/场景等依赖。UI 在 M2 接入基础阶段。
CPU-only 和 packaged Player 使用明确分支保留原契约，不能为 UI-only 变成“所有模式都创建窗口”。

### 3. ResourceMgr 分层

- 提供显式资源启动配置：Engine 根、Editor 根、可写内置缓存根，以及是否挂载项目；禁止用空路径隐式启用项目。
- 将类型/handler 注册、内置域数据库、默认 GPU 资源与项目域/数据库/DDC 分开。
- 无工程时不创建 project 域，不配置项目根，不扫描项目，不保存项目数据库；project:// 查询返回可诊断的未挂载结果。
- 复用既有 Engine/Editor URI、AssetRegistry 和 ShaderArtifactCache；不得重建旁路 UI 资源加载器。
- 查明全局 CWD 用途，新增行为改用显式根。保留暂时必须的旧行为时记录边界，不能使回滚依赖当前 CWD。
- 项目挂载先校验配置，失败后撤销此次域、resolver 状态、任务与句柄；Engine/Editor 身份和已持有 UI 引用不变。
- 资源卸载不能简单清空整个 registry 或调用全局 ReleaseRuntimeResources；定义项目资源释放集合及其调用顺序。
- 独立缓存不得写入 Engine/Res、Editor/Res 或源工程；Debug fixture 的写入全部导向 F 盘。

### 4. 清理与兼容

- 失败先停止本阶段任务，清理订阅/回调与依赖对象，再按 GPU 生命周期释放资源；依赖服务仍存活时析构其消费者。
- 基础阶段终止前 drain GPU，清除 frame resource 等对 Window/Device 的引用，最后关图形、输入和窗口。
- 核对 Application/EditorApp 析构与 Finalize，避免基础初始化失败后仍保存配置或二次销毁。
- 保持完整 Editor、CPU-only Batch、packaged Player 的资源域与只读策略；不顺带更改默认线程数和性能开关。
- 只有实际分层完成后同步 runtime-lifecycle/asset-system 中的事实。

## Validation

拟新增窄 smoke：无工程基础资源宿主，不提供 UI 产品界面。
先执行初始化→加载 UI Shader/默认纹理/字体→必要 GPU 提交→drain→退出，断言没有 project 域和工程服务。
对完成反射/窗口/图形/内置数据库/默认资源后的失败进行有界注入；已有注入点可复用，新增注入不得成为产品流程配置。
每例独立运行，保存阶段顺序、退出码和文件快照，不用一例成功推断所有失败清理正确。

| ID | 检查 | 判定 |
| --- | --- | --- |
| R1 | 无工程内置资源初始化与释放 | 资源可解析；无 project 域/目录；正常退出 |
| R2 | 项目 URI 未挂载 | 明确失败，无空路径回落到 CWD |
| R3 | 部分初始化失败 | 无崩溃/残留进程/二次关闭；资源依赖顺序正确 |
| R4 | 内置资源缺失/缓存不可写 | 给出路径与阶段原因；不误创建工程目录 |
| R5 | 原入口回归 | 有路径 Editor、CPU-only Batch、packaged Player 启动/退出契约保持 |

运行最小检查后执行 build-debug。无法运行的项目记录阻塞，不把仅编译作为 R1/R3 通过。

## Acceptance Criteria

- [ ] 实际依赖与反向清理表已记录，ResourceSystem 别名处理正确。
- [ ] R1–R5 有实际证据；没有项目域和工程服务的结论由状态/日志断言支持。
- [ ] 内置资源与可写缓存路径显式，失败注入清理正确。
- [ ] 原有完整入口和只读 Player 未被 UI-only 分支改变。
- [ ] Debug 编译链接通过；相关架构事实、progress、diff 已更新检查。

## Handoff

M1 通过后进入 M2；交付基础阶段入口、资源配置、服务状态及退出接口。
未完成项目卸载边界时不能在 M5 才临时用全量 shutdown 绕过。

