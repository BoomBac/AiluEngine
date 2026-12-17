# 预览 Mesh 导入的 BVH 临时数组复用

日期：2026-12-16。当前状态：实现、Debug构建与CPU回归通过；原生复测被其他Editor阻挡，用户要求保留该实例并先汇报。
关联驻留维护分析见同日 `blender-preview-residency-observation` 笔记。

## 问题与定位

The Shed完整预览几何仍在owner逐消息构建。最新有效Debug观测`PS16-06/shed-repeat`中，
Mesh upsert累计48.627s，其中BuildDerivedData累计25.295s；此前`PS16-05`分别为40.291s和20.985s。
这是inclusive wall，嵌套不相加，也不能当作CPU采样或稳定负载下的吞吐率。
驻留维护已经从26.280s降到14.973s，但整体就绪由144.243s变为162.855s，没有得到整链路提速结论。
下一步优先直接挡住Apply的Mesh派生数据，不改变后台原图行为。

源码中 `Mesh::GenerateTriangleBounds` 为每个submesh生成三角形数据、调用BVHBuilder并按结果重排数据与索引。
这些输出都有消费者，不能跳过。可直接确认的冗余工作位于 `BVHBuilder::BuildRange`：每个实际binning节点都创建五个临时vector，
分别保存bins、左右prefix/suffix AABB与数量。分割计算完成后不再读取这些数组，但原数组仍活到左右递归返回才销毁。

## 机制、性能原理与约束

一次Build创建一个局部BuildScratch，以引用传入递归；第一次真正binning时才分配五个数组。
每个后续节点清空bins的bounds/count并完整覆盖左右prefix/suffix，选出分割后子递归复用同一工作区。
父节点之后只使用局部split/mid/child索引，不依赖被子节点覆盖的scratch内容。

若一次构建存在B个binning节点，临时数组的存储分配由约5B次降到最多5次（bin_count=1时空数组不分配），
工作区存储由递归深度相关的同时保留降为一组O(bin_count)。仍需逐节点清空/扫描bins；
没有改变三角形遍历复杂度、SAH代价计算或partition工作量，因此不能假定整项BuildDerivedData同倍加速。
平凡叶子或所有重心相同的构建不分配scratch，避免给小mesh新增五次分配。

工作区寿命仅为当前同步Build，不存入Builder成员，不增加全局/TLS状态，不改变Builder对象布局或线程权限。
不同Builder/Build调用拥有独立工作区；本改动不把单个Builder变为可并发调用。
分割轴、浮点算术顺序、相等代价的选取、median fallback、节点创建顺序与三角形重排保持原算法。
不顺手修复既有重复Build/空输入/非法参数语义，不移除Mesh CPU或GPU派生数据。

## 验证与工程权衡

`PS16-07/build.log` Debug定向构建PASS；Engine产物与Editor部署的Engine_d.dll SHA256一致。
`BVHBuilderEquivalenceSmoke` PASS827 checks：独立结构/primitive唯一覆盖、tight bounds、brute-force ray oracle、
独立Builder确定性及已知双primitive节点/重排预期；覆盖empty/coincident/random输入、1/2/4/16/31 bins和1/4/16 leaf size。
`LightTransportMaterialSmoke` PASS106 checks，使用生产CPU trace/path消费者。测试没有复制一份同算法来充当独立oracle。
这些检查加上算术/循环/partition顺序未变的源码审查支持scratch复用的正确性；并未做全输入旧/新逐字节等价证明。

原生preview-only复测在preflight拒绝启动：已有另一任务的Editor PID46656，路径属于`game-creation-toolkit`的隔离产物。
没有启动本轮native自有进程、未改配置、没有新就绪时间。用户明确选择保留该Editor，先汇报已完成测试/热点，因此不重试或结束它。
`PS16-07/summary.json` 为PARTIAL_VALIDATION，native_after_bvh为BLOCKED_PREFLIGHT，性能为UNMEASURED。
证据、源码与二进制/日志hash均保留；分配次数收益仍属源码分析，不能将162.855s等旧时间当作本次BVH部署成绩。

最近有效原生观测（**BVH修改前**）剩余热点：Mesh48.627s（含derived25.295s、decode11.232s）、
producer instances31.219s（含static merge17.948s）、world23.182s、Main source hash21.071s（796次）。
render_frame累计47.847s跨2574帧，不代表GPU busy或单帧瓶颈；trim仍14.973s。它们是inclusive/跨进程重叠区间，不相加。
已有`PS16-05/probe-paired`的独立4K纹理probe还显示：sRGB源decode中位759.694ms、resize128.343ms、两次hash累计484.953ms；
normal分别1056.183/179.859/591.982ms。源decode/hash比新缩图核更值得继续定位，但这不是native worker临界路径分解。
此外预算估算仍按byte图32B/source pixel加两份源文件和输出headroom，4K样本约644MiB，高于256MiB普通额度，按超额请求独占。
新整数RGBA8路径已取消整幅float中间图，因此该保守估算值得单独复核；目前没有实测队列等待归因，不能直接降低安全预算或提高并发。

当前停止新增优化，等待用户后续指令。下一步顺序应先补当前BVH部署的native观测，再选择纹理解码/估算准入、源hash重复或producer工作；
20s/P2仍OPEN，后台原图不在本轮测试范围。

## 可迁移经验与源码索引

递归算法中，数组的C++词法寿命可能大于其最后一次使用点。若父调用在进入子调用前已经消费完scratch，
可以让一次顶层操作拥有工作区并串行复用；必须确认递归返回后没有读取父scratch，且所有下一节点输入均被复位或覆盖。
这种优化保留计算结果，避免通过少建节点、减少输入或修改启发式来换取速度。

- `Engine/Inc/Framework/Math/BVHBuilder.h`、`Engine/Src/Framework/Math/BVHBuilder.cpp`：BuildScratch、Build、BuildRange。
- `Engine/Src/Render/Mesh.cpp`：GenerateTriangleBounds、BuildDerivedData。
- `Test/BVHBuilderEquivalenceSmoke.cpp`：独立结构与射线回归。
- `Test/LightTransportMaterialSmoke.cpp`：实际CPU trace/材质/path消费者。
