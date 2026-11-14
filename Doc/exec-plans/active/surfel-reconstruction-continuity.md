# Surfel reconstruction continuity

> 后续执行入口已整理为 [Surfel GI Reliability ExecPlan](AiluEngine_SurfelGI_Reliability_ExecPlan/README.md)。
> 本文件保留为原单阶段实施与证据记录，不代表旧 milestone 已 Passed。
> 未达到的 50% 同位改善目标由新计划 M0 接管；后续状态只维护于其 [progress.md](AiluEngine_SurfelGI_Reliability_ExecPlan/progress.md)。

## Purpose

Fix camera-motion blotches and local static dark holes reproduced in `03_Shadow_Blocker.almap`.

## Scope

One independently accepted milestone covering surfel radius refinement, reconstruction and inherited-light convergence.

## Non-goals

No authored scene changes, new GI architecture, screen-space denoiser, new UI or RHI changes. No performance certification.

## Architecture Constraints

SurfelGIFeature retains ownership of transient GPU pools. Match C++/HLSL structured-buffer layout, preserve existing graph accesses,
grid radius bounds and fence ownership. SurfelData is transient GPU data, not reflected or serialized scene data.
Preserve all pre-existing dirty work. Test artifacts go to `F:/AiluEngine/TestArtifacts/`.

## Baseline

Diagnosis: `F:/AiluEngine/TestArtifacts/surfel_blocker_diagnosis_20261108/report.md`.
Same-pose endpoint wall RGB RMS: normal distribution 2.4988, frozen distribution 0.3094 (8-bit PNG).
Local confidence minimum 0.46875 causes dark attenuation above the existing 0.35 fallback threshold.

## Target Outcome

Continuous radius refinement; no confidence-induced dark holes inside valid reconstruction support; smoother sparse interpolation.
Reduce same-pose motion difference by at least 50% against the diagnosed baseline, retain scene detail and blocker visibility,
and verify complete motion capture coverage plus stationary behavior. Validate the supplied spacing=3 scene unchanged.

## Relevant Files

- Engine/Inc/Render/Features/SurfelGI.h
- Engine/Res/Shaders/hlsl/surfel_common.hlsli
- Engine/Res/Shaders/hlsl/Compute/surfel_placement.hlsl
- Engine/Res/Shaders/hlsl/deferred_lighting.hlsl
- Engine/Res/Shaders/hlsl/ray_trace/surfel_lighting.hlsl (consumer of shared maturity)
- Doc/architecture/rendering.md

## Milestones

M1: implement, compile, validate isolated scene motion/static output, document evidence, review diff.

## Current Milestone

Historical single-milestone implementation complete; scoped visual regression passed, original endpoint-reduction target remains unmet.
Follow-up execution and the unresolved acceptance gate now belong to M0 of AiluEngine_SurfelGI_Reliability_ExecPlan.
This record is not marked Passed or moved to completed.

## Progress

- [x] Confirmed current ownership, buffer stride, grid bounds, birth/retirement and progressive accumulation paths.
- [x] Implement and compile.
- [x] Debug build and isolated runtime/image comparison.
- [x] Review diff and record outcome.

## Decision Log

- Use one compact milestone because the fix stays within SurfelGI and its deferred consumer.
- Keep authored spacing unchanged; improve reconstruction instead of changing the test scene to hide artifacts.
- Store a persistent target radius in transient SurfelData so refinement finishes after the initial hysteresis trigger.
- First runtime iteration removed sharp dark holes and reduced worst registered frame changes, but endpoint RMS improved
  only 30.8%, below the target. Refinement also shrank the reconstruction bandwidth from coarse footprints down to a
  two-base-cell floor. Use a minimum filter radius of four base cells (five for fallback), so finer placement does not
  unnecessarily sharpen the reconstructed field. Keep the matching query bounds conservative.
- A bounded follow-up compared four versus six base-cell reconstruction floors. Six cells improved registered motion
  without the prior sharp dark defects, and was retained. Do not keep widening the filter just to hit the endpoint metric;
  the remaining smooth estimate changes are explicitly recorded rather than accepted as a 50% endpoint pass.

## Surprises & Discoveries

- Repository `Doc/exec-plans/TEMPLATE.md` is absent; required sections are supplied here.
- The legacy lighting hysteresis property is unused. Existing continuous captures ended before the last waypoint;
  new validation must verify full trajectory coverage from actual engine-frame observations.

## Validation

Targeted DXC compilation passed for maintenance, candidate commit, deferred lighting and inline-DXR lighting update.
The first standalone lighting compile used HLSL 2021 and rejected existing vector ternaries in color_space_utils;
the compatible HLSL 2018 compile passed without changing that unrelated file. Default `build-debug` passed.
Runtime/image validation is in progress under `F:/AiluEngine/TestArtifacts/surfel_continuity_fix_20261108/`.
Before/after will use the same rebuilt binary and 60-byte pool layout; before shaders retain original behavior with
the added target-radius field dormant. This avoids confounding the comparison with pre-existing RHI changes.
Both final variants reset the pool before 300-frame warm-up. Iteration 1: local red-deficit pixels above 8 levels fell
from 38/94 (start/return) to 0/0; endpoint RMS 2.6137 -> 1.8098, registered adjacent RMS 0.3174 -> 0.1922.
This iteration did not meet the endpoint target. Its artifacts remain under `iteration1_*` and `after/captures_reset`.
Final evidence: `before/captures_reset` versus `after/captures_filter6`, same rebuilt binary pair, original spacing=3,
300 warm-up frames after explicit pool recreation, AA/SR off, 768x384. Each motion sequence has 800 contiguous frames
covering the entire observed out-and-back path and settling tail; each static endpoint has 32 contiguous frames.
Wall ROI endpoint RGB RMS: 2.6137 -> 1.4686 (43.8%, below the original 50% target); native HDR RMS: 0.01340 -> 0.00749.
Registered motion adjacent RMS: 0.3174 -> 0.1449 (54.4% lower), worst pair RMS: 2.7165 -> 0.3735 (86.3% lower).
Local red-deficit pixels above 8/255: start 38 -> 0, returned 94 -> 0; static adjacent maxima remain 1/255.
Registration uses the known planar wall and top silhouette, with subpixel uncertainty. These are image-space stability
metrics, not physical irradiance error or normal-framerate/native-input certification. Visual inspection confirms removal
of sharp local holes; smooth low-frequency differences remain. Final DXC compilation and `build-debug` passed.

## Known Follow-ups

At this historical checkpoint the original 50% same-pose reduction target remained unmet. Its later closure is recorded in
[Reliability M0](AiluEngine_SurfelGI_Reliability_ExecPlan/m0-static-continuity.md): three-run median 1.255057 met the unchanged
absolute 1.306868 gate on 2026-11-08. This does not retroactively change the earlier Partial result or binary comparison.
GPU cost, other scenes, vendor upscalers and dynamic-light
convergence are outside this scoped visual regression. The broader world-space filter trades fine indirect detail for stability.

## Outcomes

Implemented the radius transition, normalized reconstruction with all-cascade fallback, a stable minimum footprint,
contribution-aware confidence and 256-sample inherited-light handoff. No original scene settings were changed.
Source/build/capture/image checks are complete; do not describe this as zero remaining view dependence or full milestone acceptance.
Report and exact artifacts: `F:/AiluEngine/TestArtifacts/surfel_continuity_fix_20261108/report.md`.

## Resume Protocol

Resume from AiluEngine_SurfelGI_Reliability_ExecPlan/README.md, progress.md and its current milestone.
Read this retained record when M0 needs the earlier implementation/acceptance evidence; preserve baseline artifacts and isolated project restoration.
