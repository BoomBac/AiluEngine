# M1 — 动态几何归属与失效

## Purpose / Entry

M0 Passed 后，解决 surfel 留在旧世界位置、对象删除/复用后仍参与 GI 的问题。
此阶段保持现有保守光照 reset 策略；局部照明失效属于 M2。

## Relevant Files

Renderer::BuildScenePrimitives、RenderingData.h / ShaderInterop.h、SceneRayTracingProxy、SurfelGIFeature、surfel_placement.hlsl。
按需查看 Scene/Entity generation 与 SkinningSystem 当前实现，不依赖 Editor picking。

## Implementation

1. 先用平移/旋转/缩放、删除再创建、mesh replacement、skinned deform 夹具复现，区分“几何点失效”和“光照历史失效”。
2. 在现有 extraction 边界建立 feature-owned 稳定 owner 映射：至少能区分 Scene runtime identity、实体复用 generation、submesh 和几何 revision。
   `_primitive_index` 仅是本帧地址；记录映射压缩、删除、重排、重用与 GPU snapshot 生命周期。先确认现有稳定标识是否足够，再新增最小字段。
3. 给屏幕候选提供可信的 Engine primitive/owner 身份。优先复用已有 Engine 输出；没有时添加最小 identity attachment/pass 或 ray-hit 验证路径。
   禁止借用 Editor PickPass；定义 MSAA/透明/边缘像素的身份一致性，不能从相邻像素误绑定对象。
4. 刚体点保存对象局部锚点和局部法线，在新 transform snapshot 下更新位置、逆转置法线与半径尺度。
   处理非均匀缩放、镜像/退化矩阵；不支持的退化情形显式失效重采样，不能继续用错误点。
5. 删除、disable、mesh/submesh revision 不匹配的点，在新快照生效后的查询中立即排除；不存在表面的点不能用视觉淡出保留贡献。
   deform/skinning 阶段先采用 geometry revision 驱动的安全失效/重采样；不要求此阶段实现骨骼局部跟随，但必须不留下悬空点。
6. GPU owner table/几何池/查询表同属同一帧快照；映射 slot 复用具备 generation，资源销毁保持既有 fence 契约。
   更新所有 CPU/HLSL stride、初始化和消费者；临时 owner 信息不写入场景资产。

## Validation / Acceptance Criteria

- 刚体平移、旋转、非均匀缩放及父层级变化：锚点相对独立 CPU transform oracle 的误差 ≤max(1e-3, 1% surfel 半径)。
- 删除/disable/几何更换：新 snapshot 生效后的 GI query 中无无效 owner 贡献；单纯 lighting reset 不能作为通过依据。
- 至少 500 次创建/删除/复用循环、primitive 重排、同 mesh 多实例、多 submesh 材质，身份串用计数为 0。
- skinned/mesh revision 用例中旧点失效，新点可恢复；恢复时序记录为下一阶段预算基线，不隐藏短期缺点。
- 场景 A/B 切换及销毁/重建无跨场景点；异步命令执行期间 owner 资源不悬空。
- 最小 identity/layout/lifecycle 测试、相关 shader、Debug 构建通过；隔离 Editor 动态图像/统计符合 oracle；M0 静态回归不退化。

## Exit

记录 owner key、generation、支持/安全失效策略、snapshot 和销毁顺序，更新 rendering / scene-ecs（仅涉及的长期边界）。
所有必需项通过后 M1 Passed，交付并停止；下一阶段才替换全池照明 reset。

## Validation Record — Passed / 2026-11-08

实现、决策及分层证据见 [progress.md](progress.md)；原始运行证据见
[M1 report](F:/AiluEngine/TestArtifacts/surfel_reliability/m1/20261108_01/report.md)。

- key：弱 Scene lifetime token + 完整 ECS handle + submesh + component kind；slot/generation 防止复用串用。
- 96-byte surfel / 72-byte candidate / 160-byte owner；同一 GBuffer draw 的 R32_UINT identity，精确 Load，不借用 picking。
- 仅 owner snapshot 变化时执行查询前更新；跨帧表使用 persistent immutable upload，遵循现有 frame/fence 退休契约。
- CPU 600 次真实 ECS reuse 通过；Editor 独立 CPU oracle 最大锚点误差 3.193041e-7。
- native 13 用例/1400 帧通过，旧 generation 无有效贡献；CPU 与新 GPU skin cache 分别验证，InfoQueue errors=0、exit 0。
- 镜像/退化矩阵安全失效；蒙皮 revision 安全失效重采样。cutout 恢复 120 帧后 11 点（切换前 23），属于后续覆盖预算基线。
- M0 冻结静态阈值全部通过；拟合淡入 4–5 的同帧细节最低 96.989%，没有放宽验收标准。
- Debug、相关 DXC、smoke、capture、数值与图像检查分别通过；不声明 GBV、RenderDoc、多视图或所有场景验收。

全池照明 reset 保留，M2 未开始。CPU/GPU skin cache 热切换和 keep-world reparent 分解的既有问题保留为独立 follow-up。
