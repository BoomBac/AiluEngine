# S4 · M5 — Native panel acceptance record

## Purpose / Scope / Target Outcome

Validate the real Asset Doctor Dock panel, its scan/report data flow, native controls, cancellation and paired B1 resources. Scope is this panel only; S2 GPU preview is cancelled. Overall M5 Gate is **BLOCKED**, because the current Editor workspace lacks a safe public in-place project-switch/no-project host entry. The requirement is not waived.

## Non-goals / Architecture Constraints

No shared UI/Dock/asset/runtime changes, fake overlays, synthetic report/task state, global MCP or unapproved integration. All native input used coordinator CUA against the verified task PID. RPC was limited to owning-instance readback/theme/capture under explicit external_effect grant. The implementation Agent did not inject Win32/PowerShell/Python input or compete for the pipe.

## Baseline / Relevant Files

M4 `18bfaccd`, own task binary/Engine DLL and assigned project. Exact binary SHA/PID/project/session are in each m5-editor-XX/launch.json and coordinator-identity.json. Evidence root:

`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-dev-20261125\s4-panel-followup`.

Design references and browser limitation are fixed in validation-card.md/reference-provenance.json. Existing preset names are Light/Dark; all four active style/theme files are byte-identical to B1 counterparts (`native-review/b1-active-resource-equivalence.json`). No invented B1 preset name or rendered HTML parity is claimed.

## Milestones / Current Milestone / Progress

M4 implementation/build/model Gate PASS. M5 functional and scoped visual checks below passed where stated, but its required project-lifecycle item remains BLOCKED. No later stage is started.

## Implementation fixes driven by actual native observations

- Explicit empty Filter/GUID input values replace InputBlock's default real `placeholder` content.
- Rebuilding detail rows clears the existing table selection, allowing consecutive Follow at the same index and cycle revisits.
- Paths/GUID/diagnostics use existing Monospace role at 11.5; no shared style edits.
- Short GUID hint avoids sibling overlap at width 540/318.
- Scan/Cancel/Load and Open HTML/Reveal use two permanent native action rows, fitting the observed compact Dock. No new responsive framework or shared minimum-size change.
- Private runner now backs up/restores source main_widget.json in addition to four runtime files, because existing EditorLayer OnDetach serializes it.

## Validation / Acceptance Criteria

| Check | Actual result | Evidence relative to evidence root |
|---|---|---|
| Final Debug Editor build | PASS, real compile/link | m5-build-03/Build.result.json and stdout/stderr logs |
| Native immutable report CPU model | PASS 14/14; includes case variants, foreign identity, malformed/missing report and safe navigation | m5-model-01; M4 m4-model-03 |
| Existing CLI/owner regressions | PASS 18 CLI checks, task service and progress service | m4-cli-01, m4-task-service-02, m4-progress-service-01 |
| Real scan and source oracle | PASS: 36 assets, 33 findings, 3 typed edges | native-review/scan-oracle.json; native-actions-run03.md |
| Native filtering | PASS warnings 1/33 and text JSON 1/33 | native-actions-run03.md / run04.md |
| Healthy resource query / forward / reverse / consecutive Follow / cycle | PASS independently queried 003→002→001→002; cycle revisit bounded | native-actions-run04.md |
| Native source reveal / HTML open | PASS: private corrupt.alasset selected in own new Explorer window; extra Asset Doctor report tab opened | native-actions-run04.md |
| Invalid and foreign report rejection | PASS; old findings/edges visibly clear to 0/0/0 | native-actions-run04.md |
| Real child cancel / close during scan / reopen / late-result discard | PASS using 120000 real asset files; no remaining Python child, reopening empty | native-actions-run03.md; cancel-process-check-01.json / close-scan-process-check-01.json |
| Paired normal 860×720 panel | PASS scoped native/PNG inspection, actual loaded report | native-review/final-dark-01/session_1 and final-light-01/session_2 |
| Paired 540×720 panel / short hint / vertical scroll | PASS after observed hint fix; serialized geometry separately identified | native-actions-run06.md; narrow-final-dark-01/session_1 and narrow-final-light-01/session_2 |
| Paired compact 318×720 panel / all action buttons / outer scroll | PASS after two-row action repair; native missing-Python Scan feedback | native-actions-run07.md; compact-final-dark-01/session_1 and compact-final-light-01/session_2 |
| In-place project change / no-project native panel host | BLOCKED; safe existing workspace entry absent | feature-requests.md, source entry evidence |
| Native title maximize | PASS observed host action | native-actions-run06.md |
| Native drag resize / restoration of old floating geometry | NOT PASSED; drag did not change size, restore docked panel at a different geometry | native-actions-run03.md / run06.md |
| Horizontal table movement | NOT PASSED; attempts did not show visible movement | native-actions-run05.md |
| Rendered B1 HTML reference comparison | NOT_RUN, browser local URL policy rejected; not bypassed | reference-provenance.json |
| Final exit/config/source restoration | PASS, runs04–07 exit0 and all five hashes restored | m5-editor-04..07/exit.json and restore.json |
| Temporary menu rollback | PASS exact reverse patch and original source SHA match | menu-glue-restore.json |

Capture transport and visual/native acceptance are separate: capture.json files are terminal completed with real 1491×902 PNGs; the coordinator opened/inspected them and separately drove actual mouse/keyboard actions. Panel widths are 860/540/318 within that client, scale 1 in native review. Narrow setup uses actual serialized Dock fields, not a passed drag-resize test. Held-pressed visual states, full Tab focus-visible behavior and widths below the observed compact size are not certified.

## Decision Log / Surprises & Discoveries

Progress owns decisions. All failed rounds remain: wrong/empty private startup fixture (-01/-02), default input and selection defects (run03), long hint (run05), action clipping after native Dock restore (run06). Actual runtime Scene fixture reuses Player/RuntimeFixtures/minimal_scene.almap with its real SceneManagement::Scene type.

The first live run did not protect source main_widget bytes in advance. Its normalized contents equaled HEAD; checkout-filter line-ending restoration was documented honestly in main-widget-restore.json. Subsequent runs use captured exact-byte backup/restore. No source layout or temporary menu line is committed.

## Known Follow-ups / Outcomes

Native panel implementation and observed fixes are delivered. M5 stays BLOCKED for project lifecycle support; permanent shared menu integration is pending separately. Existing horizontal/native-drag limitations are retained without shared-code workarounds. The narrow final build changed only layout/hint after the functional/lifecycle runs; unchanged loader/scanner/lifetime evidence is reused explicitly.

## Resume Protocol

Read task progress, feature-requests and this record. Do not mark M5 PASS from build/capture or foreign-report rejection. Resume only when a safe maintainer-owned project transition/no-project host is available. Reapply the reviewed one-line menu patch only with coordinator/maintainer authorization, keep own resource lease and explicit session, and reverse it afterward. No automatic merge/push.
