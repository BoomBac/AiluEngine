# M3 资源发布

## Implementation

Fog 在积分 Pass 声明 UAV 写入，随后公布写入版本。RenderingData 清除每视图的旧 handle。
DDGI 在自身更新 Pass 之前记录 atlas 绑定，保留「每帧只更新一次」和「可从探针或后续视图采样」的两套条件。
Renderer 通过阶段顺序调度通用 Pass，Fog 和 DDGI 的具体类型不再参与 Renderer 的资源接线。

## Validation

- Debug 构建。
- 复用实际 RenderGraph 快照，检查关闭和正交视图的 Fog 资源为空，正常视图 Composite、透明、Sprite 和 Gizmo 读取积分写入版本。
- 小 DDGI volume 验证主视图更新、探针只采样、下一视图继续采样及关闭后的无绑定状态。
- 验证现有非 RenderGraph 路径仍能完成最小 GPU smoke。

使用 `TaaGpuAcceptance <project> <artifact-dir> <isolated-engine-config> --feature-policy`。
隔离 shader 源树需保留 `Engine/Res` 与 `Engine/Inc/Render` 的相对结构。

## Acceptance Criteria

- 同一视图中 producer 和 consumer 的资源版本保持一致。
- Probe 和同帧后续视图的 DDGI 跳过更新但使用已有 atlas；关闭 DDGI 后不应有旧引用。
- 构建和运行时回归通过。
