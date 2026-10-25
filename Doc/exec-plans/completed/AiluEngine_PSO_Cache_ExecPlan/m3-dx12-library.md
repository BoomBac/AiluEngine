# M3 — DX12 Native Driver PSO Cache

> 前置条件：`progress.md` 中 **M1/M2=PASSED**，RUN-01..RUN-10 有可复现证据。M3 只做机器本地原生 Driver Cache；**不**创建跨机器 Recipe（M4）。

## Purpose

把 `ID3D12PipelineLibrary` 作为可丢弃的底层优化层加入现有 DX12 RHI，让 Graphics/Compute 在可兼容的机器上复用已创建的 PSO；在不支持、驱动变化、缓存损坏和加载失败时，确保自动走正常 Native 创建路径。

## Scope / Non-goals

- 新增 `D3DPipelineCache`：设备能力探测、Pipeline Library 创建/恢复、Load/Store/Serialize、缓存头与失效、统计/日志。接入 Graphics `D3DGraphicsPipelineState`、Compute `D3DComputeShader` 两个创建入口。
- 不将 Driver Blob 放进跨机器 Package、共享库或 Git；不依赖 `GetCachedBlob()` 单条保存策略（可作为 M3 实测证明 Library 不可行后的显式备选，必须 Decision Log 记录）。
- 不重构 Compute Shader 的上层 Runtime Manager，保留原有 Kernel/Variant 和 ShaderArtifact 流程。

## Architecture Constraints / Baseline

- M1 `PsoKey` 是稳定完整身份；M2 的 Single-flight 已确保调用时一个 Key 一个 Producer。Native Cache 失败**不应**写失败的 Runtime Entry，除非普通 `CreateGraphicsPipelineState/CreateComputePipelineState` 也失败。
- `ID3D12PipelineLibrary` 需要确认当前 DX12 Runtime、SDK、device interface 的支持（通常通过 `ID3D12Device1`）；不要假设所有用户设备都可用。
- Library 的内容受 adapter、驱动和运行时兼容性约束。读取时既要校验自定义 header，又要检查 `CreatePipelineLibrary()`/`Load*Pipeline()` 的返回 HRESULT；任何异常不影响正确渲染。
- 文件属于 **Machine-local Cache**，与已有 Shader Artifact (`Application::GetAppCachePath()/shader_artifacts`) 和 Project `DerivedDataCache` 区分。
- **线程安全**：Library 的 Store、Load、Serialize 并发行为按官方 API/实测选择最小锁；锁粒度不能覆盖额外 Shader Compile 等不相关工作。关闭时写文件之前确保不再有并发 store/load。M2 Map 锁绝不在这些调用期间持有。

## Target Outcome

- 第一次创建正常、后续有效缓存可从 Library 加载，统计清晰；Driver Cache 读取命中时不走普通 Native 创建。
- 内容不匹配 / 损坏 / 设备驱动更新 / Library 不支持时透明回退，Render/Compute 功能和画面不变。
- 可重新启动复现的二进制库缓存；写入使用临时文件 + 原子替换，异常中断不会破坏之前可用的库。

## Relevant Files

建议新增：`Engine/Inc/RHI/DX12/D3DPipelineCache.h`, `Engine/Src/RHI/DX12/D3DPipelineCache.cpp`（名字可按同目录约定调整）；修改 `Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp`, `Engine/Src/RHI/DX12/D3DShader.cpp`, `Engine/Src/RHI/DX12/D3DContext.cpp`, `Engine/Inc/RHI/DX12/D3DContext.h`, `Engine/Src/Render/GraphicsContext.cpp`（如启动顺序需要）；关联 `Engine/Inc/Render/GraphicsPipelineStateObject.h`, `Engine/Inc/Render/ShaderArtifact.h`, `Engine/Src/Render/ShaderArtifactCache.cpp`, `Engine/Src/RHI/DX12/D3DRootSignaturePool.cpp`；现有 CMake / Test DX12 Smoke。

## Milestones / Current Milestone / Progress

本文件属于 M3；初始 `T3.1`，实际进度以 `progress.md` 为准。M4 Recipe/Package 功能禁止在本阶段实现。

## Implementation Blueprint

### T3.1 — 能力与现有 native 创建入口审计

1. 在实际 Windows + GPU 上确认 `D3DContext::GetDevice()` 的接口版本、`QueryInterface(ID3D12Device1)` 结果与 `CreatePipelineLibrary` 支持情况；记录 OS、SDK、GPU Vendor/Device、Adapter LUID、驱动版本和可能的错误码。
2. 查找所有 `CreateGraphicsPipelineState`、`CreateComputePipelineState`（不仅 `D3DGraphicsPipelineState.cpp`，也包括 `D3DShader.cpp` 中 Artifact Restore 和 GenerateInternalPSO 的分支）；分类：Engine runtime、Shader Cook/headless、Test/第三方。只改 engine runtime 路径，不误入无设备的 Cook 流程。
3. 记录调用时的 `D3D12_*_PIPELINE_STATE_DESC`、Root Signature/Shader bytecode 来源、同一个 `PsoKey` 的预期内容；Compute Key 需由 CS Bytecode、RootSignature、NodeMask、Flags 等完整静态创建参数派生，带 Graphics/Compute type discriminator。
4. 检查 `GraphicsContext`/`D3DContext` 初始化与 Shutdown，保证 cache 不早于 device 初始化、不晚于 device 销毁；关联设备丢失/重新创建设备路径，不跨设备复用。
5. 抽样统计当前 Cold Native PSO 创建数量与耗时（Graphics/Compute 单独）；构建 M3 cold baseline。

### T3.2 — D3DPipelineCache 底层服务

1. 建立 `D3DPipelineCache` 实例，保留唯一 Device/Library 状态、缓存路径和基础统计。API 方向：`Initialize(device, cache_root)`, `TryLoadGraphics(key, desc, out_pso)`, `TryLoadCompute(key, desc, out_pso)`, `Store(key, pso)`, `Flush()` / `Shutdown()`；API 可按实际工程命名与 ownership 调整。
2. 缓存目录建议：`<AppCache>/pso/dx12/<adapter_driver_runtime_key>/pipeline_library.bin`。非项目级、不入 Git。**自定义 Header** 包含 magic/schema、engine pipeline ABI/schema、adapter VendorID/DeviceID/LUID、driver 版本、必要的 runtime 标识、Blob 大小与校验摘要。不要把任意文件内容直接传 API 而不检查边界。
3. 初始化：存在有效文件时读取 + 验证 Header → `CreatePipelineLibrary(bytes, size, ...)`；文件不存在则传空数据创建；不支持或无效时禁用 Library 或创建一个空 Library。正确处理 API 的不支持、驱动版本/adapter 不一致、校验失败等情况，统一返回 `cache unavailable/miss`，不终止应用。
4. 使用 `PsoKey` 完整 type tag 与 128-bit digest 生成稳定唯一的宽字符 name，推荐 `graphics_<32hex>` / `compute_<32hex>`；禁止用 Shader 名称、单独 RT id 或低位 u64，禁止覆盖已存在同名不同内容的条目。Load 后再检查 HRESULT，检测既存项 Key 不一致需诊断而不是偷偷复用。
5. `TryLoad*` / `Store` 用本类私有 mutex 保护 Library 的可变操作和 Shutdown；**不得与 M2 全局 Registry Lock 交叉反向获取**。普通 Native Create 仍在外部，失败 fallback 不应持 Library mutex。
6. `StorePipeline` 收到同名已存在项，应按可预期的错误分支处理，而不是断言崩溃；写入失败最多影响缓存，不能使成功创建的 PSO 变为 Failed。
7. `Serialize` 从 `GetSerializedSize` 获取长度，添加合理大小上限，容器校验完整；输出 `<target>.tmp` → flush/close → Win32 原子替换；异常崩溃遗留 `.tmp` 不应阻塞再次启动。`Flush` 可以在 Shutdown 前执行，也可在安全空闲点执行，但不能与并发 Store 冲突。
8. 增加 `Available/DisabledReason/LoadHit/LoadMiss/LoadError/StoreOk/StoreError/Bytes/SerializeMs` 统计，默认摘要日志而非每条 PSO Info 级刷屏；便于命中率和失效定位。

**最小示意代码（具体 HRESULT 处理和字节缓存路径请按实际实现补齐）**：

```cpp
HRESULT hr = _library->LoadGraphicsPipeline(name.c_str(), &desc, IID_PPV_ARGS(&out_pso));
if (FAILED(hr))
{
    hr = _device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&out_pso));
    if (SUCCEEDED(hr))
        TryStorePipeline(name, out_pso.Get());
}
return hr;
```

注：上面只展示 fallback 次序，不允许把它直接复制成生产实现；必须处理 Library 未初始化、重复 Store、异常 HRESULT、并发与日志。

### T3.3 — Graphics 接入

1. 在 `D3DGraphicsPipelineState::UploadImpl()` 的 Native Desc 完成后、调用 `CreateGraphicsPipelineState()` 前，尝试 `D3DPipelineCache::TryLoadGraphics(pso_key, native_desc)`；M1 保证 Key 对应当前 Descriptor。
2. 命中后正确赋 `_p_plstate` 和其他 wrapper state；不因绕过 native creation 丢掉 `GetBindResInfo`, Root Signature、Pipeline topology 等绑定信息。这些仍来自既有 Shader Artifact/Runtime 数据。
3. 若 Library 未命中或返回 HRESULT 失败，正常调用设备创建，再 `Store`；**绝不**因 Driver Cache 失败跳过 Draw。
4. M2 Single-flight 保证相同 Key native create 最多一次；确认 Driver Cache 锁不与 Manager 的 `FindReadyPSO/ProcessCompletedRequests` 死锁。

### T3.4 — Compute 接入（最小侵入）

1. 逐一改造 `D3DComputeShader` 的所有 runtime `CreateComputePipelineState()` 入口：可用 Artifact Restore 与 Legacy/Generate 路径；Cook 且无 device 的路径必须保持无需 GPU。
2. Compute Native Key 用 `ComputePsoDesc` canonical representation，必须区分 Kernel、Variant 的有效 CS 内容、Root Signature 与 Compute Desc flags；同一功能内容和 key 始终一致。Key 创建只在 artifact/variant ready 时发生，不能在每次 Dispatch Hash DXIL。
3. 与 Graphics 共用 `D3DPipelineCache`，但 Compute 的 `_elements[kernel]._variants[variant]._pso` 等原有所有权和绑定路径保持不变。
4. 验证有多个 Kernel/Variant 的 Compute Shader 在 Library 命中后仍能正确设置 RootSignature、Bindless、Sampler 和 CBV/UAV。

### T3.5 — 磁盘故障注入、启动与性能回归

1. 准备 `cold`（删除专属 PSO Native Cache 文件）、`warm`（正常重启）、`corrupt`（截断/翻转 Payload 及 Header）、`wrong device`（模拟改 Header）四种输入；只能操作本机测试缓存目录，不能删用户 Shader Artifact。
2. 测试 Library 不支持/禁用配置时的正常创建；测试写入失败（只读目录 / 无权限）和 `.tmp` 残留时仍能启动。
3. 用同一 Editor 场景、同一 shader variant 集合重复至少 3 次 cold/warm 启动；记录 Create Count、Load Hit、单次 PSO 创建延迟、启动总时长、输出一致性。**如果驱动不支持，不虚报 warm hit**，按不可用原因记录。
4. Hot Reload 时 Bytecode/RootSig 改变应生成新 Key 并普通创建或加载其自身库项；旧 Library 项不能被错误命中。
5. Debug/Release + DX12 Debug Layer 回归 Graphics 与 Compute；Resize、关闭时 Serialize 和下次 Load；修复任何新增设备错误。

## Validation — explicit case IDs

| Case | Input / Action | PASS criterion |
|---|---|---|
| LIB-01 | API support probe + device metadata | 支持/不支持均明示，未假定 `ID3D12Device1` 一定成功 |
| LIB-02 | Cold no cache | 普通 Graphics/Compute native create 可用，正确 Store，画面/输出正确 |
| LIB-03 | Warm restart | 支持时能 Load Hit 并绕过普通 Create；若不支持有显式 SKIP+原因且 fallback 测试通过 |
| LIB-04 | Corrupt/truncated/bad schema | 不 crash、不错误 Load，回退正常创建并重建可用 Cache |
| LIB-05 | GPU/Driver/Runtime metadata mismatch | 没有跨不兼容环境误命中；常规 PSO 创建仍成功 |
| LIB-06 | Concurrent Load/Store/Flush + shutdown | 无死锁、重复 Store 崩溃、部分写文件或 Map/Library 锁倒置 |
| LIB-07 | Compute Kernel/Variant + cook/headless | 全 runtime 创建路径接入，Compute 输出一致，Cook 无 GPU 正常 |
| LIB-08 | Shader Hot Reload + Graphics/Compute | 内容变更时新 Key，不会错误返回旧 native PSO |
| LIB-09 | Build + telemetry + Debug Layer | Debug/Release 编译通过，日志/退出码/性能对照齐全，渲染无新增错误 |

## Acceptance Criteria

- [x] LIB-01..LIB-09 PASS；若所在 GPU 无 Library 支持，至少完成 unsupported fallback 并明确该阶段的 warm-hit 能力未验证，**不**默许完全验收。
- [x] 缓存损坏、版本不匹配、磁盘写入失败都不影响画面正确性；Native Cache 数据可安全丢弃。
- [x] Graphics 与 Compute 使用同一 DX12 cache 服务；不改已有 Shader Artifact schema/打包格式。
- [x] 统计区分 Library Hit、普通 Create、失效与 Serialize 耗时。
- [x] 更新 `progress.md` 的测试证据、支持条件、潜在风险，方可进入 `M4 T4.1`。

## Decision Log / Surprises & Discoveries

如果实测 `ID3D12PipelineLibrary` 在目标机不可用或额外串行成本过高，可提出 `GetCachedBlob` 作为选项，但**不得**在本阶段默默双实现两套驱动缓存。将替代方案、样本与决策写进 `progress.md`。

## Known Follow-ups / Outcomes / Resume Protocol

不做跨机器共享/打包 Driver Blob，也不实现 LRU 或远程 DDC。完成时填写 cold/warm 的真实数据，至少包括 Driver Library Hit、Native Create 与启动时间。恢复只读 README Constraints、progress、**本文件**和本任务涉及源码。
