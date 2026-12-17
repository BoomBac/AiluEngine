# Math library

## Boundary and ownership

`AiluMath/CMakeLists.txt` owns the `AiluMath` static target, exposed as `Ailu::Math`.
The target compiles MatrixMath, Projection, QuaternionMatrix, TransformMath and Geometry from
`Engine/Src/Framework/Math`. Engine excludes those files from its own sources and links `Ailu::Math` publicly.
There is one canonical implementation; existing source and include paths are preserved.

AiluMath has no application lifecycle, heap owner, worker thread, GPU resource, reflection or renderer initialization.
Its dependencies are standard C++20, the existing small Core type/container/string aliases and platform/compiler macros.
Geometry does not include the Engine precompiled header or Gizmo. Mathematical preconditions use standard `assert`.

## Public package

The independent CMake project can configure without the engine root CMake project.
Installation exports an `AiluMathConfig.cmake` package containing `Ailu::Math`, a static library and an explicit header list.
The installed SDK does not require the Engine source tree or DLL. Build-tree consumers retain the existing Engine/Inc root.
See `AiluMath/README.md` for standalone build, installed-package and Visual Studio consumer instructions.

Vector, matrix, quaternion, projection and transform-operation APIs retain their namespaces, layouts and mathematical conventions.
Projection uses reversed Z (near depth 1, far depth 0). `Ailu::Math` owns and publicly propagates `_REVERSED_Z`, so
the compiled projection implementation, Engine depth/shader configuration and CMake consumers share that convention.
Do not define it only on Engine: private definitions do not propagate into the linked static math library.
Their declarations are no longer Engine DLL exports: CMake consumers receive the static dependency transitively;
manual import-library consumers must link AiluMath explicitly and rebuild old binaries.
As with other static libraries, consumers must match architecture, CRT, compiler ABI and configuration.

## Engine-only facilities

`Transform` serialization, reflected `Transform2D`, Guid, Random and BVH remain owned by Engine.
Their presence in the Math directory does not make them part of the standalone SDK.
Transform.h contains only the math value and operations; modern Transform serialization lives in SerializerWrapper<Transform>.
The unused Archive class and Transform/Camera/Skeleton/Joint text operators are removed. Camera and Skeleton assets use
modern JsonArchive/FArchive documents; their current serialized fields and legacy JSON defaults remain unchanged.
No generated reflection files or asset serialization formats are changed for this separation.

Engine BVHBuilder owns a transient scratch workspace within each synchronous Build call. Its five bin/prefix/suffix arrays
allocate lazily at the first binning node and are reset/overwritten before reuse by depth-first child construction.
Parent nodes consume all scratch data before recursion; no workspace persists in the Builder or escapes to another thread.
SAH/partition, node layout and primitive reorder semantics remain unchanged; a single Builder is not a concurrent-build interface.

## Validation scope

`AiluMath/tests/MathSmoke.cpp` checks vector operations, translation/inverse, quaternion/matrix consistency,
LH/RH perspective and orthographic near/far depth mapping, reverse-Z conversion and compiled geometry from a standalone executable.
`examples/Console` consumes the installed SDK.
These tests validate the extraction and a representative subset of existing math behavior, not all mathematical algorithms.
