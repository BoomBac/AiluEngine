# Progress — Cross-Backend Light Transport

## Current Milestone

当前[CPU Jobs / 异步 Surfel / 实时进度补充](followup-async-cpu-tracing/README.md)已实现并完成自动验证：最终完整 Debug、24项 Jobs、
旧串行与真实 Feature 生命周期回归、32点×16,384 spp 隔离 Editor 实时进度/帧推进均通过；未做原生视觉验收。
细节与当前门禁见该目录 progress/m1。D48：用户要求 Jobs 加速与提交后完成通知；D49：用户补充实时进度条，复用全局 EditorProgressService。

M7后的[LT-L005生成环境支持补充](l005-results.md)已实现/验证，**LT-L005生成快照支持已关闭**。
按D45/D46显式同步owner-thread读取实际latlong/procedural/fallback cube到自有CPU快照；不新增每帧readback/常驻cache，CPU高级玻璃范围排除不变。
当前Debug、108项CPU边界、55,752项光照回归、103项真实GPU检查通过，D3D验证错误0；M7最终独立验收/归档仍待完成。
原M7下述检查点保留为历史结果，不能覆盖本次新代码；新增实现由`LightTransport_L005_20261127_01/`独立证据覆盖。

原M7 — Final Architecture, Capability and Usage Audit检查点：修订范围下的审计与操作交付已完成，待独立验收；计划未归档。
2026-11-27用户明确将C剩余项记录为已知限制、放行Gate C并继续M7（D42）；高级玻璃材质CPU无需支持（D43）。
M6 C记为User released with known limitations，LT-L004/LT-L006/LT-L007保留；CPU高级玻璃/MNEE明确排除为LT-L008，不关闭LT-001。
M7未新增算法代码：26文件依赖/资源声明及独立ownership/GPU-hook/package审计完成，当前Debug通过；
50个源码与230个shader输入hash无漂移，复用已通过的13组CPU/Engine、21shader、strict package与Compute数值结果。
结果和实际能力入口见[m7-results.md](m7-results.md)、[m7-usage-and-capabilities.md](m7-usage-and-capabilities.md)；不宣称完整三端高级材质对等。

以下保留M6实施/验收与类型整理的历史观察，其当时的未放行状态由D42覆盖，原测试结果不变。
2026-11-27按用户要求统一共享算法及CPU入口的`float2/float3/uint`命名，ShaderInterop与LightTransport共用`ShaderInteropTypes.h`。
此次类型整理的Debug、13组CPU/Engine、21shader、strict package和Compute数值回归通过；不改变C验收状态或既有限制。
本轮C：49项CPU解析/路径、13项真实Engine提取、24项BSDF Compute、256项高级路径CPU/Compute及RNG/scatter精确对照通过；
完整Debug、8组CPU和3组Engine回归、21shader、strict package、旧Compute、5组冻结B的生产HDR/guide对照通过。
DXR仍不支持；[LT-L006](known-limitations.md)记录负行列式实例GPU法线约定缺口，新StandardSurface提取明确拒绝，旧reference不变。
结果详见[m6-c-results.md](m6-c-results.md)；这些事实不构成完整三端/全场景验收，D38不豁免C/M7。
2026-11-27用户明确“这几项先记录为已知限制，放行 Gate B，继续 M6 的 C 阶段”：D38将B记为User released with known limitations。
LT-L003/LT-L004/LT-L005继续Open；B的Fail/NotSupported不改为Pass，不豁免C/M7独立门禁。
2026-11-27续接验证：完整Debug、55,752项CPU光源/环境、80项真实资产提取、旧CPU回归、21shader、package与Compute数值通过；
native cube 12标量超出原0.002阈值（max_abs=0.005553841591），CDF通过；本机GTX1050/UHD630的DXR tier均为0。
实际证据与环境资源缺口见[m6-b-results.md](m6-b-results.md)，本轮没有新增豁免。
2026-11-27用户明确“这两项先记录为已知限制，放行 Gate A，继续 M6 的 B 阶段”：Gate A为User released with known limitations。
LT-L001/LT-L002继续Open，原始失败/unsupported数值及CPU拒绝边界保留；D35不豁免B/C的独立门禁。
2026-11-26用户恢复执行本计划，开始M6；先完成Gate A的独立门禁，再进入B/C。
M5仍为User released with known defect；用户“放行，记录下这个缺陷”的D32仅解除M5推进阻塞，LT-001仍Open，测试未全通过。
M0–M4 编译和 CPU 数值门禁通过；这些阶段的 GPU 图像及硬件 DXR 验收按此前用户明确豁免，历史结果保持未验证。
用户已于2026-11-26确认“M4通过”，随后恢复M5；最新M5放行决定D32覆盖此前必须先修复该缺陷才推进的要求，不改变测试事实。

历史M0–M5初始基线为 `master @ a1755bf8a63ee8af6bc62396a028971586c1a458`；
M6最初续接基线为 `master @ b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`，当时工作区干净；本次B续接已有A/B未提交修改，全部保留。
完整 M0 证据与续接要求见 [m0-results.md](m0-results.md)。

## Progress

| Milestone | 状态 | 验收证据 |
|---|---|---|
| M0 | Passed with explicit waiver | [m0-results.md](m0-results.md)：编译/CPU/package 通过；GPU 图像及硬件 DXR 未验证、用户豁免 |
| M1 | Passed with explicit waiver | [m1-results.md](m1-results.md)：Debug/CPU/package/29项Compute数值/21 shader编译通过；GPU图像和硬件DXR未验证 |
| M2 | Passed with explicit waiver | [m2-results.md](m2-results.md)：Debug、12k独立oracle、真实ECS snapshot、严格profile/normal/UV/GUID/ownership通过 |
| M3 | Passed with explicit waiver | [m3-results.md](m3-results.md)：Debug、共享HLSL、21shader、55CPU checks、8seed收敛与独立finite MIS oracle通过 |
| M4 | User accepted with explicit waiver / Stopped | 用户确认“M4通过”；[m4-results.md](m4-results.md)：Debug、26项CPU、真实Placement/Feature、32点×4096spp Editor命令通过；[操作指南](m4-editor-guide.md) |
| M5 | User released with known defect | D32用户明确放行；[LT-001](known-defects.md)仍Open；896样本三端/色溢、实际OIDN通过，生产MNEE失败及未运行项保留 |
| M6 | Gate A/B/C user released with known limitations | D35/D38/D42放行；原Fail/NotSupported/Not Run及LT-L001–007保留；[C结果](m6-c-results.md) |
| M7 | Scoped audit/usage delivered; awaiting acceptance | D43排除CPU高级玻璃/MNEE；Debug、hash复用与边界审计通过，GPU高级路径保留；[M7结果](m7-results.md) |

## Decision Log

| ID | 决策 | 原因 / 约束 |
|---|---|---|
| D01 | 光传输共享源码，场景访问和 traversal 分开 | 同一算法三端执行，适配各自内存和指令模型 |
| D02 | CPU 首版单层静态 world-space BVH | 降低参考实现复杂度，复用 BVHBuilder |
| D03 | M4 为 Surfel 参考填充 checkpoint | 不阻塞当前 GI 研究 |
| D04 | CPU 不属于 RHI；场景使用不可变快照 | 无 GPU 独立测试，资源生命周期明确 |
| D05 | 单次间接定义为接收点之后恰好一次其他表面散射 | 避免与 Deferred 直接光重复；区别现有 max_depth 语义 |
| D06 | 不改变已有 GPU feature；高级 CPU 能力分期 | 保持可用 baseline；显式 profile，不静默降级 |
| D07 | 不改变 Placement 和 Reconstruction | 固定点集隔离变量，消费已有接口 |
| D08 | 使用本地 `a1755bf8` 作为实际基线 | 已有 CPU Placement/Deferred 集成，保留现状；GPU transport 相对计划参考无差异 |
| D09 | M0 未验收前不进入 M1 | 本机实际查询所有 DXR tier 为 0；未取得 README §4.2.11 要求的明确阶段豁免 |
| D10 | 本轮只推进到 M4 验收通过后停止 | 用户本轮指令；M5 不属于自动执行范围 |
| D11 | tiny probe 只作为编译/package 层证据 | C++/HLSL 单份类型/函数成功不能代替 GPU 数值执行、HDR 图像或 DXR 验收 |
| D12 | 用户明确豁免本轮 M0–M4 的硬件 DXR 和 GPU 图像门禁 | 2026-11-26 用户指令；这些项目统一记为未验证，编译及 CPU 数值测试仍必须通过；M4 后停止 |
| D13 | M3 单样本 orchestration 位于同源 HLSL；CPU 只做验证、适配和 double 累计 | 不以共享几条公式替代完整单源算法；GPU full path loop 待后续阶段 |
| D14 | CPU 参考显式区分 Lambert fixture 与实际 opaque GGX；环境由请求指定常量 | 不将实际材质静默降级；uniform 灯光 profile 不宣称 GPU power/CDF/高级能力对等 |
| D15 | M4 只填充既有 Debug64B/runtime48B 数据，不实现 Deferred 重建 | 实际 `SampleSurfelIrradiance` 是返回 false 的 user-owned hook；buffer 绑定不等于已有重建 |
| D16 | M4 以同点集的三种显式填充与事务发布为 checkpoint，来源和设置留在 CPU | 不变更 GPU64B/48B layout、不伪造 manual sample count、不按帧计算；超过总预算明确拒绝 |
| D17 | M4 验收后停止，等待人工原生输入和视觉验证 | 用户本轮明确上限；M5 未加载/未执行，不能自动推进 |
| D18 | 2026-11-26 用户明确确认“M4通过”，记录人工验收完成，继续停止 | 未提供新增逐项 DXR/图像证据，D12 未验证项保留；M5 仍需另行指令 |
| D19 | 用户恢复执行，进入 M5；D12 豁免不自动扩展 | M5 必须单独记录 GPU/DXR 门禁；缺硬件不伪称通过 |
| D20 | CPU/GPU 共用一个基础 path loop，高级 GPU 能力保留编译期 hooks | 保留 terminal segment、coverage、medium、MNEE、roulette 与 guide 语义；不复制 CPU 循环 |
| D21 | Direct/Full 使用 synthetic unit-BSDF receiver，Single 保留 M3 入口 | 保持辐照度单位、真实表面散射预算及 direct/indirect 分类；M3 RNG 不变 |
| D22 | 独立 native harness 冻结资源、相机、时间和实际 sample index | 对同一生产 Compute/BVH 路径比较冻结旧 shader 与新 shader；只增加 owner-thread 只读 seed diagnostic |
| D23 | 生产 HDR/guide 与跨后端数值分别验收；DXR tier 0 不算 Pass | 两类场景各8组图像已通过，但固定点 DXR lane 与硬件图像仍待支持设备完成；M6 不开始 |
| D24 | 补齐同源固定点 DXR lane，Unsupported 使用退出码2 | CPU/Compute/DXR逐样本与整数RNG分别检查；无硬件不生成三端Pass报告，不将支持检测当执行 |
| D25 | 本次证据独立保存，历史证据可用性单独记录 | 先前M5证据根在当前文件系统不存在；保留历史报告，本次仅声明实际复验结果 |
| D26 | 用明确的Git基线重建新的生产before/after，不冒充旧M5冻结目录 | `a1755bf8a63ee8af6bc62396a028971586c1a458`归档shader/interop，对比当前源码，相同当前host和资源，记录全部输入hash |
| D27 | 实测生产DXR回归属于硬门禁，不扩阈值或沿用旧GPU豁免 | variant0原始HDR有621标量超阈值；旧循环+当前数学复现同样差异，共享循环相对该对照通过（max1.04308e-7） |
| D28 | 共享数学保留原GPU运算形式，GPU复用方向采样入口 | 恢复reflect/dot2/lerp/除法与半向量运算形式后，普通variant0逐值一致；不保留重复公式 |
| D29 | 实际OIDN在独立启用的验收target执行 | 使用校验过的官方2.5.1动态runtime，Engine的OFF配置保持原值；guided/color-only实际GPU旧新输出一致 |
| D30 | 收窄adapter、可选partition输出、direct/bounce顺序及局部hit实验无效，全部撤回 | 普通MNEE1始终2854标量失败；恢复`production-inputs-legacy-ops`中的三个积分器文件，不保留未证实的结构改动 |
| D31 | 下一轮按路径阶段记录RNG与首次非有限值，保持生产feature和阈值 | 952失败像素全部为一侧零、一侧非零；原始direct函数及opaque-only hook隔离仍失败，不能据此禁用MNEE或改变基线 |
| D32 | 2026-11-26用户明确“放行，记录下这个缺陷”；M5记为User released with known defect | LT-001保持Open，失败/Not Run不改为Pass；解除其阶段推进阻塞，允许后续M6，不自动豁免M6/M7门禁；本次仅记录 |
| D33 | 用户继续计划，进入M6 Gate A；默认M2/M4 profile保持严格，textured opaque显式opt-in | 分子门禁推进；纹理只在owner-thread提取到自有快照，不新增GPU readback或全局CPU缓存；B/C未通过前不宣称完整parity |
| D34 | M6原采样阈值保持不变；未通过的anisotropic和任意sRGB border采样明确拒绝 | RTX5070实测与简单tri/float-border oracle有差异；不能静默用tri近似或硬编码单设备量化规则。完整Gate A仍未通过 |
| D35 | 2026-11-27用户明确将两项记录为已知限制、放行Gate A并继续B | Gate A记为User released with known limitations；LT-L001/LT-L002保持Open，失败/unsupported及CPU拒绝不变；不豁免B/C，不关闭LT-001 |
| D36 | 本轮继续Gate B，保留默认reference profile，GPU灯光与环境快照显式opt-in | finite lights、alias PMF、emitter membership及environment算法同源；不扩大Surfel Inspector，不引入GPU readback |
| D37 | native cube沿用0.002原阈值；B未验收，不进入C | 12标量失败、根因未定；本机DXR tier0，不能借用历史RTX5070执行结果；缺失Gate A冻结输入时使用明确Git基线并说明比较范围 |
| D38 | 2026-11-27用户明确将B几项记录为已知限制、放行Gate B并继续C | LT-L003 native cube、LT-L004 DXR硬件、LT-L005生成环境CPU来源保持Open；B记为User released with known limitations，不改写测试结果，不豁免C/M7 |
| D39 | C以显式StandardSurface场景/积分profile接入同源glass/coverage/medium，默认reference不扩大 | 保持GPU条件RNG、单current-medium和几何TraceAny阴影；旧M3入口明确拒绝、高层Single复用统一loop |
| D40 | StandardSurface Engine提取明确拒绝负行列式实例，记录LT-L006，未放行 | GPU世界绕序frontface与不含det符号的逆转置法线恢复存在来源约定差异；不静默改变GPU或返回错误的CPU玻璃结果，旧M2/reference镜像契约保留 |
| D41 | 用户要求统一LightTransport的float2/float3/uint；提取ShaderInteropTypes.h中的Ailu::Render类型别名 | 移除ShaderInterop类型宏，避免改写LT::float3等限定名；显式导入LT命名空间，修正DXR定义的三个uint参数为头声明既有u32；不改变数学运算、GPU布局或C门禁 |
| D42 | 用户明确“C阶段剩余几项先记录为已知限制，放行Gate C，继续M7” | C记为User released with known limitations；LT-L004/LT-L006/LT-L007保持Open；不将原失败/unsupported/未运行改为Pass，不等于已验收M7 |
| D43 | 用户明确高级玻璃材质CPU无需支持；M7排除CPU MNEE/流形焦散迁移与solver三端验收 | 保留已有基础StandardSurface与GPU MNEE；LT-L008为主动范围排除，不创建CPU高级玻璃实现任务；M7收窄为最终架构/能力/使用与证据审计 |
| D44 | M7审计未发现确切源码缺陷，不做无证据清理；当前Debug验证加hash核对后复用上轮数值/package结果 | 本轮仅改文档，50源码及230 shader输入无漂移；不重复同源码测试，不将旧报告的执行或状态改写为新M7结果；独立验收前保持active |
| D45 | 用户要求LT-L005生成环境必须提供支持，启动M7后的独立支持补充 | LT-L005改为In Progress，原受限/放行事实保留；未通过新验证前不关闭，其他已知项和CPU高级玻璃范围不变 |
| D46 | 生成资源通过显式owner-thread同步GPU结果readback构建自有cube/CDF；资产入口保持原CPU backing路径 | 读取实际latlong/procedural/fallback输出，避免复制大气LUT算法；仅请求时提取、不新增全局cache或每帧读回，后续积分继续无GPU |
| D47 | LT-L005按实际支持与验证关闭，独立保留native cube精度及其他缺口 | 新Debug、108 CPU边界、55,752光照与103 GPU检查通过；首次旧RhiValidation二进制结果不计验收，显式构建该excluded target后新目录exit0；M7仍待独立验收 |
| D48 | 用户要求 JobSystem 加速 CPU 追踪，Surfel 填充提交后不等待、完成后通知 | 独立 Jobs adapter + 自有不可变输入；bounded leaf 续排，主线程校验 revision 后事务发布；原串行入口保留 |
| D49 | 用户补充烘焙实时进度条通知 | Inspector/RPC 复用全局 EditorProgressService；worker 只更新线程安全计数，主线程通知完成/失败/取消，不依赖当前 Inspector |

D01–D07 保留原计划约束；D08 起为本轮依据源码、运行结果及用户边界新增的决定。

## Surprises & Discoveries

- Gate B续接在GTX1050机器执行；计划指向的Gate A冻结目录在此不存在。新生产输入明确采用Git `b1fc386c`与当前资源，不冒充恢复了Gate A快照。
- native cube旋转近角采样12标量超阈值，彩色/黑环境CDF无失败。两种corner权重规则的离线对照不能整体解释差异，未硬编码单设备公式。
- Engine的latlong/procedural/fallback环境由`CubeMapGenPass`生成RenderTexture，无filled CPU backing；当前环境adapter仅支持CPU-backed CubeMap资产。

- M6 Gate A源码审查确认surface emission贴图替代颜色常量，但已登记triangle-light的NEE/hit使用颜色常量×贴图；
  `SceneRayTracingProxy`还按常量及既有7点纹理规则筛选emitter。该差异不能用共享表面材质求值消除；真实lookup/灯光求值归Gate B。
- M6 sampler文档与既有native test对`SampleLevel`是否叠加native MipLODBias存在冲突；新探针固定独立oracle及负控制，待实测裁决。

- M4 人工验证发现 Spot 没有 Source Radius 入口、Directional Angular Radius 最小值为0.01，阻止用户选择CPU所需delta配置。
  本次仅补齐单选/多选UI的零值入口，不改变灯光默认值或放宽CPU profile；验证记录追加于 m4-results。
- 静态调查发现 `TracePath` 在深度终止时仍处理终止光源/环境/自发光，不能直接用 `max_depth=1` 等价 pure indirect。
- 现有 CPU Placement 已接入 Scene extraction、Editor 重建及 Deferred 消费；上限 4096，debug ABI 64B。
  CPU 参考积分/辐照度填充/导出尚未实现，不能将已有 Placement 当作 M4 已完成。
- `SceneRayTracingProxy` 保留 CPU 光源 cache，但自身含 GPU 资源，需隔离提取而非被纯算法依赖。
- `Texture2D` 有 CPU 读取 helper，但 imported packed backing 不经该 helper 读取；只支持 mip0/clamp bilinear，不能假定 GPU sampler 等价。
- 同源 typed tiny probe 已通过真实 DXC/cook/serialize/strict package load；没有 GPU dispatch/readback 数值比较。
- 主路径 `kMaxPathDepth=3u`；Compute 一个 jittered path/pixel/dispatch，DXR 一个 pixel-center path。
  `PER_FRAME_SAMPLES=4` 与 legacy `kMaxDepth=9` 不能用作主路径 SPP/深度。
- 现有图像脚本依赖外部 Blender/live scene 和等待时长；automation 没有固定 seed/SPP/depth 控制，固定输入 harness 待补齐。
- 两硬件适配器 GTX 1050 / UHD 630 实际 DXR tier 均为 0；驱动分别 `31.0.15.5161` / `30.0.100.9805`。
- M4 核实 Deferred 已绑定 Surfel48B buffer，但 `SampleSurfelIrradiance` 仍直接返回 false；本轮只提供可控数据、Debug圆盘和导出，不新增重建。
- M5 对照发现 receiver offset 后有限光 MIS 必须使用 receiver position；opaque sampler 的辅助 RNG draw 必须保持生产顺序。
- M5 普通房间的 MNEE on/off 结果相同；新增玻璃双界面与解析矩形光后产生实际 MNEE 能量差异，重构前后仍逐值相同。
- 最终重复 guide guard 清理不改变预处理代码：全部16个 Compute/DXR 变体等价，原图像证据仍适用。
- 本次续接发现先前 `F:/AiluEngine/TestArtifacts/LightTransport_M5_20261126/` 不存在；无法读取其冻结baseline或复查原始图像。
- 固定点 DXR fixture 的 `[unroll]` 在 DXC Debug 下产生 undef 校验失败；改用显式 `[loop]` 后 Debug/优化版均通过，公式与采样顺序保持一致。
- 当前设备实测为 RTX5070（DXR tier值12）及AMD集显（值11），不再受历史GTX1050环境限制；以本次probe报告为准。
- DXC Debug下测试scatter函数内联后出现运行结果差异；对DXR测试adapter保留`[noinline]`边界后，896个样本三端通过，未修改生产共享循环。
- 色溢fixture将反射材质设为(0.7,0.15,0.05)，保留蓝色环境与unit receiver；三端896样本通过，且单次间接红色分量显式占优。
- 生产DXR原始Git基线对照发现稀疏零/非零切换，NRMSE=0.1066897；旧循环+当前数学复现，同数学旧/新循环则通过。
  最终保留原GPU运算形式后普通0/4/6及玻璃0通过；剩余MNEE问题与早期数学迁移问题分别记录。
- MNEE普通1的952失败像素中，495为baseline零/current非零，457为反向切换，无两侧正能量的超阈值像素。
  此前baseline pre-clamp NaN诊断也失败；这支持继续逐阶段定位非有限值，但尚不证明这些像素的具体来源。

## Validation

| 日期/阶段 | 命令与环境 | 结果 | 证据路径/备注 |
|---|---|---|---|
| 初始 | GitHub 静态源码调查 | Not Run（未编译） | `34fc58931e60c8319943f78ff38a4d0e016ff35b` |
| 2026-11-26 / M0 | `git diff 34fc589... HEAD`、源码调用链/ownership/BVH/texture 审计 | source audit 完成 | `m0-shader-audit.md`、`m0-snapshot-audit.md` |
| 2026-11-26 / M0 | `cmake --build --preset build-debug` | Pass | `build-debug.log` |
| 2026-11-26 / M0 | 同 preset 增量重编译 `LightTransportCompileProbe` | Pass | `build-probe-final.log` |
| 2026-11-26 / M0 | `LightTransportCompileProbe.exe <artifact-root>/probe` | Pass：C++ / HLSL / engine package；device query 完成 | `probe.log`、`probe/Data`、`probe/gpu-capabilities.json` |
| 2026-11-26 / M0 | `Test/LightTransportShaderBaseline.ps1 -OutputDirectory <artifact-root>/runtime-shader-variants` | Pass：Compute 8 + DXR 8，生产 SM/Debug flags | `runtime-shader-variants/shader-baseline.json`，非 GPU dispatch |
| 2026-11-26 / M0 | Surfel Placement / Rejection / SceneGeometry 三个 smoke executables | 3/3 Pass | `surfel-tests.json`、各 executable 日志 |
| 2026-11-26 / M0 | 固定场景 Compute/DXR HDR/guide、Car/Glass/ShadingNormal、constant sky/color bleed | Not Run / DXR Blocked | 缺固定输入图像 harness；无 DXR 设备；未伪造图像基线 |
| 2026-11-26 / M0 | `git diff --check` | Pass | 未修改生产 transport / Placement / Editor 行为 |
| 2026-11-26 / M1 | Debug build、CPU math、真实 package、29值Compute dispatch、21 shader variants/consumers | Pass；图像/DXR保持未验证 | `F:/AiluEngine/TestArtifacts/LightTransport_M1_20261126/validation.json`；详见 m1-results |
| 2026-11-26 / M2 | Debug、12k CPU oracle、真实 ECS snapshot/变换/斜法线/UV/ID/版本/严格拒绝 | Pass，9204 checks / 0 failures | `F:/AiluEngine/TestArtifacts/LightTransport_M2_20261126/validation.json`；详见 m2-results |
| 2026-11-26 / M3 | Debug、实际共享HLSL积分probe、21shader、CPU积分及回归 | Pass，55 checks / 0 failures、8seed收敛、8×1048576独立finite MIS reference | `F:/AiluEngine/TestArtifacts/LightTransport_M3_20261126/validation.json`；详见 m3-results |
| 2026-11-26 / M4 | Debug、26项CPU、实际ECS/Placement/Feature、事务/重置/Scene切换/容量/导出 | Pass；14 points、512 spp，数值有限、红色溢出比例正确 | `F:/AiluEngine/TestArtifacts/LightTransport_M4_20261126/validation.json`；详见 m4-results |
| 2026-11-26 / M4 | 隔离Editor PID49512，三模式、32points×4096spp、跨帧/相机/重跑/失败/Reset | Pass；131072 samples、773.13ms、0 nonfinite/errors；既有buffer ready/count通过 | `editor-run/evidence/validation.json`；非GPU readback或图像证明；8/8配置恢复 |
| 2026-11-26 / M4 人工反馈修复 | Spot/Point Source Radius、Directional零角度；Debug Editor与Inspector target | Pass；真实控件写回、Point/Spot多选Undo/Redo、CPU snapshot/profile设零前拒绝/设零后接受 | `F:/AiluEngine/TestArtifacts/LightTransport_M4_SpotRadius_20261126/validation.json`；原生输入/图像未验证，M5仍未开始 |
| 2026-11-26 / M4 人工验收 | 用户明确消息“M4通过” | User accepted | 阶段整体人工验收确认；未新增逐项 GPU 图像或硬件 DXR 验证证据 |
| 2026-11-26 / M5 | Debug全量构建、CPU path/state与M1–M4回归、shader/package、Compute数值 | Pass：302+16 checks、6回归、29 math值、896 path/receiver样本 | `LightTransport_M5_20261126/validation-final.json`、`m5-results.md` |
| 2026-11-26 / M5 | 生产Compute原生DDS，普通/玻璃场景，各8配置、128×72、16spp、seed 0..15 | Pass：所有HDR及guide RGBA max_abs=0，NRMSE=0 | `production-images-run2/`、`production-glass-run1/`；非硬件DXR/OIDN去噪验收 |
| 2026-11-26 / M5续接 | 完整Debug、六组CPU回归、21shader、strict package、RTX5070三端固定点+色溢 | Pass：9204/302/16/55/26 checks；896样本三端通过，GPU两端max_abs=2.38419e-7 | `LightTransport_M5_Dxr_20261126_01/`；`numeric-color/`、`numeric-direction/`、`cpu-regressions-direction.json`、`build-final-math.log` |
| 2026-11-26 / M5续接 | 原生生产DXR HDR，普通场景variant0，16spp，Git原基线vs当前 | Fail：621标量超阈值，NRMSE=0.1066897；捕获本身完成 | `production-dxr-smoke/`；后续诊断见m5-results，不能作为Pass |
| 2026-11-26 / M5最终检查点 | 完整Debug、六组CPU、strict package、三端896样本/色溢、29数学值、21shader | Pass；源码三个积分器文件hash匹配保留的legacy-ops快照 | `LightTransport_M5_Dxr_20261126_01/validation-checkpoint-final.json`；源码格式/PS语法/diff检查亦通过 |
| 2026-11-26 / M5生产DXR | 普通0/4/6及玻璃0，实际16spp原生HDR/guide比较 | Pass：普通HDR/guide逐值一致；玻璃max_abs=2.38419e-7 | 同根`production-dxr-legacy-ops/`、`production-dxr-room-group2/3/`、`production-dxr-glass-group1/` |
| 2026-11-26 / M5实际OIDN | 独立CUDA/DX12实际执行guided及color-only，旧新生产输入16样本均值 | Pass：输出RGB max_abs=0，D3D12 Debug errors=0 | 同根`oidn-comparison.json`；不表示Engine已启用或Editor视觉验收 |
| 2026-11-26 / M5生产MNEE | 普通1/5/7、玻璃1及各隔离控制 | Fail：普通1/5为2854、7为60、玻璃1为2184标量超阈值 | 同根最终汇总及`m5-dxr-results.md`；2/3与玻璃2..7待验证，M5不接受 |
| 2026-11-26 / M5用户放行 | 用户明确“放行，记录下这个缺陷” | User released with known defect，非测试Pass或缺陷修复 | D32、[LT-001](known-defects.md)；本次仅文档更新，原测试结果及F盘证据不改写 |
| 2026-11-26–27 / M6 A | `build-debug`、83项CPU材质、62项真实Texture2D/Material/ECS、8组最终CPU回归 | Pass；CPU仍不宣称完整feature parity | `LightTransport_M6_20261126_01/build-debug-05.log`、`material-cpu-final/`、`texture-snapshot-02/`、`cpu-final.json` |
| 2026-11-27 / M6 A | 21 Debug生产shader/consumer、16优化版shader、strict package、29数学值、三端896样本 | Pass；优化DXIL不逐字节相同 | 同根`runtime-shader-variants/`、`shader-regression/`、`package/`、`path-three-backend-02/`；三端max_abs=2.38419e-7 |
| 2026-11-27 / M6 A GPU采样 | 384首轮及560扩展query，原阈值、独立oracle/负控制、RTX5070 | Fail；扩展run材质公式隔离0失败，普通/bias/linear-border分组通过；aniso/sRGB-border未通过 | 同根`material-gpu-01/`、`material-gpu-02/`；详见[m6-a-results.md](m6-a-results.md)，A未验收 |
| 2026-11-27 / M6 A最终采样 | 560query，支持范围分类修正；所有query和阈值保留 | 369项支持范围CPU/GPU通过；191项unsupported诊断；103项GPU-vs-ideal失败，材质公式隔离0失败，整体Fail | 同根`material-gpu-03/`；max anisotropy=1归一tri，任意sRGB border明确拒绝 |
| 2026-11-27 / M6 A生产smoke | Compute普通0、DXR普通4、DXR玻璃5（MNEE+guides），128×72、16spp、seed0..15 | Pass：HDR全部逐值一致，存在的albedo/normal guides也逐值一致；非完整矩阵或视觉验收 | 同根`production-compute-room-0/`、`production-dxr-room-4/`、`production-dxr-glass-5/`；相对本轮b1fc基线，不关闭LT-001 |
| 2026-11-27 / M6 B | 完整Debug、55,752项CPU、80项真实CubeMap/ECS、7组纯CPU+2组Engine回归、21shader、strict package、29数学值和path Compute | Pass；不代表B整体验收 | `LightTransport_M6B_20261127_01/`；[m6-b-results.md](m6-b-results.md) |
| 2026-11-27 / M6 B native | 100项Compute数值、196项native cube、彩色/黑CDF、硬件能力查询 | Compute/CDF Pass；cube Fail 12标量、max_abs=0.005553841591；DXR tier0 NotSupported；debug errors0 | 同根`lighting-gpu-02/`；原abs0.002阈值未放宽 |
| 2026-11-27 / M6 B生产 | 普通Compute 0/2/5、玻璃5，128×72、16spp、sample0..15，明确Git b1fc基线 | Pass：HDR逐值一致，variant5 guides逐值一致；非Gate A冻结对照或完整矩阵 | 同根`production-room/`、`production-glass/` |
| 2026-11-27 / M6 C | 完整Debug、49项CPU解析/路径、13项Engine提取、8组CPU/3组Engine回归、21shader、strict package及旧Compute | Pass；不代表C整体验收 | `LightTransport_M6C_20261127_01/validation-final.json`；[m6-c-results.md](m6-c-results.md) |
| 2026-11-27 / M6 C数值 | 24项BSDF Compute、4×64高级CPU/Compute路径 | Pass；路径max_abs=1.192092896e-7，RNG/scatter精确一致；DXR NotSupported | 同根`dielectric-gpu-01/`、`standard-path-01/` |
| 2026-11-27 / M6 C生产 | 冻结且校验过的B current为基线；普通0/7、玻璃0/5、显式法线4，128×72、16spp | Pass：5组HDR及存在的guides逐值一致；完整原场景/variant/live验收Not Run | 同根`production-runs.json`、`production-{room,glass,shading-normal}/` |
| 2026-11-27 / 类型统一 | 一次完整build-debug、13组CPU/Engine、21shader/consumer、strict package、29数学值及旧路径/24 BSDF/256高级路径Compute | Pass；高级路径RNG/scatter精确一致，max_abs=1.192092896e-7；DXR NotSupported，未重跑HDR/视觉验收 | `LightTransport_TypeMapping_20261127_01/validation-final.json`；47文件精确替换检查及Interop结构正文不变 |
| 2026-11-27 / M6 C放行 | 用户明确放行剩余限制并继续M7 | User released with known limitations；非测试全Pass | D42、LT-L004/006/007；旧F盘报告不改写 |
| 2026-11-27 / M7 | 当前完整build-debug、26纯文件依赖/资源声明审计、独立CPU边界及GPU/package审查 | Pass；未发现需要改代码的确切问题，M7仍待独立验收 | `LightTransport_M7_20261127_01/`；[m7-results.md](m7-results.md) |
| 2026-11-27 / M7证据复用 | 50源码及230 shader输入hash，复用上轮13组CPU/Engine、21shader、package与Compute | 零漂移；复用原Pass观察，未新跑数值/HDR/DXR或视觉验证 | 同根`validation-reuse-check.json`、`shader-reuse-check.json`；D44 |
| 2026-11-27 / LT-L005 | 当前完整Debug及显式RhiValidation target、108 CPU边界、55,752光照回归、103真实GPU检查 | Pass，D3D验证错误0；真实latlong/procedural 512 cube/fallback、face/row padding、CDF、事务及图形复用通过 | `LightTransport_L005_20261127_01/validation-final.json`；[l005-results.md](l005-results.md) |

Artifact root：`F:/AiluEngine/TestArtifacts/LightTransport_M0_20261126/`；初始表中日志路径相对该目录，后续阶段使用各行明确的独立根。
`m0-results.md` 记录精确命令、能力矩阵、比较阈值、缺失图像参数和未执行测试，不以编译通过代替图像/视觉验收。

## Blockers

- **M7待独立验收**：修订范围的审计/使用交付已完成；不将本轮文档、构建或复用数值观察称为完整三端/场景/视觉验收。
  CPU高级玻璃/MNEE按D43明确排除，不是需要继续实现的blocker。LT-L005已实现验证关闭；LT-001及LT-L001–004/LT-L006–007保留。

- **M6 Gate C推进阻塞由D42解除**：LT-L006镜像实例法线来源约定、当前设备DXR tier0，以及LT-L007完整原场景/variant/live缺口保留。
  本机49/13/24/256项及5组原生HDR/guide通过不等于完整feature parity；见[m6-c-results.md](m6-c-results.md)。

- **M6 Gate B推进阻塞由D38解除**：native cube失败、当前DXR硬件及生成环境来源作为[LT-L003–005](known-limitations.md)保留。
  原始失败/NotSupported见[m6-b-results.md](m6-b-results.md)，不是测试Pass或完整feature parity；C/M7仍独立验收。

- **Gate A推进阻塞已由D35解除**：native anisotropic SampleLevel及任意sRGB border精度作为[已知限制](known-limitations.md)保留；CPU明确拒绝这些输入。
  用户放行不改写测试Pass/Fail事实，详见[m6-a-results.md](m6-a-results.md)。
  全生产variant矩阵、专用Car/ShadingNormal/Glass场景验收和完整纹理DXR数值lane仍未执行，不声明完整GPU或三端feature parity。

- M5阶段推进阻塞已由D32用户明确放行解除；以下为保留的缺陷和验证缺口，不再要求先修复LT-001才进入M6。
- 历史RTX5070运行已执行AS/TraceRay/DispatchRays及896样本三端对照，解除当时的硬件blocker；本轮GTX1050不具备该能力，B不能借用历史结果。
- **生产MNEE HDR功能回归**：普通0/4/6与玻璃0已通过；MNEE1/5/7及玻璃1未通过。最新隔离实验均未修复，已撤回。
- OIDN实际SDK回归已通过独立target；用户Engine仍为OFF，未声称开启了其生产RenderGraph后端或通过Editor画质验收。
- M5 历史生产 Compute 比较已完成；当前机器的生产 DXR 部分组合通过，完整矩阵未通过。
- D12仍仅覆盖此前M0–M4；本次M5依据独立的D32放行，不能宣称三端全功能测试通过。

## Next Step

异步 CPU 补充已完成，先读[结果](followup-async-cpu-tracing/progress.md)，证据根 `F:/AiluEngine/TestArtifacts/LightTransport_AsyncCpu_20261127_01/`。
无后台构建/测试/Editor 待接管；原 M7 独立验收状态不变，不将 Debug 诊断吞吐或 RPC 验证称为完整生产/视觉验收。

LT-L005支持补充已完成，恢复M7独立验收前先读取[l005-results.md](l005-results.md)了解新增代码与新验证；
证据根为`F:/AiluEngine/TestArtifacts/LightTransport_L005_20261127_01/`，源码hash/构建/测试均已保存，无后台任务待接管。
不能复用原M7无源码变化的声明覆盖新增实现。以下M7入口/历史检查点保留供接续：

当前恢复入口为README、本progress、[M7计划](m7-advanced-and-final.md)、[M7结果](m7-results.md)和[M7使用说明](m7-usage-and-capabilities.md)。
独立验收本轮最终交付；未验收前不归档整个计划。高级CPU玻璃不在待实施范围，既有GPU缺陷/硬件/完整场景缺口保留，不擅自关闭。
M7证据根为`F:/AiluEngine/TestArtifacts/LightTransport_M7_20261127_01/`，当前构建、审计、源码hash与复用说明在该目录；无后台任务待接管。

以下为C/类型整理/B历史检查点，保留原证据入口：
C证据根为`F:/AiluEngine/TestArtifacts/LightTransport_M6C_20261127_01/`；81个B源码hash核对无漂移，已复制B的frozen current资源/源码为C生产baseline。
C原验收汇总为`validation-final.json`，93文件源码检查点为`source-checkpoint.json`，保留其当时源码，不覆盖历史证据。
后续类型统一的当前源码hash/改名前快照与验证记录位于`F:/AiluEngine/TestArtifacts/LightTransport_TypeMapping_20261127_01/`；
汇总为`validation-final.json`。类型别名整理不改变原HDR证据的数学实现，但本次没有重新执行HDR或视觉验收；所有本轮验证进程已结束。
上一轮B证据根为`F:/AiluEngine/TestArtifacts/LightTransport_M6B_20261127_01/`；历史A/M5路径是否存在须按当前设备核实。
B最终汇总为`validation-final.json`；81文件源码检查点已验证无漂移，B构建/测试/捕获进程均已结束。

以下为历史M5/M6-A检查点说明，不能替代本轮B/C结果：

最终源码恢复`production-inputs-legacy-ops`的积分器文件，保留共享数学运算形式修复和新增真实验证工具；没有后台生产测试需要接管。
当时恢复入口为README、本progress、`m6-feature-parity.md`及其[m6-a-results.md](m6-a-results.md)检查点；
当时计划实施Gate B：统一光源、emissive lookup/PMF与环境CDF同源算法和CPU自有快照；现由上述C恢复入口取代。
证据根为`F:/AiluEngine/TestArtifacts/LightTransport_M6_20261126_01/`，最终汇总为`validation-final.json`；源码快照和25文件hash已保存。
本轮所有构建、CPU/GPU探针和生产捕获进程均已结束，共享GPU/桌面锁已归还；没有后台测试需要接管。
LT-001的RNG/nonfinite定位、MNEE修复和剩余生产矩阵作为显式遗留，复现/关闭要求见`known-defects.md`，不据此自动扩大M6范围。
旧M5证据根不可用，本次使用明确Git commit重建新的生产shader基线，详见D26及m5-results；不得冒充恢复了旧冻结输入。
保留每次F盘新目录；M5按D32用户放行，不追改历史`validation-checkpoint-final.json`的未验收状态或失败数值。

## Outcomes

- CPU Jobs / 异步烘焙：有界采样任务加速 CPU 追踪，Surfel 返回 accepted/request ID，主线程事务发布并通过全局实时进度通知终态。
  完整 Debug、24项 Jobs、旧 CPU/Feature/进度服务回归及隔离 Editor 524,288 samples 业务验证通过；Debug 4-worker诊断3.36×，非生产性能声明。

- LT-L005：生成环境显式CPU快照支持已交付并验证关闭；支持实际latlong/procedural/fallback输出、保留GPU独立生成语义。
  提取需要GPU与owner/main thread，快照/后续积分不保留GPU依赖；其他限制、CPU高级玻璃排除及M7待独立验收状态不变。

- M7：按D43交付最终架构审计、能力矩阵与CPU/GPU/Surfel使用入口；当前Debug和hash复用核对通过，未新增算法代码。
  CPU高级玻璃/MNEE明确不支持且无需实现；GPU高级路径保留，基础CPU参考仍可用；M7待独立验收，未归档、未提交。

- 类型统一：共享算法、CPU入口和相关测试使用`float2/float3/uint`；公共C++别名替代独立Vec2/Vec3/UInt和Interop宏映射。
  Debug及相关回归通过，原有A/B/C未提交修改保留；之后C按D42放行，M7按D43审计范围继续。

- M6 C：同源BSDF/medium/offset、显式CPU标准表面及真实提取/路径验证已交付；本机门禁通过，D42 User released with known limitations。
  五组生产Compute HDR及存在的guides逐值一致，256高级路径最大误差1.192092896e-7且RNG/scatter逐值一致；DXR与LT-L006/007保持已知缺口，M7已开始。

- M6 B：已实现同源灯光/环境与CPU快照、真实资产及native GPU探针；D38 User released with known limitations；后续C已按D42放行。
  Debug、55,752项CPU、80项真实资产、旧CPU回归、21shader、strict package及Compute回归通过；CDF通过，native cube失败，硬件DXR未支持。

- M4 Checkpoint：**User accepted with explicit GPU/DXR waiver，已停止**。
- 最终三端一致性：Pending。
- M0 新增独立测试工具与审计文档；无生产光传输、Placement、Editor UI 或长期架构变更。
- Debug、tiny compile/package、16 个主积分器 shader variants、三个 CPU Placement/geometry smoke 通过。
- M1 已交付单源数学与 CPU/GPU 数值探针；Compute 数值 dispatch/readback 通过，不代表完整 PT 图像验证。
- M2 已交付自有 CPU trace snapshot、closest/any/surface 与独立 Engine extraction adapter，未修改 Placement。
- M3 已交付同源单次间接积分、CPU light/environment access、路径诊断和独立数值 oracle。
- M4 已交付 Manual/Gradient/CPU Reference 显式填充、固定点集与双buffer发布、CSV/JSON导出、Inspector及Editor命令。
- 用户已确认M4整体人工验收通过；M4历史逐项未验证记录保持不变。M5已实施并获D32明确放行。
- M5 共享基础循环与 CPU 四模式已实现；生产 Compute/BVH 两类场景16组差分、CPU/Compute数值和本地回归已通过。
- M5为User released with known defect，LT-001未修复；完整生产矩阵及全功能对等仍未通过。
- M6 Gate A已交付CPU纹理快照、同源材质求值与显式textured opaque API，83+62项新增CPU测试、8组旧CPU回归、Debug/package/21shader/三端896样本及3组生产smoke通过。
  sampler完整对等仍未通过；D35/D38/D42分别放行Gate A/B/C，M7当前待独立验收；默认Surfel reference extraction profile与Inspector行为未扩大。
