# M4 子阶段 — 收窄烘焙范围

## Purpose / Scope

2026-12-14用户要求优先实现二维纹理处理、逐通道路由，并确认哪些对象独立烘焙可以安全合并；随后明确允许Standard Lit加入纹理scale/offset。
目标是减少派生纹理和几何烘焙工作，R8明确不做。
本文件属于当前M4，不表示原完整场景验收已经通过。

## Non-goals / Architecture Constraints

- 不改变默认2048、协议v1，不降低画质，不修改原blend或用户安装。新增可选material UV字段，作者向量沿用既有序列化，缺省identity。
- UV变换逐纹理槽保存，GPU零CB也必须identity；raster/alpha/depth/shadow/motion/Compute/DXR及CPU已实现的采样消费者保持一致。
- Blender传输V翻转下，source UV变换[sx,sy,ox,oy]转换为Engine域[sx,sy,ox,1-sy-oy]；不能直接复制Y offset。
- 仅支持可证明的单图仿射二维recipe；纹理×纹理、非线性、UDIM、空间/对象依赖和未知采样合同回退。过滤前后运算不可随意交换。
- prepared mesh整对象共用UV。另一材质引发独立atlas时，禁止把原UV纹理直接绑定到atlas mesh。
- RNA/像素处理留在Blender主线程；复用现有内容proof、有界缓存、PNG ready barrier、异常清理和dirty失效。
- modifier存在不能直接共享；只有evaluated geometry和所有相关上下文得到证明时才可合并。

## Baseline / Target Outcome

原失败前缀包含1200份unique encoded；已有同源只读分析123源材质/1085规划烘焙身份，二者范围不同。
实现后每通道明确constant/direct/processed/native；仅剩失败通道进native，输出共享按源内容与recipe证明，不按材质显示名合并。
报告真实工作量与剩余阻塞，规划身份减少不当作耗时或private峰值收益。

## Relevant Files

`Tools/Blender/ailu_live_link/{material_sync,material_bake,texture_processing,bake_cache_proof,analysis}.py`；
`Test/BlenderLinkValidation/`相关路由、像素和缓存测试；`Doc/architecture/plugin-system.md`。

## Milestones / Current Milestone

1. R1 **局部门槛已通过**：有限二维recipe、逐通道路由、Standard Lit逐槽scale/offset及一致消费者。CPU107/106、GPU16样本及五组capture分析、BUFFER-POOL真实GPU通过；Blender源Mapping/仿射/partial回归通过。
2. R2 **有界验收通过**：安全共享合并bake工作和输出路径，保留原每对象material GUID及协议身份；weak index只引用既有payload cache，不新增资源owner。
   第一版只接受actualUV一致/非atlas、所有实际依赖为UV、无native normal pass、有限非奇异proper TRS、同source mesh/slots/scale且evaluated geometry与完整输入proof一致。
   NormalMap/Bump、对象/空间属性和未知图仍独立；不以通用UV bool证明TBN不变。
3. R3 **完成本子阶段收尾**：同源只读规划、打包一致性、真实installed冷暖与fresh strict重开通过。原完整M4门槛另保留。

## Progress / Decision Log

- 已检查当前生产路由：任一通道失败使整个材质bake；BakeIdentityKind的modifier及全图空间检测保守。
- 二维算子先限单图仿射，避免非线性和多采样过滤次序改变。未知证明失败继续native。
- R8暂停；不因减少计划身份而跳过实际像素和mesh UV验证。
- 共享不改变bake identity/GUID，也不放松原atlas策略；因此计划身份仍可为1085，实际重复bake可减少。NormalMap输出用于颜色/粗糙度会依赖TBN/旋转，通用UV proof不得放行。

## Surprises & Discoveries

独立atlas是整对象决策，不能仅按当前材质或通道判断能否复用源纹理。即使源图相同，最终atlas覆盖和法线基础也可能不同。

## Validation

R1：r1c/r1uv03/r1scalar01/r1rgb02/r1uvnative01；CPU107/106；GPU buv-g04 16samples/5capture分析及buv-b01 BUFFER-POOL PASS。
R2：r2b原生43项，首次2pass，第二0pass/1共享hit，独立重烘焙像素差0；含替换/淘汰/篡改/输入编辑及worker/send异常透传。
R3：buv-n02/s0/scene_0真实installed operator冷暖、两个End独立source-wire-actual各223项PASS；cold 1batch/2pass/1共享hit，warm无新增bake/PNG job。
buv-r02严格fresh PASS，完整三Mesh四流/拓扑及UV材质向量一致，无transient豁免，owned正常退出/12恢复。capture transport通过并人工检查GBuffer，非完整源视觉验收。
最终shed-final只读报告source/state保持，123材质/1085身份，39个绑定仅满足共享前置条件（均Material.001），不等于39个实际命中。
最终package03 24模块source/zip/installed一致，Engine/Editor/Player/test ABI一致；package01用于native，后续仅能力感知只读分析修复经r3policy01验收，package03较02仅格式变化/AST一致。
产物统一放 `F:/AiluEngine/TestArtifacts/BlenderBakeScope_20261214/`，独立GPU因路径长度另用task专属短目录。
最终交付审计为该目录下`delivery-verification.json`：14项均通过，状态PASS_BOUNDED_BAKE_SCOPE，完整M4与全场景性能明确仍为OPEN/NOT_MEASURED。
优先Blender原生小fixture，证明RGBA输出、颜色空间、完整分支、缓存失效、无状态破坏；Python-only不重复C++构建。
涉及Engine捕获时使用既有validation runner与render-frame skill，并独占原生资源、记录owned/恢复。

## Known Follow-ups / Outcomes / Resume Protocol

多图非线性、UDIM、通用程序图、normal/TBN role共享仍为follow-up，不能忽略输入使其直传。没有完整The Shed新耗时/峰值收益数据。
本子阶段有界完成；完整M4仍OPEN。恢复只读README/progress/当前m4，按完整source与M3 cold guard门槛继续，不重复未受影响suite。
原失败保留：n01初始fixture缺相对PNG、r01的1ULP颜色strict重开失败、Sampler夹具与MotionVector alpha变体缺陷；新结果不改旧JSON。
