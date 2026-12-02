# M0 — Baseline / Identity Audit

## Purpose / Scope

冻结实际代码基线，确认每个身份使用点的真实语义与迁移责任。此阶段只做源码检查，不执行基线全编译，不创建运行时兼容层。

## Implementation

### T0.1 — 确认基线

- 阅读 `AGENTS.md`、`Doc/architecture/index.md`、reflection-codegen、runtime-lifecycle 及 shader/asset/rendering/threading 相关当前文档（只读相关段落）。
- 记录 `git rev-parse HEAD`、`git status --short`、当前 build preset、相关已有任务的工作树变更。源码与计划不同则以实际源码为准，更新 progress 的 baseline 差异。
- 核对本机 `Test/CMakeLists.txt` 中可复用的 CameraTemporalHistorySmoke、ShaderPsoIdentitySmoke、MaterialShaderLifetimeSmoke、AssetPathSmoke、InspectorMultiEditSmoke 或等价测试入口；查看现有 runner 用法。不执行完整基线测试。

### T0.2 — 全仓库调用点审计

优先用 `rg` 本地检索，覆盖 Engine、Editor、Player、Plugins、Test、脚本、codegen 输入/输出（排除 vendor/历史文档作为有效调用）。以下是起点，不是完整正则集：

```sh
rg -n 'HashCode\s*\(|\bID\s*\(|s_global_object_id|s_global_shader_unique_id' Engine/Inc Engine/Src Editor Player Plugins Test
rg -n 'ShaderHashStruct|ConstructHash\s*\(|ExtractInfoFromHash|_shader_hash|_pipeline_shader_hash|_hash_shader|ConfigureShader\s*\(' Engine/Inc Engine/Src Editor Player Plugins Test
rg -n 'ObjectRegister|ResourcePoolLut|_lut_global_resources|_object_to_asset|object_id|shader_id|pixel_shader_id' Engine/Inc Engine/Src Editor Player Plugins Test
rg -n '\b_id\s*=|\b_hash\s*=|\b_id\s*\+\+|\bObject\s*\(' Engine/Inc Engine/Src Editor Player Plugins Test
```

路径不存在时从列表剔除；另查 `*.gen.*`、反射/serializer、UI/Automation、Lua 绑定、格式化字符串、cast、`u32` 容器 key、下标编码、JSON、C 接口等。搜索输出有大量无关同名字段，逐项分类，不全局替换。对继承自 Object 的类型查直接写 `_id/_hash`、复制构造、默认 move/noexcept、按值容器/排序/赋值、对 ID 取地址/绑定非常量引用等。核对对象发布线程与查询线程。

至少记录如下 audit 列（保存实际 path:line，允许用简短 TSV/Markdown 表）：

| location | 当前值 | identity domain | consumer / width | action | milestone |
|---|---|---|---|---|---|---|
| Shader::Shader | 覆盖 Object `_id` | 旧 Shader 紧凑 ID | legacy hash | 删除 | M1 |
| ResourceMgr | `_object_to_asset` | ObjectId | u32 map | 迁移 | M2 |
| Camera::CreateRenderSnapshot | `RuntimeId()` | logical view | u64 | 保留 | M2 test |
| ShaderInterop `_ObjectID` | ECS Entity | picking encoding | GPU uint | 保留 | M2 audit |

特别区分：`HashCode()` 作为身份、内容变化检测、cache key 的实际用途；Shader/Pipeline/Material 版本和内容 identity；Scene ID、GUID、ECS index；Frame capture object ID；RHI State ID；旧 Object ID 是否进入序列化、资源缓存文件或脚本接口。不要把历史文档中的假定当作当前源码。

### T0.3 — 生命周期审计

- ObjectRegister 的注册/注销、Find/Alive、Add/RemoveReference/GetReferences* 实际使用者。确定引用边接口是否真有生产/测试/绑定调用；若完全无使用，M2 可删除，不维护无价值 API；若存在，M2 保留行为并迁移为 ID 关系或安全值快照。
- 查清 `Application::Initialize/Shutdown`、测试独立初始化、`Type/Enum : Object`、generated Type static owners、插件模块销毁顺序。确认 Object 构造可能发生在显式 init 前、析构可能发生在显式 shutdown 后的情况。选择 README C4 的 Registry 生命周期策略，并记录证据。
- 审计默认 `Mesh` move、`Vector<Object>`（Editor 示例中出现）、Camera copy/assignment、其它真实按值 Object。对每项标记 remove move / new-instance move / explicit move data；不得保留可转移实例 ID 的类型。
- 查清 `_name` 反射保持不变，Object `_id/_hash` 生成代码来源，以及当前 asset/scene serializer 未知字段行为。只要现有 GUID 和当前业务数据仍正确，不增加旧 ID 恢复代码。
- 确认如何进行高位 ID 测试：允许 test-only seed/独立 ID generator 单测、或直接用 synthetic high-bit IDs 验证真实 lookup/serialization consumer。禁止让生产 ID setter 重新出现，禁止在运行进程里重置已使用 ID 序列。

## Acceptance Criteria / Validation

- [x] 已记录 actual commit、工作树状态与 evidence root。
- [x] 已完成调用点 audit，覆盖 Object、Shader、PSO、ResourceMgr、reflection、Editor/Runtime、测试及真正的 GPU picking/其他身份区分。
- [x] 已确认 Registry 生命周期及 Copy/Move 策略（不能证明的情况记录为 blocker 或 M2 必须解决的具体风险），不遗漏 static Type 析构。
- [x] 已确认最小回归测试与构建入口；没有编造测试结果或路径。
- [x] 未修改生产代码；progress 更新后才进入 M1。
