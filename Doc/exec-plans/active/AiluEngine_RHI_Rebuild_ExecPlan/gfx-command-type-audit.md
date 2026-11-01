# M4 GfxCommand type and ownership audit

## Purpose / Scope

对照当前源码的19个有效 `EGpuCommandType`、具体类型、分派析构、payload约束与实际分配站点。本文件是M4审计附件，不独立声明阶段通过；结果以 `progress.md` 为准。

## Architecture Constraints / Baseline

- `CommandPool::Alloc<T>` 每次从原始payload placement-new一个对象；`DeAlloc` 通过类型switch完成具体析构后归还原始storage。生产代码没有调用命令级 `Reset`，本阶段已删除19个未用Reset及 `SafeResetCommand`，不引入替代Reset体系。
- 修改前 `GfxCommandTypeName` / `DestroyCommand` 均遗漏 `kBuildAS`、`kDispatchRays`；两者现已补齐。`kCount` 为测试覆盖哨兵，不是可提交命令。
- 每个类型均被 `kCommandPayloadSize` / `kCommandPayloadAlign` 的最大值计算覆盖；构造期断言比较真实 `_storage` 大小及payload alignment，不将metadata空间误作可用storage。
- 下表 `C/D` 表示源结构对应的 `is_trivially_copyable` / `is_trivially_destructible`。所有类型通过用户提供的 `TypedGfxCommand` 构造函数初始化type，均不属于trivially-default-constructible。实际size/alignment/traits由cpu-smoke-acceptance.log逐类输出，最终验收记录见progress.md。

## Relevant Files / Type Matrix

`CB` = `Engine/Src/Render/CommandBuffer.cpp`；`DX` = `Engine/Src/RHI/DX12/D3DContext.cpp`。站点按函数语义定位，避免后续同阶段修改造成行号失效。所有行的Name/Destroy分支当前均存在，所有行的Reset调用站点均为无。

| Enum | Concrete type | Actual allocation path | Ownership / borrowed data | C/D |
| --- | --- | --- | --- | --- |
| kSetTarget | CommandSetTarget | CB SetRenderTarget overloads | target handles、viewport/index值；不持native强引用 | Y/Y |
| kClearTarget | CommandClearTarget | CB ClearRenderTarget overloads | clear参数值 | Y/Y |
| kDraw | CommandDraw | CB Draw* / DrawIndexed* | MaterialDrawState及handles按值；binding entries借用FrameResourceManager当前frame-slot的FrameAllocator，不能早于Worker读完及frame-slot完成条件重用 | Y/Y |
| kDispatch | CommandDispatch | CB Dispatch / DispatchIndirect | ComputeDispatchSnapshot内联array值、handles | Y/Y |
| kResourceUpload | CommandGpuResourceUpload | DX CreateResource | 独占UploadParams*，默认nullptr，具体析构AL_DELETE；上传参数的派生析构为virtual | N/N |
| kRequireResourceState | CommandRequireResourceState | CB RequireState | resource handle、state、subresource值 | Y/Y |
| kUavBarrier | CommandUavBarrier | CB UavBarrier | resource handle值 | Y/Y |
| kAllocConstBuffer | CommandAllocConstBuffer | 未发现生产Alloc站点；DX仍有处理分支 | name内联字符数组、GPU地址等值；地址不代表ownership | Y/Y |
| kCommandProfiler | CommandProfiler | CB BeginProfiler / EndProfiler | String拥有名称存储 | N/N |
| kCopyCounter | CommandCopyCounter | CB CopyCounterValue | src/dst handles及offset值 | Y/Y |
| kReadBack | CommandReadBack | CB ReadbackBuffer | std::function拥有捕获；resource为handle | N/N |
| kReadBackTexture | CommandReadBackTexture | CB ReadbackTextureInternal | Vector拥有subresources，std::function拥有捕获；其余为值 | N/N |
| kPresent | CommandPresent | DX Present | 无派生成员 | Y/Y |
| kEndFrame | CommandEndFrame | DX EndFrame | 无派生成员 | Y/Y |
| kScissorRect | CommandScissor | CB SetScissorRect overloads | 内联Rect数组值 | Y/Y |
| kBuildAS | CommandBuildAS | CB BuildAS overloads | AS/instance handles、计数与scratch size值；不拥有native资源 | Y/Y |
| kDispatchRays | CommandDispatchRays | CB DispatchRays | DispatchBindingSnapshot为内联array值，无shared_ptr/Vector资源计数可释放；shader/scene为handles | Y/Y |
| kDestroyGpuResource | CommandDestroyGpuResource | CB DestroyGpuResource | resource handle值，销毁请求由执行器处理 | Y/Y |
| kCustom | CommandCustom | CB RecordNativeCallback | std::function拥有捕获；调用方禁止捕获短于回放寿命的栈引用 | N/N |

## Pool Flow / Decision Log

1. `Init` 在局部RAII owner下分配初始5000个payload，全部成功后才发布singleton；partial initialization异常析构已拥有storage。
2. `AcquirePayload` 从现有带mutex的ParallelQueue取空闲slot；不足时在growth mutex下每次增长256个。`_in_use=true` 表示本slot已被生产者取得。
3. `Alloc<T>` placement-new完整对象；默认构造失败时将slot归还，不分派析构一个未构造对象。成功构造后由frontend容器拥有packet。
4. Worker只能读取提交后冻结的packet；frontend容器及所借用的frame-slot FrameAllocator必须保持到对应record jobs完成。Native CommandList记录后所需强引用另由RHICommandBuffer持有并按实际Fence释放，不能与packet回池时机混淆。
5. `DeAlloc` 的 `_in_use.exchange(false)` 阻止未复用slot的立即重复归还；然后执行具体析构并归还原始storage。它不使跨reuse的stale pointer合法，调用方仍必须唯一归还当前owner的packet。
6. Shutdown在owner thread、Worker join和frontend owner释放之后执行。析构保留最终兜底回收，但发现live packet会报错；不将兜底当成合法的晚到CommandBuffer owner协议。外部对象不得持packet跨pool Shutdown/reinitialize。

Debug-only计数记录acquire、construct、destruct、release、构造异常、重复归还、当前live、高水位与payload capacity；不创建逐Draw字符串map。`CaptureCommandPoolStatistics` 要得到精确总量须在producer/consumer静止处读取，运行中采样只用于观察。

## Validation / Current Milestone / Progress

- 本附件只描述M4；阶段已验收，最终结果以progress.md及validation-summary.json为准。
- `Test/CheckGfxCommandCoverage.ps1` 静态核对19个enum、具体类型、精确Name和精确析构表达式；本次源码检查PASS，不能替代编译或运行验收。新增枚举时，CPU smoke tuple数量及顺序的static_assert也强制补齐矩阵。
- `Test/GfxCommandLifetimeSmoke.cpp` 无参数：逐类同槽构造/销毁及pool roundtrip；function取消/立即重复归还；UploadParams派生析构；构造失败slot回收；1000次Vector扩容及回调释放；BuildAS/DispatchRays各10000次；8线程同时占用7200个slot强制增长；空池Shutdown与reinitialize。
- 构造异常fixture的派生CommandCustom构造函数始终throw，不会将未登记的成功派生对象交给Destroy switch。
- 具体运行size/alignment、ctor/dtor计数、peak/capacity、构建与GPU回归结果由主执行器补入 `progress.md`；本附件不预填PASS。

## Surprises & Discoveries / Non-goals / Known Follow-ups

- DispatchBindingSnapshot当前是固定array值对象，不能按旧快照推测其拥有复杂引用；DXR分支缺失仍是明确的生命周期契约缺口，但不能声称本版本已经复现shared_ptr泄漏。
- 本阶段不以variant/虚函数重写Packet、不增加第二套resource lifetime、不改变GraphicsContext公开虚接口。
- pool目前仍使用deque-backed ParallelQueue。极端低内存时的queue push分配失败不等同于已测试的命令构造异常；没有注入全进程OOM，不宣称任意OOM场景无损恢复。
- ASan是否可用及实际执行范围见总体验证记录；普通Debug计数通过不能冒充ASan证据。性能按D036记录实际结果后延期处理。

## Outcomes / Resume Protocol

审计与实现已形成；完整Debug、CPU/GPU及回归证据已经记录，M4 PASSED（性能D036延期）。恢复仍按README → progress → M4及本附件，保留单Milestone边界。
