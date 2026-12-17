# Blender Mesh 的批量解包与直接填充

## 问题与背景

`PS16-06/shed-repeat` 的 Debug 原生观测中，Mesh upsert 累计48.627s，其中解包11.232s、派生数据25.295s。
这些是inclusive wall，区间有嵌套，不能相加。用户要求保持既有协议，优先批量解包与减少拷贝，数值校验可配置且默认关闭；本轮不再修改BVH。

生产者已经发送连续的小端SoA字节：76B头后是position/normal/tangent/UV四块float32，顶点合计48B；
随后每个submesh发送material slot、index count及uint32索引。坐标/UV/切线约定已在Blender转换，不需要接收端重新转换。
旧接收端仍为每个float拼接四字节、检查有限值、emplace临时HeapVector，再由Mesh逐元素转入OwnedHeapVector。
传入`std::move`没有消除不同allocator容器之间的实际搬运，之后VB/IB还要建立独立拥有的CPU backing。

## 实现与性能原理

新增LiveLinkMesh::PayloadView只解析标量头，保存属性/indices的只读byte spans，不构造大型临时属性数组。
包长度、顶点/submesh数量上限、完整三角形、总索引数及尾部检查始终执行；不把未经验证的偏移交给Engine。
Mesh::CreateFromStreams先构造Mesh及其最终owner数组，然后按流批量复制，直接将索引复制进最终submesh数组。
这样将`wire → Plugin临时数组 → Mesh数组 → VB/IB backing`缩短为`wire → Mesh数组 → VB/IB backing`。
复制仍需内存带宽，vector resize也仍构造元素；本改动不声称零拷贝或消除所有内存写入。

Vector2/3/4有非平凡赋值，不能把packet强转成typed数组后假定对象寿命成立。入口用编译期断言约束小端、IEEE float32、
standard layout、成员偏移与精确大小，再向已构造对象的明确浮点表示复制字节；不对任意类型提供通用representation复制接口。
packet可非对齐，借用只持续到当前Apply结束，Mesh/VB/IB不保存packet指针。

`AILU_BLENDER_LIVE_LINK_VALIDATE_MESH_DATA=1`在Plugin加载时启用完整有限值与索引范围扫描；未设置或其他值为关闭。
RPC persistence状态公开`mesh_data_validation`，加载日志也记录开关。关闭完整扫描适用于可信生产者，要求其提供有效有限的几何值。
Engine在原有submesh bounds遍历中仍融合索引范围保护，防止解引用越界；这是必需访问保护，不是额外完整扫描。
cache命中的相同字节已有同配置入库证明，无须再扫描；stale revision、材质slot、共享cache、发布及保存规则沿用。

VB/IB已有独立CPU backing与异步版本/快照寿命。直接借用Mesh内存会要求新所有权协议，互持Mesh引用又可能形成循环，
因此保留这一次必要拷贝。BVH仍在原时机创建并重排IB；其他导入器的CreateFromData路径不变。

## 验证与证据等级

证据目录：`F:/AiluEngine/TestArtifacts/PS16-08/`。以下均在用户“全部完成后停止先别测试”新指令之前完成：

- build-debug定向构建PASS，正常codegen仅更新Mesh.gen.h的源行号宏，未手改生成文件；Engine/Editor/Test DLL SHA256一致。
- BlenderMeshPayloadSmoke PASS1348 checks：独立手工线包、未对齐、所有截断、计数/长度/尾部、默认关闭/strict开启及失败输出不变。
- BlenderMeshCacheSmoke PASS：相同字节身份、碰撞、slot、弱寿命、容量与失效候选回归。
- BlenderMeshIngestSmoke PASS67 checks：独立offscreen小fixture，源包覆盖/释放后Mesh和VB/IB backing仍正确，
  新/旧入口的属性、索引、bounds、TriangleData/BVH一致，非法索引始终拒绝，资源GPU-ready与owner正确。
  该证据不是GPU readback、图像或全场景视觉验收。

parser诊断每个sample解包4096顶点16次，五次交替测量：默认关闭扫描中位0.054ms，strict中位35.551ms。
这里只测view解析与数值扫描，不包含Mesh分配、复制、bounds、BVH、GPU上传，也没有旧逐元素入口的同进程参考；
不能将该比例换算成原11.232s或整场景收益。

用户随后明确要求完成实现后暂停测试。后续不再构建、运行smoke、启动Editor/Blender或采集native数据；
原生预览复测未开始，当前部署的整体收益未测，20s目标仍OPEN。World后续收紧识别条件的验证状态见对应性能笔记。

### 2026-12-16 恢复测试：包含用户后续BVH懒构建改动

用户再次授权“运行测试，已修改bvh懒构建”。`PS16-09` 当前源码定向build-debug通过，parser1348、缓存、
BVH827、heap/artifact41、Mesh内存88、offscreen ingest67通过；SceneInvalidation原148项后补Job派发分支覆盖，最终152项通过。
新增测试使用两个Job worker和两个不同待构建Mesh，覆盖共享去重、禁用跳过和重复Ensure幂等；Wait允许调用者协助，未证明同时执行。

The Shed原生preview-only测试PASS，首次preview_ready118.9206s，原PS16-06/shed-repeat162.8546s，单次观测减少43.9340s（27.0%）。
源/依赖/配置、消息计数和几何字节一致；Editor/Blender exit0、配置恢复、源不变、D3D error0。
本次从仓库加载addon operator，旧组来自已安装目录；核验全部Python模块，只有world_sync.py内容改变。
当前还包含用户的BVHBuilder/Renderer/JobSystem/懒构建修改，不能将全部差值归因于批量解包，更不是稳定Release收益。
84项预览纹理失败保持，292项原图不等待；run审计PASS不是完整源视觉通过。

Mesh upsert48.627→18.570s，decode scope11.232s→2.815ms；新decode只处理view/metadata，可选扫描关闭，
实际批量分配复制计入CreateFromStreams（13.484s，含11.636s BVH），不可将2.815ms当作全部解包/复制成本。
`live_link.mesh_payload_view`单独记录标量头/区间解析。

发现LiveLink UpsertMesh默认build_derived_data仍为true，CreateFromStreams保留显式参数契约，因此本轮仍有476次构建。
普通Apply懒构建的CPU/Job派发测试通过，但不能用这轮native证明LiveLink已跳过BVH；未在测试任务中擅自修改创建策略。
软件光追首次切换的GPU索引同步/图像未单独验收。
World直传也未命中The Shed：World18.766s、world_cycles_exports=1，实际是HDR+旋转/强度的节点组封装，见World笔记。
剩余native热点为render_frame44.563s/2789帧（调用线程累计wall，非GPU busy）、source hash16.882s/796次、
trim12.043s、Mesh18.570s（含BVH11.636s）、World18.766s，互有嵌套/跨进程重叠，不能相加。
完整结果与来源hash见`PS16-09/comparison.json`；20s/P2仍OPEN。

### 闭合LiveLink主动BVH缺口后的验证

用户要求修复两个缺口后，UpsertMesh移除build_derived_data私有参数，普通/prototype/合并网格统一传false给CreateFromStreams。
不改变Engine通用factory的显式构建契约；Renderer/Scene的软件光追需求和debug消费者仍可按需构建。
offscreen fixture补充“源包已释放 → 构建派生数据 → 同步重排IB”顺序，验证Mesh修订、VB/IB wrapper不变、
IB upload revision推进/ready，以及新旧入口最终indices/derived/GPU backing一致，当前105项通过。
这仍不是软件光追完整图像验收，但闭合了已存在GPU buffers时的延迟构建/上传回归。

用户先因另一会话glTF拓展暂停构建，后明确恢复并豁免glTF测试。重新核对Mesh/API未冲突，`PS16-11/build.log`定向Debug构建PASS，
parser1348、SceneInvalidation152、offscreen ingest105通过；未运行glTF测试。World复用相同源码hash的PS16-10合成35项证据。

The Shed preview-only原生PASS：118.9206→93.8917s，单次观测减少25.0289s（21.0%）；本机Debug，其他会话glTF代码也已合入Engine，
不把差值当作隔离机制收益或稳定Release结论。源/全部依赖、配置、消息数、几何字节一致，退出/恢复/源不变通过，D3D error0。
Mesh upsert18.570→7.443s，CreateFromStreams13.484→1.950s；Mesh BVH scope从476次/11.636s变为0次，
本轮也没有scene.ensure_software_rt_bvh需求。该零构建结论只针对当前预览配置，不表示软件光追模式永远不建BVH。
World同时从18.766→0.252s且direct命中/cycles0，详见World笔记；区间嵌套/跨进程重叠，不能将局部减少量相加推导就绪收益。
84项预览纹理失败保持、292项原图不等待；未将审计PASS当作全源视觉验收。20s目标仍OPEN。
实际来源/二进制/证据SHA256与比较见`F:/AiluEngine/TestArtifacts/PS16-11/comparison.json`。

### 闭合LiveLink主动BVH缺口后的验证

用户要求修复两个缺口后，UpsertMesh移除build_derived_data私有参数，普通/prototype/合并网格统一传false给CreateFromStreams。
不改变Engine通用factory的显式构建契约；Renderer/Scene的软件光追需求和debug消费者仍可按需构建。
offscreen fixture补充“源包已释放 → 构建派生数据 → 同步重排IB”顺序，验证Mesh修订、VB/IB wrapper不变、
IB upload revision推进/ready，以及新旧入口最终indices/derived/GPU backing一致，当前105项通过。
这仍不是软件光追完整图像验收，但闭合了已存在GPU buffers时的延迟构建/上传回归。

用户先因另一会话glTF拓展暂停构建，后明确恢复并豁免glTF测试。重新核对Mesh/API未冲突，`PS16-11/build.log`定向Debug构建PASS，
parser1348、SceneInvalidation152、offscreen ingest105通过；未运行glTF测试。World复用相同源码hash的PS16-10合成35项证据。

The Shed preview-only原生PASS：118.9206→93.8917s，单次观测减少25.0289s（21.0%）；本机Debug，其他会话glTF代码也已合入Engine，
不把差值当作隔离机制收益或稳定Release结论。源/全部依赖、配置、消息数、几何字节一致，退出/恢复/源不变通过，D3D error0。
Mesh upsert18.570→7.443s，CreateFromStreams13.484→1.950s；Mesh BVH scope从476次/11.636s变为0次，
本轮也没有scene.ensure_software_rt_bvh需求。该零构建结论只针对当前预览配置，不表示软件光追模式永远不建BVH。
World同时从18.766→0.252s且direct命中/cycles0，详见World笔记；区间嵌套/跨进程重叠，不能将局部减少量相加推导就绪收益。
84项预览纹理失败保持、292项原图不等待；未将审计PASS当作全源视觉验收。20s目标仍OPEN。
实际来源/二进制/证据SHA256与比较见`F:/AiluEngine/TestArtifacts/PS16-11/comparison.json`。

## 另行静态分析：render_frame 的含义

既有47.847s覆盖2574次RenderPipeline::Render调用，平均18.59ms，最大444.33ms；是调用线程inclusive wall，非GPU busy。
它包含帧槽/帧credit准备、延迟资源回收、相机与剔除任务及等待、RenderGraph记录和命令提交，部分UI任务也在其中等待。
Present、UpdateResources（含trim）、UpdateScenes、RenderEditor、EndFrame是独立外层区间。
VSync开启不能据此将整个47.847s归为Present；现有数据没有细分CPU工作与等待，暂不优化该路径。
后续诊断应拆分ReserveSubmissionFrame/NewFrame、PrepareFrameViews/Cull Wait、视图/graph记录、UI Wait与提交，复用submission trace。

## 可迁移经验与源码索引

先辨认线上的实际数据布局，再决定是否需要逐元素转换；连续且已转换的数据应尽量直接填入最终拥有者。
`std::move`只是请求转移，跨allocator/owner时仍可能逐元素搬运。减少副本也必须保留异步消费者的独立寿命。
按结构安全检查、可选完整值扫描、既有遍历中的必要访问保护区分成本，避免重复扫大数组。

- Plugins/BlenderLiveLink/Inc/LiveLinkMeshPayload.h：PayloadView、DecodePayload、ValidateData。
- Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp：UpsertMesh；BlenderLiveLinkPlugin.cpp：加载开关。
- Engine/Inc/Render/Mesh.h、Engine/Src/Render/Mesh.cpp：CreateFromStreams。
- Test/BlenderMeshPayloadSmoke.cpp、Test/BlenderMeshIngestSmoke.cpp：独立协议与拥有者/寿命检查。
- Engine/Src/Framework/Common/Application.cpp、Engine/Src/Render/RenderPipeline.cpp：render_frame边界。
