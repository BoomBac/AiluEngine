# M2 注册与生命周期

## Implementation

Renderer 使用单一注册表分辨内置所有权和外借 Feature。注册 ID 使用注册时的 Feature 名字，重复 ID 或实例拒绝注册。
Editor 通过现有项目交接与关闭路径停用渲染线程、排空 GPU 工作，再从 Renderer 注销 Picking 和 Debug。
VoxelGI、VolumetricClouds、GpuTerrain 保留源码和资产，默认 Renderer 停止构造这些未调度实例。
RayTraceGI 实例保留反射设置，实际 shader、变体与 GIPass 在首个符合条件的视图准备阶段初始化。
准备失败时 Raster 提供当前视图颜色输出。Probe 不触发光追初始化。

## Validation

- `cmake --build --preset build-debug`。
- 复用 `TaaGpuAcceptance --feature-policy` 验证内置顺序、借用注册、拒绝重复、注销后重挂，以及首帧 Raster 到首次 Compute Path Tracing 再回到 Raster。
- 使用原生验收日志验证 RayTraceGI 资源初始化出现在首次 Path Tracing 视图，核对 Editor attach/detach 的实际路径。

## Acceptance Criteria

- 内置调度顺序、按名称查询、Editor 扩展注册和注销一致。
- 默认 Raster 或 Probe 不创建 RayTraceGI 的重型资源。
- 首次实际使用和重新启用均能调度，显式关闭时回退到 Raster。
- Debug 编译链接和原生验收通过。
