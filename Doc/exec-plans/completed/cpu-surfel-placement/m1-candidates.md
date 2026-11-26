# M1 — 静态场景提取与密集候选点生成

#### M1.1 纯 CPU 输入与输出

以下代码是设计参考，不要求照搬类型名称或重复定义引擎已有类型。

```cpp
struct SurfelPlacementConfig
{
    float _sample_spacing = 0.2f;
    uint32_t _seed = 2026;
};

struct SurfaceTriangle
{
    Vector3f _a;
    Vector3f _b;
    Vector3f _c;
    Vector3f _normal;
    uint32_t _surface_id;
};

struct SurfelCandidate
{
    Vector3f _position;
    Vector3f _normal;
    uint32_t _surface_id;
};
```

`SurfaceTriangle` 使用世界空间位置。`_normal` 是源三角形的几何法线，细分过程中保持不变。最终 Surfel 输出优先复用当前引擎的 Surfel 类型；需要额外记录 spacing / surface_id / source triangle 时，优先使用 CPU 局部元数据。

最小调用关系：

```text
Scene / Static Mesh Instances
    -> ExtractStaticTriangles
    -> GenerateCandidates
    -> ShuffleCandidates
    -> PlaceSurfels
    -> Validate / Report
    -> CommitStaticSurfelSet
    -> Existing Debug Draw / GPU Upload
```

前五步可作为纯 CPU 数据处理独立测试。`CommitStaticSurfelSet` 是逻辑边界，不要求新建同名管理类。

#### M1.2 提取静态三角形

- 使用真实 Mesh 索引访问顶点，遍历支持的三角形列表 Submesh。
- 同一 Mesh 被多个实例引用时，各自按对应世界矩阵变换，不可仅采样一份局部坐标点集后无条件共享。
- 从世界空间边向量叉积得到几何法线，并按引擎的正面绕序约定归一化。
- 非均匀缩放下必须在世界空间判定间距与面积。负行列式变换时，确认镜像实例的绕序与物理朝向约定，避免无条件翻转法线；测试必须覆盖镜像实例。
- 跳过零面积、近退化、非有限值或无效索引三角形，并记录数量、原因。退化阈值需要结合引擎浮点精度和世界单位设定，不能误删有效的小三角形。
- 只处理当前 GI 参与规则明确允许的静态、有效三角形几何；不自行改变透明、双面、遮挡代理等材质规则。第一版默认每个源三角形生成一侧 Surfel，不为双面材质自动复制反向点集；不支持的几何类型明确记录。
- 相同场景输入的 Mesh / Instance / Submesh / Triangle 遍历顺序必须稳定。不要依赖 unordered 容器遍历顺序。

**Surface ID 的定义**

`surface_id` 代表用于 CPU 排斥的表面分组，而不是 Surfel ID，也不是单个三角形 ID。其目的在于避免独立近邻几何相互排斥。

- 对同一连续平面的多个三角形使用相同 ID；测试场景可显式给地面、各墙面、薄层分别分配 ID。
- 一般场景优先使用已有稳定的几何表面或实例分组标识。没有更细的可靠信息时，可以使用实例级或实例 + Submesh 的稳定分组作为保守基线，并依赖法线与平面约束进一步筛选。
- 不使用单独 Triangle ID 作为分组，否则共享边附近无法去重。
- 不同实例及不相干的相邻表面不能无条件合并。相同分组中近距离、同法向、平行的独立层可能被误排斥；需要在测试中为它们提供独立分组，并把自动识别任意拓扑的限制记录为 Known Follow-ups。
- 如采用 Submesh 分组，材质接缝处可能保留重复候选点。这比错误删除独立表面更安全；记录实际分组策略与局限，不在本任务实现通用连通分量或表面拓扑系统。

#### M1.3 最长边递归二分（使用迭代栈）

设目标间距为 h，候选三角形最大边长限制为 `c = 0.5h`。

对每个原始三角形：

1. 使用世界空间边长平方找出最长边。长度相等时按固定边顺序选择，确保结果可重复。
2. 若最长边长度不大于 c，则在当前子三角形的重心生成一个候选点。
3. 否则取最长边中点，与第三个顶点构成两个子三角形；保持父三角形绕序。
4. 继续处理两个子三角形，直至所有叶子三角形满足边长约束。
5. 候选点继承原始几何法线和 Surface ID，不进行随机扰动、投影或偏移。

若顶点依次为 A、B、C，最长边是 AB，M = (A+B)/2，则两个子三角形为 (A,M,C) 与 (M,B,C)。其他边按循环重排套用同一规则。

参考伪代码：

```cpp
void GenerateCandidates(const SurfaceTriangle& triangle, float spacing, std::vector<SurfelCandidate>& candidates)
{
    constexpr float kCandidateEdgeScale = 0.5f;
    const float max_edge = spacing * kCandidateEdgeScale;
    const float max_edge_sq = max_edge * max_edge;

    // Reference only: in the actual implementation reuse scratch storage across source triangles.
    std::vector<SurfaceTriangle> stack;
    stack.push_back(triangle);

    while (!stack.empty())
    {
        const SurfaceTriangle tri = stack.back();
        stack.pop_back();

        if (MaxEdgeLengthSq(tri) <= max_edge_sq)
        {
            candidates.push_back({(tri._a + tri._b + tri._c) / 3.0f, triangle._normal, triangle._surface_id});
            continue;
        }

        const auto [left, right] = SplitLongestEdge(tri);
        stack.push_back(right);
        stack.push_back(left);
    }
}
```

上述示例省略了输入校验、候选点预算、浮点停滞保护及错误返回，**实际代码必须补齐**：

- 对极小间距、超长或极细长三角形设置候选点预算、最大处理节点数或等价的明确终止保护。
- 如果中点与端点因浮点精度重合、继续细分无法取得进展，应返回失败并报告问题，不生成违反边长约束的候选点。
- 不允许无界增长、无界递归或在预算不足时静默丢弃剩余几何。
- 不为每个原始三角形重复分配栈内存；第一版复用临时容器即可，不需要开发新分配器。

#### M1 Acceptance Criteria

- [x] 至少使用一个大三角形、一个包含多个三角形的平面、一个极细长三角形验证细分。
- [x] 记录叶子三角形最大边长，所有成功生成的叶子均满足 `max_edge <= 0.5h`（允许明确的浮点容差）。
- [x] 候选点均位于原始三角形内，并且具有有效、单位长度的世界空间几何法线。
- [x] 非均匀缩放、旋转、镜像实例验证通过；退化与无效输入不会导致 NaN、崩溃或死循环。
- [x] 固定输入多次生成候选点，数量、顺序及数据一致。
- [x] 超预算或浮点细分停滞时返回明确失败，无残缺结果被提交。
- [x] 场景提取路径真实可用，或如实记录数据获取阻塞；纯 CPU 测试通过不等于场景集成通过。

## 实施与验收证据

2026-11-26 Passed。见 [progress.md](progress.md) 的 M1 Acceptance；CPU 实现使用 double 中间几何计算，relative-area² 退化阈值 1e-24，最小 h=1e-6，候选/节点预算失败均清空输出。场景提取真实走 Scene/Mesh span；该阶段没有 GPU / 图像验收声明。
