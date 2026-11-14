# M4 — 新暴露区域与多视图

## Purpose / Entry

M3 Passed。在有限预算内改善从未被屏幕深度覆盖的表面，明确多个视图如何共同消费/更新同一场景的 surfel 数据。
不能为了“补齐离屏”每帧遍历全部三角形或无限预生成点。

## Relevant Files

SurfelGIFeature::AddRenderPasses、SurfelCandidateCS、surfel_lighting.hlsl、SceneRayTracingProxy hit mapping、RenderPipeline/Renderer view orchestration。
复用 M1 owner/generation 和 M3 调度，不引入第二套身份或预算系统。

## Implementation

1. 首先核实真实 Renderer/feature 实例与 Camera 的映射及调用顺序；复现首次转向、绕遮挡、teleport、双视图相反方向、相机创建销毁。
2. 把屏幕候选与有限的离屏候选合入同一受控入口。优先评估已有 GI ray hit 产生候选；不足时再评估有界几何采样。
   候选必须携带 M1 可验证 owner/local anchor、法线和 surface revision，经统一去重、覆盖和 spawn budget 控制。
3. 出生点的继承 donor 必须属于兼容有效表面；缺 donor 时保留可信度渐入，不能从不相关亮面填值掩盖洞。
4. 明确 scene-owned/shared 或 renderer-owned 的缓存语义，在已有 owner 内实现：
   - 同一 lighting pool 每 engine frame 最多更新一次；
   - 各 view 的 grid/query/camera 常量使用各自不可变快照，不依赖后一个 view 覆写的字段；
   - 不同 scene 不共享 identity/history；probe/preview 路径显式排除或使用独立上下文。
   若当前每视图已隔离，则只补必要一致性与生命周期，不强行合并成全局 cache。
5. 大幅 teleport 时保留仍有效可寻址点，安全回收范围外点；复位 query grid 不能引用上一 view 的实际资源。
6. 给离屏积累设置总点数/候选/内存上界和淘汰策略，避免 camera exploration 导致单调无界增长。

## Validation / Acceptance Criteria

- 固定室内/挡板夹具：预热后首次转向/揭露，GI 在 0.5 s 内有有效响应，2 s 内目标表面几何覆盖 ≥95%。
  覆盖由独立可见表面掩码与有效点统计判断，不以亮度非零替代。光照收敛误差另行报告。
- 首次冷启动、快速往返、teleport 各记录完整时序，不把预先看过场景的结果当作“从未可见”通过。
- 两个相反方向视图交换渲染顺序后，同世界 ROI 稳态 HDR RMS 差异 ≤1%（以该 ROI 平均亮度归一化，低亮度控制区另定绝对阈值）。
  记录更新次数，不能因 view 数翻倍而偷增全场景 ray budget。
- 同场景双视图、不同场景、GameView/SceneView 开关、camera destroy/recreate、probe capture 均无串池/旧 handle。
- 长路径探索至少 3000 帧，活动数和内存不突破声明上限，超限退化有统计，M3 公平性仍满足。
- Debug、shader、相关生命周期检查、M0–M3 回归通过；API 运输成功不能替代可见性与图像分析。

## Exit

记录覆盖来源、共享边界、一次更新的 owner、view snapshot lifetime、淘汰与恢复行为。每项验收成功后 M4 Passed。

## Current Milestone / Progress — 2026-11-11

**Partial。** 核心实现与限定场景验证完成；真实120Hz几何回归及下列补充门槛未闭合，M5 未开始。
完整记录：`F:/AiluEngine/TestArtifacts/surfel_reliability/m4/20261111_01/report.md`、`summary.json`。

### Implemented boundaries

- `Renderer::FrameViews()` 只提供当前 prepared views；feature 在 record 前按 RuntimeId 排序并复制 position/FOV/height/VP 值。
  最多四个普通2D views，超出则禁用该帧 GI；probe request/cube faces 排除。当前 pipeline serial record each graph before next view，
  Dispatch/Draw 各自保存 bindings；不保留 transient RG handle 到下一 view。实际 runtime 测两视图，未认证四视图上限边界。
- 一个 renderer-owned / single-Scene-lifetime pool；Scene weak token 改变时重建 pool/identity/time，A/B/A2 不复用旧点。
  网格用所有 prepared eyes 的 AABB center，deferred query 同样使用该 center；半径取最细 view demand、priority 取 frustum union。
  Maintenance 与 Lighting 每 graphics frame 各最多一次；未把旧 RenderObject/VisibilityObject 路径引回来。
- 4096×32-byte hit buffer 每次 scheduled point 仅取原有 ray0 的可信 front-face hit，owner/generation + local anchor/normal；
  next spawn opportunity 验证 owner 并重新变换后进入同一 occupancy/claim/commit。DXR pending swap 不发候选，无额外ray。
  Inherit 只接受同 owner/generation；缺 seed 使用原 birth/maturity fade。96/80/72-byte 既有布局不变，无持久字段/schema修改。
- 五个 GPU uint 保存 frame stamp、成功 birth、live cache、累计淘汰和本帧 offscreen births。CAS 只预留成功预算，失败归还；
  total <= authored cap，离屏 birth/frame 与 cache/pool 各 <=1/4。旧视野点也入 cache；frustum 内 promote，quota/pressure 回收使用 deferred list。
  这是 frustum cache，不是 occlusion-aware LRU。blue-noise 坐标按frame轮换，不修改 spacing/radius/noise-strength/模糊/曝光。
- hit emission 关闭时 shader 不访问 queue/owners，使用 null bindings 且不声明这些无访问的 RG inputs；CPU pending count 同时为0。
  此分支经过当前 Debug/native history/InfoQueue 验证，但未解决 cadence。

### Validation evidence and limits

- 当前 Engine SHA `afb0dcb998f5f51e746401e5ae304bdaf9f292349db88608564a1f8586ca8532`：40 DXC、Debug、4 direct smoke，
  4200-frame coverage + 3000-frame exploration、order、blocker、M2 history 均有原始 capture / InfoQueue / exit 0。
- 原生夹具：768×384、FOV60、box half extent3、N2048、birth64、updates256、rays4；cache<=512、hit births<=16/frame、primary rays<=1024。
  前600帧连续观测；独立 pinhole/box mask + point radius footprint，非 brightness / query support。转身2s与首次挡板揭露约2s均>=96%。
  挡板 z1.5、scale1.2×1.2 在首次render前创建，1081帧才disable；投影到z3的完整隐藏区域以64×64像素中心积分。
  4s有限历史HDR参考只报告误差，不称high-SPP真值。首次转身前109个背面点均为 ray-hit birth。
- 32-frame/order/camera 的同世界ROI平均HDR差0.39586%/0.53820% <=1%；eye offset1m且方向相反。更新sequence每engine frame一次。
  A/B/A2 room/eye y整体相差10m，实际锚点范围独立校验；preview toggle、camera recreate与六cube faces均检查。
- 先前 `0996b95c...` binary 的M0静态/细节、M1、M2动态、M3配对light均记录在report；M0最低细节96.54478%。
  这些结果不能自动转移到最后重建版本。最终版本另跑M4全组、M2 history与最小检查。
- 120-Hz几何：初次 shrink116.4318、安静复测110.92195、最终113.46038 Hz；最终return103.47664。
  30/60及曲线t50/t90通过不替代真实120Hz gate。保留所有失败；VS CPU Usage/PDB诊断位于geometry_cpu_current_02，未做Release性能结论。
- Pending：真正Editor GameView/SceneView native UI开关、低亮度绝对HDR阈值预冻结、独立physical/fence内存计量、cadence修复后的统一binary回归。
  固定buffer payload与活动数证据不代表完整native heap/retirement认证；未做GBV/PIX/RenderDoc或用户主观交互认证。

### Decision / Resume

首先关闭真实120Hz几何gate，再补上述oracle并复验同一版本。不要调低原门槛、改ROI/spacing/曝光或删去连续capture。
M4 全部通过前保持 Partial；不以内部子步骤作为 milestone Passed，不开始 M5。
