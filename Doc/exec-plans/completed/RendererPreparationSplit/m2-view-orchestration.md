# M2 视图编排

## Implementation

将 BeginScene 中的目标准备、视图设置、Pass 选择与排序、资源绑定和图录制提取为 Renderer 的内部方法。
保持场景准备、裁剪、相机常量、等待场景系统与 RenderGraph 录制的调用顺序。

## Validation

- `cmake --build --preset build-debug`。
- `TaaGpuAcceptance --feature-policy` 验证 Raster、Compute Path Tracing、探针、正交视图、非 RenderGraph 路径。
- 对照 M1 与 M2 的有序 Pass 快照，检查每个场景的实际执行次序。

## Acceptance Criteria

- 构建和原生回归通过。
- 13 个参考视图的有序 Pass 名单一致。
- D3D12 错误为 0，非 RenderGraph 路径产生输出。
