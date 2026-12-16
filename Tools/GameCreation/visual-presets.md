# Scene visual presets

The presets use the existing LightComponent, TransformComponent and camera projection owner through ordinary scene transactions. No project settings or renderer code are changed.

```python
visuals = game.Visuals()
scene = game.Scene()
state = visuals.Create(scene)  # creates one inactive directional sun
change = visuals.Preview("stylized-outdoor", scene, state=state)
print(change.affected_fields, change.diagnostics, change.preview)
state = visuals.Apply(change)

change = visuals.Preview("cozy-interior", scene, state=state)
state = visuals.Apply(change)
state = visuals.Restore(scene, state)
```

Save the returned state as JSON to resume switching. `Capture(scene, light_guid)` explicitly adopts a caller-owned, zero-intensity directional light instead of creating one. The receipt binds the scene GUID, edit revision and the observed owned fields. If the scene changes, inspect the change and establish a new receipt deliberately. Never update a receipt's revision by hand.

For a 2D scene, use `Preview("2d-unlit", scene, state=state, camera_guid=...)`. This sets the selected camera to orthographic and restores its original projection when switching or restoring. Sprite rendering uses the existing sprite pass. The recipe leaves other scene lights, fog and project settings untouched. If the scene uses volumetric fog, that pass can still affect sprites.

The 3D presets add a warm directional light with shadows. The outdoor preset uses a lighter warm sun and the interior preset a warmer, lower-intensity sun. Existing scene lights remain active and may need separate art direction. The recipes leave the existing camera and sky in place. The recipes preserve sky/IBL, tone mapping, bloom, AO, fog, exposure and quality settings. Camera exposure mode and compensation are writable through the existing camera Automation fields, and the postprocess volume exposes selected auto-exposure fields. These can be edited separately with an explicit scene transaction. The preview reports the recipe scope.

Restoration restores the adopted light's captured fields and the selected camera's projection. A sun created by `Create` remains as an inactive reusable entity. This avoids an unguarded destructive delete. Reuse the receipt to avoid creating another sun. `PreviewRestore` exposes the restoration transaction for review before `Apply`.
