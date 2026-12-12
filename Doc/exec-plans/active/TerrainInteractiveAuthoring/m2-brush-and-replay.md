# M2 — Brush Semantics, Continuous Sampling & Deterministic Recipe

## Purpose / Scope / Non-goals
Make Sculpt, Smooth, Flatten and Paint behave like interactive tools, independently of FPS and mouse event density. Add compact versioned records without changing legacy Region behavior. Keep existing CPU execution, asset publication, Agent operation contract. No GPU/alpha/stamp placement, terrain resize or layer deletion.

## Baseline / Relevant Files
README B02/B03/B06/B10; `TerrainAuthoring.h/.cpp` (ValidateOperation, ValidateOperationsAndBudget, ApplyTerrainOperations, incremental path, TerrainRegionCoverage, Smooth kernel, QuantizeTerrainWeights, replay/sidecar/legacy export); `TerrainEditSession.h/.cpp` stroke operations/IDs/recipe bytes/undo delta; `TerrainAssetEditor.h/.cpp`, `RenderView.h/.cpp`; `TerrainAssetHandler.cpp`; `AutomationTerrainService.cpp` (`_records`, `_operations`, recipe stats, V1 export/replay/checkpoint). Find all consumers via rg; do not assume only listed ones.

## Architecture Constraints / Target Outcome
Region v1 = exterior falloff; Brush v1 = radius defines total influence. New mixed records have dedicated version, deterministic evaluator, bounded sample count, stable IDs; CPU and replay share the same evaluator. Legacy `kTerrainAuthoringVersion` must not globally invalidate old operations. For this milestone preserve existing session Begin/Commit shape; M3 optimizes it.

## Implementation

### 1. Minimal types and brush weights
Define types near TerrainAuthoring, not Editor-only because replay is engine-level. Example design, align with existing Math namespace:
```cpp
enum class ETerrainBrushTool : u8 { kSculpt, kSmooth, kFlatten, kPaint };
enum class ETerrainBrushProfile : u8 { kSoft, kHard, kSphere, kTip };
struct TerrainBrushSettings
{
    ETerrainBrushTool _tool = ETerrainBrushTool::kSculpt;
    ETerrainBrushProfile _profile = ETerrainBrushProfile::kSoft;
    f32 _radius = 8.0f;
    f32 _strength = 0.35f;
    f32 _hardness = 0.2f;
    f32 _height_rate = 2.0f; // meters per second
    f32 _response_rate = 6.0f; // inverse seconds
    f32 _smooth_radius = 2.0f;
    f32 _target_height = 0.0f;
    Guid _layer = Guid::EmptyGuid();
};
struct TerrainStrokeSample
{
    Math::Vector2f _position; // local XZ meters
    f32 _duration = 0.0f; // effective time, not wall time on replay
    u8 _flags = 0u; // reverse sculpt / erase paint (base layer); fixed per sample
};
struct TerrainStroke
{
    u32 _version = 1u;
    TerrainBrushSettings _brush;
    Vector<TerrainStrokeSample> _samples;
};
```
`EvaluateTerrainBrushWeight(distance, brush)` uses inner = radius*hardness; t = saturate((distance-inner)/(radius-inner)); for d>=radius return 0; inner core returns 1. Soft `1 - t*t*(3-2*t)`, Sphere `sqrt(max(0,1-t*t))`, Tip `(1-t)^2`, Hard step inside radius (hardness disabled in this preset). Handle radius>0, hardness finite [0,0.99], finite values, explicit profile enum and bounded radius/smooth radius; use terrain local units. For tiny brush ensure hit at nearest valid sample if radius below lattice spacing? Prefer minimum radius bound derived from relevant grid spacing and show clamp, not hidden snapping. Test coverage against height lattice at vertex and weight lattice at cell center. Do not change `TerrainRegionCoverage()` nor encode new hardness into old exterior falloff.

### 2. StrokeSampler and temporal/spatial contract
New small editor helper stores last valid hit/time, pending timestamped path segments, fixed-step residual and stroke settings snapshot. Use existing frame dt or monotonic input timestamps, not both counting same time. Down/up enqueue input, each frame consumes once. Default 60Hz logical step, max spatial distance = min(radius*0.25, chosen bound documented based on grid spacing); for a time slice traverse recorded piecewise-linear valid hit path, split as needed for spatial coverage and distribute slice duration by segment time/length (sum durations exactly that slice). Use midpoint or deterministic endpoint policy fixed by brush version. Stationary valid hit produces a single time sample. Flush remainder on release; click shorter than one fixed step receives one minimum `1/60s` dab, no double-count. Miss marker resets path residual, no time during invalid hit; no bridge across occlusion-policy changes or navigation. Clamp suspension/resume (e.g. max 100ms accepted frame delta, discard paused time explicitly), not sustained slow FPS time. Do not interpolate from first hit to final hit across missed segments. Keep pending bounded; M3 drains per-frame budgets, never silently skip accepted samples. Record actual effective durations/order/flags; replay does not consult clock, cursor or FPS.

Settings frozen at stroke begin; Shift reverse Sculpt/erase Paint per sample using modifier state at event/tick. Temporary Smooth (`S` only if free, otherwise choose conflict-free shortcut) and height/material picking switch between strokes in v1; explicitly disabled while pressing; never accidentally use partial settings mid-stroke. Flatten captures height from first hit (`TerrainSample._position.y`, local units) unless fixed height selected; keep it fixed until release. If user moves off terrain before first hit, defer initial settings capture until valid hit.

### 3. Brush kernel
Apply ordered samples; common bounded rectangle calculation, existing protected-mask validation, Dirty blocks and incremental rollback. Reuse current smoothing kernel logic (source neighborhood with halo; no in-place scan direction dependency). For Sculpt `h += weight * strength * height_rate * duration * sign`. For Smooth and Flatten `alpha = 1 - exp(-response_rate*strength*weight*duration); h = lerp(h,target,alpha)`. Smooth target is deterministic kernel from pre-Dab working data, not entire terrain copy. Keep finite checks, existing height limits and protections. For paint target one-hot layer (Shift paints base layer; never claims erasing arbitrary weight independently). Blend with alpha; keep four channels nonnegative and sum to 255 via existing QuantizeTerrainWeights.

RGBA8 quantization: implement bounded per-stroke float accumulator on first-touch weight blocks, seeded from quantized working weights; update in sample order and quantize to visible bytes after each step; use exactly same accumulator initialization and end quantization during replay, discard at stroke end. Do not re-seed each frame. Protected texels must not receive latent float changes if prohibited; on batch rollback restore float state too. If no visible change yet, retain the accepted contributions until eventual visible change or end (no-op stroke with no final change yields no undo). Budget float blocks in M3; tests must prove low-strength stationary paint accumulates. Avoid full float map allocation.

### 4. Record and persistence
Extend `TerrainRecipeRecord` with explicit kind (`Operations`, `BrushStroke`; M5 adds LayerConfig) and typed payload, not one new Guid per sample. Keep existing record id/enabled semantics. Preserve operation ID uniqueness for legacy records; brush record ID unique, samples indexed by order. Use immutable shared record on commit. Store canonical finite float fields in versioned schema. Design sidecar v3: keep bounded header/section structure, distinguish magic/schema explicitly, read v2 and v1 as legacy `Operations`, write v2 when representable if cheap or always v3 after migration, never label mixed records v2. Use same existing payload format. Explicit brush version 1, reject unknown version/kind/flags, validate counts and serialized lengths before allocation, unique record IDs. Use precise compact byte estimate based on actual encoded fields (not 4096 bytes/sample); keep existing 32 MiB records cap/16384 records, explicit sample-count ceiling (e.g. 65536 per record initially, bounded by budget; adjust after measured footprint), aggregate visit/length budget. Keep legacy operation record cap 4096 unchanged. Include record kind/version/profile/settings/duration/flags; exact float round trip (existing full-precision parser); don't persist transient budget/capability flags. All validation must occur on owner-thread candidate before publication.

Replay mixed records in original record order, respect enabled; use `ApplyTerrainStroke`/same kernel, no clock, maintain stroke accumulator only for each record. Preserve base hash, recompute baked hash and validate on save/load. Agent V1 export / `FlattenTerrainRecipe` cannot represent brush semantics: introduce checked capability/error path, never silently omit or approximate brush records. Existing public Agent Region requests append to mixed recipe and read stats normally. Inspect Automation replay variants which expect flat owned prefix: reject unsupported legacy replacement of mixed records with explicit reason; allow checkpoint only explicit existing authorization; no silent loss. `RefreshHistory` labels stroke tool and sample count, no `_operations.front()` assumption. Audit RecipeVersionBytes/history memory, Copy/Replay/serialize, load validation, import/reset and UI/Automation consumers. Keep no parallel duplicate algorithm.

### 5. Temporary panel controls
Until M4 add only controls needed to exercise profile/hardness/rate and tools via existing UI. Default displayed size can be diameter (2*radius); label clearly; internal radius remains meters. Record mode semantics in code comments. Agent `TerrainOperation` legacy params unchanged. M4 replaces temporary controls rather than duplicating them.

## Validation / Acceptance Criteria
| ID | Gate |
|---|---|
| M2-A | Center/edge/hardness/profiles, radius clamping, height vs weight sample coordinates, finite validation and legacy coverage tests pass |
| M2-B | Stationary 2s Sculpt with rate 2/strength .35/weight 1 yields about 1.4m; same timestamped path at 30/60/120 FPS and variable event density gives near-identical samples/height (max absolute error <= 1e-3m for synthetic identical path), no gap bridges; reverse subtracts |
| M2-C | Smooth and Flatten converge toward fixed target; stationary low-strength Paint eventually changes bytes; weights sum 255 and inactive channels zero; deterministic replay matches baked hash for identical sample stream |
| M2-D | v1/v2 fixture load+replay hash unchanged; v3 mixed old op/brush save-load-replay exact; disabled record, malformed version/count/NaN/duplicate IDs rejected atomically; no silent legacy export loss |
| M2-E | Brush one record per stroke, one undo/redo, no-op none, cancel restores height/weights/float state; protected masks/revision conflicts/Agent legacy append+analysis+explicit checkpoint work |

Compile relevant Engine and Editor once, run targeted CPU tests and persisted fixture smoke; manual hold/drag/paint. Report sample count and bytes vs baseline for 100 strokes. Required failures block M3.

## Progress / Decision Log / Surprises & Discoveries / Outcomes / Resume Protocol
Record actual sampler time policy and schema version in progress. If exact cross-FPS path resampling is not achievable for different real event paths, report synthetic replay invariant separately from subjective input sampling; don't hide it. Continue M3 only after gates.
