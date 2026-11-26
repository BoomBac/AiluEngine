# M2 — CPU trace scene implementation and evidence

## Core contract

`CpuTraceScene` owns triangle, material, light, BVH node and reordered-index arrays. `Build` copies the supplied spans into a candidate;
invalid input leaves the previous snapshot intact. Empty geometry is valid and bypasses `BVHBuilder`'s empty-root encoding.
After building, concurrent const queries may read the snapshot; callers must not rebuild that same object concurrently.
There is no Engine runtime, GPU device, Editor, RenderGraph, proxy or resource-buffer dependency in the core.

- Ray directions are normalized world vectors (length-squared tolerance 1e-3); origin and t_min must be finite, t_min nonnegative.
  `[t_min,t_max)` is half open. Positive infinity is allowed for t_max; NaN/zero direction/invalid intervals fail the query.
- Geometry queries are two sided, filtered by ray/triangle masks. A false query result means no valid surface hit.
  Analytic emitter hit kinds belong to the light adapter/integrator; they are not simulated by this triangle-only API.
- Barycentrics `(u,v)` multiply vertices 1 and 2; vertex 0 receives `1-u-v`. Original input index and caller's
  primitive/submesh/local-triangle/material IDs survive BVH reordering. Equal-distance hits resolve to the lower original input index.
- Slab intersection accepts zero-thickness AABB touches. Triangle intersections use double intermediates, including sliver geometry.
  Relative parallel tolerance is measured against geometric normal magnitude, not edge angle; valid thin triangles remain queryable.
- Traversal uses a 64-entry inline stack plus dynamic overflow; it does not silently discard deep nodes.
- `LoadSurface` uses the hit's original triangle and revision, without tracing again. Geometric normal is the original world-winding normal;
  shading normal is normalized, aligned with winding then flipped on back faces. `_front_face` retains the winding test.
  Strongly tilted shading normals may still face away from a grazing incident ray; the integrator owns the same geometric fallback as GPU `TracePath`.
  CPU core requires supplied, nonzero vertex normals. The engine adapter can explicitly supply geometric normals when the mesh has no normal stream.
- The core rejects non-finite or degenerate geometry, bad material indices, missing normals and unsupported material flags.
  `kNoCpuTraceMaterial` is allowed for geometry-only tests; it is not permission for an integrator to invent a fallback material.

## Scene extraction boundary

`BuildCpuTraceSceneSnapshot` is a separate Engine adapter. It runs only on the Scene owner thread at a synchronized point,
copies CPU mesh/submesh streams and material/light values, and returns owned data plus GUID mappings and diagnostics.
World-space instances are expanded; vertex normals use the inverse transpose and winding handling for negative scale.
It does not modify Placement, CPU mesh ownership, Scene serialization, GPU buffer ABI or renderer caches.

Initial extraction is deliberately a strict profile: enabled static meshes, ordinary opaque Standard Lit materials,
CPU-readable constants, untextured and non-transmissive/non-anisotropic response. Enabled dynamic/skinned geometry and unsupported
inputs fail the whole operation, rather than silently removing occlusion. Emissive mesh light extraction and environment integration
are not supplied by M2. The integrator must explicitly declare its light/environment support.

Analytic lights copy the existing ECS radiometric conversions. Uniform deterministic light-selection PMF is the initial CPU profile;
this is not power-weighted GPU alias-table parity. Directional direction follows unified-light receiver-to-source semantics;
spot direction follows emission direction. Geometry/material/light data and ID mappings belong to the same extraction token.

## Validation plan and outputs

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M2_20261126/`.

- `cmake --build --preset build-debug` must compile/link Engine, Editor, Player and the stage's test targets.
- `LightTransportSceneSmoke` links only `Ailu::Math`, the CPU scene source and `BVHBuilder.cpp`; no Engine DLL/device initialization.
  It compares 12,000 fixed-seed rays with an independently coded double-precision brute-force oracle, plus ownership,
  failure transaction, masks, interval endpoints, ties, IDs, UV/normal/barycentric recovery and valid sliver cases.
- `LightTransportSceneAdapterSmoke` builds real small ECS scenes without a graphics device, verifies transform/normal/GUID/material/light
  capture and explicit unsupported-input diagnostics, and reports triangles/nodes/build time/estimated owned bytes.
- Ray offset/self-intersection handling is explicitly left to M3's integrator; M2 does not add a separate offset formula.
- Shader files and existing GPU extraction APIs are unchanged in M2. GPU image/DXR gates remain unverified under D12's waiver.

## Executed results (2026-11-26)

| Check | Result / evidence |
|---|---|
| Debug compilation/link | Pass, `build-debug-accepted.log` |
| Independent oracle / owned CPU core | Pass, `LightTransportSceneSmoke.log`: 12,000 rays, 9,171 hits / 2,829 misses, 132 triangles / 85 nodes, 9,204 checks, zero failures |
| Actual BVH reorder/internal nodes | Pass; fixture explicitly requires multiple nodes/depth and a changed original-index ordering |
| Real ECS scene snapshot without device | Pass, `LightTransportSceneAdapterSmoke.log`, two instances/two triangles/one point light |
| Negative/nonuniform transform, oblique inverse-transpose normal, UV/GUID | Pass; oblique expected components `(3,2,6)/7` and mirrored `(3,-2,-6)/7` are independently fixed |
| Snapshot ownership/version | Pass; mesh normal and light color edits change token while old snapshots remain unchanged |
| Strict unsupported input | Pass; unresolved texture GUID, transmission and dynamic occluders reject explicitly |
| Small-scene metrics | `scene-snapshot-metrics.json`: 1 BVH node, estimated 404 owned bytes, measured build time; no performance target/claim |
| Diff review | `git diff --check` passed |
| Hardware DXR / GPU images | Unverified, explicit D12 user waiver |

Intermediate failures remain in the evidence directory: missing Vec3-to-double helper overloads after the double-intersection change,
test-only private pipeline state link dependencies, and a mask fixture selecting a different triangle than its expected ID.
The independent oracle fixture was strengthened to exercise actual BVH reordering; thresholds were not relaxed.

M2 accepted with the explicit GPU/DXR waiver; `validation.json` records the decision. M3 may now begin.
