# S4 nonblocking data export requests

## Existing evidence / gap

`BuildAssetGraph.cpp::GraphJson` v1 exports graphHash/profile/nodes/references, but no originating project identity, explicit roots or complete dynamic Lua closure. DerivedDataCache exposes GetArtifactPath and mutating removal APIs; it has no immutable authoritative live-key export. The standalone tool therefore cannot prove report/project matching, complete unusedness, source-sidecar exclusivity or orphan cache status.

## Minimal reproduction

Produce any build graph v1, then inspect its top-level fields: roots/project identity are absent. Supply it explicitly to Asset Doctor: coverage_gaps state this limitation and unused candidates cannot authorize deletion. Scan Library/Artifacts without a live-key index: orphan_cache_candidates remains null.

## Suggested smallest future interfaces

Optional immutable producer export fields for project GUID, project file identity, root GUIDs and graph-generation provenance; a separately versioned read-only DDC live-key snapshot if an owning subsystem can authoritatively supply one. Keep existing consumers backward compatible. Do not add a singleton/service or change GUID, artifact, dependency or serialization semantics to satisfy the tool.

## Ownership / lifetime / threading / approval

Owning Asset/Build maintainer must decide producer support and approval; no implementation is authorized or included here. Snapshot ownership stays with caller, no borrowed runtime pointers, filesystem JSON consumption stays offline. No worker accesses live Scene/ECS or GPU state. Current fallback is explicit coverage gaps and unavailable values; these gaps do not block the defined offline CLI gates. Any future delete/repair workflow requires a separate scope and authoritative oracle.
