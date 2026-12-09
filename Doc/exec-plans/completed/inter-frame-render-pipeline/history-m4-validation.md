# M4 intermediate validation history

Superseded by m4-validation.md and M4-FINAL-ANALYSIS.json. Failed artifacts remain immutable.

## M4 source checkpoint (not validation)

- GraphicsContext owns bounded credit reservation before slot setup and exact-ID Begin/Seal/waits. Begin-before-admission failures cancel only the matching
  reservation; uncertain prepared native ownership remains pinned. Capture setup can finite-drain older admitted frames while the new identity is only reserved.
- Normal Application/RenderPipeline/Capture/DX12 callers use producer/outstanding/exact-admission semantics. Old Application finished/CV handshake is removed.
  Compatibility WaitForRender delegates lifecycle selection to Worker: a pending or last-selected legacy lifecycle must not be hidden by old normal success.
- Source review found Finalize would rethrow a drain error before runtime teardown. It now stops/joins, completes existing Application teardown, then rethrows;
  other cleanup errors propagate normally. Derived Editor tail cleanup after a throwing base Finalize remains an existing follow-up, not a successful path claim.
- CPU mock tests cover bounded order, exact historical outcomes/gaps/cancellation, third-frame credit, ordinary high256/low128, total Prelude4096, pause cutoff,
  six failure/Stop waiter scenarios, pending legacy priority and capacity guards. Source is ready; no M4 executable has run.
- Validation drivers prepared in ART: run_m4_core.py, run_m4_editor.py, analyze_m4_applications.py. Run only after core integration/source review and one batched
  build-debug. Existing M3 evidence stays immutable. Current native/render/temporal pass statements above apply to M3 only.

## M4 initial validation (still IN PROGRESS)

- First batched build failed only at two std::exception_ptr member-swap calls (C2039). Changed to std::swap; second default build-debug completed Exit0
  across the configured target cohort (build-m4-swap-fix.log). Preserve original build-m4.log. No alternate build preset used.
- m4-core-01/worker failed at the high/low watermark fixture after passing cap2 order with jobs off/on, exact outcomes and two-frame credit. Its helper
  sampled at record job127 start, before earlier jobs necessarily submitted. Test now waits for actual credit129, then still strictly requires Main blocked
  until credit128. It also preserves helper errors ahead of Abort's secondary exception. Corrected source has not yet been rebuilt/run.
- m4-core-native-01/streaming failed/errors0 because its old terminal-following Prelude used a Custom copy callback. The M4 allowlist correctly rejects it.
  Fixture migration to actual owned Engine resource upload and next-frame readback is in progress; no production rule is weakened. Other native gates
  have not run in this cohort. Failed result/logs remain immutable.
- m4-editor-01 is running separately against the frozen current runtime-m4. No application/visual pass is established yet. Batch remaining test-source
  corrections before the next default build; verify Engine SHA before reusing any unchanged gate. M5 remains locked.
