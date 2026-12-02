# M1 — 删除 Shader 紧凑 ID 和 Legacy ShaderHash

## Purpose / Scope

在 ObjectId 类型迁移之前，先清理 Graphics Shader 与基类身份的耦合。这个阶段保持现有 Object 基类 ID 类型不变，但 Shader 不再覆写它。无兼容 adapter。不要重写现有 shader compile、snapshot、PSO key 或 binding 系统。

## Baseline

- `Shader::Shader(const WString&, bool)` 覆盖 `_id = s_global_shader_unique_id++`，早于/晚于 ObjectRegister 的身份不一致；旧 ID 从 0 开始，位宽仅 6 bit。
- `ShaderHashStruct` 包含 shader 6 bit、pass 3 bit、variant 32 bit；`Shader::Compile()` 将该值写入 variant `_shader_hash`；`Shader::Bind()` 将其传入 recording context。
- `MaterialDrawState` 有 `_pipeline_shader_hash`；其真实消费者需以 M0 为准。
- 当前 `FindMatchPSO()` 已基于 `CaptureGraphicsSnapshot(pass, variant)`、snapshot `_runtime_id`/`_revision`、`RuntimePsoKey`、canonical `PsoKey` 工作。旧 hash 不应成为新 PSO 查找键。

## Implementation

### T1.1 — Shader identity

- 删除 Shader 独立 `s_global_shader_unique_id` 与所有基类 `_id` 重新赋值。
- `Shader`、`ComputeShader`、DXR Shader 的对象身份均沿用基类 Object；不要另外产生一套 shader object ID。内部 kernel/property/variant id、shader compiler digest 与 snapshot revision/runtime ID 不受影响。
- 检查默认构造与 `register_instance=false`（例如离线编译/测试）语义：该 flag 只控制现有 Shader instance 集合等业务注册，不影响 Object 实例身份；不要意外把编译工具对象加入 production shader 列表。

### T1.2 — 删除打包接口与迁移所有有效调用点

- 删除 `ShaderHashStruct`、`Shader::ConstructHash()`、`ExtractInfoFromHash()`、仅代表旧位域的 `ShaderHash` 类型别名、variant `_shader_hash` 写入与读取。
- 将所有 `ConfigureShader(shader, pass, variant, shader_hash)` 统一为明确的 `ConfigureShader(shader, pass, variant)`，删除只传 hash 的重载；不从旧 hash 反解 pass/variant。
- 删除 `MaterialDrawState::_pipeline_shader_hash`、`CommandRecordingContext::_hash_shader` 和其它仅为旧编码保存的字段（经真实调用点审计）。对于 material snapshot，保留明确的 shader owner/handle、pass、variant、binding snapshot 和 readiness 契约。
- 移除旧 shader/pass 位宽断言与旧编码专属常量；保留 pass index 的真实范围、variant validity 和其它现有业务限制。
- 迁移 `Test/ShaderPsoIdentitySmoke.cpp` 等直接使用 ConstructHash 的测试，不保留旧接口给测试使用。

建议的 recording 比较语义（示意，最终类型 M2 为 ObjectId）：

```cpp
void CommandRecordingContext::ConfigureShader(Shader *shader, u16 pass_index, ShaderVariantHash variant_hash)
{
    const auto shader_id = shader != nullptr ? shader->ID() : 0u; // M1 若 0 仍为合法旧 ID，需在 M0/M1 确认并用指针/有效位区分
    const bool shader_changed = shader != _current_shader || shader_id != _current_shader_id;
    const bool pass_changed = pass_index != _current_pass_index;
    const bool variant_changed = variant_hash != _current_variant_hash;
    if (!shader_changed && !pass_changed && !variant_changed) return;
    // 保留实际 FrameDebugger EPsoDirtyReason 的组合逻辑。
    // 更新 _current_shader、_current_shader_id、_current_pass_index、_current_variant_hash；MarkPSODirty(reason)。
}
```

不为上述示意新建复杂 key/manager。可在已有 strong ownership 确保地址不复用的前提下只比较 pointer + pass + variant；若无法证明，保存真实 Object ID 快照辅助避免地址 ABA，并在 Clear 中重置，不能读取已销毁旧 shader 指针来比较 ID。必须维护实际 command ownership，不因 ID 安全就认为裸指针安全。M2 统一该字段为 ObjectId。

### T1.3 — 保持 PSO 语义

- `FindMatchPSO` 仍然检查 snapshot revision；同一 shader/pass/variant 的热重载必须使相关 PSO 路径重新解析，不能仅依赖 ConfigureShader。
- 保留现有 snapshot 生命周期、canonical content key、runtime request cache、shader revision 检查、async PSO build 与 dirty reason。
- 不把 ObjectId 混进跨进程持久 PSO cache / shader artifact key；runtime source shader ID 字段（例如 `GraphicsPsoRequest::_shader_id/_pixel_shader_id`）在 M2 提升为 ObjectId。
- shader 内部无需再限制 64 个对象、8 个 pass 来适配位域；检查是否有其它独立限制，不能擅自修改。测试至少构造身份超过 63 的 shader 和支持的更高 pass index，确保不再发生旧 hash 截断。若当前实际 pass 解析另有限制，用明确的纯状态/测试 fixture 验证 ConfigureShader 可表示高 pass，不虚报引擎支持所有 pass 数量。

## Acceptance Criteria / Validation

本阶段为可独立静态验证的迁移 gate，不默认完整编译（M2 集中构建）。

- [x] Shader 不再重新赋值基类 Object ID；没有独立紧凑 shader 计数器。
- [x] 旧 hash 类型/编解码/成员/重载有效引用为零（vendor、真正 compiler digest、历史文档不计）；各 callsite 直接传显式 pass 和 variant。
- [x] `FindMatchPSO` 的 runtime key、canonical PsoKey、revision 与 ownership 逻辑未被绕过；dirty reason 语义保持。
- [x] M0 audit 表的 shader 相关项全部关闭，测试源码已迁移并准备 M2/M3 执行。
- [x] `git diff --check` 通过；记录实际检查输出与未执行 runtime tests。若静态检查无法消除关键不确定性，执行一次聚合的针对性 build-debug，不能保留旧 API 来让构建通过。
- [x] progress 更新 M1 PASS（static），进入 M2。
