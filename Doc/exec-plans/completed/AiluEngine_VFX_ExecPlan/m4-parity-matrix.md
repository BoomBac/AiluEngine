# M4 authoring parity matrix

Accepted M4 implementation mapping; exact evidence belongs to `m4-validation-report.md`. Mapping is not individual physical-input certification.

Functional groups: lifecycle/control PASS120, GUI/Agent numerical parity PASS12, complete synthetic Win32 authoring/Capture PASS; physical input is not claimed.

All persistent edits stage a canonical local draft, then commit through the same VfxAuthoring command as vfx.patch.
Continuous typing and dragging do not publish per-event revisions. Apply commits one command; Cancel/Escape refresh the current snapshot.

| Canonical field | Agent entry | Native entry | Evidence boundary |
| --- | --- | --- | --- |
| `seed` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].id` | asset.create / vfx.patch / asset.inspect | Generated stable identity; duplicates and templates receive fresh IDs | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].name` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].enabled` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].backend` | asset.create / vfx.patch / asset.inspect | CPU only; GPU unavailable | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].space` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].capacity` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].start_delay` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].duration` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].loop` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].emission.rate` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].emission.bursts[].time` | asset.create / vfx.patch / asset.inspect | Module numeric field / timeline burst-head drag | Local drag draft; one release callback, Apply uses shared validator/command; runtime/physical input pending |
| `emitters[].emission.bursts[].count` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.shape.type` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.shape.distribution` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.shape.size[]` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.shape.radius` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.shape.angle_degrees` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.lifetime` | asset.create / vfx.patch / asset.inspect | Constant / Random range mode and numeric values | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.speed` | asset.create / vfx.patch / asset.inspect | Constant / Random range mode and numeric values | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.size[]` | asset.create / vfx.patch / asset.inspect | Constant / Random range mode and numeric values | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.rotation` | asset.create / vfx.patch / asset.inspect | Constant / Random range mode and numeric values | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.color[]` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].initialize.direction[]` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].update.gravity[]` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].update.acceleration[]` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].update.drag` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].update.angular_velocity_degrees` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].update.size_over_lifetime` | asset.create / vfx.patch / asset.inspect | Over Lifetime key list / plot / presets | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].update.color_over_lifetime` | asset.create / vfx.patch / asset.inspect | Over Lifetime key list / plot / presets | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].id` | asset.create / vfx.patch / asset.inspect | Generated stable identity; duplicates and templates receive fresh IDs | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].type` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].blend` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].sort` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].material_guid` | asset.create / vfx.patch / asset.inspect | Typed native asset picker | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].texture_guid` | asset.create / vfx.patch / asset.inspect | Typed native asset picker | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].flipbook_columns` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].flipbook_rows` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |
| `emitters[].renderers[].soft_particle_distance` | asset.create / vfx.patch / asset.inspect | Module form / native numeric, bool or supported enum control | Shared schema/validator and functional group tests; physical input not claimed |

| Operation | Agent route | Native route |
| --- | --- | --- |
| Create blank asset | asset.create(kind=vfx) | AssetBrowser Create > VFX Asset |
| Templates | vfx.describe templates[].vfx | Shared blank/fountain/fire/smoke/explosion draft buttons |
| Emitter structure | vfx.patch operations | Add/Duplicate/Delete/Up/Down; Apply |
| Renderer structure/configuration | vfx.patch operations and set | Output array / typed pickers; Apply |
| Linear HDR RGBA | set numeric arrays | RGBA numeric fields; display-only HDR compression in gradient bar |
| Curve keys/presets/copy | set canonical key arrays | Numeric keys / plot dragging / presets / allowed-array copy/paste; Apply |
| Timing/bursts | set start_delay/duration/emission.bursts | Numeric fields; emission start/duration edge dragging; burst-head dragging with one release callback |
| Preview control/seek/seed | vfx.preview | Same VfxPreview runtime / ruler / controls |
| Background/ground/solo/camera | vfx.preview controls | Preview controls / orbit / pan / zoom |
| PNG capture | vfx.capture/status/read | Same ImageCaptureService / final postprocess PNG + metadata |
| Save/reload | asset.save / asset.reimport (clean only) | Save / close prompt / validated saved-document Discard |
| Scene configuration/playback | scene.set_property / vfx.control | VfxComponent Inspector / existing adapter and VfxSystem |

Unavailable: Hermite, random-between-curves, GPU simulation, Mesh/Trail, motion vectors.
Timeline burst heads and start/duration edges support local draft dragging, with one callback on release and Escape cancellation. Burst time clamps to
`[0,nextafter(duration,0)]`; release stably sorts by time. Equal-time entries remain independent, retaining counts and relative order, as permitted by
VfxCodec. Burst heads have priority in the upper track hit region; lower edge handles remain usable when a zero-time burst overlaps the start.
Apply publishes the complete draft through the shared command. Runtime/physical-input drag acceptance remains pending. Prewarm is bounded Seek before Play.
Physical input and exhaustive per-control Light/Dark state coverage are not inferred. Representative native Win32 workflow, both theme layouts/pixels,
real curve/HDR/timeline/Inspector UI events and shared-command persistence have separate recorded gates.
