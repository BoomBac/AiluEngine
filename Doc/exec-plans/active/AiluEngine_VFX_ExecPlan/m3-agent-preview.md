# M3 — AI Native Preview / Capture / Runtime Diagnostics

## Purpose / Scope

闭合 Agent 创作反馈环：创建 → 固定时间预览 → 获取实际画面/诊断 → 修改 → 对比。提供独立于当前场景、可复现、可取消、预算受控的预览。M3 是 AI Native 的核心里程碑；不接受只有操作接口而没有真实可读的视觉反馈。

## Baseline / Relevant Files

`Editor/Inc/Animation/AssetPreviewViewport3D.h` 支持 mesh/overlay/camera，异步 PSO 就绪，但不是通用 VFX scene renderer；`ViewCaptureService.*` 现有仅 Scene/Game/Camera；`Engine/Inc/Render/ImageCapture/{ImageCaptureService.h,ImageCaptureTypes.h}` 已有 BeginSequence/CaptureOnce/TryCapture/GetStatus、PNG/HDR、memory sink 与异步完成。`AutomationCaptureService.cpp` 的 capture/status/read/cancel、`AutomationBatchRunner.cpp` 作为任务/轮询/证据输出参考。复用 M1/M2 的 VfxAsset/Runtime/RenderFeature，不另写一个简化模拟器或 fake preview renderer。

## 1. Independent Preview Session

- Editor 侧 `VfxPreview` 拥有独立预览 scene 或符合现有 renderer 的轻量预览上下文、VfxInstance、相机、可选 ground/reference mesh、背景、render target、session generation。先核对真实 viewport 与 scene/capture job 接口，选最小可复用方案；不允许污染 active scene、GameView camera、选中实体、undo history 或 game clock。允许复用 AssetPreviewViewport3D 的 orbit/RT 设施，但不能通过 overlay 中直接实现另一套不遵循材质/RenderGraph 的粒子渲染。
- 实例使用同一个 CPU simulator、固定 step 与 Asset snapshot；创建时固定 seed/revision/generation，seek(t) 从 time=0 reset 并 replay（向前可沿当前 tick 继续），不实现负 dt 倒放。t 量化到明确 tick（建议 floor(t/fixed_step + epsilon)，记录 requested_time 与 actual_time）；同一 seed/tick/资产/相机/曝光下模拟结果可复现，截图只要求容差一致，不保证所有 GPU 像素 bit-identical。
- 允许指定 asset_guid，seed、playback_speed、background、camera、resolution、isolate_emitter_ids、ground、fixed_step（受 schema 范围限制）。camera 支持固定 eye/target/FOV 或 auto_fit。auto_fit 应按完整特效保守 bounds 或预扫得到相机并锁定，不能每个 capture 随粒子大小变化自动缩放而掩盖效果增长。相机、背景、曝光、分辨率、TAA setting 写入 manifest；预览默认固定曝光/稳定相机，实际渲染效果与 scene policy 差异需说明。
- isolate emitter 仅控制显示，默认保持所有模拟（未来子特效依赖仍运行）；如支持 solo simulation，另有明确 flag。对于变换相关效果，允许受控 motion path（M5 trail 需要），至少可设 preview emitter position/rotation 或时间采样的位移序列，不允许任意脚本。
- seek/prewarm/capture 多个时间点不阻塞编辑器：每帧有限 step budget（如 120 steps，按 Profile 定）；有 pending/running/completed/failed/cancelled 状态、超时、取消、session 数量与内存预算。默认可限制 2 个活跃 session、512x512、一次最多 16 samples、最长 seek 30s；范围由 describe 暴露，可根据实际预算调整。禁用不可控无限循环或无界 request。
- 资产修改成功后旧 session 标 stale 或继续显式 pinned snapshot，策略必须单一清晰。推荐默认 stale，需 restart/rebind 最新 revision，旧 capture 仍可用于 A/B 对比且 metadata 保留旧版本。正在捕获的异步作业持有引用，取消/关闭/切换 project 后不能把旧结果发布到新 session；使用 generation/weak owner guard 并安全释放 GPU/CPU readback。

## 2. Tool Contract

所有方法注册在已有 EditorAutomationRegistry，经原有 permission、schema、main-thread scheduling。命名为建议，执行时可与当前工具命名规范收敛；最终必须用真实 schema 发现测试验证。

| Method | Operation / result |
|---|---|
| `vfx.preview` | action=create/status/play/pause/restart/seek/step/set_camera/set_filter/close；session_id、asset revision、state/tick/time、pending progress |
| `vfx.capture` | session_id、times[]、resolution（或 session 默认）、output=frames/contact_sheet；capture_id / async status |
| `vfx.capture_status` / `vfx.capture_read` / `vfx.capture_cancel` | 如现有通用 capture job 机制可复用则不另注册；读取真实 PNG artifact/受控 base64、manifest、取消 |
| `vfx.inspect_runtime` | target=scene entity 或 preview session；统计、资源就绪状态、bounds、诊断、采样时刻 |
| `vfx.sample` | emitter_id、attributes、max_samples、optional histogram；受控、确定性采样；不默认 dump 全部粒子 |

Preview creation/controls/capture 属于 ephemeral state change，遵循已有权限模型（至少创建、推进、修改用 SafeWrite；纯读取用 ReadOnly；捕获使用现有 capture 的权限规则，不降权）。禁止将用户输入 path 原样传给文件 API；输出只在项目 Saved/Automation 下受控目录，使用内部生成 capture_id；读取限制 byte count。无有效 session、超时、引用缺失、资源/PSO pending、非法时间/大小均返回明确错误或 pending。

### Example workflow（拟议参数，不是已实现 API）

```json
{"action":"create","asset_guid":"<guid>","seed":42,"resolution":[512,512],"camera":"auto_fit","background":"dark","ground":true}
```

```json
{"session_id":"<session>","times":[0.0,0.05,0.15,0.3,0.6,1.2,2.0],"output":"contact_sheet"}
```

返回 job id 后 Agent 可 status/read，实际图像必须可由模型读取（MCP image content 或现有 read artifact mechanism），仅返回不可访问的本机文件路径不算通过。复用现有 Automation capture 的图像传输/大小约束；contact sheet 可复用已有 CPU image 编码设施，将每张实际渲染结果按时间排列、保留 time labels 或 manifest，必要时第一版返回多张可读 PNG + manifest 而非额外引入图像库。不能以示意图/统计代替渲染画面。

## 3. Capture Pipeline

1. 校验请求与 session version，固定 asset revision、seed、相机、RT 配置，冻结自动推进；对 times 排序 replay（保持请求顺序的 manifest），同一 tick 去重可复用 capture。
2. Seek 到目标 tick，等待 CPU 模拟完成、上传完成/资源就绪、实际对应 tick 的 render 完成；对同一 tick 重绘不重新 step。预览资源加载和 PSO 可能需要数帧（参考 AssetPreviewViewport3D 的 settle 逻辑），不能固定 delay 后就把空图标成功。
3. 用 ImageCaptureService 抓取合法 RT（PNG 推荐 tone map HDR），遵循 existing readback/fence/state restore。capture 与 simulation tick 对齐；多时间点之间禁止 advance 到下一步直到上一帧已提交正确 snapshot（不一定等待全部编码完成，资源生命周期必须正确）。后台编码/IO 复用现有 job system，不阻塞 UI。
4. 返回有序 manifest：asset guid、edit revision、published generation、session id/generation、seed、fixed_step、requested_time、actual_time、tick、camera、exposure、render mode、resolution、output image refs、diagnostics、per-emitter stats snapshot；失败明确标记缺失帧。对比捕获使用同一 seed/camera/time，否则提示不可直接比较。
5. close/cancel/reload/project change 时安全释放会话；完成记录有限保留，遵循现有 artifact cleanup 规则。禁止无界 image history。

## 4. Numerical Observation

| 字段 | 语义 / 采集策略 |
|---|---|
| alive / capacity / peak_alive | 当前存活、分配上限、生命周期峰值 |
| spawn_requested / spawned / died / dropped_spawn | 明确 per step 或累计，注明 scope/tick；预算、容量或停止发射等原因分类 |
| elapsed / tick / playback_state / step_count | 对应真实模拟状态，不将 render_frame 当 tick |
| particle bounds / size / velocity min,max | 有限值统计；无粒子为 null/empty，不返回伪造零 bounds |
| color/alpha min,max / nonfinite_count | 按需扫描；指出 HDR 是否可见、粒子是否过小/透明 |
| allocated_capacity_bytes / used_payload / upload_bytes | 区分 allocated/reserved/used，不把 payload 当 VRAM committed |
| cpu_sim_time / draw_count / cpu_sort_time / gpu_render_time | CPU 用已有 profiler，GPU 用现有 timestamp；未测时 unavailable，注明 sample scope/latency |
| texture/material status / shader/PSO readiness | missing/loading/ready/failed + reason；区别资产缺失和视觉设计错误 |
| cull status / screen bounds 或 coverage estimate | 如实现须注明 approximate，不将 bbox 当真实 pixel overdraw |

返回 `source=cpu`、`available`、`tick`、`asset_revision`、`render_frame`（如有）；未来 GPU 允许 `pending/unknown`、异步采样、延迟 timing。不得设计同步 readback 才能执行 inspect 的接口。

`vfx.sample` 限制默认 32、最大 256 粒子；可按稳定 id hash 选择可复现样本，输出 requested attributes（position/velocity/age/lifetime/size/color/seed 等），给出坐标空间；不向 Agent 暴露运行时内存指针。直方图只在确需诊断时做（如 alpha/age/velocity，有限 bins）；不建立常驻 profiling 系统。

## Validation / Acceptance Criteria

- [x] 真实 Agent 通过 registry/mcp 发现并调用 create→preview→capture→read，获得实际图像和统计，不操作 GUI、不读写源码、不临时修改用户场景。
- [x] 同一 revision/seed/tick/camera 两次 capture 的模拟摘要一致，图像在可解释容差内一致；从 t=2.0 seek 回 0.3 与直接 seek 0.3 一致。零时刻 Burst、pause/step、多个采样时间与统计一一对应。
- [x] 先创建故意错误的烟雾（alpha=0 / 容量不足），Agent 能通过 capture + inspect 定位原因，patch、重新预览后截图正确；前后图像都能读取，revision 与旧/新 snapshot 一致。
- [x] 透明、HDR、flipbook、scene depth 等使用真实 M2 shader/render path；Preview 和 scene 中相同配置结果匹配（记录曝光/TAA 差异）。
- [x] 并发/超限/取消/关闭 session/切换 project/资产 reload/PSO pending 不崩溃，不发布过时结果；active scene、camera、selection、scene revision 无副作用；preview sessions 不污染真实游戏实例。
- [x] 日志包含 schema、tool calls、capture manifest 与至少 2 组实际图像。若 Agent 客户端不能读取图像，M3 blocked，不能用“文件已保存”代替端到端反馈。

## Outcomes / Next Step / Resume

保存 capture 示例、统计/错误返回与 A/B 证据，写入 progress.md。通过后 M4 直接复用 preview/authoring，不再实现新的 UI-only 编辑通道。


## Accepted outcome (2026-12-04)

M3 automated gates complete; detailed evidence and limitations: [m3-validation-report.md](m3-validation-report.md). Final build-08 and GPU/native regressions include the discovered projection and forced-Lit postprocess fixes. Matching Scene/Preview original whole-frame PNGs differ by at most1/255; Agent image feedback, deterministic replay, real pending readback lifecycle and explicit asset reimport/version rebinding all passed. No M4 work, commit, merge or push. The parent ExecPlan remains active.
