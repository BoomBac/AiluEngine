# Blender 单位 UV 图的直传识别

## 问题与背景
原 Full AUTO 寻找主纹理时，只要 Image Texture.Vector 有连接就记为 approximation，最终把整个材质送到原生 Cycles 烘焙。
这将 `UV → 单位 Mapping → Image` 和真正改变坐标的图混在一起。The Shed 的旧 Analyzer 统计为1257个required identities，
单位 Mapping 反事实给出的消除下界为174；这是规划工作量，不是实际 bake 次数或时间。

## 根因与分析过程
成本来源不在单位矩阵运算，而在过粗分类触发后续 evaluated mesh/atlas、通道图、Cycles、像素读回及PNG等整条流水线。
材质节点相同不代表不同物体的 UV 相同：`encode_mesh` 读取 active UV，保留源UV的 bake 路径复制 render UV，
独立 atlas 路径又会 smart-project。只看材质或 UV 节点名字不足以安全消除烘焙。
源码审查进一步发现，另一槽的空间材质或显式 BAKE 同样能改变实际传输的 UV0；本版把该条件纳入共享判断。

## 优化方案与性能原理
`ImageCoordinateMetadata` 只读取节点/采样/文件存在等事实；`ImageCoordinatesCompatible` 对显式 UV 或单位 POINT/TEXTURE/VECTOR Mapping
做保守确认。要求 active==render、无 independent atlas，且图像为可用FILE/GENERATED、FLAT/REPEAT/Linear；不读取图片像素或改源节点。
VECTOR Mapping 没有 Location socket，按其固有无平移语义处理；未知类型/缺失其他输入继续拒绝。

确认等价后，在现有 `_image_source` 中保留原图分支，不再添加坐标 approximation；其他颜色/法线/混合阻塞仍可使整个材质烘焙。
省去的是这些材质进入 bake 流水线的工作，不引入新的纹理处理器、Shader Graph 编译器或运行时 UV 参数。
Full/Preview及显式BAKE/DIRECT的策略保持，AUTO的等价识别范围扩展。

缓存键区分 source-only None 域与 `(active_uv, render_uv, independent_atlas)`，避免首个物体的结论污染共享材质。
Analyze调用同一 classifier；binding保存实际原因，单一上下文的源材质使用对应详情，多上下文保留source/potential证据。
已经落地的识别作为机会分析的当前基线，不再重复计入未来可消除收益。

## 工程权衡与正确性约束
- 即使某些active/render不同或存在未生效空间节点的物体可以特殊证明，本版仍保守回退；避免为小优化引入路由循环和条件UV系统。
- 不支持UDIM、多级任意坐标运算、非单位Mapping、实例/对象覆盖或新采样语义，保持原fallback。
- 元数据检查和上下文诊断有额外CPU成本，通过既有snapshot生命周期缓存；没有实测该成本或墙钟加速比。
- 源UV编辑从Bake切回Direct时也要发材质；材质从UV切到空间图/显式BAKE等UV布局变化时也要重发mesh。
  复用既有observed material signature增加mode/spatial事实，避免增加独立的状态管理器。它增加一次按材质共享的空间扫描，普通颜色变化不因本规则重发几何。
- 保留原modifier/spatial/slot/scale identity分区，不靠放宽共享规则制造收益。

## 效果与验证
实际The Shed同源/依赖的原生只读对照：required identities **1257→1085（减少172，13.68%）**，bake bindings **1275→1085**；
190个binding从Bake改为Direct，78个源材质完全解除烘焙，另1个材质部分解除。123个源材质、1081个source/prototype、28467个实例、1289个slot引用保持一致，unknown仍为0。
原174下界未覆盖其他槽导致的最终atlas布局约束：`jacaranda_tree_branches` 在 `jacaranda_tree_leaves_a/b` 上的2个空间身份因此保留，
在另一个对象上仍解除1个。该差异来自补足正确性条件，不为追求旧数字误用源UV贴图。
剩余身份膨胀比会因需烘焙源材质114→36而上升；分母变化不能视为工作量回退。

- 原生25路由案例/202检查PASS：9个Direct正例实际材质payload与implicit-UV control一致，encode_mesh的GUID/拓扑/UV及V翻转精确；
  正反UV/Mapping/group/reroute、sampler/UDIM/缺图/其他槽atlas、共享缓存双顺序、增量UV及空间/BAKE模式双向切换通过。
- 现有机会回归24场景/222检查PASS：已落地UV识别的额外收益为0；Math+literalMix两个非UV阻塞仍单项0/组合1，防止把收益简单相加。
- Analyzer M0 37例、M1 snapshot/identity/异常恢复矩阵，以及Full/Preview纯Python26项PASS；`build-debug`一次PASS。
- 新报告原blend及418个真实依赖SHA与旧报告完全一致，read-only恢复PASS；native所有bake/atlas/图片合成/GUID写入guard均0。
- 首轮误删仍被资产路径检查使用的os导入，恢复后重跑；次轮VECTOR缺Location暴露类型差异，安全读取修正后通过。旧FAIL原样保留，未修改golden掩盖失败。

证据目录：`F:/AiluEngine/TestArtifacts/BlenderIdentityUvRouting_20261213/`；`comparison.md/json`、`native-r3`、`m3-native-r2`、
`the-shed-r2`、`build-debug.log`及`final-receipt.json`分别记录对照、原生回归、报告和来源哈希。安装包已按最终源码重建并逐文件验证。
未执行The Shed FullSync、Cycles烘焙或GPU画面比较，因此不能声明耗时减少比例或完整视觉等价。

## 可迁移的经验
当“不支持某个节点”导致昂贵fallback时，先区分该节点的实际语义是否改变数据。
分类条件必须覆盖最终消费者实际收到的数据布局；局部图等价与跨材质资源布局约束应同时成立。
物体上下文影响结论时，缓存的key和诊断的证据范围也必须携带该上下文。

## 源码索引
- `Tools/Blender/ailu_live_link/material_sync.py`：ExportUvKey、ImageCoordinateMetadata、MatchingExportUv、ImageCoordinatesCompatible、_image_source。
- `material_bake.py`：requires_bake、EvaluatedMeshInfo、UsesIndependentAtlas、_RequiresBakeForObject、prepared_mesh。
- `analysis.py`：DiagnoseMaterial、BuildSnapshot；`analysis_opportunities.py`：_ChannelResolved。
- `dirty_tracker.py`：_object_material_signature、_material_uv_layout、_depsgraph_update、flush。
- `Test/BlenderLinkValidation/identity_uv_routing.py`：正反例、实际payload/UV、上下文缓存、只读和增量调度。
