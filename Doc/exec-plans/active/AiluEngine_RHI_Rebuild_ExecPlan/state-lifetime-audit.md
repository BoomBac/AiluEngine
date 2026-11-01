# M3 Native State Lifetime Audit

基线 `f86214d5`，2026-11-01；这是M3当前阶段的源码审计，不是新公共RHI契约。实施/验收状态以progress.md为准。

## Ownership and timeline

```text
CreateCommittedResource / GetBuffer / external wrap
 -> D3DResource::ResetStateId / Set：单调(index,1)，copy保留精确ID
 -> LocalResourceState::_resource：录制期间ComPtr强引用
 -> submit mutex：按Queue顺序Resolve/Commit，Execute/Signal
 -> MarkSubmitted(fence)：命令池只有IsReady后才能复用/解除引用
 -> ReleaseCompletedTrackedResources：只处理available && IsReady的列表
 -> ReleaseRecordedResources：仅释放LocalTracker的ComPtr，不取消Resize所需逻辑
 -> 最后Native COM引用释放：ID3DDestructionNotifier发布精确ID事件
 -> submit mutex内Collect：以首次收集时的已提交Fence作为保守safe_fence
 -> completed >= safe_fence：erase精确ID；不扫描全部live states
```

Native资源还活着时，即使所有高层GpuResource owner均已析构，也没有退役事件；pending录制、等待提交、在途命令、raw COM和SDK持有者均可延长它。
状态记录/inbox/事件不持有Native资源，不改变既有registry、命令池或SDK的真正资源销毁策略。外部调用方仍须按其真实Fence持有资源；本设计不把Direct Fence冒充SDK完成。
callback不调用Context、不等待GPU、不分配内存；事件在注册时分配。共享inbox延长通知接收端生命期，避免Context析构后回调悬空，也没有Native引用环。

## Actual paths

| 路径 | ID/录制/最后使用与销毁 |
|---|---|
| Texture2D/Cube/Array/RenderTexture | `D3DTexture.cpp`四类CreateCommittedResource均在首次RequireState前ResetStateId；上传cmd持目的资源；upload staging由原有TrackResource/command owner管理；重建旧资源靠LocalTracker副本保护 |
| GPUBuffer/counter | `D3DBuffer.cpp`主/计数器分别ResetStateId；固定Upload heap不进入普通状态转换；default资源由LocalTracker持有；版本替换不复用旧ID |
| Vertex/Index | default vertex重建与index创建均ResetStateId；dynamic vertex临时ComPtr未进入tracker，使用固定GENERIC_READ；上传heap保留现有管理 |
| Swapchain | `D3DSwapchain.cpp`GetBuffer后ResetStateId并SetExternalState(Present)；ApplyPendingSwapChainResizes在帧边界Wait/完成池清理后释放旧Backbuffer，ResizeBuffers成功再包装新资源；状态记录没有ComPtr |
| Temp RT pool | pool cached仍属活跃Native，不删除其状态；真正重建/驱逐/registry退役和命令副本全部释放后才产生Native通知 |
| Readback | `D3DContext.cpp`RequireState(copy_src)，LocalTracker保留源；readback staging是原有pool的raw ComPtr，不进入普通StateMap；post-submit job捕获ComPtr并等实际Fence |
| BLAS/TLAS | `RayTracing/D3DRayTracingGeometry.cpp`、`D3DRayTracingScene.cpp`辅助创建均ResetStateId；AS初态显式SetExternalState；构建/更新沿原命令与wrapper持有 |
| OIDN external | `Render/Denoiser/OIDN/OidnGpuDenoiser.cpp`external buffer持D3DResource；Session持interop raw COM，Ready/Done外部Fence和native pending计数；Context::RegisterExternalGpuLifetime在shutdown停止并等retired，不替换成Direct Fence |
| FSR/Streamline | 沿原生command list录制与原资源owner管理；不增加Queue state第二套SDK完成推断；实际SDK画面回归须另列证据，不能由COPY模型冒充 |
| Command pool cancellation | Release调用CancelRecording；池可用且IsReady后解除引用，未提交cancel列表不会再成为合法提交；池复用Clear重置LocalTracker和执行标志 |

所有当前生产`D3DResource::GetAddressOf`调用均紧随创建成功后ResetStateId；没有发现需要通过新增延迟ID分配修补的生产路径。
Native资源重新包装会得到新ID；原ID通知也绑定同一Native最终销毁，不会因为临时wrapper析构删除另一ID。32位rollover仍是follow-up。

## Locks

```text
submit -> retirement inbox
submit -> command pool (planning获取prelude)
submit -> cmd_fence (Signal)
command pool -> native Release -> retirement inbox
registry Sync (pending mutex已释放) -> Native Release -> retirement inbox
Native callback -> retirement inbox only
```

Collect不进入pool/registry，不在持inbox锁时获取submit锁；Submit结束后先释放submit锁，再ReleaseCompletedTrackedResources，再Collect。
WaitForGpu沿原有submit->cmd_fence顺序，不在新增Collect中使用。SDK shutdown保持原有外部完成等待，不能持inbox锁进入它。

## Baseline and validation

- 原M2隔离runtime的BASE-07：10000历史，active<=16，末尾10006 Queue entries，errors=0。
- 证据根：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M3/2026-11-01/`；完整命令和binary hash由runner保存。
- LIFE-01：真实Native 1k/10k/100k；完成后与实测resident精确比较。
- LIFE-02/03：延迟B、真实QueueGate、旧新ID、raw COM保持和同pointer重包装。
- LIFE-04：真实pending readback的Resize与全像素oracle；保持池ReleaseRecordedResources。
- LIFE-05：真实COPY Queue、独立completion Fence、upload/readback payload；Direct drain期间外部工作仍被gate阻塞，raw COM保持状态。
- 无Native notifier支持时明确失败，不静默漏删/假装有界；当前RTX5070的100k Debug/10k GBV LIFE及实际DXR资源路径已通过。
- 独立退役checkpoint A=`507ec1b1`，Overlay checkpoint B=`418fbeb9`；最终功能、Submit、全局性能和环境限制统一见progress.md，不从本审计推断阶段已通过。

Microsoft API语义：
[ID3DDestructionNotifier](https://learn.microsoft.com/en-us/windows/win32/api/d3dcommon/nn-d3dcommon-id3ddestructionotifier)、
[RegisterDestructionCallback](https://learn.microsoft.com/en-us/windows/win32/api/d3dcommon/nf-d3dcommon-id3ddestructionotifier-registerdestructioncallback)。
callback只使用预存ID与inbox，不访问正在析构的Native对象。
