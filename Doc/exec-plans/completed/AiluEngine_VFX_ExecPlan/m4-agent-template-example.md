# Shared VFX template tool example

The Human Editor and `vfx.describe` use `VfxAuthoring::CreateTemplate`. `blank`, `fountain`, `fire`, `smoke` and `explosion` are canonical CPU
bodies, with new emitter/renderer IDs on each request. Fountain/fire and the explosion burst derive from the accepted M2/M3 pipeline fixtures;
smoke and sparks compose the existing modules. No external material or texture is required. These are editable starting points, with no artistic
quality or performance acceptance implied.

Use the existing production Automation Registry (the calls below denote method plus JSON arguments):

1. `vfx.describe {}`: select the `templates` item whose `name` is `explosion` and retain its `vfx` object.
2. `asset.create {"kind":"vfx","asset_path":"project://Vfx/Explosion.alasset","vfx":<selected object>}`. Use a new writable path. Create
   supplies the asset GUID; retain the returned `asset_guid`, `revision`, `snapshot_revision`, and the `id` of its `Smoke` emitter.
3. Apply one atomic edit, using those returned tokens:

```json
{
  "asset_guid": "<created asset GUID>",
  "expected_revision": 1,
  "expected_snapshot_revision": 1,
  "operations": [
    {"op":"set","emitter_id":"<Smoke emitter ID>","path":"initialize.color","value":[0.15,0.2,0.35,0.4]},
    {"op":"set","emitter_id":"<Smoke emitter ID>","path":"update.size_over_lifetime","value":[{"t":0,"value":0.5},{"t":1,"value":2.5}]}
  ]
}
```

The method is `vfx.patch`. Replace both example `1` tokens with the actual returned values. A conflict requires fresh `asset.inspect` and an
explicitly rebased patch; retrying old tokens must not overwrite another editor. `asset.inspect` reads the same canonical `vfx` body as the GUI.

4. `vfx.preview {"action":"create","asset_guid":"<asset GUID>","seed":7,"resolution":[256,256],"background":"dark"}`. Retain `session_id`.
5. `vfx.capture {"session_id":<session ID>,"times":[0,0.25,0.75,1.5]}`. Capture requires SafeWrite and ExternalEffect grants. Poll
   `vfx.capture_status {"capture_id":<capture ID>}` to completion, then call `vfx.capture_read` with that ID and `frame_index` 0 through 3.
   Inspect real returned PNGs and use `vfx.preview_status`/`vfx.sample` for numerical feedback. Captured PNGs are opaque postprocess output.
6. `vfx.preview {"action":"close","session_id":<session ID>}`. `asset.save` with the current edit revision persists the patch and requires
   DestructiveWrite. Creation already saved the initial body. Preview never changes the active Scene or asset values.

After another patch, close/create the preview to pin its current revision. Completed old captures keep their original revision metadata.
