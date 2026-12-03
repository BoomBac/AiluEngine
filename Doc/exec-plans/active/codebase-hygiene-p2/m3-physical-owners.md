# M3 — Physical descriptions, default views and telemetry

## Purpose / Scope
将 Buffer 默认视图、隐式 counter 策略从旧物理 DTO 的长期存储中移出；texture 默认视图核实并收敛策略入口；inventory 只读取物理描述和显式视图。

## Non-goals / Architecture Constraints
不在 RHI physical descriptor 中加入 element shape、默认视图或 attachment 策略。不改资源 registry、native identity、descriptor cache 或实际提交 fence 的所有权。
不在本阶段迁移 FrameResource/RenderGraph pool，不删除仍供 authoring/serialization 使用的兼容 DTO，不改资产 wire schema。
GPUBuffer 和各 texture wrapper 继续拥有自己的 view cache；counter 的独立 native snapshot 和录制命令 retain 保持至原 fence。

## Baseline / Target Outcome
2026-12-03 master dirty，M1/M2 已验收；当前 Git status 可用。历史 F 盘 CodebaseHygiene 证据目录在本机不可见，不覆盖或假定旧二进制仍在。
目标：DX12 buffer 创建/默认绑定不再读取 legacy BufferDesc；GPUBuffer 不再保留重复物理字段；inventory 的 element shape 来源于可解释的默认视图，physical-only 为 unknown/0。

## Relevant Files
Engine/{Inc,Src}/Render/Buffer、Render/LegacyBuffer.h、Render/GpuResource.cpp、RHI/DX12/D3DBuffer；
Render/LegacyTexture.h、RHI/DX12/D3DTexture；Test/RhiBufferLegacySmoke、RhiViewTypesSmoke、MemoryTelemetrySmoke 与相关 native 验证。

## Milestones / Current Milestone
M3 已独立验收通过；下一阶段为 M4，本文件不声明 M4 实现。

## Implementation
1. 兼容创建入口把 normalized legacy BufferDesc 转为 RHI physical desc 和显式 DefaultBufferViews；GPUBuffer 保存这两类数据及上传 stride。
2. DX12 默认 SRV/UAV、counter 创建和默认绑定读取 owner 的显式策略；private counter handle 只在 native cache 请求时补齐。
3. Inventory 保留 physical size/usage/kind，默认 structured/typed/raw view 决定展示 element shape；无默认视图不虚构 shape。
4. Texture 已有 canonical physical desc 和 wrapper-owned typed cache；只在实际无歧义的边界收敛默认 view helper，保持显式 array/cube selector 的类型契约。

## Progress
- [x] 核对源码、现行 ownership 与已有测试，分配 buffer/texture 无冲突实现。
- [x] 完成 owner/config 与 telemetry 迁移及定向回归源码。
- [x] 静态边界检查、集中 Debug 构建。
- [x] 实际 DX12 buffer/view/telemetry 验证与负责入口独立复核；最终 diff 检查见下方。

## Decision Log
- 不把 element count/stride 塞入 RHI::BufferDesc。它们描述 view interpretation；upload stride 单独保留兼容 CPU SetData<T> 校验。
- Physical-only 创建继续无默认 view/counter；counter 创建仍记录初始化 copy 并保持真实 creation fence。
- Texture 默认维度只保留一个单组 array 提示；多层 array、cube、3D 和 depth aspect 由 RHI 默认视图 helper 决定。

## Surprises & Discoveries
- Texture inventory 已使用 physical desc；旧 GetLegacyDesc 仅残留于 buffer element shape。
- 历史证据的 F 盘目录当前不存在；本轮使用新的 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m3/。
- 首次 build-debug 在 CMake configure 被其他工作新增的 VfxAsset/VfxTypes 缺少生成输出阻塞；正常运行已有 AiluHeadTool 后恢复，未手工改生成文件。
- build-02 遇到并行 VFX 重复声明，用户授权跨会话协调；对方将 VFX 迁至 F:/AiluEngine/Worktrees/vfx-m1 并清理主 checkout 接入残留。
  主 checkout 复核 master / 0ea5818b，保留原 index.lock；对方独立构建输出，M3 未修改 VFX 业务代码。

## Validation
Acceptance：新增定向用例覆盖 raw/typed/structured/counter/physical-only shape；旧 DTO 不再驱动 backend；相关 CPU 回归、build-debug、实际 native 与 telemetry 回归通过。
编译和运行结果分别记录；不把 standalone native factory 测试当作 production wrapper 集成通过。只用 cmake --build --preset build-debug。
静态 RHI header boundary 检查通过（17 roots / 19 headers / 30 native seams / 0 errors）；负责文件 diff --check 通过。
build-01 失败原因是缺失 VFX 反射输出；正常 codegen exit 0。build-02 出现 VfxAssetHandler 重复定义及连锁错误后主动中止，原日志保留。
build-03 的 Engine 已成功链接；Editor 仍使用清理前收集的 VfxAuthoring.cpp，在文件移出后失败。build-04 又发现主 checkout 新增的 VfxSimulator.cpp 缺少配套 header；
已跨会话协调移走迟到文件，正常 ZERO_CHECK 重新收集输入后构建恢复。

2026-12-03 验收结果：M3 PASS。证据根 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m3/。
- build-05/configure.log、build.log：ZERO_CHECK 与集中 build-debug 均 exit 0；Engine、Editor、EditorTestHarness、Player 和九个所需测试目标通过。
- validation-01：BufferTypes 185、TextureTypes 268、ViewTypes 254 checks 全通过；LegacyFormat 的格式/旧 artifact/默认 texture view 回归通过；
  constructor-lifetime 8 checks 通过。CPU 的首次 BufferLegacy 新夹具把隐式 byte size 与修改后的 stride 混用，正确触发范围拒绝；
  夹具显式设置 64 bytes 后，cpu-fix-02 补编与 129 checks 全通过。生产实现未因此修改，首轮失败原样保留。
- validation-01/BUFFER-READBACK：78 checks，通过实际同步/异步内容、独立 counter、初始化 fence 和队列门禁。
- validation-01/VIEW-INTEGRATION：266 checks，通过 typed view/cache/counter version、旧 handle 失效、命令 retain 与精确 fence 释放。
- validation-01/TEXTURE-INTEGRATION：生产 texture/RenderGraph attachment 数值回读通过；BIND-INTEGRATION 的默认/typed binding 与 shader GPU 数值回归通过。
  四项 native result.json 均 PASS、debug errors=0、complete_message_evidence=true；消息 transport 为 info_queue_poll，未启用 GBV。
- validation-01/MemoryTelemetrySmoke：119 checks 全通过，包含新增 physical-only/typed/raw/storage-only inventory；MemoryAccountingIntegrationSmoke：38 checks 全通过。
- cpu-fix-01 补编曾与运行程序的部署文件锁冲突；待所有运行进程退出后 cpu-fix-02 成功，未更改部署脚本、未终止其他会话进程。
- Engine 原始 DLL 与测试目录 DLL SHA256 相同：d341dcee8b15c443b98107ae6a275924c8d4a5566b82326616644d56c36f6276。
  生产代码在 build-05 后未变；随后仅修正 CPU 夹具和任务文档，不重复无关 GPU 验证。
- 本阶段采用 native 数值/生命周期 oracle，未执行新的 Editor 人工视觉验收或性能测量。
- 最终负责源码/文档 diff --check exit 0；生产入口独立复核无阻塞。最终 acceptance.json 汇总 12 项检查，初次失败与修正证据分别保留。

## Blockers
无。并行 VFX 已隔离源码及输出，主 checkout 恢复稳定；既有 .git/index.lock 保留。

## Known Follow-ups
M4 pool/旧物理桥退役；M5 Editor 拆分。Texture authoring dimension 与物理 dimension/array 的 view 类型不能在单层 array 时盲目等同。

## Outcomes
M3 全部门槛通过。GPUBuffer 不再存储 legacy DTO；默认视图/counter 属于既有 owner，telemetry 读取物理描述与视图几何。
仍在 master / 0ea5818b，未提交或推送。M4 pool/旧桥退役与 M5 Editor 拆分尚未实施。

## Resume Protocol
先读 README、progress、本文件；核对工作区、代理与本轮产物，保留历史失败，M3 未通过不得进入 M4。
