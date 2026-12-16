# Blender 材质导入：以只读诊断区分图复杂度和 Bake Identity 放大

## 问题与背景

同一个源材质可绑定多个物体；生产路由还可能因为 modifier、空间坐标、mesh/slot/scale 等条件生成不同 bake identity。
因此“材质有几个复杂节点”和“同步要准备几份烘焙输出”不是同一指标。原 Analyze 的树行包含重复引用，仅有 reason 文本，
不能可靠回答哪类转换优化最值得实现。本任务建立诊断能力，不改变 Full Transfer / Quick Preview 策略或转换算法。

## 根因与分析过程

代码事实：Full 先判断材质直接表达能力，再结合其他槽的 BAKE、源 UV 与保守图片全树扫描作 object 级提升。identity 又独立受
modifier、保守空间坐标扫描和 mesh/slots/scale 影响。Preview 绕过 native 材质 bake，但 World 仍可 bake。Generated component
走 object-less 材质导出，不能仅根据材质 policy 判断它实际会 bake；empty external prototype 在生产中可能根本不发送材质。

这些边界来自当前 `material_sync`、`material_bake`、`object_sync` 与 `mesh_sync` 的实际调用顺序。诊断必须复用判断依据，
不能维护第二套“看起来类似”的节点分析器，否则新增转换支持后报告会漂移。

## 方案与原理

生产的图片解析与 direct 判定接受可选 recorder。普通同步仍短路返回；Analyze 才继续收集其他通道，并保留第一次权威失败。
显式 DIRECT 的图证据标 suppressed；显式 BAKE 与图本身的可表示性分开。final approximation aggregate 与 early image-resolution
failure 分开，避免把 Gamma 包裹的 missing image 错报为单纯颜色调整。

一次 Blender owner-thread metadata scope 共享 evaluated material/UV 信息并缓存每个源材质的诊断。`BuildSnapshot` 同时服务控制
协议与 headless report；按 source/prototype slot 保存 binding，按生产共用 identity 规则去重，不按每个实例复制整张节点图。
聚合使用集合去重和 identity ID 索引；不在每条 binding 上线性搜索所有 identity。插件每份快照建立查询索引，分页只读取已发布
数据，不重新扫描 Blender。它避免为一次诊断执行昂贵的 bake，但不宣称生产 Full Sync 因本任务变快。

对一个具有S个槽、B个baked bindings的物体，诊断只构造一次生产equivalence前缀，再以小整数base ID与material ID组成key。
若每条binding都重新拼接完整mesh/slots/scale字符串，不仅工作量接近O(B×S)，字典还会保留B份重复长前缀。现在为每个物体缓存
base，对共享前缀intern，工作量按对象前缀构造与bindings线性增长；base字符串同样计入内存预算并设1MiB上限。该缓存只属于
一次只读快照，不进入生产GUID/payload缓存。证据是源码复杂度与原生production-GUID等价计数测试，没有单独benchmark或实测加速比。

## 工程权衡

详细证据只在 Analyze 期间存在，仍会增加诊断时间和内存。256KiB/detail、1MiB/message/query、64MiB/snapshot 及 record/graph
上限使超大输入明确失败；不静默截断。临时 evaluated mesh 在 finally 中释放；不读取图片像素、不写 GUID、不创建 bake scene。
session ID 保留 equivalence 分组，但不模拟生产 GUID collision repair。静态合并后实体数量与原始实例数量不同，报告分别说明。

## 效果与验证

- M0：37 个原生 Blender 材质 case、循环负控、UV/identity/模式恢复，以及既有26项 Sync Modes 回归通过。
- M1：297 个被引用源材质、307 bindings、27个 Full identities 的原生 fixture，通过 sparse/OBJECT override/linked/collection/GN、
  257槽分页数据、重复统计、生产 GUID-equivalence 对照、异常清理和报告失败负控。
- 插件 CPU smoke1993 checks、Debug构建与真实Editor15项集成通过。各证据位于
  `F:/AiluEngine/TestArtifacts/BlenderImportAnalyzer_20261213/`，不把窗口截图当成 shader parity 验收。
- The Shed 的 M1 初步只读分析得到123源材质、1081 source/prototype rows、28467实例、1257 required Full identities；
  amplification 约11.03。源SHA前后相同。此为预测工作量，不是实际烘焙次数、缓存miss或秒数；最终M3报告将以最终源码更新。
- 无可比的优化前后生产耗时；本任务没有实现转换优化，不声明实际同步加速百分比。

## M3：从出现次数到可证明的消除下界

受限planner只读取一次快照中的节点证据，以hypothetical material predicate调用同一个生产object/atlas helper。它不改节点，
不把结果挂回生产路由。对每个独立方案重查所有槽的联动，再把仍有任一bake引用的logical identity保留下来。当前保持原来的
modifier/spatial/mesh-slot-scale划分，因此统计的是既有等价类的存活，不拿跨方案临时GUID字符串差集冒充收益。

本次有两个有学习价值的诊断边界：legacy MixRGB使用`use_clamp`，不能只读取现代Mix的`clamp_result`；单位Mapping的上游
坐标也必须保留`from_instancer`等语义。漏掉这些元数据会产生假证明。The Shed大量坐标通过Reroute/Group连接，直接看第一条
link又会漏掉真实可识别模式；现在复用生产`_shader_source`遍历并可选返回socket，默认生产返回形状不变。

最终headless报告位于 `F:/AiluEngine/TestArtifacts/BlenderImportAnalyzer_20261213/m3/the-shed-final-r2/`。
原场景SHA前后相同；418个实际依赖文件均存在并逐项hash。16个UDIM pattern展开为真实tile文件，pattern本身不是丢失文件。
快照有123源材质、404 image datablocks、1289 bindings、1257个Full required identities，全部计划分辨率2048；Preview没有native
材质bake计划，World仍排除。实际执行次数、passes、cache misses和秒数均未由这些数值推断。

| 单项方案 | 当前受影响identities | 可证明消除下界 | 说明 |
| --- | ---: | ---: | --- |
| 单位Mapping与匹配UV | 993 | 174 | 102源材质匹配模式；79源材质完全解除本方案下的阻塞，剩余类总数1083 |
| 二维纹理图预处理 | 862 | N/A | 候选，需确认多纹理/颜色/UDIM/过滤/mip与UV契约 |
| Partial Channel / Surface Bake | 233 | N/A | 候选，不能仅凭一个通道触发就省略整份bake；shared atlas契约未实现 |
| Normal Strength | 208 | N/A | 候选，`ph_shed_ivy`已有Strength5.0，既有BOX-height强度不能直接当tangent-normal语义 |
| UV Transform | 12 | N/A | 候选，需验证真正的变换与采样契约 |
| Texture Factor | 8 | N/A | 候选；不能看到MULTIPLY就推断另一个操作数是uniform常量 |

这里的174是workload计数下界，不是174次已执行bake或实测CPU收益。显式组合也得到174，不能把它与单项再相加。本样本的
常量Math folding、literal MIX端点和独立显式UV识别没有匹配命中；不应因为demo容易展示而把它们排到实际场景的优先队列。

`shed_brackets_metal`单个源有334个required identities，但其Multiply另一侧是纹理的Separate Color，不是常量因子；
`greenhouse_misc`有216个。它们说明大型机会通常来自共享UV空间的图预处理，而非简单把每个Multiply映射成材质tint。
不过862仍只是候选覆盖，未知/UDIM/其它通道问题可能保留整个bake，不能声称会全部消除。高放大率让“先证明材质函数是否
独立于每个对象的atlas”比减少一个局部节点遍历更值得研究。

时间关联只适配已有collector输出，不新增profiler。旧报告的cold/warm是测量标签，Top10对象名和inclusive scopes没有足够
source/exporter/quality/真实identity证据；本快照因此显示unavailable。多identity batch不均摊给材质，所有batch先验证后才输出
Top10。timing纯Python41项、反事实原生23场景211项、插件CPU2258项及M3 Debug构建通过。最终真实The Shed原生30项通过，
对照两次实际Analyze的Full/Preview counts/opps，并验证原生机会筛选、旧树、源/418依赖/资产/实体不变；两端exit0、状态完整恢复。
图审只针对诊断UI；不代表材质图像parity或生产Full Sync性能验收。

## 可迁移经验

先区分源数据、引用、有效工作项和去重后的执行身份，再讨论优化收益。把诊断接到真实决策分支；记录“为什么第一个失败”与
“还有什么潜在阻塞”，而不是将所有遍历到的节点当成根因。实例化和缓存存在时，必须在全局等价类上计数，不能将局部命中相加。

## 源码索引

- `Tools/Blender/ailu_live_link/material_sync.py`：`_image_source`、`_can_export_direct_uncached`。
- `Tools/Blender/ailu_live_link/material_bake.py`：`_RequiresBakeForObject`、`BakeIdentityKind/Value`、`ReadOnlyAnalysisSnapshot`。
- `Tools/Blender/ailu_live_link/analysis.py`：`MaterialDiagnostic`、`BuildSnapshot`、`Analyze`。
- `Tools/Blender/ailu_live_link/analysis_opportunities.py`：受限proof、atlas反事实与logical identity存活集合。
- `Tools/Blender/ailu_live_link/analysis_timing.py`：严格关联、inclusive batch语义与bounded ranking。
- `Plugins/BlenderLiveLink/{Inc,Src}/LiveLinkControl.*`：staging、验证、只读查询和索引。
- `Test/BlenderLinkValidation/import_analyzer_{m0,m1,report}.py`：原生只读测试与同源报告。

M0–M3已完成限定验收，原始FAIL及driver修复仍保存在ExecPlan progress与F盘artifacts。下一轮转换建议待用户审核，本次不启动实现。
