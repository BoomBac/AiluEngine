# M4 results — CPU reference Surfel checkpoint

Status: **User accepted with explicit D12 waiver; stopped**. The user explicitly confirmed “M4通过” on 2026-11-26. M0–M4 compiler/CPU gates are closed.
Hardware DXR and GPU images remain unverified. M5 has not been loaded or started.

## Scope and acceptance

- Reuse the actual CPU static Placement result; preserve positions, normals, stable index IDs, surface IDs, order and count.
- Explicit ManualConstant, AnalyticGradient and CpuReference operations. Manual/analytic sample count is zero;
  CPU counts are actual M3 samples, with no receiver albedo, display exposure, EMA or tone mapping stored in the data.
- Publish a complete candidate to Debug 64B and runtime 48B CPU records before their existing upload path.
  Failed input, scene extraction, capacity or export operations retain the previous complete result.
- Exact geometry/ID hashes and CPU replay are required. Analytic coefficients and float results use float round-trip serialization.
  CPU point results must agree with the M3 API at the same stable ID, snapshot, settings and sample indices.
- Hardware DXR, GPU images and visual image acceptance remain **UNVERIFIED** under D12. CPU/Editor command behavior,
  source checks, Debug compilation and numeric checks remain required.

## Validation

Test root: `F:/AiluEngine/TestArtifacts/LightTransport_M4_20261126/`.

| Level | Result | Evidence |
|---|---|---|
| Full Debug build | Pass | `build-debug-checkpoint-final.log`; final test-only copy-oracle correction compiled in `build-final-edgecases.log` |
| Pure CPU fill | **26 checks / 0 failures** | `LightTransportSurfelReferenceSmoke-verified.log`: three modes, exact coefficients, M3 same-point result, eight seeds, 16384 spp, invalid input/overflow, 4096/4097 capacity |
| Real ECS → Placement → Feature | Pass, no graphics device initialization | `cpu-final.log`, `cpu-final/surfel-placement-chain.json` |
| Actual Debug/runtime CPU records | Pass | Same point order, position, normal, surface ID, spacing; identical E/sample counts in 64B/48B records |
| Reset, stale point revision, failed fill | Pass | Real Feature smoke; geometry retained and no partial replacement |
| Scene switch and actual source capacity | Pass | Real Feature/source smoke; next Scene clears old provenance; both setters reject 4097 points without truncation |
| Atomic export failure | Pass | Existing directory target and sentinel survive failed replacement; published lighting retained |
| JSON/CSV data analysis | Pass | JSON parses, 64-bit metadata retains strings, all E finite, sample sums agree with totals |
| Isolated Editor commands | **Pass, PID 49512, 32 fixed points, 4096 spp** | `editor-run/evidence/validation.json`, `driver.log`, `binary-hashes.json` |
| Cross-frame/camera/repeat | Pass | Same geometry and lighting hashes after repeated CPU fill and camera movement; frame 4 → 194 |
| Existing upload path | CPU-side readiness/count Pass | Debug buffer ready; runtime buffer ready/count 32. Not GPU readback proof |
| Light/Dark command round-trip | Pass for RPC behavior | Switched Light, restored Dark; not native-input or visual acceptance |
| Workspace restoration | 8/8 hashes/existence checks Pass | `editor-run/restoration.json`; isolated Editor closed |
| GPU images / hardware DXR | **UNVERIFIED, waived D12** | No image, ASBuild, DispatchRays or full PT image Pass claim |
| Native Inspector clicks / theme visual states | **UNVERIFIED; manual handoff** | Controls compile and share native helpers; RPC behavior is a distinct evidence level |

Real CPU ECS fixture: 4 triangles → 256 candidates → **14 placed/filled Surfel points**, 512 spp, 7168 actual samples.
One floor point receives `(0.002139965, 0.000534991, 0.000267496)`, the expected 4:1 and 8:1 red Lambert bleed ratios.
The final fill took **44.82 ms** including snapshot extraction on this machine. This is a small-fixture timing, not a performance claim.

The isolated Editor project under `editor-run/project/` contains constant StandardLit white floor/red cube materials,
no textured/transmissive inputs and no finite-radius point/sun lights. It does not alter the user's project.
Its CPU run used **OpaqueGgxSingleSurfaceScatter**, seed 731, explicit environment `(0.1,0.12,0.15)`, 4096 spp,
32 points / **131072 samples**, total fill **773.13 ms**, zero nonfinite/errors.
Maximum E was `(0.11235118,0.13482141,0.16852677)`; minimum zero is valid for the pure indirect partition.
Geometry checksum remained `65d586552ab83eed`; input/output point hash remained `1954838474506475443`.

Deliverable data: `editor-run/evidence/manual_constant.csv`, `analytic_gradient.csv`, `cpu_reference.csv`.
The CPU reference export is the high-spp checkpoint; exact settings/provenance are in its comment metadata and validation JSON.
The CPU-only Feature also exported `cpu-final/surfel-placement-reference.csv` and `.json`.

## Commands and corrections

```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target LightTransportSurfelReferenceSmoke LightTransportSurfelReferenceSceneSmoke
F:/AiluEngine/artifacts/out/test/bin/x64/debug/LightTransportSurfelReferenceSmoke.exe
F:/AiluEngine/artifacts/out/test/bin/x64/debug/LightTransportSurfelReferenceSceneSmoke.exe <artifact-root>/cpu-final
node Test/LightTransportSurfelEditorAcceptance.mjs <isolated-project-directory> <empty-output-directory> <expected-editor-pid>
```

The isolated launch/backup/restore script is `<artifact-root>/run-editor-acceptance.ps1`.
It copies the selected Debug executable/DLLs into the task directory and uses only the isolated project.

Initial compilation found missing header/type qualifications, a callback scope issue and a removed sample-limit constant;
these were fixed. The first CPU Feature harness had not mounted a ResourceMgr domain; a real CPU-only metadata mount fixed it.
Editor attempts `failed-1`–`failed-3` preserve fixture asset-database and driver decimal/hex/CSV-comment parsing failures.
The acceptance thresholds and geometry/data invariants were retained. `accepted-preview` preserves the earlier 16-spp Pass.
Final 4096-spp Editor run used the final Debug UI/Engine binaries; its Engine DLL matches the final built DLL hash.

## Architecture / limits

See `Doc/architecture/light-transport.md` for canonical source, CPU scene ownership, adapter/profile boundaries and Surfel publication.
No Placement algorithm, GPU ABI, Renderer/RDG ownership, per-frame integration or reconstruction was added or changed.
Deferred binds the 48B Surfel buffer, while `SampleSurfelIrradiance` remains a false-returning user-owned reconstruction hook.
Raw Debug disks and exported data are the current inspection surface, not a claim of reconstructed GI.

## Handoff

[Editor operation guide](m4-editor-guide.md) is delivered. M4 human acceptance is confirmed; remain stopped pending further explicit instructions.
This plan remains active because M5–M7 are not delivered; no automatic M5 continuation is authorized.

## Manual-validation follow-up — light source radius

The user found that Spot Light did not expose Source Radius despite the CPU profile requiring zero.
The native single-selection Light Inspector now shares Source Radius between Point and Spot; the multi-selection schema exposes the same field/range.
Directional Angular Radius now admits zero in both paths. Defaults, serialization and CPU finite-source rejection are unchanged.
This is an M4 usability correction; M5 remains unstarted.

Validation **Pass**: Debug Editor and Inspector test target compiled (`build-debug-verified.log`);
`InspectorMultiEditSmoke --light-radius` passed (`light-radius-smoke-verified.log`): actual control writeback, dirty revision,
Point/Spot mixed-selection Undo/Redo and CPU snapshot/profile rejection-before/acceptance-after zeroing.
The headless test synchronizes transforms using the real TransformSystem before building the snapshot.
Native mouse/keyboard and theme images remain separate, unverified levels.
Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M4_SpotRadius_20261126/`.
