# S1-M1 · 物理内容创作与配置诊断

## Purpose / Scope

先使 Agent 能建立真实 2D/3D 场景物理配置，不新增求解器或角色控制器。对当前受支持形状提供可解释的自动拟合、批量预览、配置验证和安全事务。

## Relevant Files

`Physics/3D/Physics3DTypes.h`, `Physics3DSystem.*`, `Physics3DWorld.*`, `Physics/2D/*`, `Engine/Inc/Scene/Component.h`, `Engine/Src/Assets/ScenePhysics3D.cpp`, `EntitySerializer.cpp`, `PrefabSystem.cpp`, 对应 Inspector editor、AutomationReadModel/WriteService、已有 mesh bounds / Transform API。共享接入按 S0 契约提出请求。

## Implementation

### 1. 审计真实 authoring 数据

列出现有 2D/3D Component stable type、字段/枚举、默认值、禁用语义、序列化规则、长度单位及坐标系。3D 重点：`CRigidBody` motion/mass/gravity/damping/sleep/CCD，`CCollider` shape/center/dimensions/trigger/material/layer/mask；确认实际字段与限制，不按本文件示例猜测。保留 collider 无 rigidbody 即 Static 的语义。Box 为 half extents，capsule 现有 authored 参数使用 cylinder segment length/axis；不可与 SDK 最终 half height 混用。

补齐缺失的 descriptor 注册和 property validators。优先复用现有 setter 和 validation，避免全局反射 unrestricted write。支持 `scene.add_component` / `scene.set_property` / transaction，2D 原有 recipe 行为不变。组件绑定、保存、Prefab/Clone 和加载保持真实数据；非法输入不创建半配置 Body 或丢失已有字段。对 mass/scale/shape 的跨字段规则进行最终事务校验（不逐字段造成 transient failure）。

### 2. Collider 拟合（建议 physics.fit_collider / preview）

输入一组 entity GUID、shape = box/sphere/capsule、motion 意图、padding（有限非负、明确单位）、overwrite policy（默认跳过已存在 Collider）。2D 仅适用已有 shapes；M1 必做 3D box/sphere/capsule 与静态场景批量 box 拟合。

- 从真实 Mesh local bounds 或 Sprite 本地有效几何边界读取，不从 world AABB 逆推已经旋转后的形状。空 bounds、未知 mesh 或非有限值返回诊断。
- Box：`center=(min+max)*0.5`、`half_extents=(max-min)*0.5+padding`，按 wrapper 合法范围校验。Sphere：从 bounds 半对角估计包围球，若已有更紧且可靠的 local bound 可直接用；不要宣称最优拟合。
- Capsule：按最长轴或显式 axis 拟合，半径至少覆盖垂直平面 bounding rectangle 的角点；可选择保守地让 cylinder segment 覆盖整个轴向 box（半径会带来额外外包），或者采用明确说明且测试覆盖的紧拟合；不要用 `max(height-2r,0)` 就宣称覆盖 box 角点。返回实际 cylinder length/axis，说明是否保守。
- 写入本地 authored 尺寸与 center。现有 Physics3DSystem 在同步中应用 Transform scale，禁止预乘 world scale 造成二次缩放。非 identity parent/unsupported scale 等沿用现有拒绝规则，不自动移动实体或改变层级。用户可以显式选择 static proxy 方案，但本期不绕过限制。
- 批量 preview 返回每个 entity 的已有 collider、建议值、风险和预计 diff；Agent 明确指定 static/dynamic/kinematic/trigger 意图，不能让系统自动推断。apply 通过正常事务并重新校验 revision。重复应用无新增重复 Collider；失败原配置不变。
- 复用现有 Collider Gizmo/scene capture 验证拟合位置，无需新建渲染系统。

### 3. 结构化诊断（建议 physics.inspect / validate）

配置 inspect 以 ECS authored 数据为源；运行 inspect 使用 `ReadBodyDescription`/HasBody/GetDiagnostic 等真实 applied 数据（M2 扩展）。分开 `configured`, `body_created`, `availability`, `authored`, `applied`, `diagnostics`；未同步时 body_created 不得被误报为创建失败。诊断 code 稳定、包含 entity GUID 和 property_path；复用原生判断，不能复制一套与 solver 不同的限制表。

覆盖：缺 Transform/Collider、非法尺寸/质量/scale/rotation、父变换限制、2D/3D 冲突、disabled、trigger/shape/motion unsupported、容量或创建失败、可疑 bounds 不匹配。初始穿插若有合法世界查询，在同步后的只读诊断中检查并作为警告（允许有意相交）；Layer/Mask 真实过滤诊断在 M2/M3 完成。诊断明确 suggested fix，不自动修改用户场景。

### 示例（S0 确认真实字段/方法）

```json
{
  "entities": ["<entity-guid>"], "shape": "box", "motion": "static",
  "padding": 0.02, "overwrite": false, "mode": "preview"
}
```

输出拟合候选和必要字段，随后通过 approved transaction 应用。不要新做第二套场景序列化。

## Validation / Acceptance Criteria

- [ ] 从空 scene 用公开 Automation 创建 static floor、dynamic box、kinematic platform、trigger；检查现有 Inspector/组件与保存后 reload 数据；2D 已有 descriptor 回归通过。
- [ ] 非均匀缩放的 box / sphere / capsule、偏心 bounds、无 mesh、父变换不支持、已有 Collider、非法数值各有 CPU 测试；正向 case 与实际 applied 尺寸吻合，未重复乘 scale。
- [ ] 批量 preview 不写任何资产/场景；apply 可 Undo 或明确使用既有不可 Undo 受控写入语义（场景操作必须 Undo）；重复应用幂等；无效项目不留下部分变更。
- [ ] 对禁用组件、invalid scale、非法父变换、2D/3D 冲突能给出结构化诊断；信息区分未同步与创建失败，不能仅靠日志字符串推断。
- [ ] 运行实际 `Physics3DWorldSmoke`、与 component/serialization 相关目标（从 CMake 核实名称）、现有 Automation smoke；build-debug PASS。共享 glue 验证按协议记录。

## Outcomes / Resume Protocol

交付组件描述符/拟合算法/诊断接口、事务/序列化证据及 integration requests。更新 S1 progress，检查 diff、独立 commit。M1 PASS 后才能 M2。
