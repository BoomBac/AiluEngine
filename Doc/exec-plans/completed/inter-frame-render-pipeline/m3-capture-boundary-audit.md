# M3 FrameCaptureService CPU boundary audit

Status: SOURCE IMPLEMENTED; NOT BUILT / NOT RUN by this owner. CPU credit remains one. Root owns concentrated build/runtime evidence.

## Purpose and scope

Protect the existing raw `FrameCaptureSession *` borrow while a newer frontend frame reserves its identity. No session cloning, GPU idle, new
submission protocol or capture transport redesign. Only FrameCaptureService.cpp/.h change here; root updates its two recorder-retired callers.

## Producer / consumer inventory

| Caller / borrower | Contract | Boundary |
| --- | --- | --- |
| RenderPipeline::Render, after ReserveSubmissionFrame and before NewFrame/BeginSubmissionFrame | Main may request cancellation or arm the next session while backend N still records | Conditional BeginFrame CPU wait and prefix drain before any session mutation |
| RenderGraph::Execute / CapturedTextureCapture::PrepareGraph and RecordPass | Frontend preparation borrows the active session synchronously | A new admission cannot occur inside an already open unsealed frontend frame |
| GpuCommandWorker::RecordCommandGroup / parallel recording batches | Each writer belongs to the active session; jobs may retain raw writer pointers until join | Wait old sealed CPU completion; prefix drain also joins standalone queued writers |
| GraphicsAnalyzerWindow | UI only requests cancellation | Atomic request is consumed at a later safe capture admission boundary |
| Ordinary direct Main CancelCapture / native capture tests | Existing captures may have queued standalone or sealed consumers | Drain old sealed CPU frame plus prefix before deleting session |
| GraphicsContext::OnWorkerAbortFrame | Recording jobs and active writer stack borrowers are retired by the caller's abort protocol | Explicit CancelCaptureAfterRecorderRetirement, no self-wait or owner-pump recursion |
| D3DContext::ImmediateRecordingGuard failure | Guard clears native capture writer and returns/cancels the native list before canceling | Explicit recorder-retired entry; never recursively flush its existing immediate/Pause scope |
| EngineRuntime::Shutdown | Application stops asynchronous rendering; runtime drains jobs/GPU before image-capture shutdown | Existing direct CancelCapture takes the ordinary Main boundary; teardown caller must already have relinquished frontend recording |
| CapturedTexture asynchronous transports | Callbacks retain image slots/session IDs, not the mutable FrameCaptureSession | Existing image cancellation remains outside service mutex; native/readback lifetime stays independently fenced |

## Boundary implementation

BeginFrame first reads capture/cancel request flags and state. Idle/Ready with neither request returns before touching GraphicsContext. Armed with a
capture request, pending cancel, Capturing or Finalizing enters the rare boundary. Main waits an open frame only when sealed, then calls
FlushPendingCommands. No GPU wait, new Seal, frame-counter inference or unconditional normal-frame drain is added. A missing graphics context retains
CPU-only service behavior.

The helper deliberately does not use TryWaitForDestructiveRenderBoundary: the pipeline has already reserved the next frontend identity, which makes
that generic API reject even though the new frame has not admitted backend consumers. Instead it checks actual Worker open/sealed state. An open
unsealed frame returns unsafe; BeginFrame throws without consuming request flags or modifying session ownership. The service mutex is not held
while waiting/draining, so the old backend may enter FinalizeFrame, exchange/delete its session and publish Ready normally.

Ordinary CancelCapture uses the same CPU boundary. An unsealed producer or a foreign thread only sets RequestCancelCapture and returns; it never
exchanges/deletes the raw session. After a successful boundary it invokes CancelCaptureAfterRecorderRetirement. BeginFrame already established the
boundary and invokes that explicit entry directly when consuming a cancel request, avoiding a second drain.

CancelCaptureAfterRecorderRetirement is the original cancellation body: exchange active session and state under the service mutex, then cancel image
transports and delete session outside. It never waits or pumps. The public name and header contract make the caller's join/borrow obligation explicit.
This distinction is required even on Main: RunSync/FlushPending/Stop aborts and immediate failure cleanup can execute inside owner-pump/Pause scopes;
thread identity alone cannot establish permission to reenter the Worker. Existing asynchronous aborts likewise need no self-wait.

Root integration was confirmed in source at GraphicsContext::OnWorkerAbortFrame and D3DContext's ImmediateRecordingGuard failure branch. No other
foreign-thread caller is entitled to the explicit retired entry without proving all session/writer borrowers retired. Pooled native buffers clear their
writer on reuse; a dormant pointer is not permission for future recording after retirement.

## Validation and limits

Pure source checks: both edited files retain CRLF, no new trailing whitespace or lines over160 columns; the boundary contains WaitForSubmissionFrame
and FlushPendingCommands, no GPU wait or generic TryWait. No build, native run or binary inspection was executed during the coordinated sampling
window. Root's retry and capture/abort tests remain required evidence. Capacity2 behavior, multi-frame capture scheduling and cancellation presentation
semantics are not established by this change.

## Standalone capture fixture migration

Native CAPTURED-TEXTURE initially failed its graph/image count with errors0 because old standalone test contexts left frame index0 while the session
was armed for a nonzero backend diagnostic frame. Six directly related capture headers now supply that same explicit diagnostic identity; no library
fallback or relaxed session check was introduced. The next run passed full-history modes0/1/2, retained physical reuse, metadata/thumbnails/budgets,
unsupported formats and uninitialized graph handling, then found two manual scenarios that bypassed the helper's allocation-epoch advance. Those
manual RequestCapture paths now open a real standalone slot before graph recording; the production open-slot guard remains strict. The full capture
gate is still pending rebuild/retry.
