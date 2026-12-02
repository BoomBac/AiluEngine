# M3 — 集成回归 / 清理 / 内存归因契约

## Purpose / Scope

以最小但有真实覆盖的运行验证确认 ObjectId 迁移没有破坏 Shader/PSO、资产、Scene/Camera 缓存和 Editor 的主要行为。此阶段原则上不再修改架构，复用 M2 build-debug 产物。遇到本任务缺陷时针对性修复、增量编译并只重跑受影响 tests。

## Implementation

### T3.1 — 最终无兼容残留审计

复用 M0 搜索结果，重新检查 Engine、Editor、Player、Plugins、Test、generated code 与实际运行的工具脚本。

- 旧 Object ID setter、Object `HashCode()`/`_hash`、Shader `s_global_shader_unique_id`、`ShaderHashStruct`、旧 `ConstructHash`/`ExtractInfoFromHash`、旧 shader hash 成员/重载，真实使用为零。历史文档、DXC digest、Python benchmark 内容 hash、其它独立 ID 不算残留。
- 所有 ObjectId 真实索引/局部变量/日志/JSON/跨模块 ABI 全宽；不能通过静默窄化、`static_cast<u32>`、未使用旧字段、额外临时 ID 等方式留下旧协议。
- 确认无新增 `_memory_owner_id`；无不必要的新全局 registry、隐式生命周期、额外 ID 生成域。
- 审核 `git diff --check`、实际生成代码差异和无关改动。记录所有确需改变的公开接口及调用点，不维护兼容 adapter。

### T3.2 — 最小必要运行验证

使用真实测试入口和 M2 当前构建产物，不重复整套 RHI/性能基准、全场景截图或 Release 构建。下面是必需覆盖的行为及可复用的既有入口；本地按实际 test 使用方式选择最少 runner，同一 fixture 可以覆盖多条。不要求逐 case 新建 exe。

| Gate | 最小验证 | 建议入口（先核对实际参数） |
|---|---|---|
| V1 Shader / PSO | 多个不同 Shader 实例身份唯一；实际 graphics shader 编译/绘制不依赖旧 6-bit ID；pass/variant 切换与 hot reload 保留 cache/revision invalidation；content-identical PSO 仍可共享既有 canonical key | `ShaderPsoIdentitySmoke`（迁移原 ConstructHash 调用）；实际支持高 pass 的 fixture 或纯 ConfigureShader 检查 |
| V2 Shader / asset reload | 原 Shader 对象与 reload 新对象同 Asset GUID、不同 ObjectId；材料重新解析/保活正确；旧实例的销毁不删除新对象注册/资源 lookup | `MaterialShaderLifetimeSmoke` 或已有相应 hot-reload validation |
| V3 ResourceMgr / assets | 加载不同同名资产/子资产、GUID lookup、ObjectId lookup、unload/reload 一致；对高位不同的 ObjectId 负向 lookup 不会别名；当前版本序列化业务值不丢失 | 扩展一个现有 AssetPath/Asset/Inspector fixture，或 ObjectIdentitySmoke 的实际集成子用例 |
| V4 Scene / Camera | 同场景稳定 identity；不同场景同 ECS entity ID 仍隔离；相机移动/渲染 snapshot 不引发 identity/cache 错误；保持 temporal history 语义 | M2 `CameraTemporalHistorySmoke` 已通过时复用证据；必要时一个代表性 scene/cache fixture |
| V5 Editor / shutdown | 启动真实 Editor 或已有 headless Editor 集成 fixture，打开一个包含 Mesh/Material/Shader 的代表场景，确认资产浏览/Inspector、渲染提交、切换场景或 reload 的代表路径与正常退出 | 现有 batch/automation/Editor smoke；若已有 V1～V4 同时覆盖完整 Editor 启动、渲染和退出，可直接复用，不另跑重复测试 |

具体要求：

- 不能只以“编译通过”“能看到窗口”“没有崩溃”作为 V1～V3 的全部依据。保留至少一个真实数值/行为断言（如同内容 PSO key equality、两个 ObjectId 不相同、lookup 对应对象准确、实际渲染 smoke 原有断言）。
- 对 Shader/PSO 已有的 native draw/GBV/Debug Layer checks 优先使用已有 fixture，不自行构造新大型 oracle。若任务确实影响渲染输出或原有 GPU 断言失败，按 `AGENTS.md` 的 render-frame-validation skill 进行针对性定位；不是默认要求全场景图像对比。
- 使用 `ShaderPsoIdentitySmoke` 时保留原来内容 key、热重载/异步行为等相关测试强度。不能删除失败 assertion 只为通过新身份迁移。
- 若可选 Player / plugin 未在本机 Debug preset 启用，记录覆盖边界。对已知涉及但未构建的真实消费者完成静态审计；不要声称已经构建全部平台。因 ABI 已改变，旧插件 DLL 必须重新编译，用户已授权无旧 ABI 兼容。
- 如果运行环境缺 GPU、资源或依赖，标明 BLOCKED / NOT_RUN 并保留实际失败信息；不能用无 GPU 的 smoke 证明真实 GPU 行为。只在所有必需 gate 得到等价真实覆盖后标完整 PASS。

### T3.3 — 更新架构文档

在现有 `Doc/architecture/` 中选择最合适位置（优先 reflection-codegen 与相关 rendering/asset 说明），简洁记录稳定事实：

1. ObjectId 定义、生成域、不可变、Copy/Move/assignment 规则、与 Registry 的借用关系、实际初始化和关闭策略。
2. Asset GUID / Entity GUID / GpuResourceHandle / Camera RuntimeId / Shader snapshot / PsoKey / capture ID 的区别；Shader 不再有 legacy packed shader ID。
3. ID 不参与 reflection/serialization，不作为持久 asset/cache key。
4. Memory Attribution（后续接口）示例：

```cpp
// Future MemoryAllocationContext contract only; do not implement it in this task.
struct MemoryAllocationContext
{
    EMemoryTag _tag = EMemoryTag::kDefault;
    ObjectId _owner_id = kInvalidObjectId;
};
```

- allocator 仅保存 ID 数值；不包含 `Object.h`、不访问 Registry/ResourceMgr。若实际 owner 被销毁、GPU allocation 仍在 Fence retire 阶段，owner 数值保持有效归因，名称解析可由后续诊断系统使用历史 metadata 或显示 retired/unknown。
- 同一 Mesh 的多个 native allocation 可以统一归因至 Mesh.ID()；VertexBuffer/IndexBuffer 自身仍有不同 ObjectId。共享物理分配按 Allocation ID 去重，不因 owner 数值相同把对象身份/资源所有权合并。
- 后续 `allocate_shared` 构造前分配和 owner-aware 容器移动是独立任务，不添加预留 ObjectId setter 或强行复制所有权。

### T3.4 — 最终交付 / Owner Review

在 progress 的 Outcomes 中简明给出：

- 新 `ObjectId` / Object 公共接口和 Registry 责任边界。
- 删除旧接口清单、实际调用点覆盖、Shader identity 迁移方式。
- 生命周期图或 10 行以内 ASCII 图：Object construct -> ID -> Register -> use -> Unregister；分配归因保留 ID 值。
- 构建命令、测试结果、覆盖边界、仍存在的 follow-ups，明确标注哪些未运行。
- 若之前发现的旧问题已修复，只写实际证据支持的结论；若不属于本任务而未修复，注明风险和原因。

不需要生成新 HTML、额外 UI、长篇源码说明或大规模性能报告。用户只需 review 身份、生命周期及验收证据。

## Acceptance Criteria

- [x] 最终静态审计无有效旧接口、无已知 32-bit narrowing、无身份域误迁移。
- [x] V1～V5 所要求的最小行为均有实际通过证据，或同等已通过 fixture 覆盖；不存在未披露的 BLOCKED/NOT_RUN gate。
- [x] 已复用 M2 构建结果；如有修复，最新产物增量构建与相关测试再次通过。
- [x] 当前版本资产/反射/场景语义保持，运行时 ID 不持久化；旧 Object schema/ABI 不兼容情况明确记录。
- [x] 架构文档与源码一致，progress 含完成状态、验证、后续事项、最终 outcomes。任务按仓库约定归档。
