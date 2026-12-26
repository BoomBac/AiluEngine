# M4 子阶段：渐进纹理预览

> 最新交接（2026-12-26）：[HANDOFF-shading-20261226.md](HANDOFF-shading-20261226.md)。用户当前要求文档，实施/构建/测试暂停。
> 新任务为整体偏亮与墙面差异，当前细化计划 [m2-shading-parity.md](m2-shading-parity.md)；旧m2中的17.98s/220checks仅属前一轮版本。
> 当前源码已有后续Filmic/AO/UDIM实现，但发行/安装副本落后，分因素GPU对照FAIL，当前版本视觉与20s未验收。先读交接，不自动执行存储的提示词。

## Purpose / Scope

2026-12-15用户授权开始优化，目标20秒内完整几何可操作、512px预览纹理就绪并呈现首帧；原图后台补齐。
本目录属于仍OPEN的M4，阶段结果不替代完整质量、离线保存或完整源视觉验收。

## Non-goals

不实现通用逐mip residency/虚拟纹理；不做R8；不修改Full Transfer的质量、默认烘焙分辨率或源blend。
不以提前发End、关闭渲染、无界并发或静默丢失材质完成20秒目标。

## Architecture Constraints

复用AssetLoader拥有的TaskGroup及现有owner/fence；worker只处理不可变文件、设置、proof及CPU artifact。
CPU准备按并发和估算在途字节双重限制，完成而未消费的artifact继续占额度，未知/超限有明确失败。
512px先为独立真实小资源；完整图GPU就绪后经同GUID版本/依赖规则升级，旧快照沿原生命周期退休。
snapshot、mount、源内容和资产revision改变时拒绝过期结果。升级失败保留preview并报告；Save Assets不得误存preview为原图。

## Baseline / Target Outcome

用户于 2026-12-16 确认旧 94.006s 基线来自另一台机器，不再用于当前性能比较。本轮 `PS16-02/s/scene_0` 作为当前机器基线。
计时含录制依赖hash/复制，约1.655GB材质源文件夹在producer timer内；额外成本必须单独测量，不能从raw wall直接扣除。
目标分开记录preview-ready首帧与full-resolution-ready，20s为目标不是既成收益。

## Relevant Files

Engine Assets TextureImporter/AssetLoader/AssetSystem；Plugins/BlenderLiveLink的Session、Persistence、Plugin tick；既有performance runner和原生验证。

## Milestone Overview / Current Milestone

M4-P1（已通过受控 fixture 门槛）：CPU预览解码、有界external prepare、Live Link逐阶段绑定和保存门禁，定向CPU/原生小场景验收。
M4-P2（当前）：复测The Shed、真实首帧与原图升级、按实测剩余瓶颈推进20秒。仅加载本README、progress和当前milestone。

最新小步（2026-12-24）已完成通道/UV 与限定 dust 透明发光修复、安装副本更新及 Shot_01 同投影对照：
runtime/capture 220 checks 通过，白色悬浮实体颗粒消除；完整画面仍有亮度/墙面差异，Filmic、首UDIM tile及其他预览近似保持开放。
独立新进程计时 SHP24-t01=20.802427s、SHP24-t02=17.980918s，失败0/待绑定0、原图378项未等待。
最新一次达到20s数值门槛，首轮超标保留，不声称稳定20s。完整M4/全源视觉仍OPEN；以progress最后记录和m2顶部为当前状态，以下为历史过程。

当前用户关注点已收窄为预览就绪速度：不重采完整录制对照，不等待后台原图完成。整数RGBA8区域过滤已通过CPU与原生小步验证，
本机单次预览观测由`PS16-04/light`的198.461s降至`PS16-05/shed`的144.243s，20s目标仍未达到。
后续继续处理预览临界路径，后台机制维持现状；本次区域核与原TRIANGLE权重不同，具体语义和证据见 progress、m2和性能笔记。
后续驻留观察优化在`PS16-06/shed-repeat`中将trim累计26.280s降到14.973s，但整体preview_ready为162.855s，未观察到整链路提速。
首轮RPC超时FAIL保留，同二进制复测PASS；最新部署观测与144.243s历史参考都保留。下一候选是Mesh/BVH临时空间复用，尚未实施。
随后已实现BVH临时空间复用：`PS16-07` Debug、827项BVH检查与106项CPU消费者检查PASS；native被其他任务Editor阻挡。
用户要求保留该Editor、先汇报测试与热点；本轮不再开始优化。当前BVH部署整体耗时未测，162.855s仅为BVH前参考；P2/20s仍OPEN。
随后用户授权Mesh批量解包/减少拷贝（保持协议，完整数值校验默认关闭）及World简单图直接转换，BVH与渲染路径不再改变。
Mesh与配置已实现，World简单图转换及保守回退已实现；PS16-08中门禁前Debug/parser1348/offscreen67/cache通过，World早期合成10项通过。
最新用户要求：全部实现完成后停止，测试等待命令。后续只做静态收尾，不启动构建或程序；最终World收紧条件及整体预览收益待验证。
用户后续已恢复测试并说明BVH懒构建已修改。PS16-09定向构建/CPU/offscreen/World合成通过，原生preview-ready118.921s，
原162.855s单次参考减少27.0%，20s仍OPEN。确认LiveLink显式factory仍构建476次BVH，World因HDR旋转/强度的组封装仍回退烘焙；
测试与缺口定位已收尾，未自动开始这两项后续优化。以progress最后记录为最新状态。
随后按用户要求完成两项修复并在暂停glTF并行构建后恢复验证：PS16-11构建与定向回归通过，
真实The Shed导入期Mesh BVH=0，World direct=1/cycles=0，preview-ready93.892s（前118.921s，单次减少21.0%）。
用户豁免glTF测试；未等待后台升级，84纹理预览失败保持。两项缺口小步已验收，P2/20s仍OPEN，详见progress最后记录。
随后按用户要求补齐 worker 内部分段与三类排队统计，PS16-12 定向 Debug 和 7 张实际纹理共 63 次 CPU 局部测试通过。
解码/双 SHA/缩图分别占样本 worker 时间约 55%/27%/15%；4K 估算超普通额度，样本批量只准入 1 个任务，pool 等待很小。
未修改预算或再跑整场景；93.892s 仍为 PS16-11 native 观测。完整结果见 progress 最后记录及 texture-worker-timings 性能笔记。
随后用户授权继续核实内存并优化准入：PS16-13完成整数WIC估算、768MiB有界预览预算及Ready实际容量计费，原图/混合预算仍256MiB。
Debug与局部回归、91次真实纹理准备通过；两worker批次中位约5.05s，初始准入两张4K加一小图，Ready保留不再阻挡排空。
实际批次private增量约368MiB（旧约150MiB），为有界内存换并行，不是降低进程峰值。四worker耗时有噪声，整场景新部署未复测。
性能机制及约束见 `2026-12-16-blender-preview-memory-admission.md`，最新native仍93.892s，P2/20s仍OPEN。
随后实现首次冷全量预览免SHA和驻留观察合批：资源继续发布，普通扫描在preview_ready后合并处理；稳定租约/结构检查与sRGB语义保留。
后续增量/重同步/原图仍使用严格证明，未验证源不能保存。用户最后要求实现即可不测试，本轮未构建/运行，实际收益未知。
当前停止点见progress最后记录和 `2026-12-16-blender-first-sync-maintenance.md`，不自动继续测试。

## Global Rules / Known Follow-ups

最新用户指定的大EXR估算/公平优化已验收：独立CPU峰值测量后，实测范围4K预留收窄为372–377MiB，预算不变；
仅约束后发preview的四次绕过保证已通过混合原图回归。EX16-n02真实preview_ready17.916394s、失败0，前18.630750s。
CPU四图批次中位1.406→0.841s，同时private峰值545–548→785–786MiB；不得把降低估算描述成降低真实峰值。
原图378项未等完成；指定小步完成，完整M4仍OPEN，详细证据见progress最后记录和exr-workspace-admission性能笔记。

2026-12-16最新验收：84张失败EXR全部DWAA，TinyEXR头部不支持所致，已改OpenEXR静态解码。
Debug、实际84图原图/512preview CPU回归和既有纹理回归通过；`EX16-n01/s/scene_0`真实preview_ready18.630750s、失败0。
原图378项未等完成；单次owner状态观测不替代GPU像素/稳定性能/全质量验收。此修复小步完成，完整M4保持OPEN；详见progress最后记录。

保留全部dirty/staged工作；集中build-debug一次，失败仅窄修重编；产物写 `F:/AiluEngine/TestArtifacts/` 下新的任务目录，最近为 `PS16-13/`。
历史EXR缺图不能当性能收益，最新84图已修复；GPU首帧使用既有render-frame-validation流程。Full M4、R8、逐mip streaming仍独立。

## Resume Protocol

读本文件、progress、当前m2，核对agent ownership/源码状态及最后报告；先收尾当前门槛再进入下一阶段。
