# The Shed：源材质到烘焙身份的扩增审计与保真优化方案

## 1. 问题与背景

本次只诊断，不修改生产逻辑、材质或原始 blend，不运行 FullSync、Cycles Bake、PNG生产、Editor或渲染验收。用户要求解释原测量的93个源材质为何对应747个烘焙身份，并提出不降低当前材质还原度的方案。M3仍为 IMPLEMENTED / NOT ACCEPTED，不因此进入M4。

输入为磁盘上的 `I:/Downloads/the_shed/the_shed.blend`，SHA256始终为 `fe6294a84839e2225f2d9702a05ff5bc4472ff78743daabbcc60a7a95761c6e1`。当前用户Blender窗口保留，诊断使用独立background进程、禁用autoexec和保存、使用F盘TEMP及原有机器锁；不读取其未保存编辑。四次轻量只读盘点每次约数秒，所有自有子进程正常退出，原文件hash未变。

源码HEAD为 `c7ecc1487f834477b93a334eb9775cba8112740a` 加当前dirty工作区。已核对M0留存 `material_bake.py` 的hash与原运行manifest相符；当前identity核心分支、spatial扫描和atlas策略未变，M1增加的分析cache没有解决这里的身份扩增。

## 2. 实测口径：93与747不是同一层的数量

历史run `78a0856b-e7c0-4130-b8e9-4c899b054f53` 在71.873分钟由用户中止，没有End：

- 93为已经触达的源材质GUID去重数，可关联为87个完成烘焙的源材质名、5个direct材质、1个volume-only材质。
- 747为已经开始的派生bake identity：746个完成批次，加1个正在执行的身份。每个完成批次只有1个材质、2048分辨率；746个 `(source material, object)` 组合没有重复执行。
- 第747批停在 `Ivy_Instance_1.050:color`；其Bark刚完成，下一材质依据槽位与GUID推断为 `ph_shed_ivy`。保留推断等级。
- 这不是全场景总量。当前完整只读盘点：1072个mesh对象，1266个需烘焙的对象材质槽，按现有公式为1248个不同烘焙身份、111个源材质。所有1266个槽都确有面使用，没有发现unused-slot或atlas-promoted导致的额外烘焙。

| 源材质 | 历史已完成批次 | 历史Cycles累计 | 全场当前对象用户 |
| --- | ---: | ---: | ---: |
| `shed_brackets_metal` | 191 | 513.385 s | 334 |
| `greenhouse_misc` | 130 | 504.286 s | 216 |
| `Bark` | 121 | 433.893 s | 201 |
| `ph_shed_ivy` | 120 | 1026.769 s | 201 |

前四项共562/746批。Ivy的两个材质共241批、1460.661s，占完成Cycles计时约48.44%。这些是归属工作量，不是优化后可直接减去的时间；partial checkpoint和最终日志安全行的计时边界存在小差异，不把嵌套范围相加。

## 3. 根因：按对象分裂的规则过于保守，材质表达合同又过窄

当前关键机制可概括为：

```text
material_guid = UUID5(bake_identity(object), source_material_guid)
bake_identity = object_guid                     if 有任意modifier或任意槽spatial
              = mesh_guid + 全槽身份 + scale     otherwise
```

全场1072个对象中，679个走modifier分支，205个走spatial分支，188个走mesh/slots/scale分支；本场景没有两项同时命中的对象。modifier检查只看集合非空，不区分禁用、无输出变化、几何变化是否真的影响该通道。对象任何一个槽的spatial命中，还会拆分其它需bake的材质。

`shed_brackets_metal` 的334个用户都有WeightedNormal，部分还有Bevel/GeometryNodes；`greenhouse_misc` 的216个用户多数有GeometryNodes/Bevel。这些modifier不意味着每个对象都需要一套不同颜色与ARM纹理，但现有key一律分裂。

spatial扫描遍历整棵树和组，不按active Surface的实际可达路径。The Shed的Ivy有一个不在Surface可达图中的Geometry节点，也会触发spatial。不过，Ivy自己仍有ObjectInfo.Random、Noise，而且同对象Bark有真实Object坐标依赖；删除这个死节点命中不能证明Ivy可共享。未使用材质槽和死图像节点属于源码存在的风险，本次未观察到它们增加烘焙批次，不能作为此次收益。

另一个独立原因是AUTO direct只要看到Image.Vector显式连接就报告坐标approximation，即使是 `UV → 恒等Mapping → Image`。Mix等节点也会保守拒绝。因此一些本可直接表达的常规PBR仍进入Cycles。

### 可重复输入与必要对象依赖的区分

历史746个完成批次全部按材质名/对象名关联到当前盘点。source03的精确求值geometry、loop topology、polygon material、corner normals、全部UV、slots、renderUV、scale及texspace分组得到：

| 历史材质 | 当前身份数 | 严格候选组 | 多出的候选身份 |
| --- | ---: | ---: | ---: |
| metal | 191 | 70 | 121 |
| greenhouse | 130 | 7 | 123 |
| Bark | 121 | 78 | 43 |
| ivy | 120 | 77 | 43 |

这是候选查找结果，不是安全合并或节省量。未包含全部orco、任意属性、实际atlas/coverage/margin/tangent采样、源对象随机上下文。Bark与ivy不能仅凭mesh相同复用。两次跨进程对照中各有129个对象只有UVMap hash变化，其余已采集部分一致；未取得数值差，不能称为无害ULP。source01/02最初的embedded node tree名字不唯一，最终source04改用本run唯一tree ID关联；旧文件保留，不用同名tree字典推断节点值。

## 4. 哪些可直传，哪些确有额外计算

### 4.1 已识别的常规PBR候选

124个源材质中，85个当前拒绝原因仅是坐标警告。限定单Principled、有限平坦图、全部Mapping为恒等POINT、实际坐标只取UV后为79个；再保守排除有效额外Principled效果、非opaque alpha、TILED图、多UV未证明一致等情况，剩72个候选，其中70个当前在场景使用，合计171个材质用户对。

例：`Barrel_02`、`CheeseBox_01`、`WoodenTable_03`、`bench_vice_01`、`lubricant_spray`、`metal_tool_chest`。这些候选在历史记录对应53个源材质、93个完成批次、266.493s Cycles工作量。266.493s是原成本归属，不是承诺节省。

实施时可直接保留常量参数与原Base/Normal路径，Roughness/Metallic若来自分离通道则复用已有标量转换，不需要Cycles。必须保留实际源renderUV、sRGB/data解释、FLAT/Linear/REPEAT及Tangent NormalMap的Strength1、UV选择、手性和切线语义。分类器当前返回direct=true也不等于全Principled保真；未覆盖的Coat/Sheen/Anisotropic/Transmission等必须继续拒绝或显式支持。

### 4.2 两个金属大户：有可复用输入，但不是无运算PBR

两者实际图均为恒等Mapping，法线为TANGENT/Strength1，但Base Color是：

```text
base_rgb = sample(diffuse_sRGB, uv) * sample(ARM_NonColor, uv).r
roughness = sample(ARM_NonColor, uv).g
metallic = sample(ARM_NonColor, uv).b
```

Mix Factor确为1、MULTIPLY、clamp_result=false。第二个因子是随UV变化的贴图，不是可放进常量factor的数。现有packet/Standard Lit只有base路径乘常量，不能忽略ARM.R，也不能把它只作为间接光AO处理——源图直接调制albedo，会影响直接光与间接光。

metal三图为2048² RGB16的TILED图，只含1001；实际使用面UV范围约 `[.004318,.995682] × [.004318,.994936]`。greenhouse三图为4096² RGB16普通FILE，使用UV同样落在单位tile内。三图均FLAT/Linear/REPEAT，diffuse sRGB、ARM/normal Non-Color。metal具备单tile显式解析候选条件，但仍需验证边界/mip采样；不能直接把含`<UDIM>`的字符串当普通文件。

离线预乘PNG不能称为严格等价，因为通常 `filter(C*A) != filter(C)*filter(A)`，非线性操作也不与mip/过滤交换。保真优先路线是保留当前bake作为fallback；若要整体直传，需明确增加“两张图独立采样后linear RGB相乘”的小合同，并让所有材质消费者执行同一操作。

### 4.3 Bark与Ivy：不能套用普通路径直传

`Bark` 为Object局部坐标→恒等Mapping→SPHERICAL Gradient→三点LINEAR ColorRamp。Roughness=.74545455、Metallic=0、无Normal。颜色依赖局部几何位置，当前协议不能表达；变换不同不必然要求新图，但局部几何/atlas/coverage不同则不能凭源材质名共用。没有文件路径可直接替代这个程序图。

`ph_shed_ivy` 有ObjectInfo.Random、3D normalized Noise、POWER2.5、无clamp MapRange、OVERLAY和非中性HSV；Normal Strength=5，另有Principled/Translucent的.24混合及图像Alpha驱动Transparent。它需要保留对象随机、空间变化、normal及closure语义，当前普通PBR字段不能完整表达。

还发现需先核查的保真风险：ChannelGraph对OBJECT_INFO仅通用复制节点，临时 `AiluBakeObject` 只复制mesh/world matrix，未发现显式保留源Random身份。历史120个Ivy color输出只有73种PNG SHA，最大相同导出geometry组46个对象的color PNG完全相同。输出重复是事实，源Random上下文正确性尚未验证；不能用可能丢失随机差异的输出作为安全共享证明。本次没有运行源Random渲染，保留SOURCE_RANDOM_UNVERIFIED。

## 5. 优化方案与工程权衡

按可验证收益与实现风险推进，均为方案，尚未实施：

1. **精确识别UV透传与恒等Mapping，先落地72候选白名单。** 用有上下文的可达socket图替代“一连Vector就拒绝”，保留严格输入/采样/额外效果检查；标量通道继续正确提取和共享。不强制DIRECT，不删节点、不改原材质，不降低2048。
2. **UV-only对象做通道计划及证据支持的会话内复用。** 对两组金属先保留颜色的必要原生计算，复用原Normal与ARM通道转换；几何求值仍逐对象正确执行，bake key按实际通道输入/geometry/UV/atlas等证据划分。不能仅删modifier条件或按材质名缓存。混合spatial atlas对象暂留原路，不为提速悄悄绑定原UV贴图到新atlas。
3. **若收益需要，单独实现有限base modulation合同。** 让diffuse与ARM.R独立采样后在linear域相乘，ARM.G/B可按明确swizzle采样或仍用共享标量图。Texture身份包含源版本、colorspace、swizzle、采样/import设置，不含无关object GUID。Material文档/依赖/Residency/保存、raster、CPU材质适配、GPU scene/PathTrace、Cook与capture必须同步；旧receiver/不支持路径保留bake。完成后两组材质才有从逐对象生产转为共享源参数/路径的依据。不是通用节点解释器，也不是本次立即扩展Shader。
4. **Ivy先验证源对象上下文，再谈去重。** 选同geometry但不同ObjectInfo.Random的两个对象，建立源图与导出结果的独立数值/图像oracle；保留alpha、double-side、透光/normal强度。随后把真正独立的常量、ARM/normal等通道与依赖随机/位置的通道分开。不要以46个相同PNG为理由固化潜在保真缺陷。

“每材质在完整UV域烘焙一张图”可另作有条件实验，但不能直接当成无损方案；coverage、padding、UV重叠、derivative/LOD和过滤都可能改变。当前不采用未验证的预乘PNG、全场关闭bake、统一源材质GUID、降低分辨率或关闭必要持久化/更新。

## 6. 验证方案与收益证据等级

本次已确认历史计数/耗时、当前实际节点参数、使用槽/UV范围、求值输入重复候选和源码机制；未证明任何优化后的画面或耗时。没有生产代码变更，所以无需编译。不是一次新的整景性能测试。

实现前可按三个小cohort独立验收：普通PBR白名单；AO调制的metal/greenhouse；同geometry不同随机的Ivy。保持原图/源分辨率/原2048 bake fallback，检查全部material slots、source UV、坐标/normal、alpha与正反面；使用真实Engine GBuffer和Final、实际对象覆盖、固定相机及多连续frame，并检查ray/CPU消费者能力。M3已发现的帧稳定性问题须独立处理，不能抬高噪声阈值借机通过。

性能硬计数应包括unique源材质/整材质身份/各通道输入身份、Cycles pass与像素、源/生成贴图数量、cache hit、decode/mip次数、实际保存与内存峰值。先检验预期工作量下降，再做同条件重复wall对照；原历史266s或1018s不能直接作为未来节省值。FullSync End、保存重开、失败恢复及原文件hash继续保留。

## 7. 可迁移经验

- 身份数量是数据流设计的结果。先区分source、object-dependent evaluation、prepared atlas、channel output，不能用一种GUID承担全部缓存键。
- modifier有无、节点类型出现、源材质相同都不能单独证明输出差异或等价。证明应针对实际可达输入、求值网格、UV和采样合同。
- 不支持的“一次简单贴图乘法”叠加过宽的对象身份规则，会把本来共享的PBR输入变成数百套离线纹理生产。
- 相同输出也可能来自遗漏输入。优化去重前先确认对象上下文正确，避免以错误结果的稳定性作为缓存依据。

## 8. 源码与证据索引

- `Tools/Blender/ailu_live_link/material_bake.py`：material_guid、_RequiresBakeForObject、_tree_uses_spatial_coordinates、_bake_identity、prepared_mesh、ChannelGraph.output、_export_materials。
- `Tools/Blender/ailu_live_link/material_sync.py`：_image_source、_constant_input、_can_export_direct_uncached、_export_scalar_texture、send_object_materials。
- `Engine/Res/Shaders/hlsl/standard_lit_common.hlsli`：原base path×factor、固定UV/roughness/metallic/normal采样。
- `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp`：实际packet消费、纹理usage与材质保存。
- `Test/BlenderLinkValidation/shed_bake_audit.py`：只读节点图、唯一tree引用、eval mesh/UV/used-slot/texspace审计。
- 证据根 `F:/AiluEngine/TestArtifacts/blp-audit-20261213/`：`audit-findings.json`汇总；`source04/summary.json`、`audit.json`、`audit_script.py`为最终盘点/精确脚本；`history01/history_summary.json`、`bake_batches.json`为747口径和逐批join；`analysis01/identity_join_analysis.json`明确绑定source03候选分组；`analysis-direct/material-patterns.json`为72完整名单/逐项排除；`history01/ivy_color_hash_check.json`为输出重复与Random未验证证据；`final-cleanup.json`核对原文件、生产源码hash和自有进程退出。

该报告是诊断和待验证方案，不改变现有架构事实或里程碑验收状态。
