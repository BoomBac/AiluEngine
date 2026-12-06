# M3 — Terrain Authoring & Editor

> 2026-12-06：PASS / STOP。逐项证据见 [m3-validation.md](m3-validation.md)，本地检查点见 HANDOFF 与 F 根 m3-final-acceptance.json。

## Purpose / Scope

在人和 Agent 共用的纯算法层实现区域操作、材质权重、可重放操作记录和版本提交。首先实现 API/数值测试，再接入现有 Editor Undo 与原生 Terrain 工具。此阶段无需 MCP、Scatter、Spline 或 GPU erosion；M4 直接复用本阶段的 command/preview 核心，不复制算法。地形编辑仅 edit mode；Play mode 使用已发布 baked data。

## Relevant Files

阅读 `AGENTS.md`、`Doc/architecture/{terrain,asset-system,scene-ecs,threading,ui-design-system,ui-layout,transform-gizmo}.md` 及 `Doc/editor-theme-visual-validation.md`。检查现有 `EditorCommandManager` 的真实 API、`IEditorCommand` / `AutomationCommand.h`、asset reload/save、Scene selection / picking / gizmo、Inspector/Widgets、terrain M1/M2 新文件；使用现有 Editor UI/control/style、asset picker 与 render overlay。新增 TerrainAuthoring、Editor command/session 和小面板即可，不要复制 Editor 整体架构。

## Implementation

### 1. Operation data model

用少量 enum/variant/普通结构，明确参数、默认值、边界、版本。纯 CPU 函数接收 immutable source、candidate 和 operation；不执行 Scene mutation/IO，输出 dirty rect、modified count、diagnostics。所有浮点输入 finite，负半径/重复 GUID/无效参数 fail；禁止从未初始化内存读取或无界循环。首版 Region：all、axis-aligned/rotated rectangle、circle、simple polygon（有限顶点、拒绝自交），falloff 为外侧米数；Spline 留 M5。区域共享 `Coverage(position)`，内部 1，外部 `1-smoothstep(0,falloff,distance_to_boundary)`（falloff=0 硬边）；边界采样、polygon winding、轴向方向固定。仅迭代区域 AABB 对应 grid，clamp 到地形，不把完全越界误判为成功修改；空区域返回 no_change。限制单次 batch 操作数及 footprint，先检查预算。

```cpp
struct TerrainEditResult
{
    RectI _dirty_height_samples; // convention explicitly defined, e.g. half-open
    RectI _dirty_weight_texels;
    u64 _changed_samples = 0;
    u64 _changed_weight_texels = 0;
    // Affected tiles, warnings/errors; use existing result/error facilities.
};
```

不同 operation 共享 region/dirty handling；不为 Brush 和 Agent 分别写一套代码。按 height→weight 采样约定使用世界米制。统一 `strength ∈ [0,1]`（AddHeight 的 delta 是有符号米，其他操作自有单位）；effective w = coverage*strength。每个操作读上一操作的完整结果，顺序有语义，不任意重排；对同一 operation 的邻域读 snapshot，不用正在写的 scanline 造成方向性依赖。

### 2. P0 操作算法及精度

| Operation | 合同 |
|---|---|
| SetHeight | `h'=lerp(h,target,w)`，绝对米；允许负值 |
| AddHeight | `h'=h+delta*w`；重复执行不是幂等，M4 做 revision 守卫 |
| Flatten | 同 SetHeight 数学内核，语义为平整地基；可通过 region/falloff 调整边缘；无需重复算法 |
| Smooth | separable box/gaussian（首版任选一种，固定 kernel version）；`h'=lerp(h,filtered,w)`；输入 frozen，允许 region 外邻域参与过滤，写入限 region；使用 meter radius 换算轴向 sample radius，边界 clamp；限制 radius/iteration；常量输入不变 |
| Noise | deterministic 2D value/gradient fBm，现有 math noise 可复用；amplitude 米、wavelength 米、octaves 1–8、lacunarity/persistence 固定范围、offset 与 seed；明确 normalize by sum(amplitudes)，输出 signed [-1,1]，`h'=h+w*amplitude*noise`；固定整数哈希/seed，不用 global RNG 或时间 |
| Stamp | 导入资产/内存 height patch，指定局部中心、尺寸、旋转、height scale/offset 与 blend mode add/replace；按 stamp local UV 采样明确 filter/clamp，region 外不写；不读取任意 OS 路径 |
| PaintLayer | 目标 layer GUID，`w'=lerp(old_weights,one_hot,w)`；擦除可选择 base layer（明确语义，不产生 all-zero） |
| PaintByRule | 按高度/坡度（degree）及可选 region 计算规则 mask；区间两端 smoothstep feather，支持 priority 与明确覆盖关系；M5 增加语义 mask filter |

Noise 的 seed 与 algorithm version 写入操作，随机结果与线程调度无关；允许不同平台浮点误差但同构建同输入输出稳定。不要引入大型噪声/侵蚀第三方库。Stamp 导入使用 M1 资源路径与方向约定，使用 immutable source ref/content hash 记录可重放输入。任何生成结果非 finite 或超过数据合同范围，都拒绝整个 candidate。

PaintByRule 首版选一种简单策略并固定：规则按声明顺序处理，较晚规则优先覆盖，`weights=lerp(weights,onehot(rule.layer),rule_mask*strength)`；可提供明确的 reset_to_base 布尔量（默认 false），完整自动材质分布可先 reset 再 paint。重叠区有稳定结果，外部保持原材质。坡度/高度必须以 M1 surface query 定义（cell center），先生成地形再运行规则；不逐帧重算。最后每 texel float weights 转整数：floor(255*w_i/sum)，剩余按 fractional part descending、stable layer index tie-break 分配，保证 Σ=255；未用通道 0；全部零只作为输入错误或明确 fallback base。RGBA 输入由 M1 验证。

### 3. Candidate / transaction / Undo

- 人工笔刷按下时建立编辑会话，记 base asset GUID/revision/hash 与 scene/entity（若有）。拖动只修改 private working copy，可有临时 CPU/overlay preview，不每个 sample publish，不每个鼠标事件全量复制；mouse-up 以一个 command 产生一次提交。Esc/cancel 丢弃 preview；外部 revision 变化则冲突，不盲覆盖。
- 使用 `TerrainEditCommand`（按实际现有 command API）：Validate 检查权限由 caller、资产可写性、expected revision、数据/预算；Execute 原子地在 CPU 层发布一个 validated candidate，必要时记录 asset dirty；Undo/Redo 还原 before/after 的 region bytes + metadata / history changes 并发布新 revision。多操作批量只形成一个 Undo；no_change 不产生历史条目或 revision（明确记录）。多资产场景 transaction 若部分失败，走现有 rollback 并报告不能恢复的部分；不得宣称磁盘原子。
- Undo history 使用 before/after dirty patch（多个相邻 rect 可以合并；first-write wins 保存原始数据），初版亦可对全地形 recipe 使用 bounded 全量 snapshot。记录 CPU memory bytes、最大 history bytes/operation limit（建议 64 MiB terrain history per editor session，可配置）；超预算拒绝或明确请求用户确认丢弃旧记录，不能默默丢当前 Undo。重放/Undo 不通过反向 AddHeight 推算，防止量化误差。Undo 若 asset 已被外部修改，按现有冲突机制失败，不覆盖用户新版本。
- Render/physics 通过 M2 version invalidation 接收新 source；dirty rect/tile 仅用作优化提示，若消费者漏过版本/历史链不完整，就 full rebuild。不能跳过某 revision 的 dirty 范围仍报告 ready。M2 的全量 GPU 更新可先保留；碰撞仅重建涉及 Tile/共享边界，brush 预览不触发 Jolt rebuild。commit 结果包含 ready/pending/failed。
- Save 使用 M1 handler，执行/Undo 是内存事务，explicit save 才持久化；默认不要为每一 brush 自动保存。Save failure 保持 dirty/可重试。Asset 创建沿用现有非 Undo 机制；不能伪装 terrain 创建与 edit 都可 Undo。

### 4. 轻量非破坏性 Recipe / operation history

不要实现完整 layer graph。编辑器可保存可重放的 `TerrainRecipeDocument`（建议作为 terrain asset authoring metadata/sidecar；用既有 serialization），包括 `version, algorithm_version, base_source_ref/hash or immutable base data, stable operation_id, enabled, ordered operations, input dependencies, baked_content_hash`。Runtime 仅加载最后的 baked terrain；Recipe 不成为第二份 runtime 权威。

- 生成地形从 flat 或明确 import/base snapshot 开始；每次 rebuild 都从同一 base 执行有效操作，绝不在上次 baked 上重复叠加。修改 operation ID/参数、禁用/启用/重排则重放。Stamp 依赖变化或 base 丢失明确报错；不静默使用当前 baked data 当 base。
- 人工 brush 如要可重放，记录有界的 region/brush stroke samples 或保存明确的 manual patch operation。首版可采用 manual delta patch（before hash 与受影响 source 检查）；当早期操作改动造成 manual patch conflict，要求用户选择重建或 rebase，不能默默应用到不匹配地貌。简单方案：保存可重放的笔刷操作序列，限制每次 stroke sample 数；手动不可表达的外部导入则作为新 base 并经显式 reset history。
- 资产保存与 history metadata 同一 manifest commit 可重开；记录实际 baked hash，若外部编辑导致不匹配，显示 recipe stale，要求显式 rebase/reset。Undo/Redo 同时恢复对应 operation history 状态。历史面板不强制完整 layer UI；首版 list + select/replay/enable/disable 即可。

### 5. 最小原生 Editor 体验

遵循现有 B1 Light/Dark 两主题与 docking/Inspector。优先复用现有 viewport、raycast、asset picker、native UI widgets；不造新的独立 3D viewport 或操作录制器。

- 创建/导入 TerrainAsset、选中 TerrainComponent 后显示 asset、size/resolution（有数据时 readonly，resize 明确独立操作/本计划非目标）、revision、derived status、LOD debug、collision toggle；选择共享 asset 时显示影响实例数，并提供复用现有 duplicate asset 的 Make Unique 流程。
- Sculpt tools：Raise/Lower、Flatten、Smooth、Noise/Stamp（可通过参数面板执行），选项 brush radius 米、strength、falloff 米、target height；viewport cursor 用 TerrainQuery Raycast，遮挡/选择规则沿用 Editor，不穿过前景物体误编辑。输入按下/移动/抬起/取消，使用固定世界间距的 stroke sample 以减少帧率依赖；UI frame event 仅记录操作，commit 一次。
- Paint：layer picker、texture refs、weight preview、PaintLayer/规则应用，禁用无效层或不存在 asset。
- Edit History：显示 base、stable operation id、名称、enabled、参数摘要；支持明确的 replay preview/commit 与 Undo/Redo；显示 pending collision/render version。高度/坡度/LOD overlay 可复用既有 capture/debug，不开发复杂节点编辑器。
- Editor 关闭、切换 asset/scene、进入 Play 时取消未提交 session，已提交正常保存；不在 Game view 写资产。CPU-only automation 不依赖窗口或鼠标。

## Validation / Acceptance Criteria

| ID | Case | Pass 条件 |
|---|---|---|
| M3-A1 | region math | circle/rect/rotated/polygon 全内/边/外，falloff=0/非零、越界、空区行为符合合同；无 NaN，invalid polygon 拒绝 |
| M3-A2 | operation oracle | 解析 flat/set/add/flatten，Smooth 常量保持且结果与 frozen oracle 一致；同 seed noise/stamp 重放 hash 一致；只改 footprint；negative input 无 mutation |
| M3-A3 | material rule | height/slope 阈值和 feather/重叠次序符合定义；随机 texel 量化 Σ=255，未用通道 0，dominant tie 稳定 |
| M3-A4 | transaction | 多 op 一次 publish/Undo；Undo byte-exact 恢复、Redo hash 一致、revision 单调；外部并发修改冲突；cancel/失败/预算不足不改变 old snapshot |
| M3-A5 | history | 修改/禁用已有 noise/flatten 操作，从 base 重放不重复叠加；save/reopen baked + history 一致；stale/missing dependency 明确失败 |
| M3-A6 | derived | commit tile 边界 edit，所有受影响实例 render/physics 按 M2 版本同步；跳过多版本时 full rebuild 或覆盖完整 dirty；brush preview 不更新 physics |
| M3-A7 | Editor native | Light/Dark 实际输入完成创建、至少一次 sculpt、paint、Undo/Redo、保存重开；共享资产提示及 Make Unique 验证；Esc/scene switch/Play 退出编辑；观察截图与数值，不只是 mock UI |
| M3-A8 | build/regression | 集中 Debug build，M1/M2 关键 smoke + 本阶段 CPU/editor smoke；Engine 无 Editor 依赖、无新增平行 Undo；检查真实新增文件规模 |

将操作版本/weight math/ownership 更新到 terrain architecture；记录界面截图、数值 hash、undo memory budget。本轮仅授权 M3：通过后建立本地检查点并 STOP M3，不进入 M4，不推送。
