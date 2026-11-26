# M2 — CPU Trace Scene and Ray Queries

## Goal

实现静态场景 CPU closest/any hit 与表面恢复；可独立于 GPU 设备、Editor 和光传输积分运行测试。

## Implementation

### Snapshot and ownership

新增最小 `CpuTraceScene`（或现有等价类型）和引擎场景提取 adapter。核心构建函数接收 CPU triangle/instance/material/light input view，持有构建后所需的稳定数据；引擎 adapter 在安全线程/同步点从 Mesh、submesh、transform、material、light cache 提取。使用 geometry/lighting revision 或一次性 snapshot token，不能混用不同版本的 ID/变换。禁止 CPU 核心 include `SceneRayTracingProxy` 或 GPU Buffer；可以在外部 adapter 读取其 `GetUnifiedLights()` / sampling table 或复用拆出的纯 CPU light builder。私有 path-light lookup 如需公开，优先最小只读快照接口，禁止暴露可变 cache。

首版支持静态、可读、非退化 triangle mesh。不能从 GPU 获取的几何或非支持动态对象必须报告（严格 reference mode 下拒绝，不能静默造成缺失遮挡）。相同实例共享 Mesh 可在首版展开至 world space；保留稳定 primitive/submesh/local triangle/material 映射，禁止用 BVH 重排下标代替原 ID。顶点位置、插值法线和 UV 来自实际 Mesh；正确处理非均匀/负缩放、逆转置 normal、绕序/front face。几何法线与 shading normal 分别恢复并归一化；输入缺法线的规则与 GPU baseline 一致或明确拒绝。

```cpp
struct CpuTraceTriangle
{
    Vector3f _positions[3];
    Vector3f _normals[3];
    Vector2f _uvs[3];
    uint32_t _primitive_index;
    uint32_t _triangle_index;
    uint32_t _material_index;
};
// Conceptual API: Build(input), TraceClosest(ray, hit), TraceAny(ray), LoadSurface(hit, ray).
```

具体布局由实际类型决定，不作为 GPU ABI。CPU surface record 至少有 world position、geometric/shading normal、UV、front_face、primitive/material ID。

### BVH / traversal

- 复用 `BVHBuilder` 的 SAH/节点构建与 reordered indices；验证 leaf range 与内部节点编码，处理 empty scene、单三角形、退化输入、stack depth。CPU traversal 可用局部栈；不能栈溢出时静默丢交。无需复制 HLSL 双层 traversal。
- 使用现有正确的 Ray-AABB/Ray-Triangle 实现（若不足则独立实现 slab + Möller–Trumbore），world direction 单位向量、明确定义闭/开 t interval、近平行与 zero direction；closest 用当前 best t 剪枝，any 首次合法命中退出。按 M0 约定 mask 和面剔除；若 CPU 初版只支持 opaque，严格 profile 限制，不将透明几何当 opaque。
- 返回重心坐标约定（u,v,1-u-v 的对应顶点）、世界距离、hit kind 与稳定 IDs。初版 geometry-only closest/any 不需要计算 analytic emitter hit；M3 通过 light adapter 构造 `PathHit`。边界共面/等距允许不同合法命中 ID，但须记录比较规则。
- 构建暴力三角形 oracle，独立于 BVH traversal。固定 fixture 和 randomized rays 进行比对；命中重心恢复位置必须与 `origin + t*direction` 一致。比较 GPU 的几何 hit 时统一场景映射，不直接假设 GPU primitive 编号等同 CPU 重排编号。

## Validation / Acceptance Criteria

- [x] Headless CPU test 不初始化 GPU/RHI，空/单三角形/多个实例可构建/销毁；snapshot 使用期间无外部 mutable 引用或悬空引用。
- [x] closest / any 与暴力 oracle 一致（12,000 条固定 seed 射线）；tie 选择最低原始 triangle index。
- [x] 负缩放、非均匀缩放、斜法线逆转置、UV、ID、BVH 重排测试通过；ray offset / self-intersection 明确留给 M3。
- [x] 严格 profile 与拒绝诊断、真实 ECS 场景、tri/node/time/owned bytes 已记录。
- [x] M2 未修改 shader 或原 GPU extraction；GPU 图像/硬件 DXR 按用户 D12 豁免，保持未验证。

2026-11-26：Passed with explicit waiver，执行记录见 [m2-results.md](m2-results.md)。

## Handoff

提供可测试的 `TraceClosest/TraceAny/LoadSurface`，明确几何 hit 到 light/material 的扩展点；不引入 CPU Renderer。
