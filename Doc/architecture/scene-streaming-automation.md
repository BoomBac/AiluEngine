# Scene streaming Automation

These commands expose Scene streaming authoring and the active streaming Edit/Play coordinator through the Editor Automation registry. They use the existing Scene
streaming system, `SceneStreamingAuthoring` validation and state helpers, and the existing `EditorCommandManager` Automation history. Native UI uses its
existing `g_pCommandMgr` history over the same authored-state operations. They do not create a second scheduler or asset
cache. Authored mutations require the active Edit Scene's persistent `scene_guid` and its current `expected_scene_revision`; one successful call records one
undoable state change. Saving remains a separate Scene operation.

## Authored Scene commands

| Command | Purpose |
| --- | --- |
| `scene.streaming.configure` | Set the Scene streaming enable flag, default policy, and scheduling budgets; optionally set runtime-only budget overrides. |
| `scene.streaming.set_policy` | Set or clear explicit policy exceptions on one or more atomic subtree roots. |
| `scene.streaming.groups` | List, create, update, remove, assign, or unassign named configuration groups. |
| `scene.streaming.validate` | Validate authored policy groups and bounds without instantiating entities or loading resources. |
| `scene.streaming.rebuild_bounds` | Rebuild distance-group bounds for one root or all roots. |

### Scene defaults and entity exceptions

`scene.streaming.configure` requires `scope: "authoring"` with `scene_guid` and `expected_scene_revision`, or `scope: "runtime"` with
`scene_instance_id` for the current streamed Edit or Play Scene. Authoring accepts `enabled`, `default_policy` (`always_loaded`, `distance`, or `manual`), `max_concurrent_groups`,
`max_entity_creations_per_frame`, `max_entity_destructions_per_frame`, `integration_budget_ms`, `scan_interval_seconds`, `default_load_distance`, and
`default_unload_distance`. Runtime accepts budget fields only; it rejects `enabled` and `default_policy`. The response includes the effective authored
`default_policy`; runtime stats include the runtime scheduler's default policy in `budget.default_policy`.

Entities inherit the Scene default unless their top-level atomic subtree root belongs to a named configuration group or has an explicit entity override.
The precedence is entity override, configuration group, then Scene default. Required-resident safety rules may change the effective policy to
`always_loaded`; the returned `policy_source` and `policy_reason` explain that resolution.

`scene.streaming.set_policy` requires exactly one of `entity_guid` or nonempty `entity_guids`, plus `policy`. Accepted policy values are `always_loaded`,
`distance`, `manual`, and `inherit`. Entity GUIDs may identify descendants: each is normalized to its atomic subtree root, duplicate roots are removed, and
one Automation undo record covers the full batch. `inherit` clears the root's policy and custom-distance exceptions. An existing baked bounds record is retained. Optional
`load_distance`, `unload_distance`, and `use_scene_distances` update only supplied fields; radii are finite, nonnegative, and require unload to exceed load.
Supplying a radius without `use_scene_distances` sets that root to use explicit radii. Empty `entity_guids` and simultaneous use of both GUID fields are
rejected before mutation.

The result contains `changed`, `scene_revision`, `root_count`, and `roots`. Each root reports `root_guid`, `name`, `member_count`, `effective_policy`,
`policy_source`, `policy_reason`, `configuration_group_guid`, `configuration_group_name`, `load_distance`, `unload_distance`, and `bounds_valid`.

### Named configuration groups

`scene.streaming.groups` takes `scene_guid` and `action`. `list` is read-only and returns the group's settings and root descriptions. All other actions
also require `expected_scene_revision` and commit atomically through Automation Undo.

| Action | Additional fields | Behavior |
| --- | --- | --- |
| `list` | none | Return every named configuration group, including empty groups. |
| `create` | `name`; optional `policy`, distances, `use_scene_distances`, `entity_guids` | Create a group with a generated `group_guid`; omitted policy defaults to `inherit`. |
| `update` | `group_guid`; optional `name`, `policy`, distances, `use_scene_distances` | Change only supplied group fields. |
| `remove` | `group_guid` | Remove the group; its roots return to their explicit entity override or the Scene default. |
| `assign` | `group_guid`, nonempty `entity_guids` | Assign selected atomic roots to the group, removing those roots from any previous group. |
| `unassign` | `group_guid`, nonempty `entity_guids` | Remove selected atomic roots from this group. |

Names must contain 1–128 characters and be unique case-insensitively. Groups may remain empty. A group starts with `inherit`, so it follows Scene defaults
until an explicit group policy is selected. `distance` groups may use Scene default radii or explicit radii. Descendant GUIDs normalize to roots; assigning
a root moves it as a unit because hierarchy subtrees are indivisible streaming groups. The service rejects unknown groups/entities, invalid settings,
duplicate group names, and conflicting group membership before changing the Scene. Mutations return `changed`, `scene_revision`, all `groups`, and
`affected_roots`; each root includes its effective policy and provenance.

Disabling streaming preserves these settings as dormant authored data while normal Scene loading remains eager. Distance policy requires finite,
nonnegative radii and `unload_distance > load_distance`. Bounds validity remains part of validation output.

## Runtime commands

Call `scene.streaming.stats` without an ID while a streaming Edit or Play Scene is active to discover its `scene_instance_id`. Pass that ID to other streaming-instance commands.
The ID is checked against the active Scene object's ID and coordinator epoch; the Scene asset GUID alone never selects a live instance.

| Command | Required fields | Purpose |
| --- | --- | --- |
| `scene.streaming.request_load` | `scene_instance_id`, `entity_guid`, `session_id` | Add caller-owned manual demand for a Distance or Manual group. |
| `scene.streaming.request_unload` | `session_id`, optional `request_id` | Release one request or all requests owned by that caller/session. |
| `scene.streaming.await_ready` | `request_id`, `session_id`, optional `timeout_ms` | Poll without waiting for the owner tick. `ready: true` means the group is actually Loaded into ECS. |
| `scene.streaming.retry` | `scene_instance_id`, `entity_guid` | Retry a failed group through the existing scheduler. |
| `scene.streaming.set_source` | `scene_instance_id`, `session_id`, `position` or `clear: true` | Set a session-owned distance-source override or clear that same current override. |
| `scene.streaming.query` | `scene_instance_id`, `entity_guid` | Read effective policy, provenance, state, distance, bounds validity, dependencies, and current demand. |
| `scene.streaming.stats` | optional `scene_instance_id` | Read group counts, runtime budget/timings, source state, and shared AssetSystem residency diagnostics. |

Runtime group descriptions expose `policy_source`, `policy_reason`, `configuration_group_guid`, and `configuration_group_name`. These fields identify
whether the effective policy came from a Scene default, a named configuration group, an entity exception, or a required-resident safety rule. Runtime
commands observe the resolved policy; they do not edit authored policy or group membership. Read-only queries do not load resources or create pins. The
resident/payload summary is read from the existing AssetSystem diagnostics snapshot; its measurement availability flags must be preserved by clients.

Request IDs belong to the Automation caller and supplied session. A one-request release returns remaining manual demand and records `canceled` for a later
poll. Releasing a whole session removes its requests and its source override only when that session still owns the current override revision. Request and
source records expire after five minutes; stopped/replaced runtime identities are removed during the owner tick. Automation transports currently expose a
caller identity rather than a per-client disconnect callback, so callers should invoke `request_unload` at session end and may rely on the bounded TTL for
cleanup after an abandoned session.

Edit-mode `request_load` adds caller-owned demand to the current group. Once an optional root loads, SceneMgr adds its own Edit-session demand to keep the authored+root and any Undo target resident. Releasing the Automation request therefore releases only the Automation owner. Editor source updates continue during a debug freeze;
only the source override is cleared by its owner.

`await_ready` returns `pending` while the group is queued, preparing dependencies, or waiting for ECS integration; the nested `group.state` preserves the
scheduler's detailed state. It returns `ready` only for Loaded, `failed` for a terminal group failure, `timeout` when the requested age limit expires, and
`canceled` after explicit release. Polling never blocks Scene or AssetSystem ticks.
