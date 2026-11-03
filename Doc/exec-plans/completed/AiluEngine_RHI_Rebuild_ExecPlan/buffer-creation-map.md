# M8 Buffer 创建、访问与所有权审计

2026-11-01，T8.1。以下基线来自启动 M8 时实际源码和调用关系；后续修改以当前源码为准。本文不代替 progress.md 或运行验收。

## 创建矩阵

| 入口 / 实际使用者 | 基线 native memory / 写入频率 | View、更新与读回 | Owner / 退役边界 |
|---|---|---|---|
| `GPUBuffer::Create/CreateSync(BufferDesc)`；Scene mesh/BVH、FrameResource material/primitive/GI/light、SpriteBatcher instance、SH、DDGI、SurfelGI、RTXDI、VoxelGI、Fog | DEFAULT；CPU 初始或每帧更新，也允许 GPU UAV 写入 | `Structured` stride、Raw、Typed 由旧 descriptor 解释；创建前 `_initial_data`，创建后 `BufferDataVersion` 从 frame/persistent Upload copy | `AdoptGpuResource` → registry handle/generation；前端 packet capture data version；native state tracker/descriptor references 保留至取消或实际 Fence 完成 |
| `GPUBuffer` 旧 `kConstant` | UPLOAD，仅凭 target 判 heap；16-byte 后再256-byte padding | 原 SRV/UAV 默认均 true，常量路径虽不创建 UAV 仍可能错误创建 typed SRV；创建后的通用版本 copy 原会尝试转 UPLOAD→COPY_DEST | 同一 registry 协议；逻辑 requested 与 allocated bytes 原未分开 |
| `GPUBuffer` `kAppend/kCounter`；GpuTerrain node/patch、RayTraceGI debug | DEFAULT 主资源 + 独立4-byte DEFAULT counter；CPU SetCounter reset + GPU Append/Consume | UAV 关联 counter，counter 自己有 `ResourceStateId`；`CopyCounter` 输出到目的 buffer offset，GetCounter/CommandReadBack 异步 fence读回 | counter 是 `D3DGPUBuffer`成员 native owner，与主包装一并 registry退役；state/命令引用各自保留 |
| `GPUBuffer` `kIndirectArguments`；GpuTerrain Dispatch/Draw、RayTraceGI debug draw、SurfelGI Dispatch/Draw | DEFAULT；CPU初值或GPU compute写参数 | 旧 UploadImpl 隐式 `_target |= kCounter`；生产 `ExecuteIndirect` 的 count resource确实使用该独立counter，不能仅凭文档移除 | 主包装持有参数与count资源；命令要求主/计数IndirectArgument state |
| `VertexBuffer::Create/SetStream`；Mesh、Gizmo、2D unit quad、UI | 静态流：UPLOAD staging→DEFAULT；动态流：长期mapped UPLOAD；GPU stream直接引用GPUBuffer | 布局/stream/stride保持高层职责；IA native view；可额外bindless raw SRV。动态stream来自CPU数据指针，SetData直接memcpy | 高层registry owner；native stream各D3DResource；GPU stream持Ref<GPUBuffer>；stream rotation刷新view version |
| `IndexBuffer::Create/Resize`；Mesh/2D/UI | 原静态与动态均UPLOAD；动态持久mapped，静态创建时memcpy并Unmap | R32_UINT IA view +可选raw SRV；静态索引应迁至factory GPUOnly+Copy。Resize仅动态有效 | 包装registry owner；native command IA/使用时须保留引用；in-flight更新不能覆盖旧allocation |
| `ConstantBuffer::Create`；FrameResource camera/scene、旧 ConstBufferPool | `GpuResourceManager`分配UPLOAD页子区间，256对齐 | root CBV地址；CPU每帧写；不是GPUBuffer旧kConstant通道 | allocation由现有manager回收；frame slot Fence保留，不替换为第二个allocator |
| BLAS/TLAS result/scratch/instance；`D3DRayTracingGeometry/Scene` | result/scratch DEFAULT；TLAS instance UPLOAD mapped | result在实际 `RAYTRACING_ACCELERATION_STRUCTURE` 状态创建并 `SetExternalState`；scratch UAV；GPU VA是后端内部值 | RayTracingGeometry/Scene registry owner；build list与native引用遵循现有Fence。真实AS并非 Scene.cpp `_blas_buffer/_tlas_buffer`（后者是软件BVH structured数据） |
| `UploadBuffer::Page`；native command upload / FrameResource upload / persistent versions | UPLOAD pages；常规2MiB及大页；map一次、suballocate | CPU memcpy后CopyBufferRegion或root CBV；slot reuse必须实际Fence完成，不能以elapsed frame代替 | command upload页随native命令Fence；frame upload随frame slot；persistent owner由版本资源引用保留 |
| `ReadbackBufferPool`；D3DContext所有Buffer同步/异步/CommandReadBack | READBACK，CopyDest固定状态 | staging可能大于请求，必须CopyBufferRegion；GPU copy Fence后Map，在Map期间memcpy/callback | 基线只按超过2帧复用，未等待callback CPU消费；M8改显式shared lease，最后owner释放前禁止复用/清理 |
| OIDN `SharedBuffer` / `OidnGpuInteropD3D12` | 专用DEFAULT/SHARED UAV committed buffer，export handle | 外部CUDA/OIDN ready/done fence；SharedBuffer仅适配上层RG owner，非普通GPUBuffer创建 | Session/interop专门owner、外部共享fence与context external lifetime；保留专用allocation，不将SHARED flags悄悄丢入普通factory |

搜索范围：`Engine/Inc`、`Engine/Src`、`Editor/Src`、`Player`、`Test`（排除 generated）。业务GPUBuffer调用集中在 Render/Scene；Editor没有独立GPUBuffer创建通道。资产旧数据未见BufferDesc序列化/反射标注，仍不删除legacy DTO。

## 需要 M8 关闭的基线正确性问题

1. 旧 `_size` 为u32；元素乘法先u32计算；构造16对齐会截断。新物理Desc用u64，创建前检查溢出；旧wrapper API范围不能以padding冒充逻辑容量。
2. UploadImpl篡改 `_target`（Append/Indirect添加Counter）。counter应由wrapper兼容owner显式决定，物理Desc和pool identity保持不变；保留生产Indirect count语义。
3. `D3DGPUBuffer::ReadBackAsync(dst,size,callback)`是空stub，仅 `AL_ASSERT(true)` 和注释，实际不回调。
4. D3DContext同步两重载以requested对齐后的staging调用CopyResource，可与源大小不同；先Unmap再memcpy；未拒绝越界。
5. `D3DContext::ReadBackAsync(GpuResource*,callback)`原lambda捕获`[&]`，copy_dst/fence/callback/size是局部变量；原native overload还捕获this。应值捕获source、destination lease、native Fence及callback，保留JobSystem worker callback语义。
6. Readback pool原只按frame age复用资源；callback可在GPU Fence后挂起跨多帧，native refcount或frame数量不等于CPU消费结束。Tick原也缺mutex。显式lease需贯穿copy提交、Fence和CPU Map消费。
7. CommandReadBack主资源原直接要求native CopySource，可能绕过尚未物化的BufferDataVersion。应经包装RequireState，再取得当前native；Upload rename后也须重新捕获resource。
8. M0已修Hash遗漏_target和碰撞equal；但key仍是未规范化legacy DTO，`size=0`隐式乘法与显式size等价会分桶。M8 normalize兼容DTO后pool hash+equal，View解释仍需参与wrapper pool key（M9前不能只凭物理大小复用不同stride/views）。

实现时进一步确认：CpuUpload版本不能写回共享包装的native pointer，否则两list并行录制选择不同版本会竞态。当前改为native command拥有所选version resource，`ResolveBufferResource`返回该list选择；ReadBack/CommandReadBack/Indirect必须经该接口取native。GPUOnly的“已上传version”也必须记录每owner当前generation，不能简单保存曾见过的generation集合，否则v1→v2→v1跳过最后上传。新fixture对两种memory均覆盖三次copy与两list并行录制、逆序提交和包装提前释放。

`ConstBufferPool`并非无用代码：ComputeShader::PushState、ComputeShader::CaptureDispatchState与RayTracingShader::CaptureDispatchState均使用。正常RenderPipeline先NewFrame并等待3-slot Fence，给原`age>2`复用提供间接保障；pool本身没有实际Fence/slot归属，独立command捕获或offscreen多次EndFrame路径不能仅靠age推断完成。较大常量区间复用还必须重设requested bytes，不能把allocated/padded size作为CPU写入范围。

## M8 只读审计发现的边界

- 物理`GPUBuffer`新创建不需要默认SRV/UAV。旧DTO按实际View需求薄适配，不把Raw/Structured存回新物理desc。
- 生产vertex/index dynamic路径可直接写长期mapped地址，Fence安全与raw CPU pointer使用约束必须由实际回归证明；不能只证明factory返回UPLOAD就视为更新安全。
- Texture ImageCapture路径自己创建dedicated READBACK资源，逐subresource footprint与post-submit Fence采集，不调用ReadbackBufferPool；本次buffer pool返回lease接口无需改变texture捕获。
- CPU→GPU upload页与GpuResourceManager constant页有各自既有owner；M8尽量统一native创建factory，不新增allocator或全局生命周期。

## 最小验证入口

- `cmake --build --preset build-debug --target RhiBufferTypesSmoke RhiBufferDx12Smoke RhiValidation RhiResourcePoolSmoke`；之后 `cmake --build --preset build-debug`。
- 新 `RhiBufferReadbackValidation.h::RunBufferReadbackValidation(output, iterations)`接入RhiValidation独立case。覆盖部分copy/guard、requested边界、非空callback、真实QueueGate延迟Fence、worker callback、source值捕获、pool active lease跨帧不复用和最终释放后复用。
- `Test/RunRhiValidation.ps1 -Executable <当前任务独立runtime/RhiValidation.exe> -OutputDirectory F:/AiluEngine/TestArtifacts/RHI_Rebuild/M8/2026-11-01/<fresh-case> -Case BUFFER-READBACK -Iterations 12 -EnableGBV`（runner case需一并注册）。
- 有针对性的旧回归：`STATE-CORRECTNESS`（ST07独立counter与fixed heap）、`DESC-BINDLESS`（更新/销毁/Fence）、`FRAME-POOL`（池与slot Fence）、`RG-UAV`（实际RG执行与像素）；各输出fresh目录，不覆盖旧证据。
- BUF-01..10最终结论仍由生产路径/native Debug+GBV的实际结果决定。本文为源码审计，没有将未运行测试标为通过。
