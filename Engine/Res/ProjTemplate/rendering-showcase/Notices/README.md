# Aurel — material pavilion

A curated architectural material exhibit built from original arrangements of engine primitives and project-local PBR materials. Travertine colonnades, brass louvers, warm limestone bases, petrol enamel and terracotta vessels establish one consistent art direction. Seventeen slowly rotating brass blades form the central helix; the building's skylight ribs, floor joints, stepped entrance and repeated plinths give the space scale and rhythm.

The authored scene uses the real Studio Small 08 HDRI providing studio-softbox reflections and IBL, a soft shadow-casting 300 lux directional key, and a calibrated broad-key / side-softbox / low-fill rig of real rectangular area lights. The gallery uses a close opening camera to emphasize the helix, unlike the industrial arena. The sixth camera brings polished and satin gold into the same close shot. Compare the edges of the reflected rectangular lights. Original turned ceramic vessels flank the sculpture. Ten identical sphere specimens expose real shader parameters under shared lighting: the front row fixes metallic=1 and varies roughness through 0.08, 0.29, 0.50, 0.71, 0.92; the back row fixes roughness=0.27 and varies metallic through 0, 0.25, 0.50, 0.75, 1. Labels are HUD annotations; the actual parameter values live in separately registered ordinary Material documents.

Controls:

- Space / Right advances through six composed cameras: pavilion, helix, side lighting, roughness, metalness and reflection detail.
- Left goes to the previous camera.
- C alternates between the roughness and metalness studies and displays the actual specimen values, ordered left to right.
- O starts/stops a smooth orbit around the helix. Switching a curated view stops orbit.
- R returns to the opening camera and resets sculpture animation time.

The public Lua camera wrapper uses explicit position and quaternion rotation, preserving the established workaround for stale LookTo writeback. Camera/UI ownership remains with the scene. All resources use standard engine cube/sphere meshes and the standard PBR shader; no custom RenderFeature or shader is required.

Generate and Cook a fresh normal sample project. TemplateAssetDatabase includes every local Material, Script, InputAction and WidgetAsset, and BuildProfiles retains strict shader/dynamic-reference policies. Prior three-object composition/projection evidence describes the historical minimal sample and does not certify this upgraded exhibit. The first three `view_changed` values still cycle 1,2,3; there are now six views.

Observable events: `hud_ready`, `view_changed` (1–6), `material_comparison` (the explicit roughness/metalness parameter sequence) and `orbit_changed`. Suggested acceptance: render all six cameras, inspect floor/column shadows and dark material readability, verify roughness highlight broadening and metalness differences under the same light, run orbit without clipping the camera into architecture, verify the helix actually rotates and reset returns to the initial composition. Capture transport, decoded-pixel checks, material registration and human visual review are separate gates. A parameter sweep is not a renderer accuracy certification.

Geometry arrangement, local PBR parameter materials, text and Lua are original project content. The floor/stone surfaces use a CC0 Poly Haven PBR texture set; see THIRD-PARTY-ASSETS.md. No image-generation tool or downloaded models are used in this gallery. The shared deterministic content authoring source is `Tools/SampleProjects/Generate3DTemplateContent.cjs` in the repository; it rebuilds both 3D template scenes, materials, HUDs and registries while retaining hand-authored Lua.

The PBR ground surface now uses the documented Poly Haven CC0 diffuse, normal and roughness maps on a meter-scaled UV mesh. The camera uses manual physical exposure (f/8, 1/125 s, ISO 100) with the selected studio rig, and HUD text has an explicit opaque backing/style. See THIRD-PARTY-ASSETS.md for sources and distributed-file hashes.

The five material specimens are also individually labeled at their plinth positions in the two dedicated comparison cameras, using numbered R / M values. These annotations are hidden in other cameras and during orbit.

The selected high-key default uses Studio Small 08 at intensity 12, +3 EV compensation and a 300 lux key. Three actual two-sided rectangular area lights provide a 6 x 3 m broad front key (400,000 lm), a 3 x 5 m side softbox (300,000 lm) and an 8 x 1.2 m low fill (180,000 lm). Standard LTC shading supplies area-light diffuse and specular responses. Distinct daylight and high-key candidates are recorded under task evidence for native comparison; actual visual acceptance remains separate from authoring these values.

The final material pass uses neutral scan multipliers for the room/stone and warm pale stone on specimen pedestals, avoiding multiplication of an already dark scan by near-black tint. Roughness remains separate from albedo.

The two comparison cameras retract the helix blades and its white pearl below the floor, preserving the common projection while keeping all five specimen spheres unobstructed. Other cameras and orbit restore the artwork. The `comparison_display` event records this retraction/restoration. Unused A/B HDRIs and their build roots are removed from the final template.
