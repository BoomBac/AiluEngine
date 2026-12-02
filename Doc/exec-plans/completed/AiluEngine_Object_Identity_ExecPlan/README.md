# AiluEngine — Object Identity 全面重构 ExecPlan

状态：已完成 / M0–M3（2026-12-02），必要 gate 均通过。实际基线 commit：`b4f09f65af4571fefa3fd5502ea5b9673e08d3e9`；证据与最终接口见 progress.md / audit.md。无旧 API、ShaderHash 编码或 ABI 兼容层。

## Purpose

将 `Object::ID()` 统一为进程内唯一、不可变、永不重用的 64-bit 实例身份，修复 Shader 修改基类 ID 导致 Registry 身份不一致的问题，消除历史位域 ShaderHash 与重复 Object hash。为后续 CPU/GPU Allocation Owner 归因提供公共身份，不增加 `_memory_owner_id` 或另一套对象 ID 系统。

## Scope

- `ObjectId`、Object 构造/复制/移动/赋值与不可变身份；全仓库所有实际 Object ID 消费者。
- `ObjectRegister` 的索引、并发、引用关系和初始化/关闭契约。
- 删除 Object 的可写 ID、`_hash` 和 `HashCode()`；删除相应 reflection/serialization metadata。
- 删除 Graphics Shader 6/3/32 bit 的 legacy hash 编码与 Shader 独立紧凑 ID，迁移 Material/CommandRecordingContext/PSO 请求关联路径。
- `ResourceMgr`、Editor、Runtime、测试等真实 ObjectId 的类型迁移及依赖修复；验证 shader、asset、camera、scene、反射等代表性路径。
- 更新现有长期架构说明；记录后续内存归因使用 ObjectId 的契约。

## Non-goals

- 不实现 MemoryOwner Tracker、STL Allocator Adapter、GPU Heap Allocator 或 Memory Insights 的具体功能；不迁移 Mesh 容器。
- 不合并 `Guid`、AssetHandle、ECS Entity/Entity GUID、GpuResourceHandle、Camera RuntimeId、RenderViewId、Shader snapshot runtime identity、PsoKey、capture-local ID、GPU picking ID 等不同身份。
- 不重做 PSO cache、shader variant、descriptor、GPU resource registry、反射 generator、资产文件格式、ECS、插件 ABI 或渲染架构。
- 不提供旧 API alias、兼容 setter、旧 hash 编解码、旧二进制 ABI shim 或将旧 Object ID 恢复进新对象的迁移机制。历史文件的 `_id`/`_hash` 若存在，可按现有未知字段规则忽略；不保证旧 Object 序列化 schema 可无损读取，但不得破坏无关的持久化业务字段、GUID 或当前格式往返。
- 不为追求“整齐”全局替换其它模块的 `_id`、`_hash`、`HashCode` 等同名而不同义的标识。

## Architecture Constraints

### C1. 唯一身份

`ObjectId = u64`；0 为无效，实例构造分配新 ID；非零 ID 在整个进程中不复用，包括引擎重新初始化。生成器在 Engine 单一 `.cpp` 定义，线程安全、无符号耗尽明确失败，不能回绕。所有模块使用同一 ID 域，不为 Shader 保留数字区间。不以地址、内容 hash、GUID、对象类型或当前帧数生成 ObjectId。

### C2. 值语义与实例语义

| 操作 | 新对象身份 | 源对象身份 | 目标已有身份 |
|---|---|---|---|
| 普通构造 | 新 ID | — | — |
| Copy/Move construction | 新 ID | 不变 | — |
| Copy/Move assignment | — | 不变 | 不变 |
| 析构 | 注销自身 | 不影响其他实例 | — |

移动仅指移动数据，不转移实例身份；可根据实际调用删除不需要的派生类 move。不得将可能注册/分配的构造声明为 `noexcept`。不得复制/转移 Registry 边或 `enable_shared_from_this` 的拥有关系。ID 不参与反射、保存、加载、编辑、业务内容复制。

### C3. Identity 不等于 Ownership / Hash

| 身份 | 作用 |
|---|---|
| ObjectId | C++ 实例、诊断归因；运行时 |
| Guid / AssetHandle | 资产持久身份 / 资产注册表的安全访问 |
| Entity / Entity GUID | ECS 实体 / 场景持久身份 |
| GpuResourceHandle、ResourceStateId | GPU 资源寻址与 native version 状态身份 |
| Camera RuntimeId、RenderViewId | 逻辑视图、Temporal history；snapshot 可共享 |
| Shader snapshot runtime_id/revision | 编译结果/版本生命周期 |
| PsoKey / Shader artifact key | 内容身份、持久缓存；不能混入进程 ID |
| CaptureObjectId、picking `_ObjectID` | capture 局部身份 / GPU 编码的 ECS 实体身份 |

相同 Asset GUID 的重载前后实例拥有不同 ObjectId；同一逻辑 Camera 的原始对象和 render snapshot 拥有不同 ObjectId，但 RuntimeId 可相同。不得因统一 ObjectId 破坏这些关系。哈希与 revision 使用其已有语义，不用 ObjectId 代替变化检测。

### C4. Registry 和生命周期

Registry 是非拥有索引，不能使 Object 额外存活，也不充当新的 handle/asset/resource owner。全部容器读写使用同一明确的同步协议；`Find`/`Alive` 仅保证查找时刻的状态，返回裸指针须遵循已有上层生命周期/线程约束。构造和析构过程中 Object 可能部分构造/析构，不得通过 Registry 在其他线程调用未安全发布的对象。注册不覆盖其他 ID，失败须回滚所有已插入项。注销只移除匹配实例及相关双向边。

Registry 本身不得被 Allocator 反向依赖；不得在 allocator lock 下查询 Object/ResourceMgr，不得通过强引用延长 Object 生命周期。M1/M2 必须处理实际 `Type : Object`、generated Type function-static owner 与引擎关闭顺序。优先以 Engine `.cpp` 中线程安全的函数静态 Registry、独立于引擎 Allocator shutdown 的普通基础容器实现；只有 M0 证明模块/静态析构顺序成立时采用。否则选用现有显式生命周期方案并证明静态对象晚析构安全、没有重新懒创建/锁 UAF。禁止靠永久泄漏 Registry 或全局关闭错误断言绕过问题；不顺手重写 reflection 生命周期。

### C5. 无兼容残留

最终源码、生成代码、活跃测试中不存在旧 Object ID setter、基类 `_hash`/`HashCode()`、Shader 紧凑 ID、旧 `ConstructHash`/`ExtractInfoFromHash`/`ShaderHashStruct` 和 legacy pipeline shader hash 的有效调用或兼容 adapter。保留历史任务文档、第三方代码、真正的内容 Hash 与无关 ID。真实 ObjectId 的字段/参数/查找键/格式化/自动化输出不得静默缩窄到 32-bit；外部接口重建，不维护二进制兼容。若 IPC/JSON 客户端使用浮点整数，使用精确整数或十进制字符串并统一消费者。

### C6. Memory Attribution 契约

后续 `MemoryAllocationContext::_owner_id` 直接使用 Core 的 `ObjectId`；0 表示无对象归属。Allocation 保留分配时 owner 数值，不能依赖 Object 在释放时仍可解析。GPU Allocation 归因可选择 Mesh ID 而非 VertexBuffer 自身 ID；归因关系不是 Object 身份，也不等同于资源拥有权。后续若带 owner 的容器移动数据到另一对象，需明确维持原归因或执行显式转移，不由本计划偷偷更改 ID。Object 自身 `allocate_shared` 在构造前分配的归因仍是后续独立问题。

## Baseline

以下为制定计划时从 master 读取的源码事实，M0 在本地 checkout 核验完整调用点。

| 位置 | 已确认现状 |
|---|---|
| `Object.h/.cpp` | u32 `_id`、u64 `_hash`、公开 setter、反射字段、非原子自增起始 65；构造时注册，默认基类复制未定义新的身份契约 |
| `ObjectRegister` | ID map 为 u32；`Register` 下标覆盖；`Find`/`Alive` 无锁；`Initialize` 未实际初始化，`Get` 懒分配；reference map 使用 Object* |
| `Shader.h/.cpp` | Shader 构造覆盖 `_id`，独立 atomic u16 计数；位域 Shader=6、Pass=3、Variant=32；编译时调用 ConstructHash |
| `GraphicsPipelineStateObject.cpp` | 真正 runtime/持久 PSO 已采用 snapshot runtime ID、revision、RuntimePsoKey/PsoKey；ConfigureShader 仍携带旧 hash，另存 shader/pass/variant |
| `ResourceMgr.h/.cpp` | `ResourcePoolLut`、`_object_to_asset`、`Get<T>(u32 object_id)` 等依赖 u32 Object ID |
| `Camera.h/.cpp` | Camera 已有独立 RuntimeIdentity；复制/赋值及 render snapshot 的 Object/RuntimeId 语义不同；现有 smoke 覆盖 |
| `Mesh.h/.cpp` | 默认 move ctor/assignment 声明 `noexcept`，需要审计用途与身份语义 |
| `Type.h`、reflection docs | Type/Enum 属于 Object；generated Type 有 function-static owner，部分 metadata 在 Allocator shutdown 后仍有历史生命周期问题 |

已发现的具体风险：Shader 在 Object 基类注册之后覆写 `_id`，使 Registry 查找/注销使用不同 ID；这是源码层面的契约缺陷，未声称已经运行复现。仓库的完整调用点与实际编译/测试尚未执行。

## Target Outcome

- 每个实例有且仅有一个 ObjectId；无 setter、无可序列化身份、无重用或重复 ID。
- Shader 和普通 Object 使用同一身份域；超过 64 个 shader、超过 8 个 pass 不再受到旧位域编码限制（其它真实业务能力限制保持不变）。
- Registry 可靠注册、查询、注销；复制、移动、跨线程创建、引擎关闭无新增身份错误或悬空索引。
- 所有真实 ObjectId 消费者完整支持 64-bit；Asset/Scene/Shader/Camera/Editor 关键语义保持。
- 后续内存归因可直接使用 `Object::ID()`，无额外实例 ID。

## Relevant Files

实际路径以 M0 本地结果为准；仅列主要入口，按当前阶段读取。

| 区域 | 文件 |
|---|---|
| Core / Object | `Engine/Inc/Framework/Core/Types.h`, `Engine/Inc/Objects/Object.h`, `Engine/Src/Objects/Object.cpp`, `Engine/Inc/Objects/Type.h` |
| Reflection / lifecycle | `Engine/Inc/Objects/generated/Object.gen.*`, `AiluHeadTool`, `Engine/Src/Framework/Common/Application.cpp`, `Doc/architecture/reflection-codegen.md`, `Doc/architecture/runtime-lifecycle.md` |
| Shader / PSO | `Engine/Inc/Render/Shader.h`, `Engine/Src/Render/Shader.cpp`, `Engine/Inc/Render/MaterialDrawState.h`, `Engine/Src/Render/Material.cpp`, `Engine/Inc/Render/GraphicsPipelineStateObject.h`, `Engine/Src/Render/GraphicsPipelineStateObject.cpp`, `Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp`, `Engine/Inc/RHI/DX12/D3DShader.h` |
| Assets | `Engine/Inc/Framework/Common/ResourceMgr.h`, `Engine/Src/Framework/Common/ResourceMgr.cpp`, `Engine/Inc/Assets/Asset.h`, asset serialization/registry/Editor 消费者 |
| Rendering / identity users | `RenderPipeline.cpp`, `Renderer.cpp`, `SceneRenderPreparation.cpp`, `FrameResource.*`, `Scene/RenderSystem.cpp`, `Render/Camera.*`, `Render/Mesh.*`, `Editor/Src/Render/PickPass.cpp`, ResourceBrowser、FrameDebugger、Automation |
| Test | `Test/CMakeLists.txt`, `Test/CameraTemporalHistorySmoke.cpp`, `Test/ShaderPsoIdentitySmoke.cpp`, `Test/MaterialShaderLifetimeSmoke.cpp`, `Test/InspectorMultiEditSmoke.cpp`, `Test/AssetPathSmoke.cpp`, `Test/RhiValidation.cpp` |

## Milestones

| Milestone | 实现 | 独立 gate |
|---|---|---|
| M0 | 本地 audit / 基线 / 迁移表 | 调用点和身份语义表完整；不编译 |
| M1 | 移除 Shader legacy 编码和特殊 ID | 全调用点静态闭环；新 shader 不再修改 Object ID；必要时聚合小范围构建 |
| M2 | ObjectId + Registry + 全仓库迁移 + 反射 | 生成代码、64-bit 审计、一次 build-debug；Object Identity/Camera tests |
| M3 | 集成回归、资产/PSO/序列化、架构文档 | 复用同一构建产物运行最小集成 tests；按需 Editor smoke；最终清理与验收报告 |

M1 可以单独完成源码层验收，不声明 runtime PASS；M2 集中编译，M3 仅有代码修复才重新增量编译。每个阶段的 gate 是其明确限定的验证，不等同于全任务通过。不得以未执行的测试标注 PASS。若 M1 发现必须靠运行验证才能安全前进，可以进行一次合并针对性 build-debug；避免每个 callsite 单独构建。

## 全局执行规则

1. 遵循仓库 `AGENTS.md`、`Doc/architecture/index.md` 和相应当前架构文档；用户已授权全面迁移相关接口，不保留兼容层，但不要改动无关模块。变量/成员/函数按仓库命名、160 列。保留用户已有未提交修改；不批量格式化或恢复无关工作。
2. 先读 README 与 progress，再读当前 Mx；M0 调用点表放任务证据或 progress 中的链接，后续只读取当前需要部分。
3. 不新增通用 Identity Manager/Service、额外全局 map、跨层抽象，除现有 ObjectRegister 和一个原子 ID 生成器外保持简单。仅修复与本任务有关的线程/生命周期问题。
4. 按 `AGENTS.md` 使用 `cmake --build --preset build-debug`，如需目标构建在此 preset 下加 `--target`；禁止 build-develop，禁止为回避错误关闭断言、跳过生成代码或使用旧 DLL。目标、runtime、runner 参数从本地 CMake/test 源码核实，不猜命令。
5. 证据写 `F:/AiluEngine/TestArtifacts/ObjectIdentity/<run-id>/`（按仓库要求；环境无 F 盘时遵循仓库实际配置并记录），不覆盖历史证据。日志简短记录命令、exit code、关键断言、产物路径；不生成重复的长报告。
6. 当前里程碑未通过其验收不进入下一阶段。遇到与现有实现不一致，在 progress 记录发现、决定和影响；可以自主解决范围内问题，无需逐步确认。违反核心 identity/非目标、无法验证关键行为或环境阻塞时标 BLOCKED，不能假装完成。

## Known Follow-ups

- CPU allocator `MemoryAllocationContext`/STL adapter 及 Mesh/Texture 等资产 owner 归因。
- GPU Memory Allocator 记录 owner、retiring resource metadata；Memory Insights 展示。
- `allocate_shared` 预构造 owner ID 归因（不本次公开 ID 分配接口）。
- 既有 Type metadata 留存/静态生命周期若与本任务无关则保留为独立 follow-up；不为消除旧泄漏而扩大重构。

## Resume Protocol

每次开始或 context compaction 后：读取 README、progress，确认 checkout 和工作树，读取 `Current Milestone` 对应文档，检查未勾选任务与已保存证据；从第一条未完成任务继续。阶段完成后更新 progress、记录验收结果、确认 git diff，再更新 Current Milestone。最终在 `Doc/architecture` 更新身份/反射/渲染等相关说明，将任务包按仓库规则移至 completed（如用户采用外部任务包，先按实际路径执行）。
