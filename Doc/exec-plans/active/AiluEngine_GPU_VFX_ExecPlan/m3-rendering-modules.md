# M3 — Rendering & Module Expansion

> 状态：Pending。前置：[M2](m2-parity-lifecycle.md) Gate 通过（按雪/现有特效实际需求选择落地项）。

## Objective

扩展透明排序、Mesh 输出、风场、世界域碰撞与可选介质着色，并验证无状态 world-cell producer（雪原型）复用同一 GPU drawable contract。

## Deliverables

1. **Per-view depth sort（可选）**：
   - 深度降序 + stable tie ID（`serial`）。
   - 小 N 可用 bitonic（O(N log²N)），大 N 评估 radix/back-to-front（按计时决定）；sort scratch 为每 view 独立（≤16B/view 另计，262K 单视口约 4 MiB）。
   - 明确记录跨 emitter / 透明 mesh 仍非严格全局排序的已知限制。
2. **Mesh renderer 共用粒子池**：
   - 复用原 submesh 参数与 GPU shader 变体，多 renderer 共享同一模拟池不重复 simulate。
3. **Wind module（明确 opt-in）**：
   - 镜像 `Scene::WindFieldSnapshot`（`Engine/Inc/Scene/WindField.h:15,79`）为 GPU shader helper；不自动注入，不把 `cloud_speed_scale` 误作雪风；同 seed/time/坐标做 CPU/GPU 交叉验证。
4. **Collision（可选只读 provider）**：
   - 优先平面 / box / 地形高度查询（world-based deterministic），主深度只做 per-view soft fade（避免视野外无碰撞及多相机结果不一致）。
   - 天气 exposure top-down world map 由天气系统拥有；可注册通用 read-only collision field provider，避免引入全局距离场/RT。
5. **Soft depth & 可选 shared medium**：
   - 与 `vfx_particle.hlsl:273–294` 公式一致；雾着色仅雪或需 lit/medium 的 renderer 显式 opt-in，使用 `ApplyVolumetricFogPremultiplied`（`volumetric_fog_common.hlsli:78`）按粒子真实深度查询一次 `T*Cpremul + alpha*L`，显式声明全球 fog/M4 SRV 资源，不用雾当软粒子 mask。
6. **无状态 world-cell producer 原型（天气雪）**：
   - 整数 cell ID 与 slot hash、fixed tick/reduced phase、累计 wind translation；CPU 双精度/64bit 计算 cell floor（正确处理负坐标），GPU 传相对 anchor 与高低整数 ID；各 view 仅选可见 cell 并做邻格/距离 band fade。
   - 无 persistent slot / free-list / compaction；直接复用 quad、renderer VM 参数/texture、args/data access helpers。
7. **GPU debug draw 与真实 overdraw 压测**：
   - 在实际场景压测 `additive` vs `alpha unsort` vs `alpha sort`，单列 sort 代价。

## Gate

- 模式 A/B 对比完成，非可见场景仍模拟，透明顺序限制已书面说明，sort 代价单列。
- 双视口画面正确；天气雪原型无额外通用 VFX pipeline。
- 计算开销与像素 overdraw 瓶颈清晰分离并记录实测数据。
