# Workspace Change Log — 2026-12-01

This index summarizes the accumulated source and documentation changes committed from the workspace. Detailed implementation decisions, validation evidence, and limitations remain in the linked task records.

## Change groups

- **CPU allocation and render preparation:** added linear, heap, scratch, and PMR allocator adapters; migrated frame allocation and selected render graph/scene preparation scratch paths; added allocator and asset-container smoke/benchmark targets. See `linear-allocator.md`, `allocator-adapters.md`, `asset-heap-containers.md`, `frame-allocator-hotpath.md`, and `render-scratch-slices/`.
- **GPU memory and render graph diagnostics:** added resource lifetime snapshots and accounting to RenderGraph/Graphics Analyzer, the Resource Lifetime panel, and allocation architecture documentation. The completed GPU allocator plan and its milestone reports record placed-resource scope, lifetime gates, evidence, and exclusions under `AiluEngine_GPU_Memory_Allocator_ExecPlan/`.
- **Editor and asset reliability:** updated generated reflection outputs with their source headers, parser and resource allocation paths, launcher behavior, and associated smoke/acceptance targets.
- **Profiling and validation tooling:** improved CPU profile capture/analysis and diagnostic-session sampling/reporting, with usage guidance and regression checks. See `vs-profiler-workflow/` and the profiler tool documentation.
- **Cross-cutting build/test integration:** registered focused smoke, regression, and acceptance support in CMake and updated affected test runners and documentation.

## Validation record

This log is an index, not a new validation claim. Refer to each linked execution record for exact commands, results, artifact locations, and limitations. No additional tests or builds were run while reconciling this workspace log.

## Commit scope notes

Runtime output in `FileAppender_log.txt` is excluded. A duplicate untracked GPU allocator plan under `active/` is also excluded because it still says NOT STARTED and conflicts with the completed plan and evidence in `completed/`.
