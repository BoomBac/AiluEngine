# M3: real Editor CPU analysis

## Implementation
Inspect target process/time window first; report actual interval, duration, stack coverage, own/system-module symbol coverage and compiler flags.
Compare main/render/worker threads, self/inclusive hot functions and relevant source locations. Distinguish sampled CPU occupancy from blocked time,
full-frame latency and GPU busy time. Keep unresolved modules and warm-up/scene limitations explicit.
Produce a concise side-by-side report with prioritized findings, source links and actionable follow-ups, without implementing optimizations.

## Acceptance Criteria
- Claims cite matching trace/report evidence, with sample counts and denominators explicit.
- Develop /Od versus Release /O2 is described as a configuration comparison, with Editor /O1 and diagnostic flags also recorded.
- Do not add nested/self/inclusive costs or infer wait chains without scheduling evidence.
- Update progress/outcomes, inspect full task diff, and archive this plan only after required work completes.

## Outcome
Accepted: full system/project analyses and comparison report completed. Both traces use 10ms samples with zero loss and matching own-module PDBs.
The report separates CPU occupancy, self/inclusive counts, export/name coverage, sparse stack anomalies and unsupported frame/GPU/wait/leak claims.
No runtime/allocator optimization or business migration was performed in this profiling workflow milestone.
