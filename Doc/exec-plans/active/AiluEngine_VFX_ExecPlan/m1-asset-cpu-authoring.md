# M1 — Asset / CPU Simulation / Agent Authoring

## Purpose / Scope

建立不依赖相机、渲染设备、GUI 的特效资产和确定性 CPU 模拟核心；从第一天开始让 Agent 能完整发现、创建、读取、编辑、校验、撤销和保存资产。此阶段不要求绘制；通过独立模拟与实际 Automation 入口验收。

## Baseline / Relevant Files

见 README。重点核对 `Asset.h`、`AssetRef.h`、`AssetDocument.h`、`AssetHandlers.cpp`、`WidgetAsset.h`、`ResourceMgr.*`、`Curve.hpp`、`WidgetAuthoring.cpp`、`AutomationContentService.cpp`、`AutomationAssetService.cpp`、`AutomationWriteService.cpp`、`AutomationCommand.*`、`AutomationRegistry.*`。源码已有 asset revision 及 snapshot 发布机制；不要另造版本管理。

## 1. 资产与属性模型

建议 `VfxAsset` 沿用 WidgetAsset 的 Object + AssetDocument + IAssetHandler 路径；持久化文档沿用 `.alasset`、统一 AssetDocumentHeader。注册类型、handler、创建/保存入口、依赖记录、资源浏览显示及构建/打包所需的现有路径。GUID、路径和资源注册由 ResourceMgr 负责，不允许 Agent 自行填写或覆盖资产 Header。建议字段（实际类型与反射能力匹配即可）：

```cpp
enum class EVfxSimulationSpace : u8 { kLocal, kWorld };
enum class EVfxPlaybackState : u8 { kStopped, kPlaying, kPaused, kDraining, kFinished };

struct VfxEmitterDesc
{
    Guid _id;
    String _name;
    bool _enabled = true;
    u32 _capacity = 1024;
    EVfxSimulationSpace _space = EVfxSimulationSpace::kLocal;
    f32 _start_delay = 0.0f;
    f32 _duration = 1.0f;
    bool _loop = false;
    VfxEmissionDesc _emission;
    VfxInitializeDesc _initialize;
    VfxUpdateDesc _update;
    Vector<VfxRendererDesc> _renderers;
};

// 具体 ACLASS / APROPERTY / GENERATED_BODY 按实际工程要求补齐。
class VfxAsset : public Object
{
    // effect-level default seed / playback defaults / emitters;
    // 不保存运行时状态、资源指针、存活计数。
};
```

- `_id` 由引擎创建且持久化，复制 Emitter 必须生成新 ID。名称可重命名；同名允许时所有按名称查找必须明确 ambiguous。Renderer/事件具有独立编辑需要时也用稳定 ID；不为每个普通字段建 ID。
- Effect 由多个独立时长、延迟、循环配置的 Emitter 组成。Effect 结束：所有 enabled Emitter 停止发射且存活数为零，循环 Emitter 令 Effect 保持运行直到 StopEmitting。初期不做全局与 Emitter 双重循环；若需要 effect duration，只作为显式统一播放限制并定义边界，不重复隐式重启。
- 默认 backend=cpu。Agent schema 可描述 future backend 枚举但 supported_backends 仅含 cpu；资产读取到 gpu 返回 unsupported_backend，不能运行无效资产。无需空 GPU 实现。
- 参数可用明确标量/向量/颜色/enum/资源 GUID 和数值分布。VfxScalar 支持 constant、uniform_range；按用途增加 curve、between_curves。随机选择在出生时采样一次并缓存所需 base 值/固定随机系数，不能每帧重新抽样。颜色为 linear RGBA，RGB 允许 HDR 正值，alpha 0..1；文档明确单位：秒、引擎世界单位、角度（Agent degree，运行时 radians）、每秒发射数、归一化年龄。
- curve keys 时间 [0,1]，有序、有限，重复 t 拒绝；至少 1 个 key，端点外 clamp。初期线性插值；按 `Curve.hpp` 复用 Hermite 时明确 tangent 语义、插值枚举和过冲策略。Gradient RGBA 线性插值，HDR 不 clamp 到 1；alpha clamp。随机曲线需固定混合权重，不重新采样。
- 初期模块集合：Spawn rate/burst/start delay/duration/loop；Initialize lifetime/size2D/rotation/color/speed/direction、point/sphere/box/cone/circle（定义如下）；Update gravity/acceleration/drag/angular velocity、size/color/speed over lifetime、简单可配置风/噪声（可在 M5 扩展）。输出描述先支持 billboard/stretched_billboard/flipbook/material/texture/sort/blend，M2 实际绘制。未实现 renderer/type 不标为 supported，预留并不等于承诺可用。
- 参数、类型和 schema 尽量从同一 C++ 描述/元数据构造。固定模块可以集中于少量文件，不为每个模块创建一个 class 或 reflection registry；Agent schema 的友好键映射到同一份 typed data，不是第二份资产模型。

## 2. CPU 模拟（独立于 ECS 与 Render）

### 2.1 存储、调度接口与 GPU 边界

```cpp
struct VfxStepInput
{
    f32 _delta_time;
    u64 _tick;
    Matrix4x4f _emitter_to_world;
    // 只读描述/参数快照、确定性 seed、明确的 spawn request。
};

struct VfxParticle
{
    Vector3f _position;
    f32 _age;
    Vector3f _velocity;
    f32 _lifetime;
    Vector4f _base_color;
    Vector2f _base_size;
    f32 _rotation;
    u32 _seed;
    // 如需要当前 size/color、稳定 id、随机权重等，按实际需求增加；不追求固定 64 B。
};

// 示意：签名按项目现有容器/类型调整。
void StepCpuEmitter(VfxEmitterInstance &instance, const VfxEmitterDesc &desc, const VfxStepInput &input);
```

`VfxInstance` 拥有共享资产快照、状态、固定步 accumulator/tick、每 Emitter 状态；`VfxEmitterInstance` 只在模拟核心内部访问 dense particle array。按容量 reserve、append、SwapRemove；确保移入索引重新检查，不漏更新。粒子分配和死亡顺序不得影响其他 Emitter 的随机序列；随机流采用 effect seed + emitter GUID 的稳定 hash + spawn serial，固定算法，不依赖 std::hash 实现或实体内存地址。不要把 renderer/Authoring 绑定到内部粒子容器或暴露裸指针。记录 position/velocity 等输出语义，未来 GPU 独立存储。

### 2.2 时间、发射和死亡

- 默认 fixed_step = 1/60s（可配置、有限范围）；step accumulator 保留余数，frame dt 合理 clamp 且限制单次步数（默认 8，可配置）；明确记录丢失/积压时间及 step_count，不允许无上限追帧。preview offline seek 使用相同步长，在跨帧预算内逐步执行，不跳过时间。time=0 特别定义：零时刻 Burst 只触发一次，不能因重复 Render/Pause 反复触发。
- 用 double/整数 tick 或稳定时间基处理 Burst 边界。对 emission window 取步内相交区间，rate accumulator += rate * active_dt，spawn_count=floor(accumulator)；保留 fractional remainder，不累积被容量拒绝的整数请求。Burst 按时间穿越触发，不以 float 相等判断。区间采用明确的半开语义；零时刻和循环边界单独测试。跨多个 cycle 不丢/重复 Burst；步内过多循环受到预算限制且明确诊断。
- 容量不足：丢弃新请求，保留存活粒子并递增 dropped_spawn。每步顺序建议：更新/移除已有粒子 → 生成本步请求 → 初始化并按出生时刻推进剩余子步（同一步不重复推进）。Rate births 在有效区间均匀分布，Burst 使用确切触发时间。若采用简化步末出生，需要写明时间误差≤fixed_step，仍保证可复现且所有测试按该约定；不要混用两种规则。
- age/lifetime 分离；寿命大于 0，达到边界死亡。Loop 只重启发射时钟，不清空仍存活粒子；StopEmitting 不再产生任何新粒子（含未触发 Burst），现有粒子继续更新；StopAndClear 立即清空、重置时钟；Pause 保存此前状态且不累积 dt；Resume 恢复此前 Playing/Draining；Restart 重置 seed/time/arrays。
- 限制预热步数、粒子容量、Emitter 数、每步请求、输入 dt，拒绝非有限值；给出结构化错误，不能用 silent fallback。建议初始 cap：256 Emitter/asset、65536 粒子/emitter、256k 粒子/effect（依据真实 Profile 可调整并通过 schema 暴露）。全场景预算另在 M2/M5 管理；数值是设计默认值不是实测性能保证。

### 2.3 数学和坐标

- Point：固定局部原点；Box：三轴独立 uniform；Sphere volume：方向均匀采样，r=R*cbrt(u)；surface：r=R。Circle disk：r=R*sqrt(u)，角度均匀，约定法向。Cone：初期以局部 +Y 为轴（或仓库统一上方向），定义形状为底部圆盘位置 + cone solid-angle 发射方向，cos(theta) 均匀分布于 [cos(half_angle),1]；不得声称实现完整 cone volume 却采样错误。对 local/world 方向约定写进 schema。
- 半隐式 Euler：`velocity += acceleration * dt; velocity *= exp(-drag * dt); position += velocity * dt; rotation += angular_velocity * dt; age += dt;`，drag>=0。对 gravity 测试用同一离散公式，不用连续轨迹的严格相等。speed-over-life 定义为运动控制系数或输出速度之一；建议不反复乘当前 velocity 造成累乘衰减：用明确的 base/reference speed 或速度增量。M1 不加入含糊的 speed 曲线则 schema 标 unsupported，到后续补齐。
- size/color over lifetime = birth base × curve/gradient（gradient alpha 独立），不累乘前一帧的值。normalized age = clamp(age/lifetime,0,1)。随机 between-curves 用出生时固定权重。
- Local: 粒子状态局部存储，渲染使用当前 emitter-to-world；世界 gravity 等参数若声明 world space 必须逆变换至局部（初期可明确全部 force 为 simulation space）。World: 生成时转换 position/velocity，之后不跟随 emitter 移动。明确非均匀缩放对 velocity/size 的策略（建议旋转影响方向、scale 影响出生形状，size 在 local 渲染随 scale，world 出生后 size 固定）；测试一致性，禁止重复应用变换。
- CPU runtime diagnostics 至少有 alive/spawned/died/dropped/peak/allocated_bytes/elapsed/tick 及非法数据计数。完整扫描统计或 sample 仅按需，常规热路径只维护必要计数。bounds 由当前粒子位置+尺寸保守估计或输出阶段计算（M2）；无粒子明确 empty。

## 3. Agent 创作 API（M1 即接入真实 Registry）

### 3.1 Schema 与命令

| method | 语义 | 权限 |
|---|---|---|
| `vfx.describe` | 支持能力、模块、字段、默认/范围/单位/示例、阶段、资源类型、预算、schema_version | ReadOnly |
| `vfx.validate` | 验证 draft 文档或基于 revision 的 patch，不修改状态 | ReadOnly |
| `asset.create` kind=vfx | 扩展现有 kind；提交 vfx body 并创建 project://*.alasset；不覆盖现有文件 | SafeWrite |
| `asset.inspect` | VFX 返回完整规范化描述、GUID、revision、可编辑字段与诊断 | ReadOnly |
| `asset.query` | 搜索 VFX/材质/纹理等；沿用现有方法 | ReadOnly |
| `vfx.patch` | 原子编辑 asset，支持 add/remove/duplicate/reorder emitter、renderer 和 set/replace curve/gradient/burst 列表等 | SafeWrite |

保存采用现有合法保存入口（核对其权限；若为 DestructiveWrite 不降低权限），`editor.apply_transaction` 注册 vfx.patch command builder（若实际 builder 限制不允许资产事务，先复用同一 IEditorCommand，明确报告跨域未支持；M4 前补齐或记录经过批准的限制）。所有结构化方法通过 EditorAutomationRegistry.Register/Invoke，不能在旁路 RPC 或脚本直接改对象。工具返回可机器理解的 error_code/path/message/expected/actual。

`vfx.describe` 支持可选 filter（stage/module/type），列出 supported backend/output/parameter modes，以及当前是否真正实现。示例：`initialize.shape.cone.angle` 的定义为半角 degree，范围 [0,90] 或实际定义值；`emission.rate` 粒子/秒；`update.gravity` simulation-space acceleration；模块描述包含应用顺序、范围、默认、单位、依赖、示例和性能说明。不要维护一份独立手写 Markdown 作为 schema 权威。

Agent 创建 body 示例（省略项由明确 schema 默认补齐）：

```json
{
  "kind": "vfx",
  "asset_path": "project://VFX/Sparks.alasset",
  "vfx": {
    "seed": 42,
    "emitters": [{
      "name": "Sparks", "backend": "cpu", "space": "world", "capacity": 256,
      "duration": 0.5, "loop": false,
      "emission": {"rate": 0, "bursts": [{"time": 0.0, "count": 64}]},
      "initialize": {"shape": {"type": "sphere", "radius": 0.1, "distribution": "volume"},
        "lifetime": {"range": [0.5, 1.0]}, "speed": {"range": [2, 5]}, "size": [0.04, 0.04]},
      "update": {"gravity": [0, -9.81, 0], "drag": 0.5},
      "renderers": [{"type": "billboard", "blend": "additive"}]
    }]
  }
}
```

这是拟议协议（非仓库已有接口）；实现 Agent 应按 README 约定收敛键名、输出版本、真实的类型 schema，不能仅为该样例硬编码。通过 validate 返回规范化 body，create/inspect/patch 往返必须稳定。M1 可持久化 M2 的输出描述，但必须在 capability 中区分 authorable 和 executable，不声称已有绘制能力。

Patch 示例：

```json
{
  "asset_guid": "<asset-guid>", "expected_revision": 12,
  "operations": [
    {"op": "set", "emitter_id": "<emitter-guid>", "path": "emission.rate", "value": 80},
    {"op": "set", "emitter_id": "<emitter-guid>", "path": "update.color_over_lifetime", "value": [
      {"t": 0.0, "color": [4, 1, 0.2, 1]}, {"t": 1.0, "color": [1, 0, 0, 0]}]}
  ]
}
```

支持一次提交多操作（例如 add emitter + set fields；新对象可使用 transaction 临时 ID 或同批 add 描述，二选一保持简单）。稳定 ID 定位 emitter、renderer；曲线/burst 列表先采用整体替换，避免 index 路径与 ID 机制膨胀。数组编辑后校验整体；禁止任意反射字段路径，特别是 Header、runtime state、资源指针。`expected_revision` 使用 Asset::GetRevision，避免并发覆盖；外部 reload 可能影响 snapshot generation，核对现有 revision 推进，必要时同时校验 generation，不创造第三套计数器。

### 3.2 Authoring & Undo 实现顺序

1. `VfxAuthoring` 为 Editor 内共享的普通函数/轻量模块：Decode/Encode/Describe/Validate/Create/ApplyPatch。底层类型/数学约束校验放 Engine 以支持 handler load（不依赖 Editor）；Editor 负责文件路径、权限调用、undo/redo。避免重复 validator。
2. ApplyPatch 先在工作副本应用完整 operations，解析资源类型、检查 ID、范围、容量、非有限数、曲线边界、未知字段与循环事件。失败不改变资产、revision、dirty、undo stack 或 runtime；不存在“前半成功”。
3. 成功由一个 `IEditorCommand` 提交 before/after typed snapshot（资产描述很小，先不做 delta compression）；使用现有 Asset/ResourceMgr dirty/publish 路径，单次逻辑 revision 变更、一次资产变更通知/预览 invalidation、一个 Undo。核对 ResourceMgr 的编辑对象 vs AssetRegistry 不可变快照；严禁直接修改已被其他线程借用的发布对象。需要时实现小范围的 typed copy+publish 接入，而非另建 VFX asset registry。undo/redo 恢复内容并产生新的编辑 revision，避免 ABA；不得覆盖其他命令已改变的数据。发布失败必须回滚或不提交，测试。
4. 创建路径复用 `ResolveWritableAssetPath` / `CreateAndSaveAsset` / 合法 document 注册；现有 create 不可覆盖。若保存失败、引用缺失，返回明确状态，不能声称资产已持久化。
5. Agent/人类编辑未来调用同一命令。`vfx.patch` 返回 changed paths/new revision/normalized values/diagnostics；validate 返回可读且机器可处理的 diagnostics（warning 与 error 分离）。

## Validation / Acceptance Criteria

在真实 checkout 用现有测试框架或小型独立 CPU 测试入口（避免引入新框架）验收：

- [x] 保存、重新加载、相同 GUID/Emitter ID/曲线/资源引用，inspect round-trip 等价；两个运行时实例共享资产但状态互不影响；asset 不包含运行时字段。
- [x] 通过真实 automation.list_methods 发现方法，经 Registry 调用 create/inspect/describe/validate/patch；至少一份多 Emitter JSON 无需 GUI 或手写资产；错误路径、非法值、未知字段、只读权限、revision conflict、错误类型资源、非法 backend=gpu 全部拒绝。
- [x] 两操作 patch 第二项非法时第一项不生效；成功 patch 只产生一次 Undo，undo/redo 内容一致且 revision 不回退成旧可写 token；保存/重载后修改仍存在；跨资产/场景事务如实现需失败回滚测试。
- [x] 固定 seed/step/同一输入重复运行结果一致（同 build/平台数值容差）；不同实例、不同 emitter 互不干扰。Rate=60/s、120 steps、lifetime 足够长，累计发射 120（明确边界）；零时刻 Burst、跨边界 Burst、循环 Burst、容量满、死亡 SwapRemove、Pause/Resume/Stop/Restart、预热上限全覆盖。
- [x] gravity-only 离散公式、drag 衰减、age 曲线非累乘、shape range/distribution（固定 seed 多样本均值/范围）、local/world 变换测试；无 NaN/Inf、寿命/容量越界。
- [x] CPU 模拟热路径无逐粒子分配或虚函数；预分配容量稳定；记录粒子 sizeof、capacity memory 和一次简单压力测试。无需达到任意 FPS 指标。
- [x] 新增文件和依赖满足 README，未创建 GPU 模拟代码、空类或 runtime Editor 依赖。

## Outcomes / Next Step / Resume

交付 canonical schema 和真实 tool 示例、模拟测试日志、保存的测试资产、失败验证样例，写入 progress.md。确认 M1 完成后再进入 M2；此阶段不以截图作为通过条件。


2026-12-03 M1 automated acceptance: PASS. Grouped Debug build-04 and Authoring-only build-05 passed; all three executables passed in run-05. Exact evidence, retained failures and deliberate limits: [m1-validation-report.md](m1-validation-report.md). M2 NOT STARTED. Cross Scene/asset transactions remain explicitly unsupported as allowed above; no rendering/visual/FPS acceptance is claimed.
