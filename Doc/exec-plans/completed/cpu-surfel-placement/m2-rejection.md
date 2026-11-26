# M2 — CPU Spatial Hash 排斥与分布验证

#### M2.1 基本思想

候选点非常密集，但不直接作为最终 Surfel。以固定种子洗牌后，逐个接受候选点。如果已接受的某个相容 Surfel 在 h 距离内，丢弃当前候选点；否则保留。

这是在有限候选集合上的**确定性贪心极大排斥集**，近似 Poisson Disk Sampling，而不是精确最大点集，也不保证严格蓝噪声频谱。

#### M2.2 Spatial Hash Grid

- Cell Size = h。
- Cell Key = `floor(world_position / h)` 的三维有符号整数坐标；不能用向零截断代替 floor。
- 每个 Cell 保存其内部已接受 Surfel 的索引列表，而不是仅保存一个点。不同表面、不同法线的 Surfel 可能同处一 Cell。
- 对候选点的 Cell 查询 `[-1,1]³` 范围内的 27 个 Cell。由于排斥距离为 h，理论上足以找到所有距离小于等于 h 的相邻点；边界浮点误差应在实现和测试中考虑。
- Hash 冲突必须通过 Cell Key 的完整坐标相等判定解决，不能仅比较 hash 值。
- 使用已有整数坐标 / hash 组件，或者局部简单实现。对于巨大世界坐标、极小 h 导致整数转换溢出的情况，应明确失败或采用安全的宽整数表示。
- 不依赖 Hash Grid 的遍历顺序产生 Surfel ID。固定邻域遍历顺序；找到任意一个冗余点即可提前退出。

#### M2.3 空间排斥条件

对于候选点 a 和已经接受的 Surfel b，只有以下条件**全部成立**才视为冗余：

```text
a.surface_id == b.surface_id
length(a.position - b.position) <= h
dot(a.normal, b.normal) >= 0.95
abs(dot(a.position - b.position, a.normal)) <= 0.1h
abs(dot(a.position - b.position, b.normal)) <= 0.1h
```

距离约束使用世界空间距离；平面约束双向检查，避免把近邻但位于明显不同局部平面的点合并。法线均已归一化。

```cpp
bool IsRedundant(const SurfelCandidate& a, const SurfelCandidate& b, float spacing)
{
    constexpr float kNormalDotThreshold = 0.95f;
    constexpr float kPlaneDistanceScale = 0.1f;

    if (a._surface_id != b._surface_id)
        return false;

    const Vector3f delta = a._position - b._position;
    if (LengthSq(delta) > spacing * spacing)
        return false;

    if (Dot(a._normal, b._normal) < kNormalDotThreshold)
        return false;

    const float plane_threshold = spacing * kPlaneDistanceScale;
    if (std::abs(Dot(delta, a._normal)) > plane_threshold || std::abs(Dot(delta, b._normal)) > plane_threshold)
        return false;

    return true;
}
```

注意：全局最小间距并非 h。不同 Surface ID 或几何不相容的 Surfel 允许距离小于 h，这对于薄墙、折角与独立相邻表面是有意设计。

#### M2.4 固定顺序贪心采样

```cpp
void PlaceSurfels(std::vector<SurfelCandidate>& candidates, float spacing, uint32_t seed, std::vector<SurfelCandidate>& surfels)
{
    std::mt19937 rng(seed);
    std::shuffle(candidates.begin(), candidates.end(), rng);

    SpatialHashGrid grid(spacing);
    surfels.clear();

    for (const auto& candidate : candidates)
    {
        const bool redundant = grid.AnyNeighbor(candidate._position, [&](uint32_t index)
        {
            return IsRedundant(candidate, surfels[index], spacing);
        });

        if (redundant)
            continue;

        const uint32_t surfel_index = static_cast<uint32_t>(surfels.size());
        surfels.push_back(candidate);
        grid.Insert(candidate._position, surfel_index);
    }
}
```

`SpatialHashGrid::AnyNeighbor` 是建议接口，可用已有邻域访问接口替代。此示例省略失败返回和容量检查；实际实现必须在插入前检查上限及索引范围。

固定种子只保证随机源的初始状态相同，还需要稳定的候选输入顺序、固定的边选择规则。`std::shuffle` 不承诺跨标准库实现得到相同排列；本任务只要求同一构建环境及相同输入的可重复性，不要求不同编译器、平台间 bitwise 一致。若未来确实需要跨平台复现，再实现明确规定的洗牌算法及浮点策略。

#### M2.5 覆盖率的数学依据

对于同一 Surface ID、同一法线的理想平面，细分叶子三角形最大边长不超过 h/2。

设任意表面点 p 位于某个叶子三角形 ABC 内，其重心为 g：

```text
|A-g| = |(A-B + A-C)/3| <= (|A-B|+|A-C|)/3 <= h/3
```

B、C 同理。由于三角形内任一点可由三个顶点的凸组合表示，且欧氏距离是凸函数：

```text
|p-g| <= h/3
```

每个候选重心 g 要么被接受，要么在贪心排斥时已经找到一个距离不超过 h 的保留点 s。根据三角不等式：

```text
|p-s| <= |p-g| + |g-s| <= h/3 + h = 4h/3
```

因此，对于上述理想平面，在不截断候选或 Surfel 集合且无非法数值的前提下：

- 任意表面点到至少一个相容 Surfel 的距离不超过 `4h/3`（考虑浮点容差）。
- 同分组、同法向的平面 Surfel 之间不会存在距离小于等于 h 的点对（考虑浮点容差）。

该上界不是对任意复杂曲面、错误分组或最终光照插值质量的保证。独立三角面采用不同法线时，仍可检查每个原始候选点是否有相容保留点，但不得将其等同为任意曲面上的可靠像素级重建保证。

#### M2.6 复杂度与统计

设 C 为候选点数、S 为最终 Surfel 数。细分生成与洗牌通常为 O(C)；固定密度、局部占用受限时 Hash 排斥通常接近 O(C)，空间约为 O(C + S)。极端情况下同 Cell 内堆积大量不相容表面，排斥可能退化到 O(C²)，不得宣称严格线性时间。

实现至少输出：

| 指标 | 用途 |
| --- | --- |
| 输入 Mesh / Triangle 数 | 识别扫描范围 |
| 跳过的三角形及原因 | 识别异常几何 |
| 候选点数、最终 Surfel 数 | 观察排斥结果 |
| 排斥比例 | 诊断分布与成本 |
| 候选生成、排斥、总耗时 | 建立 CPU 基线 |
| 每 Cell 最大 Surfel 数 | 识别局部密集几何 |
| 每 Surface ID 的 Surfel 数 | 验证几何分组与覆盖 |
| 覆盖查询最大距离、P95 | 观察是否存在明显采样空洞 |
| 构建是否成功及失败原因 | 防止残缺数据被误认为成功 |

覆盖率验证可以先对 CPU 测试场景使用暴力查询，无需在正式渲染热路径执行。覆盖误差统计须按相容表面查找最近点；不能让另一个几何层的近邻点掩盖本表面空洞。输出 `4h/3` 上界检查结果与实际统计值，区分理论结论和离散测量。

#### M2 Acceptance Criteria

- [x] 对同一份候选点顺序，Spatial Hash 与 O(C×S) 暴力贪心参考实现接受完全相同的 Surfel 索引集合。
- [x] 使用稳定输入、固定种子重复运行，最终 Surfel 数量、索引和几何数据一致。
- [x] 对平面测试，任意两个相容的保留点不违反 h 排斥约束（浮点容差明确）。
- [x] 所有原始候选点均被保留，或存在一个通过 `IsRedundant` 检查的最终保留点。
- [x] 在平面测试中，以间距不大于 `h/10` 的规则表面采样点进行覆盖检查（包含边界与三角形共享边）；最大最近相容 Surfel 距离不超过 `4h/3 + tolerance`。
- [x] 负坐标、Cell 边界、多个点同 Cell、薄墙、独立近邻表面、折角测试通过。
- [x] 候选或最终 Surfel 超预算时明确失败，不输出部分点集作为有效结果。
- [x] 输出统计数据；不设置缺乏硬件基准依据的强制毫秒性能指标。

## 实施与验收证据

2026-11-26 Passed。具体命令、数值与限制见 [progress.md](progress.md) 的 M2 Acceptance。
