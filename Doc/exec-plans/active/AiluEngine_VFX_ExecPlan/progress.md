# Progress — AiluEngine AI Native VFX

## Current Milestone

**M3 COMPLETE — automated acceptance passed (2026-12-04). Stop at this milestone; M4 is not started.**

M1–M3 原始实现工作树：`F:/AiluEngine/Worktrees/vfx-m1`，HEAD baseline
`0ea5818bdf559c62a5545e2455f509ec3288d8da`；原始验收和隔离构建证据保留在 M1/M2/M3 报告中。
2026-12-04 主干集成基于 `master` 的 `c1d7e972968223e8579588aece5d51871b91c37a`，集成工作树为
`F:/AiluEngine/Worktrees/vfx-main-integration`，独立构建输出为 `E:/AiluEngineIsolated/vfx-main-integration`。
任务差异、主干生命周期适配、后台 Debug/CPU/GPU/RPC/生命周期复验均通过，详见
[merge-validation-report.md](merge-validation-report.md)。原工作树和主干既有改动受到逐文件保护；最终 refs 和快进结果见
`F:/AiluEngine/TestArtifacts/VFX/MergeToMaster-20261204/merge-result.json`。未推送远端，没有关闭用户 Editor。
所有验证子进程隐藏／后台运行；Editor 使用 offscreen。

## Progress

- [x] M1 — Asset / CPU Simulation / Agent Authoring
- [x] M2 — Scene / Render / Playback
- [x] M3 — Independent Preview / Capture / Diagnostics / Agent Feedback
- [ ] M4 — Human Editor
- [ ] M5 — Composition / Gameplay / End-to-end Acceptance

M1 and M2 details remain in their milestone files and validation reports. M3 delivered bounded independent preview sessions, fixed-step replay,
real RenderGraph/ImageCaptureService PNG feedback, numerical observation/samples, revision pinning/stale behavior and lifecycle cancellation.
Final gate results and commands: [m3-validation-report.md](m3-validation-report.md).

## Decision Log

| ID | 决策 | 原因 |
|---|---|---|
| D001 | CPU simulation only | 用户明确要求；保留 GPU 接入边界，不写空后端 |
| D002 | Emitter 固定阶段、固定顺序，参数化 | 易于 AI 编辑与验证、降低运行时与维护成本 |
| D003 | Agent 与 GUI 共享 Authoring | 消除 GUI-only 和两套编辑逻辑 |
| D004 | 使用现有 Asset revision、CommandManager、Automation Registry、Capture | 基线具备对应设施，避免重复建设 |
| D005 | M3 先完成 Agent 观察闭环，再制作人类专用编辑器 | AI Native 是目标而非事后适配 |
| D006 | GPU 自定义模拟、任意脚本和 VFX Graph 延后 | 当前 CPU 版本不需引入编译器/VM；复用已有材质 Shader 输出能力 |
| D007 | M2 采用独立透明粒子 Pass，暂不全局透明排序 | 限定侵入范围；局限需要明确文档与测试 |
| D008 | M1 文件分工：Engine 模型/codec、CPU 模拟、Editor Authoring 各有独占新文件；集成者统一修改现有共享入口并集中构建 | 已阅读 S1–S7 PARALLEL_PROTOCOL；该文档的任务 allowlist 仅适用外围 sprint，VFX 实施范围以本计划为准 |
| D009 | 使用 Asset 编辑 revision + AssetRegistry snapshot revision 校验 Copy-on-edit 发布；Undo/Redo 产生新 token | 现有 Asset::CopyFrom 保留编辑 revision，而 reload/发布会推进 registry revision；两个 token 防止覆盖 reload 或外部修改 |
| D010 | VfxAssetDocument 复用统一 Header，body 保存 canonical codec JSON，运行时持有 typed VfxEffectDesc | 避免为固定参数引入通用反射或第二套资产模型；Handler、Authoring 和 build closure 共用严格 codec |
| D011 | World velocity applies the birth transform linear part and normalizes to preserve authored speed; nonuniform scale may turn oblique directions | Matches the owning Math::TransformNormal implementation; schema, source and tests use this explicit policy. World size remains authored size; Local output size follows current scale |
| D012 | Private particle age uses f64; tagged dense particle storage uses existing kScene, allocated_bytes measures particle reserve only | Avoid age accumulation stalling across supported step/lifetime ranges; do not introduce a new allocator subsystem or imply whole-instance memory coverage |
| D013 | M3 previews own an independent Scene/System/Camera/target and use the same renderer | No SceneMgr switching, second simulator or fake renderer |
| D014 | Publication changes stale the pinned session; close/create binds latest | Restart only resets time on a current snapshot; completed old captures remain readable/versioned |
| D015 | Capture requires Registry SafeWrite and trusted-host ExternalEffect | Preserve both permission checks; pure reads remain ReadOnly |
| D016 | PNG captures are final postprocess output, opaque dark/black/light, with fixed Deferred Lit/EV/AA policy | Existing ToneMapping writes alpha1; do not advertise transparent output or depend on user viewport mode |
| D017 | Use published f32 fixed_step for floor(time/step+epsilon), record requested/actual time separately | Avoid pretending author input is exact double simulation time; Finished may stop before requested time |
| D018 | Set preview output size before LookTo rebuilds projection | OutputSize alone changes fields and does not rebuild matrices; do not alter the global Camera contract |
| D019 | Validate reload through existing explicit asset.reimport in a private fixture | Engine .alasset auto-watch is not an implemented reload path; no watcher subsystem added |


## Surprises & Discoveries

- Physical worktree and output isolation are both necessary. Earlier M1 isolation correction and original dirty baseline evidence remain under M1/M2 artifacts.
- VfxAsset is an Object payload. Asset metadata supplies GUID/edit revision; AssetRegistry handle supplies published revision. Do not call metadata APIs on the payload.
- Scene::PrepareForRender provides a zero-clock owner boundary for independent render data; it omits script/gameplay/global camera updates.
- Delayed multiple zero-time bursts must read the pre-loop emitted flag, then write the accumulated flag after all same-time bursts are visited.
- Preview camera projection must be rebuilt after setting output size. Final square/wide/portrait native checks and matching Scene/Preview images pass.
- Forced Lit must be applied before gating postprocess. Final GPU tests preserve exposure under global Wireframe mode with identical PNG output.
- Native readback can already be `finalizing` while work is in flight. Lifecycle gates use real submitted/in-flight/completed counts, not a state-name shortcut.
- Earlier failed test adapters confused nested diagnostics, lazy metadata, sample frame counters, and seek-vs-step time semantics. Failures are preserved;
  final run-06 passes the complete workflow and ReadOnly probe together. No assertions were relaxed to ignore a product rendering defect.
- FileWatcher does not reload .alasset documents automatically. The explicit Registry reimport route passed snapshot/stale/rebind acceptance.

## Validation

2026-12-04 主干集成复验全部通过，详见 [merge-validation-report.md](merge-validation-report.md)。下表保留 M3 原始验收证据。

| Gate | Final evidence / result |
|---|---|
| Concentrated Debug build | build-08 PASS: Engine/Editor/Player and all8 smoke targets |
| CPU | runtime-04 all6 PASS; CPU simulator/authoring code unchanged in final Renderer/Editor corrections |
| Raw shader pixels | gpu-01 all17 PASS: blend modes, HDR, flipbook, depth/soft cases and per-view isolation; native errors0 |
| Complete render pipeline | gpu-02 PASS:673 frames,3 views,TAA/Bloom,3 resource cycles,native errors0 |
| Global mode / exposure | gpu-02 forced Lit EV-2 PNGs under global Lit/Wireframe: max delta0; EV0 changes output energy |
| Agent RPC | run-06 PASS_RPC_AND_REAL_IMAGES,8 PNGs,rewind/direct max delta0,repair/baseline delta0,ReadOnly rejection; both exits0 |
| Native lifecycle | lifecycle-03 PASS,exit0; square/wide/portrait projection;3 real in-flight cancellation/handoff cases; replacement PNG valid |
| Reload | reimport-launch-01 PASS,exit0;snapshot1→2,old capture tokens retained,stale/recreate,simulation and PNG delta0 |
| Same configuration | scene-preview-final-images PASS:whole256² PNG max channel delta1/255,statistics equal at tick29,no crop/mask/rescale; exit0 |
| Real model feedback | manual-feedback/run-01:root viewed alpha0 defect and repaired PNGs;18 live particles,alpha_max0→.58625,2439 changed pixels |

Machine aggregation: `acceptance.json`. Task-only diff/clean-filter/private apply checks and source tree are recorded by `review/vfx-m3-manifest.json`.
Failed/interrupted intermediate runs remain intact. Before this consolidation, the full append-only progress history was saved as
`progress-before-m3-closeout.md` under the M3 artifact root.

## Blockers

None for M3. External MCP bridge, artistic quality, performance, non-DX12 platforms and M4 native widgets are not claimed.

## Next Step

Wait at the M3 boundary. On a new instruction to continue implementation, read README, this file and m4-editor.md; reuse existing authoring/preview
services. Read UI design/layout contracts before adding widgets. Preserve the user's background-verification and concentrated-build preferences.

## Known Follow-ups

The existing plan retains GPU simulation, particle motion vectors/reactive masks, global cross-type transparency sorting and platform/performance work.
M4/M5 scope remains as defined in README; no GUI-only authoring channel or parallel simulator is needed. Automatic playback is bounded and clamps
catch-up to .25s/update; high requested speed is not a wall-clock guarantee when that limit is hit. Capture/seek uses explicit fixed ticks.

## Outcomes

M3 closes Agent create→preview→actual PNG/statistics→diagnose→patch→recapture through the existing Registry. Independent scene ownership,
metadata/snapshot versions, bounds and numerical samples, render-only filters, fixed camera/EV/AA, bounded jobs and stale/cancel/close/handoff behavior
have executable evidence. The real projection and postprocess-order defects found by stronger validation were corrected and regression-tested.
The parent ExecPlan remains active because M4/M5 are unfinished. M1–M3 已形成经过复验的主干集成提交；未推送远端。
最终合并 refs 和既有改动保护结果见 merge-validation-report.md 指向的 merge-result.json。

## Resume Protocol

1. Confirm physical worktree/branch and current dirty state; do not reset or stage unrelated baseline changes.
2. Use milestone and validation reports as state; original M1/M2 private trees and M3 baseline-source remain available for review.
3. M3 has no open acceptance work. Begin M4 only on a subsequent user instruction, one milestone per turn.
4. Keep verification hidden/background, use build-debug, collect necessary edits before compiling, and save artifacts only under F:/AiluEngine/TestArtifacts/.
