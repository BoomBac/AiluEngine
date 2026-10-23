# AiluMath library separation

## Purpose
Use the same mathematical implementation from Engine and independent C++ console programs.

## Scope / Non-goals
Extract vector, matrix, quaternion, projection, transform operations and pure geometry into a static CMake target.
Keep source/include paths stable. Do not migrate Transform serialization, Transform2D reflection, Guid, Random or BVH.
Do not change mathematical conventions or repair unrelated algorithms.

## Architecture constraints
No Engine DLL, Editor, render initialization, reflection generator, logging or allocator dependency in AiluMath.
Engine publicly links Ailu::Math and does not compile its sources twice. Existing dirty work must be preserved.

## Relevant files
AiluMath/, Engine/CMakeLists.txt, Engine/Inc/Framework/Math/, Engine/Src/Framework/Math/.

## Current milestone
M1 complete: standalone library, Engine integration, installed SDK and consumer verification.

## Progress
- Dependency audit complete; Geometry's Render/Gizmo include is unused.
- Independent static target, transitive Engine linkage and install/export package implemented.
- Independent smoke and installed-package console compile/run passed.
- Final full Debug Engine/Editor build after compiler-option/header cleanup passed, exit 0.
- Architecture and consumer documentation complete; execution record archived.

## Decision Log
- Keep canonical files in their existing directories to avoid a broad move and preserve include compatibility.
- Use a static library and remove Engine DLL import/export annotations from its public declarations.
- Ship only the mathematical headers and their small standard-library alias/platform dependency closure.
- Use standard C++ assertions for isolated mathematical preconditions.

## Surprises & Discoveries
- ExecPlan TEMPLATE.md is absent in this checkout; required sections are reproduced here.
- Git status cannot read HEAD due to permission errors on loose objects; no reset/checkout is used.
- Escalated read-only Git inspection succeeded; pre-existing changes in root/Engine CMake and unrelated subsystems remain.
- Sandboxed Visual Studio discovery failed; normal compiler access outside the sandbox configured and built successfully.

## Validation
Run on 2026-10-22, Windows x64 / MSVC 19.51 / Debug:

| Check | Result | Evidence |
| --- | --- | --- |
| Standalone `cmake --build --preset build-debug` from AiluMath | PASS | `.artifacts/ailu-math/standalone-debug.log` |
| CTest standalone smoke | PASS, 1/1 | `.artifacts/ailu-math/build/Testing/Temporary/LastTest.log` |
| SDK installation | PASS | `.artifacts/ailu-math/install-debug.log`, `.artifacts/ailu-math/sdk/` |
| SDK-only consumer Debug build | PASS | `.artifacts/ailu-math/consumer-debug.log` |
| SDK-only consumer execution | PASS, `3.00,5.00,7.00`, exit 0 | `.artifacts/ailu-math/consumer-output.txt` |
| Consumer DLL dependencies | System/MSVC only, no Engine | `.artifacts/ailu-math/consumer-dependencies.txt` |
| Engine source ownership | Five implementations compiled only by AiluMath | generated Engine/AiluMath vcxproj files |
| Scoped `git diff --check` | PASS | root/Engine CMake, math files and architecture index checked |
| Final root `cmake --build --preset build-debug` | PASS, exit 0; Engine and Editor linked | `.artifacts/ailu-math/engine-debug.log` |

No Editor launch, GPU capture or visual acceptance was needed for this library extraction.
Release, other platforms and exhaustive math correctness were not tested. The user's separate ConsoleApplication1 project
was not modified; its Visual Studio integration instructions are in `AiluMath/README.md`.

## Outcomes
The Debug SDK can be copied independently of the Engine checkout. Existing mathematical APIs, data layouts and
serialization/reflection headers remain stable. Manual Engine import-library consumers must also link AiluMath and
rebuild old binaries. Build-tree source files remain in their historical locations, owned by the new standalone target.
