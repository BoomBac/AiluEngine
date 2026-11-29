# First Person (M2)

Scoped native Authoring/fresh Replay/ordinary Play PASS (m2-first-person-20261127-01); M2 also passed its separate Showcase visual acceptance; see S5 progress for bounds. This is a minimal original walking/collision/wall-switch sample, not a complete FPS toolkit.

Controls after normal authoring: W/S forward/back, A/D strafe, Left/Right arrows yaw, E interact with the wall within3m, R reset through the existing Physics3D teleport API. No new native API, jumping, crouching or imported character model.

The existing schema-4 template supplies a floor, wall, sphere indicator and dynamic capsule Player. It uses existing Engine cube/sphere/M_Default GUIDs without copying engine binaries. Public GameRecipe adds the existing perspective camera, Sun and controller ScriptAsset; asset.create adds the normal InputActionAsset. The same Lua/scene then runs in normal Play and the fixed replay.

Frozen fixture replay: forward movement at45, real 3D wall contact/no crossing at90, yaw10degrees and raycast-based wall interaction at120, indicator Y=2.0, no scene errors. Root replay/acceptance remain the archived M0 semantic contract; fixture/ contains the strict executable adapter without weakening those behaviors.

Generate through Tools/SampleProjects/sample_projects.py. Reserved Desktop Run-GameSample.ps1 -sample first-person -action All authors/saves, reopens to read-only replay, and checks normal W/E/R in a third Editor. Do not open source template directly. See S5 progress for actual gate state and DEPENDENCIES-AND-LICENSE.md for provenance.

M4 input: template/Config/BuildProfiles.json declares the existing sample_windows_development loose manifest profile, including all dynamic Lua/UI/Input/Sprite assets. The generator derives an initial typed-document registry before first open; existing Engine materials remain external GUID references. Author once before invoking AiluBuild. Development packaging/Player gates remain per-sample and are not inferred from this profile file.

M4 representative development package PASS: actual clean Author, Cook/Verify, relocation, native standalone Player input/output/natural exit and post-runtime Verify. See player-acceptance.json and S5 m4-validation.md for the frozen bounded checks; this is not strict shipping or full packaged gameplay replay certification.
