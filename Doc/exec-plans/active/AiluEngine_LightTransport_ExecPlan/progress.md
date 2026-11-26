# Progress — Cross-Backend Light Transport

## Current Milestone

M5 — Unified Integrator，**User released with known defect / 用户明确放行，LT-001仍Open，测试未全通过**。
2026-11-26用户明确指令“放行，记录下这个缺陷”：解除该缺陷对M5推进的阻塞，允许后续进入M6；本次未启动M6。
M0–M4 编译和 CPU 数值门禁通过；这些阶段的 GPU 图像及硬件 DXR 验收按此前用户明确豁免，历史结果保持未验证。
用户已于2026-11-26确认“M4通过”，随后恢复M5；最新M5放行决定D32覆盖此前必须先修复该缺陷才推进的要求，不改变测试事实。

实际基线 `master @ a1755bf8a63ee8af6bc62396a028971586c1a458`，初始工作区干净。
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
| M6 | Ready to start / Not Started | M5推进阻塞已由用户解除；本次未实施 |
| M7 | Pending | — |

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

D01–D07 保留原计划约束；D08 起为本轮依据源码、运行结果及用户边界新增的决定。

## Surprises & Discoveries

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

Artifact root：`F:/AiluEngine/TestArtifacts/LightTransport_M0_20261126/`；表中日志路径相对该目录。
`m0-results.md` 记录精确命令、能力矩阵、比较阈值、缺失图像参数和未执行测试，不以编译通过代替图像/视觉验收。

## Blockers

- M5阶段推进阻塞已由D32用户明确放行解除；以下为保留的缺陷和验证缺口，不再要求先修复LT-001才进入M6。
- 历史硬件DXR blocker已解除：本机RTX5070已执行AS/TraceRay/DispatchRays及896样本三端对照。
- **生产MNEE HDR功能回归**：普通0/4/6与玻璃0已通过；MNEE1/5/7及玻璃1未通过。最新隔离实验均未修复，已撤回。
- OIDN实际SDK回归已通过独立target；用户Engine仍为OFF，未声称开启了其生产RenderGraph后端或通过Editor画质验收。
- M5 历史生产 Compute 比较已完成；当前机器的生产 DXR 部分组合通过，完整矩阵未通过。
- D12仍仅覆盖此前M0–M4；本次M5依据独立的D32放行，不能宣称三端全功能测试通过。

## Next Step

最终源码恢复`production-inputs-legacy-ops`的积分器文件，保留共享数学运算形式修复和新增真实验证工具；没有后台生产测试需要接管。
下一次继续计划时读取README、本progress及`m6-feature-parity.md`，按M6独立门禁推进；本次只记录放行，不启动实现。
LT-001的RNG/nonfinite定位、MNEE修复和剩余生产矩阵作为显式遗留，复现/关闭要求见`known-defects.md`，不据此自动扩大M6范围。
旧M5证据根不可用，本次使用明确Git commit重建新的生产shader基线，详见D26及m5-results；不得冒充恢复了旧冻结输入。
保留每次F盘新目录；M5按D32用户放行，不追改历史`validation-checkpoint-final.json`的未验收状态或失败数值。

## Outcomes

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
- M5为User released with known defect，LT-001未修复；完整生产矩阵及全功能对等仍未通过。M6可后续开始，M6/M7目前均未实施。
