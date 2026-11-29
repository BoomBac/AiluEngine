# M4 — Captured Texture Preview & Final Validation

## Purpose

让 Graphics Analyzer 不仅能观察当前运行中的纹理，还能在目标 Frame Capture 完成后查看当时捕获的纹理结果。

同时完成资源生命周期展示、预算控制、最终性能和架构验收。

## Scope

- 明确区分 Live Preview 与 Captured Preview。
- 实现受预算控制的 Capture-time Texture Thumbnail。
- 提供显式的 Full Output History 选项；默认关闭。
- 支持捕获指定 Pass / Resource 的 Before / After 输出。
- 捕获结果携带 Frame / View / Graph Execution / Resource Identity。
- Capture 完成后允许在后续 Frame 运行时继续查看已捕获图像。
- 在数据可靠时展示逻辑 Resource Lifetime。
- 在存在可映射的 GPU Timestamp 数据源时展示 Pass GPU Timeline。
- 完成旧窗口入口收敛、文档更新和最终回归。

## Non-goals

- 不实现完整 GPU Replay。
- 不默认捕获每个 Pass 的所有输出。
- 不无限保留多个 Frame 的高分辨率历史。
- 不为 GPU Timeline 重写一套通用 RHI Query System。
- 不把 Logical Resource Lifetime 冒充真实物理显存占用。
- 不复制 S7 已有的离线 Capture / HTML / CLI 导出功能。

## Architecture Constraints

### 1. Live vs Captured Preview

Live Preview：

- 继续使用 Renderer 持有的 `RenderGraphTextureDebugger`。
- 使用当前 Graph 的有效 Pass Access Boundary。
- 通过已有 Preview Request / Generation 机制提交。
- 不跨帧持有源 transient Texture 裸指针。

Captured Preview：

- 必须在目标 Frame 执行时完成 GPU Copy / Resolve / Readback。
- 结果必须独立于源 transient resource。
- Capture 完成后，源资源池复用不能改变已捕获图像。
- UI 必须标记源 Frame / View / Graph Execution。
- 新请求不能把旧图像和新 Metadata 无标记地混合。

### 2. Capture Output Modes

现有 `FrameCaptureOptions` 已定义：

- `kMetadataOnly`
- `kOutputThumbnails`
- `kFullOutputHistory`

M4 必须先核实现有模式是否有真实图像数据路径。不能仅根据枚举存在就认为功能已实现。

建议语义：

| 模式 | 行为 | 默认 |
|---|---|---|
| MetadataOnly | 仅保留元数据 | 是 |
| OutputThumbnails | 对明确选择的 Pass / Resource 输出生成低分辨率结果 | 否 |
| FullOutputHistory | 对明确选择的输出保存更完整的子资源结果 | 否 |

禁止默认对所有 Pass 做全分辨率 Copy。

### 3. Budget

至少分开核算：

- GPU Preview Target Bytes。
- Readback Buffer Bytes。
- CPU Captured Image Bytes。
- Capture Metadata Bytes。

不要把 CPU `_memory_budget` 当成 GPU 预算直接使用。

超预算时：

- Capture 开始前拒绝；或
- 明确标记部分 Capture / 截断。

不能将部分结果标记为完整 Capture。

### 4. GPU Synchronization / Lifetime

- GPU Copy / Resolve 必须进入 Graph / RHI 的有效资源访问协议。
- 源 Resource 的读取必须有正确的 Resource State / Barrier。
- 目标资源在 GPU 写入完成前不能回收。
- Readback Buffer 在 Fence 完成前不能释放。
- 取消 Capture 不得提前释放仍被 GPU 使用的资源。
- 关闭窗口不能破坏已经完成的 Captured Preview。
- 不允许为 UI 显示同步等待 GPU idle。

### 5. Resource Lifetime

RenderGraph 的逻辑 First Use / Last Use 与物理资源池 Alias 不是同一概念。

显示时必须区分：

- Logical Resource Lifetime。
- Physical Allocation / Pool Lease。
- Aliasing Relationship（只有存在可靠数据时）。
- Estimated Memory（必须标记估算来源）。

没有可靠数据时显示 unavailable，不从 Texture Descriptor 直接推断实际 GPU Memory。

### 6. GPU Timeline

只有存在可映射到 Graph Pass / Frame Capture 的 GPU Timestamp 时才展示 GPU Duration。

- CPU Record Time 不等于 GPU Execution Time。
- Command Submission Order 不等于 GPU 完成时间。
- Tracy / GPU Profiler 的 Scope 只有在能稳定映射到 Pass Identity 时才用于 Pass Timeline。
- 没有可靠数据时标记 unavailable，不创建虚假的 0 ms。

## Baseline

- 现有 Texture Debugger 支持当前 Graph 的 Preview / Thumbnail / Freeze。
- FrameCapture 默认 UI 使用 MetadataOnly。
- FrameCapture 当前数据模型没有已确认的历史 Texture Pixel Store。
- RenderGraph Snapshot 有 Texture Physical Description，但不保留历史纹理内容。
- RenderGraph ResourceVersion 有逻辑 First / Last Use，但 Snapshot 未必完整公开。
- 真实 GPU Timestamp 与 Pass Identity 的映射需要 M0 / M1 审计确认。

## Target Outcome

Capture 完成后：

1. Graphics Analyzer 保留该 Frame 的 Pass / Resource / Dependency 元数据。
2. 对明确选择的输出，显示捕获时生成的独立图像。
3. 后续 Frame 继续运行，历史图像仍保持原样。
4. Live Preview 恢复后继续观察当前 Graph。
5. 所有图像都有明确 Frame / View / Graph Execution 来源。
6. 预算、失败、取消、截断和不支持格式都有明确状态。

## Relevant Files

- `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`
- `Engine/Inc/Render/FrameDebugger/FrameCapture.h`
- `Engine/Inc/Render/FrameDebugger/FrameCaptureSession.h`
- `Engine/Src/Render/FrameDebugger/FrameCaptureService.cpp`
- `Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp`
- `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Engine/Inc/Render/RenderGraph/DebugTexturePreviewTypes.h`
- `Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp`
- `Engine/Inc/Render/ImageCapture/ImageCaptureService.h`
- `Engine/Src/Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.cpp`
- `Engine/Src/RHI/DX12/D3DContext.cpp`
- M2 Graphics Analyzer Preview Panel
- M3 RenderGraphCanvas / Resource Inspector
- `Engine/Inc/Render/FrameDebugger/CapturedTextureImage.h` 与对应 `.cpp`：immutable CPU像素、预算估算与线程安全slot。
- `Engine/Inc/Render/FrameDebugger/CapturedTextureCapture.h` 与对应 `.cpp`：selection绑定、preflight、pass边界readback adapter。
- `Engine/Src/Render/ImageCapture/ImageCaptureService.cpp`、`Engine/Src/Framework/Common/EngineRuntime.cpp`：memory sink与shutdown retirement。
- `Editor/Inc/Widgets/GraphicsAnalyzerWindow.h`、`RenderGraphTexturePanel.h` 与对应 `.cpp`：显式范围、状态、历史上传与逻辑Lifetime。
- `Test/CapturedTextureImageSmoke.cpp`、`CapturedTextureNativeValidation.h`、`CapturedTextureAcceptance.py`、`RhiValidation.cpp`、`CMakeLists.txt`。

## Milestones

M4 是最终功能阶段。M4 完成后执行最终集成验收和文档收尾。

## Current Milestone

M4 — Captured Texture Preview & Final Validation。

## Implementation

### Step 1 — Audit Existing ImageCapture

1. 读取 `ImageCaptureService` 和 `RenderGraphImageCaptureBridge`。
2. 确认它们捕获的是 Input、Output 还是独立 Render Pass。
3. 确认捕获时间点、GPU Copy / Resolve、Readback、Fence 和输出生命周期。
4. 确认能否复用现有路径生成 Graphics Analyzer 的 Captured Preview。
5. 如果现有 ImageCapture 语义不匹配，先记录最小缺口，不要直接复制第二套实现。

### Step 2 — Define Capture Selection

允许用户在 Capture 前选择：

- 指定 Pass。
- 指定 Resource。
- Before / After。
- Mip / Slice 范围。
- Thumbnail 或 Full History。

Capture 开始时固定选择集合和预算。Capture 执行期间不允许 UI 修改已提交的 Capture Selection。

### Step 3 — Capture-time GPU Work

1. 在目标 Pass 的有效访问边界安排 Preview / Copy。
2. 对输入和输出分别定义准确时刻。
3. 对 MSAA 使用明确的 Resolve 语义；不支持的格式显示原因。
4. 对 Mip / Array Slice 使用准确 Subresource Range。
5. 不改变原 Pass 的 Load / Store / Discard 语义。
6. 观察 Pass 不得产生未声明的资源访问。
7. 将结果写入独立、可管理的 Preview Target 或 Readback Buffer。

### Step 4 — Publish Captured Result

结果必须包含：

```text
capture_revision
frame_index
view_id
graph_execution_id
pass_record_index
resource_handle_id
resource_version
access_index
is_output
mip_level
array_slice
display_parameters
capture_status
```

图像与 Metadata 必须通过同一 Capture Identity 关联。

### Step 5 — UI Integration

- Live / Captured 模式切换。
- Captured Preview 显示源 Frame 和 View。
- Captured Preview 不随当前 Graph 更新。
- 恢复 Live 后重新绑定当前 Snapshot。
- Capture 失败、超预算、未初始化、Discard、格式不支持时显示具体原因。
- 资源被销毁、窗口关闭或 Scene 切换时，不得访问失效源资源。

### Step 6 — Lifetime / Timeline

1. 若 Snapshot 已有 First / Last Use，展示逻辑 Resource Lifetime。
2. 若能获得物理 Pool / Alias 信息，独立展示，不与逻辑 Lifetime 混淆。
3. 检查 GPU Timestamp 数据源是否可映射到 Pass Identity。
4. 若能映射，展示 GPU Duration / Timeline。
5. 若不能映射，明确标记 unavailable 并写入 Known Follow-ups。

### Step 7 — Final Integration

- 旧窗口不再作为默认入口。
- 公共 Dock / Menu 注册由集成者完成。
- 更新 `Doc/architecture/render-graph.md` 和 `rendering.md`，只记录已验收事实。
- 检查 S7 的离线 Viewer 数据交接。
- 删除仅在迁移期使用的重复 UI 代码，但不删除仍有调用方的 Engine 服务。
- 提交前检查 diff、文件 allowlist 和完整构建。

## Progress

状态：`ACCEPTED`。用户授权的主干M4实现与对应验收完成。实现边界及E4证据目录见progress.md。

实现、GPU/原生UI及Capture-off匹配A/B验收完成。E4为
`F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m4-01/`。全部代码未提交，保留主干原有及并行任务修改。

### Implemented data flow

`CapturedTextureCapture` 在目标 Graph 的不可变 snapshot 中绑定显式 selection，并在原 pass 的 Before/After command 内记录既有 ImageCapture readback。
选择用 View + 同 View execution ordinal + pass declaration/access/direction 定位；目标帧绑定实际 revision/frame/execution/RGHandle version。
名称只校验选择是否漂移。默认 MetadataOnly；最多16个选择、64个子资源结果，选择和预算在 RequestCapture 时复制冻结。
GPU-preview逻辑payload/readback/CPU历史分别默认64/128/128MiB，metadata沿用 session budget。Thumbnail先读完整选中mip，再在CPU缩小。
不支持的格式、MSAA、维度、Discard、无生产者、缺失执行、越界或预算失败均有明确状态，不生成替代历史像素。

既有post-submit fence完成后，背景任务转换并发布独立linear RGBA32F。Slot为线程安全的first-terminal-wins；回调使用weak ownership。
取消只禁止后续发布，已提交native source/readback继续保留至真实fence；memory session在terminal、无inflight且转换future结束后才清理。
Editor主线程从完成CPU值创建自己的Texture2D，通道转换使用私有上传副本；窗口关闭清理UI请求/上传缓存，已完成历史仍由FrameCapture持有。
新捕获替换旧结果时取消旧pending transport，外部读者保留的完成图像不变。shutdown先Drain，再取消FrameCapture，最后关闭ImageCaptureService。

逻辑Lifetime来自同一immutable graph中精确handle version的访问范围；物理allocation/aliasing和可映射GPU timestamp没有可靠来源，显示unavailable。
旧窗口入口收敛到Legacy Graphics Tools，仍复用迁移后的Panel；S7 JSON v1及原四源文件standalone fixture保持兼容，不新增像素导出schema。

## Decision Log

- D4.1：历史 Texture 必须在目标 Frame 执行时复制，不得事后 Resolve transient handle。
- D4.2：MetadataOnly 是默认模式。
- D4.3：GPU / CPU Capture Budget 分开计算。
- D4.4：GPU Timeline 和物理 Memory 只展示有可靠数据来源的指标。
- D4.5：复用原pass内ImageCapture边界，而非后置Live preview pass；使用独立CPU像素，不留存历史transient resolve。
- D4.6：readback footprint逐子资源以base0查询，再按512字节对齐累加offset，修复原多mip相对/绝对大小混用。

## Surprises & Discoveries

- 原多mip GetCopyableFootprints缺陷已修复；一个readback命令中6个子资源的逐像素oracle通过。
- 资源池按首个可用entry选择，单Graph后续帧可能永远复用较早entry。夹具改为保持每帧3个并发lease，并严格验证原捕获wrapper实际被复用。
- UNORM夹具原clear输入0.5遇到半码舍入差异（127/255与128/255）。改为提交明确bytegrid码值；16个texel仍按原1e-6精度校验。
- UI中真实prefilter纹理10mip范围可提交，但该源格式转换不支持，显示10个Unsupported。此尝试未记作多mip像素UI通过。
- 历史失败全部保留：native-pixels-01启动参数、02池复用前提、03/04 UNORM夹具；最终05通过，不覆盖失败目录。

## Validation

### Texture Correctness

- [x] 已知frame/phase/mip/slice/quadrant图案：43张结果、1352个texel，严格1e-6。
- [x] 24个后续真实frame，每帧3个graph，历史图像bytes不变；原生UI Live推进后历史ROI hash不变。
- [x] 原捕获transient wrapper在后续帧实际被复用，frame/fence/slot/identity CSV留档。
- [x] 原pass Before/After不同phase，末尾另一次覆盖不能改变历史。
- [x] 3 mip × 2 slice区分图案；serial、同步jobs、异步jobs、2 View/3 executions逐图oracle通过。
- [x] Unsupported/Discard/无生产者编译失败/缺失执行明确返回原因，无伪造像素。

### Budget / Lifetime

- [x] MetadataOnly没有image slot或image/readback/upload字节；source guard不录制额外copy。
- [x] Thumbnail显式开启并独立核算完整source readback与缩略后payload。
- [x] Full Output History由UI显式选择，完整选中mip尺寸通过oracle。
- [x] 三种独立tiny budget均拒绝且标记partial。
- [x] GPU gate挂起期间取消不发布图像，inflight维持至真实fence。
- [x] Fence前后readback accounting及释放检查通过。
- [x] 原生窗口完成图像close/reopen身份与像素不变；UI未实际观察到pending，严格在途检查由backend gate完成。
- [x] capture/slot/pixels weak references释放，memory session清理通过；UI上传缓存通过既有RHI生命周期释放，不声明全Engine无泄漏。

### Timeline / Resource Lifetime

- [x] N/A：未找到能可靠关联capture/pass的GPU timestamp source，不展示伪造Duration/Timeline。
- [x] CPU Record Time不作为GPU时间。
- [x] Logical Lifetime单独展示，Physical Allocation/Aliasing明确unavailable。
- [x] 缺失指标显示unavailable，而非0。

### Final Acceptance

- [x] 主干完整build-debug最终exit0；私有源码/资源/构建/输出的Editor及RhiValidation编译exit0，产品overlay按hash核验。
- [x] GRAPHICS-CAPTURE、RG-CONTRACT、CMD-WORKER和CAPTURED-TEXTURE通过，全部D3D debug errors0；默认DDS完整64texel/PNG头回归通过。
- [x] 原生MetadataOnly/thumbnail/full、Live/Captured、通道/导航、Light/Dark和close/reopen通过，实际截图检查通过。
- [x] 后续Live帧不改变历史；结果无source graph/Texture/UI裸指针，weak回收检查通过；不扩展为完整Engine leak认证。
- [x] 匹配配置8run/1440sample严格PASS；Debug串行50-pass p50 A15.37820/B14.99295ms，无正向中位数差；进程peak memory中位数亦无增加。
- [x] S7 v1 standalone导出/loader/DOT通过；四份长期架构文档更新。
- [x] 最终diff范围自审与清理通过；保留其他任务修改、51个产品源码hash一致、Main未变、正常退出与lease重获；不冒充用户人工review。

Capture-off证据：E4/capture-off-ab-02/ab-result.json、memory-arm-summary.json。固定ABBAABBA，每run warmup60/sample180、seed17；
原GpuBenchmark严格oracle和CPU-idle门槛未变。比较整个当前dirty Engine与edab2647，不单独归因M4。
较大arm内run中位range0.42170ms，B−A为−0.38525ms（−2.505%），不把负差值宣称为性能优化。
Windows进程内存包括启动/cache/driver/teardown，不等同post-warmup分配或leak认证；该边界与Release/并行/GPU busy time未覆盖一并保留。
首个A/B目录因隔离fixture缺ShaderFeatureInterop.h被原strict oracle判INVALID；补齐同一baseline include后使用新02目录重跑，未覆盖失败或修改oracle。

## Known Follow-ups

- 完整 GPU Replay。
- Shader Debugger。
- 多 Frame Capture Ring Buffer。
- 高级 Resource Aliasing 可视化。
- 跨 Frame Graph Diff。
- 更高级的 GPU Timeline 和 Queue Scheduling 分析。
- Metadata已Ready但image仍Pending时，切到Live会禁用Cancel按钮；切回Captured可取消。保持为低优先级可用性follow-up，不影响transport取消/fence协议。

以上不影响本次核心交付，不得为了扩展范围阻塞已完成的核心验收。

## Outcomes

M4 ACCEPTED，M0–M4整体完成。历史像素、预算/生命周期、原生UI与既有回归通过；Capture-off性能按上述Debug范围验收。
GPU timestamp/physical aliasing unavailable、unsupported格式、实际UI多mip像素未覆盖及低优先级Cancel可用性限制均保留。

## Resume Protocol

读取README/progress/本文件及E4机器结果，核对主干dirty与51文件产品overlay证据。若历史纹理不正确，优先检查捕获边界、Resource State、Fence和生命周期，
不得通过延迟到帧末读取源Texture绕过。GPU验证取得统一lease，不复用旧PID/坐标；新输出必须使用F盘新目录。
