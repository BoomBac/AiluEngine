# M4 — Residency, AssetRef & Safe Eviction

> 前置：M3 PASS。先证明资源真正可驱逐，再允许 Scene Streaming 接入。此阶段不增加场景策略。

## Purpose / Scope / Non-goals

显式管理驻留需求，区分资产身份、当前版本、具体对象生命期与 GPU native retirement；让共享资产在最后一个真实需求解除后可安全释放。无 GPU residency API、新内存分配器或自动复杂预算优化。

## Baseline / Relevant Files

AssetRef.h/.cpp、AssetRegistry、M3 AssetLoader、SmartPtr/Object、Mesh/Material/Texture/Shader、ECS Component、Animation/UI/Audio/Script、Editor preview/edit session、GraphicsContext、FrameSlot、RHI resource retirement、现有 memory tracking。读 M0 consumer 清单。

## Architecture Constraints / Target Outcome / Milestones

Catalog 保持 owner-only metadata 权威，Registry current 保持唯一系统级 current 强缓存。沿用 M3 loader/commit 和 RHI fence retirement；禁止 use_count 推断需求、worker 新建 pin 或关闭正常并发。
唯一当前 milestone 为 M4；目标是下方六项独立 AC 全部通过。实现顺序与已完成结果见本文件及 m4-validation.md；不进入后续阶段。

## Design / Implementation

### 1. 四种引用（硬契约）

| 类型 | Identity | 业务驻留 pin | 具体版本所有权 | 主要使用处 |
|---|---|---|---|---|
| `SoftAssetRef<T>` | GUID | 无 | 无 | 持久文档/按需字段 |
| `AssetHandle<T>` | slot + generation | 无 | Resolve 时获得 snapshot | 状态查询/Debug/监听 |
| `AssetRef<T>` | Handle | 有，RAII | Resolve 得到当前版本 | ECS/Material/动画/UI、加载准备、编辑会话 |
| `Ref<T>` | 对象 | 无隐式 asset pin | 强引用当前具体版本 | 创建者拥有的非资产、候选、帧快照 |

`AssetRef` 只接受已注册有效 canonical identity，不再把未注册对象降级成 weak fallback；非资产 runtime object 使用 `Ref<T>` 由真实 owner 持有。确实需要两种数据来源的组件，沿用其已有显式字段/互斥分支：注册资产使用 AssetRef，程序化对象使用 Ref，任何时刻仅一种来源；不要新造通用 variant resource handle。不得在 registered asset 组件长期同时存两份强当前版本缓存。对于现有需要固定某一版本的业务，保留 exact Ref 并明确不是自动跟随资产；登记原因。

```cpp
template<typename T>
class AssetRef final
{
public:
    AssetRef() = default;
    AssetRef(const AssetRef &other);
    AssetRef(AssetRef &&other) noexcept;
    AssetRef &operator=(const AssetRef &other);
    AssetRef &operator=(AssetRef &&other) noexcept;
    ~AssetRef();
    void Reset();
    AssetHandle<T> Handle() const;
    Ref<const T> Resolve() const;
    bool IsAssigned() const;
};
```

`Acquire<T>(guid, options)` 仅 owner 创建 pin 并发起/合并非阻塞加载；`Load<T>(guid)` 仅 owner 安全阻塞点走相同请求，成功返回有效 pin+可 resolve snapshot，失败返回明确状态；复制已存在 AssetRef 不发 IO、不创建任务；`Resolve()` 不发 IO、不阻塞等待加载。若现有业务需可变类型，可使用审计过的 mutable edit/owner API，不为简化大范围 const_cast。移除 `get()/operator->` 等从临时 Ref 返回裸指针的接口；使用局部 `auto snapshot = ref.Resolve();` 确保整个使用区间有效。`SoftAssetRef` serialization 仍写 GUID，反序列化不隐式加载；由实际 runtime instance 取得 pin。

### 2. Pin 数据与跨生命周期安全

每个 canonical **owner group** 一个共享 residency control record，按 slot generation/mount lifetime 建立（不是每个 AssetRef 新分配）。包含原子 pin count、active 标记；AssetRef 持有该 control record，Handle 带已有 registry lifetime guard。初次 Acquire 必须由 owner 在有效 group 下建立，禁止从裸 handle 隐式产生 pin；复制增加 1，移动转移，Reset/析构减 1，copy assignment 先保新 pin 再释放旧 pin，自赋值无净变化。任何 late destructor 只操作仍存活的 control record，不访问已销毁 Registry、slot、AssetSystem 或 scene；shutdown 标 inactive，旧 control 不影响复用 slot 的新 generation。记录下溢/溢出断言；不依赖 shared_ptr use_count 推断业务 pin。Worker 可复制/销毁已取得的 pin，但不得请求加载或改变 catalog；owner 是唯一新 pin/eviction 决策方。Handle Resolve 与 owner destruction 仍遵守 drain 契约（不允许并发 shutdown）。

驻留原因至少分类为 Consumer、Dependency、InFlight、EditorDirty/EditSession、Builtin/ExplicitKeep；仅在取得/释放处统计（无每帧 draw 原子更新）。可以共用 pin control 的简单计数数组；无逐对象复杂 owner graph。dirty asset 在成功保存或显式 discard 前持有 pin，不能因为 Inspector 关闭而丢数据；编辑中的 reload 要么拒绝并提示冲突，要么按既有显式操作处理，不覆盖 unsaved edits。

### 3. Required 依赖的驻留

M3 Required graph 是 canonical owner-group DAG。每个准备/候选对象在完成前保有 Required dependency pins 及 exact snapshots；成功 commit 将这些依赖 pin 和必要的 exact snapshot 移交给具体版本的真实消费者。首选 Runtime Object 内已有依赖引用字段持有 AssetRef（需要固定旧版本的 Material/Shader 等同时拥有实际绑定的 exact snapshot）；不要将这些 pin 单独附在“当前 slot”而让 retired V1 的依赖在发布 V2 时过早释放。若某 handler 的实际对象不能保存依赖，使用与该具体版本同寿命的共享 owner（必须验证所有 snapshot 共享其所有权，不能只是 slot sidecar）。候选失败、取消、旧版本最后释放时依赖 pin 一并释放。

OnDemand 依赖仅在使用时 Acquire 并保持到使用结束，不把整个 Build closure 预加载。禁止 Required 跨组环和同组 self-pin（owner payload 持有自身子资产不应对组 pin+1）；循环检测在 M3，新增动态 Required 边仍校验。由旧版本导致延迟依赖驱逐属于真实需求，不强制打断。Trim 可在下一 tick 回收级联解除 pin 的依赖；不递归无界清空。

### 4. 驱逐策略和状态机

- `_pin_count > 0`：不可驱逐；`Ready && count == 0 && !in_flight && !dirty`：可回收候选。owner tick 观测从 >0 到 0 的时间，保守地以观测时刻开始 grace；默认 10 s，可配置。重新 Acquire 取消回收计时。
- `Trim` 支持明确的 `EvictUnused()` 测试/手动请求（跳过 grace，但不跳过安全检查）及 CPU/GPU payload 预算压力下的优先回收；候选按 last-unused time、GUID 稳定排序。预算不是硬实时保证；仍被 pin 或 fence 持有的 bytes 记 blocked/retired，不能通过错误释放达标。
- 同 owner 的 child pin 累加为 group pin；group Evict 原子清除所有 `_current`、resident/object index，保留 metadata/alias/deps/slot generation/artifact locator；推进 revision，状态 Unloaded，发送 owner 线程 eviction event。未发布 candidate 要先 cancel/失效，不能迟到 publish。不要用 Unregister 实现 Evict。
- 释放 Registry 强引用后，旧 Ref 仍然安全可用；CPU 对象只在实际最后一个 Ref 退出时析构。GPU native allocation 按既有 RHI fence retire；退役统计和当前缓存分开。不得用 Evict 事件当作 GPU memory 已归还。
- `Unregister` 是明确 authoring/unmount 注销身份，禁止把被正常业务 pin 的资产静默移除；在项目关闭/删除确认时先清消费者或显式失效，旧 snapshot 可以安全退休。Delete 仍是磁盘 authoring 操作。保留 metadata-only 未加载状态，重新 Acquire 通过同一 M3 pipeline 再加载。

### 5. 渲染/组件迁移

按 M0 consumer 矩阵，所有需要长期引用持久资产的 runtime consumer 改为 AssetRef 或明确业务固定版本。读取当前版本在 Scene extraction/Material revision change/准备阶段取得 snapshot；旧 render command 持有 Ref 或由既有 FrameSlot retain。禁止每 draw Acquire/Release，禁止每个 draw 额外全局锁。对于大量重复 Mesh/Material 在渲染热路径，利用现有 frame/primitive/material 缓存按 unique asset/revision 解析，不另造 Persistent GPU Scene。Renderer 不理解 streaming state，资源未 ready 由实例化门槛或既有默认表现处理。

`BeginShutdown` 之后不接受新 pin，drain tasks 和 callbacks、停止 Scene/Editor consumer、释放 candidate/current，遵循 render join/GPU fence，最后销毁 registry/storage；晚析构只访问独立 control。项目卸载后旧 project pin/handle 不误操作重新挂载的新 slot。

## Validation / Acceptance Criteria

- [x] copy/move/reset/self-assignment/容器迁移/late destruction 单元测试：pin 精确，无下溢，旧 generation 不影响新 slot；Handle 不持 pin，Resolve 不隐式 IO；非资产直接 Ref 生命周期正确。
- [x] A/B 共享 Mesh/Material/Texture：释放 A 后 B 可正常渲染；释放最后一个 pin，grace 到期/强制 trim 后 cache Unloaded、GUID/Handle/child locator 仍有效；再次加载正常且 revision 单调。
- [x] Material V1 snapshot 跨 reload V2 与 Evict：V1 绑定 Shader/Texture 仍合法，旧依赖 pin/Ref 直到 V1 使用结束；Required DAG 可级联回收；OnDemand 不误 pin；alias/child 单独 pin 保持 owner group。
- [x] Dirty/edit/explicit keep、in-flight/reload/cancel 与 trim 竞态：均不会错误驱逐；budget 不可达时统计 blocked 而非伪成功。
- [x] 实际 GPU fixture 执行加载→提交帧→Evict→下一帧→fence 完成：无 UAF/debug-layer 错误，逻辑 resident count 下降、Ref 释放后 CPU live payload 下降、GPU pending retire drain 后 live allocation 回落；allocator reserved page 可保留，不能把 reserved 不降误判为 leak。
- [x] 20 次反复加载/驱逐，等待稳定/retirement drain 后无单调增长 live object/payload；测试 dirty save、project remount、shutdown；build-debug PASS。

## Outcomes / Next

M4 六项独立验收通过。资产驻留与具体版本生命期分离；本次交付停在 M4，不读取或进入 M5，不推送。详细证据、失败历史和限制见 m4-validation.md。

## Current Milestone / Progress — 2026-12-05

M4 only is authorized. M3 code31b5ffaa / identity e67b4185 are ancestors of resumed HEAD424471d0; no subsequent committed source drift.
Only local isolation presets were dirty. No M5+ content was read. M4 acceptance is PASS; local checkpoint identity is recorded in progress.md / m4-validation.md after saving.

Implementation order (all belong to this independently accepted milestone):
1. Standard-allocated owner-group control + RAII pin/AssetRef, identity-preserving atomic group eviction.
2. Facade canonical Acquire, in-flight demand and concrete-version Required dependency pins; dirty/edit/keep protection.
3. M0 consumer migration: registered residency versus explicitly owned procedural/exact versions; no temporary raw AssetRef helpers.
4. Owner stable-point grace/ordered payload-budget trim and truthful blocked/retired diagnostics, existing CPU join and RHI fence retirement.
5. Focused CPU/regression checks, full build-debug, real GPU frame/retirement and20-cycle checks plus necessary native business regression.
6. Review diff/architecture, record new source/binary/evidence identities, local checkpoint; STOP AFTER M4, no push.

Parallel file ownership: core agent owns AssetResidency/AssetRef/AssetRegistry; consumer agent owns runtime/Editor consumers;
validation agent owns Test/CMake and new F-root runner/baseline artifacts; root owns ResourceMgr/AssetLoader/AssetEditor/Object and documents.
Public pin/Acquire/eviction interfaces are agreed before dependent edits. One build/deploy owner; no native process holding task DLL during build.

## Decision Log

- Registry owns the sole registered-current cache. Facade resolves child/alias to Catalog canonical owner before obtaining its group pin.
- New pin control is standard heap storage independent of engine allocator/Registry lifetime; late copies/destructors never call the system.
- Required pins travel with the concrete Object version (including retired snapshots), never a slot-only sidecar; no self-group pin.
- Load returns AssetRef; explicit LoadSnapshot exact-Ref calls use the same M3 loading path. Persistent consumers acquire residency or document fixed-version ownership.
- Grace begins at owner observation of zero demand; manual trim skips grace only, never demand/loading/dirty safety.

## Surprises & Discoveries

- Ordinary sandbox git status/diff reports 'must be run in a work tree'; expanded-permission checks are valid and showed only local presets.
- At resume M3 AssetRef had weak unregistered fallback and temporary raw helpers; replacing both required consumer migration, not only a counter.

## Validation

PASS all six original criteria above; per-criterion evidence is in m4-validation.md. Debug06 + sealed25/25, actual GPU20cycles/110frames, current Editor cold/hot and strict package/actual Player pass. Source/binary identities and failed/superseded attempts are preserved.
M3 baseline538 files were frozen before working-output replacement; M3 PASS is never substituted for new M4 evidence. Final aggregation/checkpoint: new F-root final-native-acceptance.json.

## Known Follow-ups / Resume Protocol

Read README/progress/current M4 plus current source/diff. Preserve every failed attempt and M3 limitations. Do not read or implement M5+.
No performance/process-memory/physical-residency/global leak-free inference. Stop after M4 acceptance/checkpoint, without push.
