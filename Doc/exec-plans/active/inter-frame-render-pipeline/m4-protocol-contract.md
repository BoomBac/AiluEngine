# M4 implementation contract

Status: source validated at production capacity1 / isolated mock2 after M3 source checkpoint `2d64340d`. Production remains capacity1; only CPU mock tests configure2.

## Ownership and storage

Use two stable active records plus one separate legacy/bootstrap consumer record, one ordered ingress, and at most one Main producer/reservation.
CPU record indices are unrelated to GPU slots. Reserve occupies CPU credit before slot preparation; Begin makes that record consumable and adopts only
the unbound resource suffix. Seal clears producer ownership; consumer owns the head until jobs/readers/terminal/M2 CPU publication finish. No record
pointer survives a pause acknowledgment/resume; select again by saved ID/generation to avoid ABA after owner-terminal completion/reuse.

Keep exact pure-ID waits with first/last accepted IDs, successful retired watermark and merged sparse skipped/canceled/failed ID intervals. Gaps exist
because standalone allocation epochs can jump IDs. Active records are bounded; historical POD intervals grow only on identity discontinuity/cancel,
not per ordinary successful frame. Check known success/failure/gaps before current sticky failure; later failure cannot revoke old success. An old
failure cannot be hidden by a later success watermark after Stop. No exception object/Ref is destroyed under the protocol lock.

## Worker public contract (root/owners agree these names)

- `SetFrameCapacity(u32)`, `FrameCapacity()`: owner/quiescent only;1 or2.2 requires running async Worker and nondeferred mode; no production caller2 in M4.
- `ReserveFrame(u64)`: Main/unpaused, unique valid source ID, wait for CPU credit. Record reserved but not consumable. Failure/Stop wakes credit waiters.
- `CancelFrameReservation(u64) noexcept`: cancel only reserved/not-begun matching record, return credit and remember canceled outcome; never cancel older frames.
- Existing `BeginFrame(u64, FrameTicket={})`: bind matching reservation/ticket and adopt suffix; direct CPU/legacy callers may obtain credit internally if no
  reservation yet. Pure CPU tests keep invalid slot tickets. No Main write to a consuming record's telemetry/identity.
- `SealFrame(u64)`: exact current producer; terminal once. Owner-only terminal pauses through terminal-1 before publishing Seal, then consumes that exact
  frame on Main; leaves future suffix queued. Public Pause still rejects a requested future suffix beyond an unsealed terminal.
- `WaitForFrame(u64)`: thread-safe exact outcome. Main cannot wait for its own unsealed frame; a foreign waiter can await Main's later Seal. Unknown/future/
  skipped IDs reject; canceled/failed IDs report explicit failure; already successful IDs return even if a newer frame failed.
- `DrainFrames()`: finite snapshot of begun/admitted records only; reject any unsealed target. Reserved/not-begun identity is excluded (capture setup needs this).
- `HasProducingFrame()`, `HasOutstandingFrames()`, `IsFrameAdmitted(u64)`, `IsFrameSealed(u64)`, `HasFrameProtocol()`, `IsWaitingForSeal()` are locked queries.
  HasProducing includes reservation; outstanding means begun/incomplete. HasFrameProtocol distinguishes normal frames from retained bootstrap/standalone.
- `NotifyLegacyFrame()`: wake the legacy/direct-context path; normal Begin/Seal/credit/pause/Stop use Worker CV predicates, not Application boolean handshakes.
- `CaptureProtocolSnapshot()` returns POD `SubmissionProtocolSnapshot`: `_frame_capacity`, `_reserved_frames`, `_admitted_frames`, `_ordinary_groups`,
  `_prelude_groups` (includes adopted), `_terminal_groups`, `_waiting_frame_credit`, `_waiting_group_credit`, `_pause_requested`, `_paused`,
  `_next_sequence`, `_last_completed_sequence`, `_last_acknowledged_sequence`, `_producer_frame_id`, `_consumer_frame_id`, `_last_admitted_frame_id`,
  and `_frames` array2 of POD `SubmissionFrameSnapshot` (`_frame_id`, `_begun`, `_sealed`, `_consuming`, `_ordinary_groups`, `_prelude_groups`, `_terminal_sequence`).
- Existing no-argument Seal/Wait and IsFrameOpen/HasExplicitFrame/IsFrameSealed compatibility wrappers may remain temporarily for old diagnostics. Wait
  captures the selected legacy lifecycle (also after completion/failure) before an older normal ID; a new normal Begin selects its last admitted ID; no normal production caller uses an ambiguous latest generation. Wrapper semantics must be explicit in code/docs.

## Group identity, credits and pump

Resource Prelude allowlist starts with actual `kResourceUpload` packets (create/update uses this command kind). Do not allow arbitrary Custom/dispatch/
copy/readback/draw after terminal or before Begin in normal protocol. Reject an explicitly stale source ID; never wash it to invalid and reattach N+1.
Only a matching reserved setup ID may be normalized to unbound resource suffix before its Begin; no slot-dependent upload may escape into that suffix.
Approved legacy/bootstrap direct-context behavior stays separate; ordinary production groups always belong to current begun producer.

Credits: ordinary per-frame256 high/128 low, global ordinary<=capacity*256; total Prelude<=4096 including adopted; one bypass terminal/frame; max6 recording
batches, cost1024/groups8/deadline200us unchanged. Count credit retirement by actual group kinds in submitted batches/single groups, not sequence delta.
Cancellation acknowledgment differs from executed sequence. Group credit is returned after submit/cancel, CPU frame credit only after M2 CPU publication.

Pump parameterizes selected consumer, never reads producer state, never pulls another frame/unbound suffix. Batch stores immutable frame ID and credit
counts. Prefix driver repeatedly Pump(head, fixed cutoff), leaves Registry/pump scope, publishes that head's normal completion, then selects next head.
Pause acknowledgment follows all relevant jobs/readers/pump release. Nested pause does not expand cutoff. Main sync and async share the same Pump.
Stop detaches all canceled work/records under lock, destroys/marks slots outside it, wakes every waiter with captured stop epoch and sticky error. Normal
mode switch first drains sealed records and flushes legal standalone suffix so Stop does not silently discard normal work. No fake fence/completion.

## GraphicsContext facade / callsites (root owns facade)

Add `SetSubmissionFrameCapacity`, `SubmissionFrameCapacity`, `CaptureSubmissionProtocolSnapshot`, `CancelSubmissionFrameReservation(u64)`,
`WaitForSubmissionFrame(u64)`, `DrainSubmissionFrames`, `HasOutstandingSubmissionFrames`, `IsSubmissionFrameAdmitted(u64)`,
`IsSubmissionFrameSealed(u64)` and `NotifyLegacyWorkerFrame` as thin Worker forwarding. Preserve current Main RenderFrameContext/ticket setup.
Reserve waits credit before NewFrame/setup; Begin errors cancel reserved state; RenderPipeline/UI-only use exception guard for unbegun reservation.
`SealSubmissionFrame()` remains unambiguous current-Main operation, forwarding its explicit ID after closing upload/slot phase.
Destructive helper rejects Main producing, finite-drains admitted sealed records, then prefix pause. Capture Begin after Reserve uses direct finite old-
admitted drain/prefix, not generic producer-rejecting helper. DX12 completion asks whether its specific ticket is admitted, not any outstanding frame.
Application normal waits/callbacks no longer use `_render_finished/_main_finished` to count frames. Existing external legacy/direct-context notification
entrypoints may forward to Worker legacy CV. Current immutable authoring/prefix callsites keep their narrower guarantees.

## Work ownership / validation

Worker header/cpp: core protocol owner. GraphicsContext header/cpp: root. Application/RenderPipeline/Capture/DX12 caller migration: separate owner after
facade agreed. CPU tests: separate owner; only mock capacity2, deterministic gates and readonly snapshots, no new GPU test harness. No one compiles or
runs native/helper independently; root batches required source/tests then uses only `cmake --build --preset build-debug`.