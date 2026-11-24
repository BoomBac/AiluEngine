# M1 场景准备

## Implementation

迁移材质索引与材质上传、Primitive 和 GI 数据、静态漫反射探针缓存、场景常量与灯光准备。
帧槽切换后清除当前场景快照。保持材质先于 Primitive 建表，裁剪 join 先于蒙皮刷新。
每视图灯光使用显式 ShadowSet、场景键、相机键和当前 FrameResource。

## Validation

运行 Debug 构建和 `TaaGpuAcceptance --feature-policy` 的真实 Raster、Compute Path Tracing、probe、正交与兼容路径。

## Acceptance Criteria

- Debug 构建、原生回归和本任务 diff 检查通过。
- SceneRenderData 由组件持有，发布的材质索引仍从同一表解析。
- 当前帧槽与视图灯光缓冲的 key、排序和同步行为保持一致。
