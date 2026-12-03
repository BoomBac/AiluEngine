# M4 — Canonical pool requests and physical bridge retirement

## Purpose / Scope
完成 FrameResource、RenderGraph transient 和 temporary RT pool 的规范化创建请求迁移，退役 LegacyBuffer/LegacyTexture 物理桥。
保留 authoring/资产序列化输入语义，由 Render 创建入口转换一次，pool/backend 不保存或重复解释旧 DTO。

## Non-goals / Architecture Constraints
不进入 M5；不改资产 wire schema、枚举 ordinal、反射元数据、GPU registry/native identity、提交与退休 fence。
LegacyFormat、LegacySampler 是仍有效的序列化/authoring 转换，保留；本阶段不把它们误删为物理桥。
不把不同默认 view/counter/上传契约的 buffer 按物理 bytes 合并；不把单层 array 或单组 cube-array 的不同 shader view 类型合并。
FrameResource 继续按 frame-slot 的实际 fence 释放租约，temporary RT pool 保留其后续提交边界与 completed fence 的复用规则。

## Baseline / Target Outcome
2026-12-03 master / 0ea5818b dirty，M3 已通过；已有大量其他任务变更，全部保留，不提交或推送。
目标：pool 与 graph node 只保存显式 canonical request；backend 从 canonical physical 描述创建；旧 LegacyBuffer.h/LegacyTexture.h 及其转换函数调用归零。
authoring DTO 仅存在于输入适配边界，不是 pool key 或长期 graph 物理描述；graph 查询和调用端使用 canonical 请求，不反向重建旧 DTO。

## Relevant Files
Render/{Buffer,Texture,FrameResource,ResourcePool}；Render/RenderGraph/RenderGraph；RHI/DX12/{D3DBuffer,D3DTexture}；
Test/{RhiBufferLegacySmoke,RhiResourcePoolSmoke,RhiBufferPoolValidation,RhiTexturePoolValidation,RhiRenderGraphValidation,RhiTextureIntegrationValidation}。

## Milestones / Current Milestone
当前 M4 已独立实现、验证与差异检查通过；本轮不进入 M5。

## Implementation
1. BufferCreateDesc 组合 RHI::BufferDesc、DefaultBufferViews、upload stride；完整 canonical equality/hash 供 pool 和 graph 使用。
   authoring BufferDesc 在 Render facade 转换；DX12 不再接收旧 DTO；显式创建请求验证默认视图和私有 counter 的所有权。
2. TexturePoolKey 组合 RHI::TextureDesc 与规范化单组 array 提示；TextureLeaseDesc 单独保存 readability、sRGB authoring 与 attachment 策略。
   TextureCreateDesc 组合 key/lease；直接创建不经物理描述到旧 DTO 的往返；每次 lease 刷新可变策略。
3. FrameResource 与 temporary RT pool 使用新 key；RenderGraph node 保存新请求，同名重声明比较实际创建与租用契约。
   imported metadata、snapshot、subresource 和 access 校验使用 RHI 字段；删除有损的旧 GetTextureDesc，迁移全部调用端至 GetTextureCreateDesc。
4. 删除旧物理桥头文件和依赖；资产/authoring 格式与 sampler 转换保留并记录边界。

## Progress
- [x] 核对 M3、架构、当前主干、pool owner 和调用链。
- [x] 独立核查 buffer、texture 与可退役桥边界，确定不重叠实现文件。
- [x] 完成 canonical 创建入口、pool/graph 与测试迁移，清除旧桥和旧查询引用。
- [x] 静态边界/退役检查、集中 Debug 构建。
- [x] CPU/native/pool/graph 数值与生命周期验证、必要渲染验证、更新架构和最终差异审阅。

## Decision Log
- 保留 TextureDesc/BufferDesc 的 authoring 输入适配及序列化 enum，不把移除内部物理桥扩大为资产 ABI 改版。
- texture physical-only key 会混用单层 array/default shader view；将这一有效 view 策略纳入两个 texture pool 的 key。
- buffer key 包含 upload stride，因为 SetData<T> 和初始 counter count 是调用契约的一部分。
- 阶段内集中修改；构建和运行验证串行，避免部署脚本与运行中的 DLL 文件锁冲突。
- 独立审阅确认反向重建旧 DTO 会丢失 mip/array 提示与 authoring 标志；删除旧 graph 查询并迁移调用端，避免保存冗余兼容状态。
- 物理描述统一由 Texture 基类 key 持有，含 Device-only 纹理；Release 保留描述，受控重建保留单调 upload revision。
- partial mip 的公开 setter 维持首次上传后拒绝修改的规则；受控 ReCreate 使用私有验证/恢复路径，并验证两次 GPU 上传及逐 mip 字节。
- 保留旧 RenderTexture authoring 在未指定 color/depth 时隐式创建 color attachment 的行为；显式 canonical 请求仍要求声明 attachment usage。

## Surprises & Discoveries
M3 已把 GPUBuffer owner 分离，但 FrameResource/graph 仍长期保存旧 DTO；temporary RT pool 虽使用物理 key，仍忽略单组 array view 拓扑。
普通进程无法删除两个 OneDrive 旧桥文件；使用已授权的 elevated 精确路径 unlink 后删除成功，未改 ACL、Git 索引或其他文件。
独立审阅发现 partial mip 的 ReCreate 不能调用首次上传后受保护的公开 setter，也不能用全链提示覆盖已导入的实际 mip 数；已在受控重建路径修复并加入两次 GPU 回读。
新增运行 TEXTURE-CPU 暴露过期测试：它要求 BC1 CubeMap 普通创建失败，但 HEAD 已支持 BC block/尾 mip，架构也已记录。已改为完整块上传/回读，继续拒绝随机写与逐像素编辑，不回退生产能力；独立审阅确认无测试削弱。

## Validation
只用 cmake --build --preset build-debug，可指定必要 targets。产物 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m4/，每次运行独立目录，保留失败。
CPU：creation validation、canonical key/forced collision、authoring 兼容、public RHI header boundary。
Native：BUFFER-POOL、TEXTURE-POOL、RG-CONTRACT、RG-STATIC、TEXTURE-INTEGRATION、VIEW-INTEGRATION、BUFFER-READBACK；按改动补充实际图像或数值验证。
再运行 MemoryTelemetry/MemoryAccounting，核对最终 DLL identity；区分 Debug 构建、native 数值/生命周期、图像与人工视觉验收。
M3 基线已完成：baseline-rg-uav 4 帧、seed 17、63×33 float4 DDS；独立 shader 算术 oracle 全像素精确，engine_frame 0..3 连续，debug errors=0、消息证据完整。
编译前源码/测试 diff --check 与 public RHI dependency check 通过（17 roots / 19 headers / 30 native seams / 0 errors）。
新增 DEVICE-INTEGRATION Release/重建与 TEXTURE-CPU 字节回读验证；生产代码冻结后开始 build-01。
build-01 的 Engine/Editor/Harness/Player 和 CPU smoke targets 成功；RhiValidation 因 GraphicsAnalyzerFormatValidation 的 if 分支缺花括号失败，修正测试后 build-02 剩余四个 targets 全部通过。
validation-01 首轮 24 项中 23 PASS/1 FAIL，唯一失败是上述过期 BC 断言；保留 results.json、原始 result.json 与日志。CPU/pool key/constructor 9 项、BUFFER-POOL 39 checks、TEXTURE-POOL 45 checks、RG-CONTRACT、RG-STATIC、TEXTURE-INTEGRATION 1855 checks、VIEW-INTEGRATION、BUFFER-READBACK、BIND-INTEGRATION、DEVICE-INTEGRATION、COLOR-ONLY、FORMAT-PREVIEW、RG-UAV 与内存两项通过。
RG-STATIC 32 帧/1024 GPU pixels/3 transient allocations，state entries peak=final=66、pending retire=0；上述 native debug errors=0、消息证据完整。
build-03 仅重建 RhiValidation 通过；validation-cpu-fix-02/TEXTURE-CPU 复验 PASS：650 checks、62 rejections、10 CPU color formats、5 volume mips、18 普通 cube subresources、24 BC1 cube face/mip subresources（8/4/2/1 尺寸，336 bytes）和 2 partial artifact mips。
全部 13 项 native result 为 Debug/PASS/debug_layer=true/errors=0/complete_message_evidence=true；消息来自 info_queue_poll，未启用 GBV，不把 callback evidence=false 误判为消息缺失。
MemoryTelemetry 119 checks、MemoryAccounting 38 checks，failures 均为 0。FORMAT-PREVIEW 验证 1536 format texels + 800 subresource texels，实际 shader 输出与捕获对照均通过。
image-comparison.json：RG-UAV seed17 的 4 帧、63×33 float4 DDS，独立算术 oracle 全像素误差 0；与 M3 baseline 全部逐字节相同，engine_frame 0..3 连续。
首轮 Engine/Test/Editor/Player DLL SHA-256 一致：A9643516BC3679318B2AE1A9DA160E7C4778ADF10ABD257067814DD1B52E3EA0。
最后测试重建使 Engine 仅重编 BuildIdentity.cpp 元数据（其余 Engine 实现对象未变），同时重编 RhiValidation.cpp。最终四处 DLL 一致：87220B1FDC7AE667C26121FBDD472BE7B7426AC08CB26260D440F48F6E7AAFDF。
首轮和最终 TEXTURE-CPU 复验的 binary provenance 分开记录于 acceptance.json；不声明首轮所有测试都运行在最后哈希上。
最终静态退役检查、相关 diff --check 和独立源码审阅通过。完整汇总为 acceptance.json，构建日志 build-01/02/03 保留首轮失败和修正结果。

## Blockers
当前无。VFX 在独立 worktree 与专属输出目录，本轮不修改其业务文件。

## Known Follow-ups
M5 Editor 大文件与 UITheme/头依赖清理。typed RHI 本身可表达的 1D/MSAA 不自动意味着所有旧 authoring wrapper 都新增此能力。
后续 M5 原生 Editor 验证发现旧 Texture3D 工厂的隐式 dimension 兼容回归；本阶段原 native 用例显式填写 3D，未覆盖 VolumetricFog 未填写该字段的启动路径。
修复、补充回归和最终证据见 [M5](m5-editor-modules-and-headers.md)；本文件保留 M4 当时的精确二进制与验证范围，不将其扩展为完整 Editor 启动验收。

## Outcomes
M4 通过：pool/graph/backend 不再长期保存旧 authoring 物理 DTO，两个旧桥头文件已删除且代码引用归零；architecture 文档已同步。
保留有效 authoring/序列化兼容层及原有 GPU registry/fence owner 边界。24 项回归已闭环；不声明性能收益、完整 Editor 人工视觉验收或 M5 完成。
仍在 master / 0ea5818b dirty，未提交或推送，未覆盖其他任务变更。

## Resume Protocol
读 README、progress、本文件，核对 master、dirty、代理与产物；只恢复当前阶段。编译与运行不重叠，不覆盖既有失败证据或其他任务文件。
