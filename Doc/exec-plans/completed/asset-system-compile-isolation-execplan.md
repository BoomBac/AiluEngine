# AssetSystem 编译依赖隔离 ExecPlan — 实施记录

来源：`D:\Downloads\asset-system-compile-isolation-execplan.md`。实施日期：2026-12-14。
状态：**Static review complete; build/runtime validation pending**。
按输入计划采用单文件、单 Milestone；本记录压缩重复的实施说明，保留约束、结果和恢复所需信息。

## Purpose

将 AssetSystem 聚合头收敛为公共 Facade，通过薄模板、公共值契约和私有 PImpl 隔离无关实现，减少重复前端处理与增量重编译传播。
本任务只交付源码与静态审查结果，不配置、构建、链接、运行、测试、执行 codegen 或采集性能数据。

## Scope

- GetHandle、LoadSnapshot、Load、LoadAsync、Acquire 全部现有模板重载的类型无关逻辑移到 CPP。
- 提取 Handle/Publication/Load/Catalog/Storage 契约，保留旧头 re-export 与嵌套回调兼容别名。
- 迁移所有实例状态到一个地址稳定的 Impl，适配原 Loader/AssetEditor 友元与白盒访问路径。
- 补齐 Engine/Editor/Player/Test/插件消费者的直接依赖，静态核对 CMake、导出和反射约定。
- 同步架构记录，创建中文性能工程笔记，明确证据等级与未验证事项。

## Non-goals

不改变加载算法、资产格式、Registry/Database/Storage 职责、线程模型、驻留、事务或热重载协议。
不新增服务定位器、接口层、第二套 Registry/缓存、单独子系统 owning pointer、Modules、extern template 或 PCH 策略。
不处理其他编译热点，不覆盖已有 dirty changes，不提交或推送。本次不提供旧 DLL 布局二进制兼容。

## Architecture Constraints

- Database 保持元数据所有者；Registry 保持发布身份/版本所有者；Storage 管理位置；Loader 协调请求；AssetEditor 管理 authoring。
- Handle/Ref 字段、弱生命周期、复制移动与 Resolve 路径不变，不通过 Facade/Impl 增加资源解析间接层。
- 保留 owner guard、canonical/alias、revision/generation、subasset、pin、请求/回调次数及 Loader 调度线程。
- 保留动态转换成功判定，GUID Load 的加载前查询、URI Load 的加载后查询以及 Acquire 的 FromBinding/IsAssigned 后 Request 次序。
- 保留同步/异步失败、Reject、defer shader compile、reimport、auto_release 及初始化失败/关停流程。
- Impl 按原声明顺序内嵌 Database、Registry、Storage、Editor，并持有原 Scope<AssetLoader>；没有重复权威状态。
- 私有 Impl 不得进入公开头或业务消费者，只允许三个内部实现 TU 和既有白盒测试访问入口包含。
- 保留公开签名、默认参数、const/noexcept、导出、反射类型身份与序列化字段；不手改 generated 文件。
- 遵循仓库命名和 160 列规则，不做无关格式化。所有既有 staged/unstaged/untracked 工作保留。

## Baseline

HEAD：`c7ecc1487f834477b93a334eb9775cba8112740a`。输入计划与当前 HEAD 一致，但源码工作树已有大量未提交变动，以实际源码为准。
AssetSystem.h 原先包含五个具体资产子系统、Diagnostics、Ref、IParser、TaskGroup/Queue；Ref 又包含完整 Registry。
IParser 继续带入 Mesh/Texture/Clip/Allocator。原有模板直接读取 Catalog、导入设置和 Loader；inline 访问器暴露私有布局。
输入计划中的 Build Insights 数据只作为历史诊断背景，本次未重新采集，也未将单 TU 耗时视为可节省预算。

## Target Outcome

AssetSystem 只暴露公共声明、契约、薄模板与 Scope<Impl>。必需头不再递归引入具体 Database/Registry/Storage/Editor/Loader/IParser。
真实完整类型使用点自行 include。静态实现完成不等同编译、运行或性能验收。

## Relevant Files

| 范围 | 文件与实际修改 |
| --- | --- |
| Facade | `Engine/Inc/Framework/Common/AssetSystem.h`、`Engine/Src/Framework/Common/AssetSystem.cpp`：薄模板、helper、访问器与静态容器定义 |
| 私有状态 | 新增 `Engine/Src/Assets/AssetSystemImpl.h`，原 31 个实例字段及 PendingAssetReload，声明顺序/默认值保留 |
| Handle/发布 | 新增 `Engine/Inc/Assets/AssetHandle.h`、`AssetPublicationTypes.h`，调整 `AssetRegistry.h`、`AssetRef.h`、`AssetDiagnostics.h` |
| 加载 | 新增 `Engine/Inc/Assets/AssetLoadTypes.h`，调整 `AssetLoader.h/.cpp` |
| Catalog/Storage | 新增 `AssetCatalogTypes.h`、`AssetStorageTypes.h`，调整 `AssetDatabase.h`、`AssetStorage.h`，旧头 re-export |
| 内部访问 | `Engine/Src/Assets/AssetEditor.cpp`、`AssetLoader.cpp`、`Test/AssetSystemTestAccess.h` |
| 自身依赖 | `Engine/Src/Assets/AssetRef.cpp` 显式包含 mutex；Loader.cpp 补齐 IParser/Mesh/Texture/mutex，AssetEditor.cpp 补齐 Queue |
| Engine 消费者 | RenderDefaults、Shader/RayTracingShader/Material、Scene/ScriptScene/GameUI、Animation/Render/VfxSystem、FileWatcher、VolumetricClouds/RayTraceGI 等直接使用处 |
| 其他消费者 | Editor 的 Automation/Assets/Editors/Terrain/Widgets/Dock，PlayerRunProbe，BlenderLiveLink LiveLinkSession，以及资产/动画/场景/UI/VFX/地形相关 Test TU/fixture |
| 架构 | `Doc/architecture/asset-system.md`、`cpp-build-boundaries.md` |
| 性能记录 | `Doc/performance/2026/2026-12-14-asset-system-compile-isolation.md` |

整体 Git diff 含大量任务前的修改，不能当作本次独占改动清单。消费者修改限必要直接 include；测试断言与业务逻辑没有为隔离而删除。

## Milestones

M1 — 一次性完成全部修改，然后统一静态检查并修复发现的问题；没有中间验收或构建关卡。
唯一验收：静态依赖、声明/定义、模板、生命周期、消费者、构建声明和文档全部适用项完成。

## Current Milestone

M1 — **Static review complete; build/runtime validation pending**。

## Progress

- [x] 阅读输入计划、当前源码、架构索引及资产/编译边界/线程/内存文档；记录 dirty baseline。
- [x] 完成五类模板全部重载的非模板 helper，保留类型适配与动态转换。
- [x] 完成五族公共值契约拆分和兼容 re-export。
- [x] 完成 PImpl、初始化/析构、友元和白盒访问适配。
- [x] 补齐可静态识别的消费者直接依赖，检查 CMake/generator/DLL 契约。
- [x] 统一静态检查、修复问题，更新架构与性能笔记。

## Decision Log

| 决策 | 原因 |
| --- | --- |
| 单文件、单 Milestone、只做静态审查 | 严格执行输入计划的任务范围，构建/运行属于后续独立任务 |
| 一个 Impl allocation，保留子系统内嵌布局 | 隔离私有实现而不改变所有权职责或额外分配多个子系统 |
| MakeScope 使用普通默认 deleter | 未找到已验证 tagged Scope 设施；不将 AL_NEW_TAG 指针交给默认 deleter |
| 公共值按族拆分 | 切断 Ref→Registry 和嵌套回调别名依赖，同时满足 optional/值返回的完整类型需求 |
| 复用 AssetCommon/Artifact | 既有轻量值与抽象 IAssetHandler 契约没有具体子系统/IParser 链；不为减少头数继续拆分 |
| Catalog 函数声明随值契约移动 | FindAssetType/AssetTypeName 无需完整 Database；原 Database 头继续 re-export |
| 保持 friend 协作 | 不扩大为 Loader/Editor 职责重构，不添加公开状态 getter |
| 无 CMake 或 generator 改动 | 既有 Src/Inc glob 和 Engine root include 覆盖新头及白盒路径；未移动反射定义 |

## Surprises & Discoveries

- 单独 PImpl 无法处理 Ref→Registry 及嵌套回调别名造成的实现回流，必须同时拆公共契约。
- Loader/AssetEditor 构造只保存 system 引用，无 Impl 安装前回读。
- 真实消费者广泛依赖 Facade 传递获得 IParser/资源定义，除了访问器调用，还需检查动态转换模板、指针调用和 Allocator 宏。
- AssetRef.h 去掉 mutex 后，Ref.cpp 必须显式包含它；已修复。部分 inl 由其宿主 TU 提供完整类型，未创建假聚合头。
- Impl 一次普通堆分配不计入外层 AssetSystem resource tag；非模板调用/Impl 指针访问的运行时成本尚未测量。
- 工作树已有架构文档和实现修改，包括本来未跟踪的 cpp-build-boundaries.md；本次只增量更新相关内容。

## Validation

仅使用 Git/diff、rg、只读文本脚本及人工审查。没有调用构建系统、编译器、反射生成器、引擎或测试程序。

1. 全仓 `git diff --check`、`git diff --cached --check` 均 exit 0；新头无 trailing whitespace；status/stat 已结合 dirty baseline 审阅。
2. 递归 quoted include 文本图：AssetSystem.h 可达 30 个项目文件，AssetRef.h 可达 17 个；未发现未解析 quoted include。
   两图均不含具体 Database/Registry/Storage/Editor/Loader/IParser、Mesh/Texture/Clip 或私有 Impl。文本图不是编译器依赖跟踪。
3. 移动类型均只有一个完整定义；原 namespace/导出/默认值/字段保留；旧头 re-export；回调别名类型等价。
   对 21 个迁移的 struct/class 定义逐个去空白后与 HEAD 原定义比较，结果全部一致；此比较只证明声明文本，不替代编译或 ABI 验证。
   新 helper 声明和 CPP 定义数量匹配，构造与析构在完整 Impl 可见的 CPP 中。
4. Facade 模板没有直接访问具体子系统/导入设置字段。保留动态转换成功、canonical GUID、查询时机、FromBinding/IsAssigned 后 Request。
   LoadAsync 仍经原 Loader Request/Reject，保留回调适配、reimport/defer/auto_release、reason 和调度路径。
5. 31 个实例字段按原顺序迁移，静态 FileWatchService 指针留在 Facade。构造子系统后才注册 Type/发布 singleton；
   析构先 BeginShutdown→Drain→Loader reset，再清理两个 resolver/singleton，然后 Impl 逆序销毁。显式 Shutdown FBX cache/AL_DELETE 流程保留。
6. 三个内部实现没有未迁移的旧状态访问；私有头仅被这三个 TU 和 Test 白盒入口包含。Handle/Ref Resolve 路径未增加 Facade/Impl 跳转。
7. 消费者按实际使用补头；CMake 既有 glob 和 Engine root include 已覆盖新增文件与白盒入口，无需新 target。
   ImportSetting 反射定义仍在 IParser；未更改 schema/反射名或手改 generated 输出。DLL 导出/所有模板实例化仍需后续构建确认。
8. 性能笔记已记录机制、静态证据、分配统计边界和风险，没有编造提速数据。

## Known Follow-ups

后续独立任务再执行完整 Engine/Editor/Player 和相关测试 target 的重编译及正常 codegen，验证导出/链接和所有模板实例化。
随后复用初始化失败/关停、alias/subasset、同步/异步、驻留/热重载、逃逸 Handle/Pin 的既有测试。
有性能任务时再比较同配置 FE/墙钟/增量构建，以及运行时 GetHandle/Resolve/Acquire 和资源 tag；本次不把这些隐含为验收项。

## Outcomes

M1 静态实现和审查完成，未发现未解决的确定性静态 blocker。运行时行为、DLL/模板/codegen 以及实际性能仍未验证。
**未执行构建、测试、codegen、程序运行或性能采集**。未提交、推送或覆盖无关 dirty changes。
AssetSystem 对象布局与 out-of-line 导出已变化，后续必须整体重编译消费者，不得混用旧布局 DLL。

性能工程笔记：`Doc/performance/2026/2026-12-14-asset-system-compile-isolation.md`。

## Resume Protocol

恢复时先读本记录、当前 git status/diff 和相关架构，再看实际改动源码。不要重做已完成迁移，也不要因恢复启动构建。
如用户另行授权后续验证，建立独立验证任务并保留本次静态结论边界；发现错误先修复并更新记录，不将理论收益当作实测结果。
