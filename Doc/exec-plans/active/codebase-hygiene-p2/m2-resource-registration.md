# M2 — Resource registration ownership

## Purpose / Scope
移除公开的 RegisterResource/UnRegisterResource 双入口，持久资产以 RegisterAsset/UnRegisterAsset 管理 metadata、cache、reverse lookup 和 publication。
生成对象使用已有 RegisterRuntimeResource/ReleaseRuntimeResource；无需全局身份的渲染/UI缓存由既有 owner 持有。

## Non-goals / Architecture Constraints
不把 worker 的内部加载缓存改成 main-thread transient API；不改资产文档和 artifact wire schema；不改 RHI descriptor；不创建全局缓存或单例。
保留 worker 加载、stable Asset*、共享对象多资产别名、registry handle/revision 和拥有引用的既有线程/生命周期契约。

## Baseline / Target Outcome
M1 最终格式检查与负责入口 diff 审阅已通过。HEAD 当前为 0ea5818b，master dirty；不提交或推送。
普通 Git 被 OneDrive offline pack 阻塞；本任务 Git/构建进程使用 F 盘独立对象缓存和 GIT_OPTIONAL_LOCKS=0，不更改原对象/索引/锁。
目标：旧公开 API 调用归零，持久注册所有索引一致，alias 注销重选 owner，CreateAsset 覆盖及 MoveAsset 不产生失配。

## Relevant Files
ResourceMgr.{h,cpp}、Asset.cpp、AssetRegistry.{h,cpp}、RenderSystem.cpp、CommonPasses、VolumetricClouds、EditorTheme、EditorApp；
Test/ResourceRegistrationSmoke.cpp、MemoryTelemetrySmoke、MemoryAccountingIntegrationSmoke、AssetMigrationSmoke、NativeSdkConsumer。

## Implementation
1. RegisterAsset 在 asset mutex 下提交稳定 Asset 对象、私有缓存、reverse lookup 和 registry snapshot；observer 通知在解锁后进行。
   Registry 支持显式延迟通知事件，默认 Publish 行为保持。持久注册通知异常只记录已提交事件，不伪装 rollback；transient 原失败回滚契约保留。
2. 更新已有 Asset 时 CopyFrom 保留指针，复制 domain/artifact/dependencies metadata，保留 Editor revision 状态。
3. CreateAsset 的新建/覆盖收敛到 RegisterAsset；MoveAsset 在同一锁内更新 cache key 和 URI，不重发 snapshot。
4. 原 pool API 改为 ResourceMgr 私有缓存实现；移除外部双注册、重复 publish，并按各 owner 收敛生成资源。
5. 共享对象的持久 alias 仍分别持有 GUID；反向对象 lookup 始终指向存活 owner，不注销其他 alias 的缓存/handle。
6. UnmountProject 保留同一对象仍由 Engine/Editor asset 持有的非 project cache，重建 reverse owner；被移除的 asset/subasset/cache 引用在 owner lock 外析构。

## Milestones / Current Milestone
M2 单独验收；M2 通过前不进入 M3。

## Progress
- [x] 核对现行线程、持久/瞬态 API 与 67 处文本命中（包括无关 DX12/Windows 同名API）。
- [x] Core registration/cache/publication 收敛。
- [x] 调用端 owner 迁移、回归与独立 SDK 消费迁移。
- [x] 集中 Debug 构建、CPU/必要原生渲染/SDK 验证和 diff 审阅。

## Decision Log
- 无需全局身份的 Wireframe Shader、Cloud texture 由既有 pass/feature owner 持有，避免为删除旧 API 改造生命周期。
- 观察者运行不能持 asset mutex；snapshot 的提交仍需与 cache mutation 同步，避免并行加载造成 cache/registry 顺序倒置。

## Surprises & Discoveries
当前 RegisterAsset 替换 loaded Asset 会释放旧指针；CopyFrom 漏 domain/artifact/dependencies；CreateAsset 覆盖没有统一 registry publication。
Publish 在 slot 提交后调用可能抛异常的 listener，不能捕获后盲目回滚已提交的持久资产。
最终审阅另发现 UnmountProject 按已移除 ObjectId 无条件删除跨域 alias cache，会破坏仍存活的 Engine owner；已修复并新增定向断言。

## Validation
ResourceRegistrationSmoke 覆盖稳定指针、cache/GUID/object/handle coherence、覆盖/移动/删除、多 alias、通知重入/异常；
MemoryTelemetry/MemoryAccounting、AssetPersistence/Migration、独立 NativeSdkConsumer；相关 render/UI owner 用最小运行 smoke。
仅 cmake --build --preset build-debug，阶段内集中修改后构建。证据在 CodebaseHygiene/20261202-02/resume-02 下的新目录。

验收结果：M2 PASS。所有证据位于 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261202-02/resume-02/。
- m2-build-02：Editor/Harness/Player、注册/内存/持久化/迁移/物理/脚本/RHI/Shader 测试及 package_player 全部构建成功，exit 0。
  首次配置因独立 Jolt 仓库的对象目录与根对象缓存不匹配失败；指定其原 objects 为 Git alternate 后通过，未修改第三方源码。
- 两内存 smoke 新增可选 --engine-root，避免默认编译期源码路径；m2-memory-build-01 补编二目标 exit 0。
- m2-render-validation、m2-ui-validation/RESULT.md：五项 offscreen、hidden Picking、两主题原生 Mesh/Brass/Input/Grid、Sun Billboard 显示/鼠标拾取、atlas Dark/Light/Dark 切换通过。
  这些视觉证据绑定 ef73f16d Engine；最后仅修改 UnmountProject 生命周期，未修改渲染/UI代码，不声明视觉已用最终DLL复跑。
  错误 offscreen 模式被能力门禁拒绝、原生双击时序未打开面板的失败均保留；后者用同业务入口原生菜单 Open 复测通过，不宣称修复双击。
- m2-final-build-01：跨域 alias 卸载修复后最终 Editor/Harness/Player、CPU/内存测试和 package_player 构建全部 exit 0。
- cpu-validation/run-04、RESULT.md：六项 CPU PASS；注册 40 checks，持久化 67，脚本图 62，物理 7 groups 且零残留 worlds/allocations/sdk_errors，迁移 record、Shader CPU 通过。
  新 smoke 初次缺隔离 Engine DB 且测试 teardown 提前销毁 LogMgr；已修夹具并保留失败。最终覆盖回调重入卸载及跨域 alias Unmount，不跳过生产校验。
- native-sdk-01/RESULT.md：最终独立 headers/consumer Debug 构建，CPU/exception/assertion/symbols/真实 audio/offscreen graphics 6/6 PASS；旧公开 API 不可访问静态断言通过。
- m2-player-probe/RESULT.md：最终 paired suite 实际启动场景、前台观察、WM_CLOSE 后自然 exit 0；workspace integrity 全 true。
- m2-memory-validation/results.json：最终 DLL 的 MemoryTelemetry 113 checks、MemoryAccountingIntegration 38 checks 全 PASS；资源根与输出均隔离 F 盘。
- 最终 Engine SHA256=4ee90f0437d5904d778a499766c98effa0e271be0ceedfd18198bd8978ade361；
  Player suite=4b0201c7ed3f4ab0eb44c2c8a4f6b339a0518523b5c9214c8a6eb28fb21e7979；身份 sourceRevision=0ea5818b、sourceDirty=true。
- 最终全工作区 diff --check（忽略第三方 submodule 查询）exit 0；负责入口独立复核无新增阻塞。未提交、推送或更改原 Git 对象/索引锁。

## Known Follow-ups / Outcomes
M2 已独立验收通过。尚未实现 M3/M4 物理描述及 M5 Editor 大文件拆分；接下来只细化 M3。

## Resume Protocol
读 README、progress、本文件；设置本任务 Git object cache 环境，核对 dirty 文件归属和当前验证状态后继续。
