# Progress

## Current Milestone
Complete. M1 tools, M2 real Editor collection and M3 analysis accepted.

## Progress
- Preserved pre-existing allocator refactor/optimization changes.
- Parser unit fix delegated; capture/analysis scripts and documentation/skill updates delegated separately.
- Located real pref_test scene in F:/AiluEngine/AiluTestProj/Assets/scene/pref_test.almap and matching current Editor scene configuration.
- M1 accepted: parser tests at 1/10/0.25ms, real 100Hz reparse, script AST/mock ownership paths, real scripted native capture,
  and real analysis-wrapper build/parse passed. Docs and skill match the final script interface.
- Added opt-in AILU_ENABLE_PROFILING_SYMBOLS (default OFF), adding Release Engine/Editor /Zi and /DEBUG:FULL /OPT:REF /OPT:ICF without changing /O2.
- Develop and Release Engine/Editor compile/link passed with matching PDB files. Same scene/camera/EngineConfig/dock-layout seeds were copied
  into separate F: user directories, and their source hashes were recorded.

## Decision Log
- Use the explicit verified E:/VS2026 collector path as a discoverable fallback, never infer absence solely from vswhere.
- Use actual sample interval for sample-time descriptions; sample counts/percentages remain separate from wall-clock time.
- Retain develop Engine /Od and Editor /O1. Release diagnostics add matching PDBs without changing /O2 optimization.
- Capture one fixed scene/camera/window/VSync configuration, after warm-up; compare build configurations, not optimization patches.

## Surprises & Discoveries
- Current shell has no discoverable ailu command; repository develop/release CMake presets encode the corresponding configurations.
- User state can be isolated with the existing --editor-user-dir argument; normal Editor capture need not modify runtime code.
- Bare CMake output requires FBX release, DXC and PIX DLL search paths for both requested configurations; an initial 0xC0000135 run was retained and rejected.
- Initial readiness replies preceded long initialization/asset-preview work: a 60s warmup plus a 10s RPC timeout incorrectly suggested a persistent hang.
  A diagnostic retry subsequently reached frame 1236 and exited 0. Keep it as startup evidence, not steady-state comparison.
  Formal runs now warm 120s and require two successful snapshots with advancing frames before sampling.
- Release first cold launch exceeded the initial 180s readiness deadline. Its separate 20s diagnostic has 1945/2103 self samples in dxcompiler.dll
  and 2011/2103 inclusive samples on CompileDxcStage/ComputeShader::Compile; it is shader-compilation evidence, not a proven allocator deadlock.
  A retry with a 600s readiness limit became ready after 10.093s; shader optimization modes were not changed.
- VS CLI may return exit 0 after agent loading failure; script now requires Running status before marking a session as started or issuing stop.
  A root-owned bad-agent test left an inactive Created session. CLI stop rejects this state; bounded owner-only COM investigation could not obtain
  the owning service interface. No active sampling session remains from that test; no shared service/registry changes were made.

## Validation
- Parser 1ms/10ms/0.25ms real ReportBuilder tests passed; zero warnings/errors.
- Parser final rebuild has one pre-existing SymbolResolver.cs CS8604 warning, zero errors.
- Native script smoke passed: CPU window 1.03s, process CPU 1.00s, 97.054% of one core / 8.088% of 12-core machine, owned process exit 0.
- Mock start failure and exit0/Created-state tests issue no stop; attach-mode test never closes the target.
- Analyze wrapper builds/outputs on F: and parses the real 501-sample session; two report unit descriptions now both say 10ms.
- The wrapper's completely default invocation also passed a real 501-sample parse; report/cache/build bin+obj all land in a unique F: task directory,
  and the prebuilt checkout parser DLL timestamp is unchanged.
- Skill scalar frontmatter/name/description and workflow target links checked with stdlib validation; bundled quick_validate.py cannot run because
  PyYAML is absent, so no additional package was installed.
- Both requested builds passed; generated target-specific settings record Develop Engine /Od, Editor /O1 /Zi /Zo, Release Engine/Editor /O2 /Zi.
- Develop steady run: PID 38828, pref_test 6 entities, visible/restored 1491x902 window and 896x512 SceneView; frame 7555 -> 7880 before sampling,
  then 10434 afterwards. A 30.005s CPU window used 25.984375s CPU / 7.217% of 12 logical processors; Editor exited 0.
- Release steady run: PID 56352, same workload/window/camera; frames 7571 -> 7890 before capture, 10365 afterwards; 30.016s CPU window,
  15.015625s CPU, 4.169% machine / 50.026% of one core; Editor exited 0.
- Scene/project/source-config SHA256 values are unchanged. Original project session JSON restored byte-for-byte; no Editor remains and none
  of the four actual capture GUIDs is Running. Both formal runs report DXGI teardown hr=0/messages=0, but allocator leak tracking is disabled.
- Local PDB coverage: Develop Engine 2803/2803 addresses (2734 lines), Editor 72/72 (71 lines); Release Engine 1308/1308 (1289 lines),
  Editor 42/42 (40 lines). This is separate from global symbol/name coverage; full dbghelp/system resolution is running.
- Existing parser stack association relies on adjacent xperf Stack rows without cross-checking their PID/TID. Develop WinMain inclusive stacks
  have 951 main-thread hits plus two isolated worker hits; do not interpret its threads=3 as three main loops. Self/module counts are primary.
- Full analyses completed successfully: Develop 2732 samples, 97.33% stack coverage, 99.63% name hits; Release 1519, 97.10%, 99.54%; both 10ms and 0 lost events.
  Name hits include export+offset fallback, not necessarily driver-internal function symbols. Final report is editor-cpu-comparison.md.

## Blockers
None currently.

## Next Step
No further implementation authorized. See report/README limitations before any new optimization or parser-association work.

## Outcomes
Sample-unit fix and three-interval regression tests passed. Reusable capture/analysis scripts, documentation and skill updated.
Both requested Editor builds, real matched-scene captures, PDB/system-name resolution, workload/source identity and owned lifecycle checks passed.
Observed average machine CPU 7.217% Develop versus 4.169% Release (about 42.2% lower for this single configuration comparison).
Dominant steady CPU path is GPU command recording/state handling; separate cold-start diagnosis is synchronous DXC compute compilation.
No frame-rate, GPU-busy, leak-free or allocator-before/after speedup claim is made from these traces.
