# Transform rotation gizmo

`Editor::TransformGizmo` owns sampled world-space rotation arcs and their SceneView pixel projections.
Drawing and CPU picking consume the same segments. The `_RIBBON` variant of `transform_gizmo.hlsl`
expands instanced built-in planes in clip space to a constant pixel width with an antialiasing fringe.
It reuses `Gizmo::DrawMeshInstanced` and its `_ProbeInstanceData` matrix buffer binding.
Rear arcs draw first at reduced opacity; both front and rear arcs remain pickable.

Picking selects the closest projected segment within seven viewport pixels, with a 1.5-pixel
preference for the existing hover to stabilize crossings. XYZ axis colors remain the same in both themes.

Rotation drag freezes the press-time world axes, starting world rotation and interaction mapping.
Plane intersections produce incremental signed angles. Near edge-on presses instead map pointer
displacement along the picked segment tangent. Angles accumulate across turns; snapping applies to
that accumulated angle. Transform writes retain the existing parent-local conversion, interpolation
reset and Undo command path.

These are implementation facts, not runtime or visual acceptance evidence. Compilation and validation
were explicitly excluded from this implementation task.
