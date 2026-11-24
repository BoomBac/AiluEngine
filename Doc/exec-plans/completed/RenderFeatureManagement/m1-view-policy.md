# M1 视图策略

## Implementation

Feature 保存原子三态覆盖。Renderer 按视图使用管线默认值和适用条件生成调度结果，Probe 只跳过本视图工作。
Raster 默认请求 SSAO/Fog。RayTracing 默认请求 RayTraceGI，RTXDI 需显式启用。探针跳过上述四项，正交视图跳过 Fog。
RayTracing 中显式关闭 RayTraceGI 时回退到 Raster，以确保当前视图仍有 HDR 颜色生产者。
RayTraceGI 的 denoiser 生命周期跟随全局管线和覆盖值。Fog 的旧导入入口仅在本视图成功入队时使用。
Editor 的功能开关和 Automation 的按名称入口使用同一覆盖值。自动化可清除覆盖。

## Validation

先运行静态检查，再运行 `cmake --build --preset build-debug`。
通过现有每视图 RenderGraph 诊断查看实际 Pass 列表。按透视相机、探针或正交视图、透视相机顺序验证状态隔离。
`TaaGpuAcceptance --feature-policy` 使用小尺寸真实 RenderGraph 验证 Raster、探针、正交和 Compute Path Tracing，
并校验 Fog 累积纹理存在性与 D3D12 debug layer 错误。

## Acceptance Criteria

- 默认路径的四项调度符合约定，RTXDI 默认关闭。
- 显式关闭 SSAO/Fog 跨视图持续生效，清除覆盖恢复管线默认值。
- 探针不改变 RayTraceGI 的全局激活，关闭或未入队的 Fog 无累积纹理输入。
- Debug 编译链接通过，现有用户改动保留。
