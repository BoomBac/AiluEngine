### M3 — 公共诊断与 Shader 注册状态（任务 5、6）

#### M3.1 CpuPayloadContext 独立

- 新建 `Framework/Common/CpuPayloadContext.h`，原样搬迁 Context 定义与 `<unordered_set>`。保留 `Claim(const void *block)` 的 null 拒绝、指针去重及每次 capture 独立所有权。
- CpuPayload.h 只保留 `class CpuPayloadContext;`、CpuPayloadUsage、ICpuPayloadProvider；保留 Usage 所需 `<limits>/<cstdint>/<string>` 和现有虚方法签名、默认委托逻辑。
- 当前构造/调用集中于 AssetSystem.cpp、WidgetAsset.cpp，WidgetAsset.h 只需要引用声明；全局搜索所有创建、`Claim`、`sizeof`、成员值存储和模板调用，显式补新头。

#### M3.2 ShaderNameRegistry 隔离

1. 将 `ShaderPropertyRegistry`、`ComputeShaderKernelRegistry` 从 CoreType.h 迁至 `Render/ShaderNameRegistry.h`，公开原有签名不变；将 Get/Intern/Find/GetName、构造等非模板实现放在 CPP。保留两个 ID 别名与无效常量在 CoreType，避免基础值类型依赖注册器容器。
2. Get 的函数内静态对象由唯一 Engine 实现持有，确保 Engine 与 Editor/插件获得相同实例；核对 AILU_API。保持 Property 0 空字符串、Kernel 的 invalid sentinel、容量断言、ID 插入顺序、锁、返回 `const String&` 和原有引用生命周期；不在本任务修改 vector 的引用失效策略或修复其他并发问题。
3. CoreType 的真实隐藏依赖不止两个：`RenderPropertyIds::Resolve`、`ShaderBindResourceInfo` 带参数构造、`ShaderPropertyInfo` 带参数构造，三处均外移实现，保留初始化列表、union 分支、默认值。`PerObject/PerCamera/PerMaterial/PerScene` 已在 Shader.cpp，保留其现有 cache 与快速路径。新增跨 DLL 构造函数需要显式导出（不要无故改整个类型布局）。
4. `Shader.h`、`Material.h`、`RayTracingShader.h` 有直接 inline Intern/Find。优先将这类名称路径的非模板 wrapper 原样外移到相应 CPP；真实模板/必须 inline 的消费者显式依赖窄注册表头。不要通过 CoreType 重新 include 新头，不改 ID 热路径。
5. `ShaderBindResourceInfo::s_reversed_res_name` 当前只见 Material.cpp、D3DShaderReflectionUtils.cpp 使用。优先提供原集合内容的窄实现访问函数并迁移这两处；如果需保留公开静态成员兼容，保留声明和唯一 CPP 定义，不能声称 `<set>` 依赖已消失。保留全部字符串（包括历史拼写 `SceneStatetBuffer`）、判断逻辑与初始化生命周期，不顺便修正名称。
6. 新 CPP 若无法证明纳入目标，优先使用现有 Shader.cpp；新头应自包含，清理 CoreType 的 mutex/unordered_map/vector/set include 仅限确认无其他用途者。

**静态 Acceptance Criteria：** CpuPayload.h 无 set 定义且真正创建者补头；CoreType 无两个完整注册器及其直接实例化路径；三处隐藏实现已迁移或明确保留理由；跨 DLL 实现唯一、ID/缓存/锁/返回语义未改变；保留名称集合逐项一致。通过后进入 M4。

