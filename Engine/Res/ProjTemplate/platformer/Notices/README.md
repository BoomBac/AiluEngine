# Original 2D Platformer (M1)

M1 sample behavior, fresh reload, normal Editor input and readable HUD PASS in the scoped fixture. See S5 progress for exact evidence; package/Player remain later gates. Original compact ground/platform/hazard layout; no Mario layout or external game code. A/D move, Space jumps, R restarts. Real Physics2D overlap/contact drives ground/jump/landing/death. Retained GameUI is updated through public Lua handles.

Generate with Tools/SampleProjects/sample_projects.py --sample platformer. Reserved Desktop Run-GameSample.ps1 -sample platformer authors real assets and Main.almap, exits, then starts a new normal Editor to replay the persisted project without recipe apply. Opening that generated project and pressing Play uses the same script/input.

The M0 replay/acceptance files at the package root remain archived semantic input. Executable fixture/replay.json preserves those move/jump/landing/restart expectations and adds a real hazard death/restart route. fixture/acceptance.json is the independent strict oracle; no thresholds are relaxed.

The template contains a real original WidgetAsset and empty starter; generation alone is not gameplay PASS. License/dependencies: existing engine and six original 32x32 procedural textures from art_source.py; full provenance in fixture/ASSET_LICENSE.md. No new dependency or download.

Visual repair: camera size is full world width (Camera.cpp halves it for left/right), now 18.0 so spawn/ground/platform/hazard/goal all fit. Artwork uses original square patterns rather than stretched shooter icons. HUD is explicitly non-blocking and uses the authored 1280x720 reference. Behavior thresholds are unchanged.

M4 input: template/Config/BuildProfiles.json declares the existing sample_windows_development loose manifest profile, including all dynamic Lua/UI/Input/Sprite assets. The generator derives an initial typed-document registry before first open; existing Engine materials remain external GUID references. Author once before invoking AiluBuild. Development packaging/Player gates remain per-sample and are not inferred from this profile file.

M4 representative development package PASS: actual clean Author, Cook/Verify, relocation, native standalone Player input/output/natural exit and post-runtime Verify. See player-acceptance.json and S5 m4-validation.md for the frozen bounded checks; this is not strict shipping or full packaged gameplay replay certification.
