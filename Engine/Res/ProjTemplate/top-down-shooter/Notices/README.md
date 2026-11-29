# Top-down Shooter (M1)

Final input package: Authoring, fresh read-only Replay and normal Editor native PlaySmoke PASS; clean retained HUD visibly confirmed in actual GameView/window captures. Earlier foreground refusals remain recorded. Package/Player remain later gates; see S5 progress. Independent of the frozen space-shooter M0 baseline. WASD move, Space or left mouse fires, R restarts. Real Box2D projectiles damage enemies/player; retained GameUI shows health/score/failure.

Generate with the S5 standard-library CLI. Run Test/GameSamples/Run-GameSample.ps1 with -sample top-down-shooter through the reserved Desktop wrapper. Author saves all assets and Main.almap; Replay starts a fresh normal Editor and only reads the saved scene before fixed gameplay. Opening the generated project and pressing Play uses the same script and project InputActionAsset.

Frozen cases: horizontal and vertical movement, fire/score/victory and three actual projectile hits/death/restart. Thresholds are separate in fixture/acceptance.json; gameplay must satisfy them. No new core API or dependency. Seven existing Kenney CC0 PNGs with unchanged provenance. Project-authored Lua/HUD uses repository-owner distribution terms; no blanket code redistribution license. M0 fixture remains unchanged.

M4 input: template/Config/BuildProfiles.json declares the existing sample_windows_development loose manifest profile, including all dynamic Lua/UI/Input/Sprite assets. The generator derives an initial typed-document registry before first open; existing Engine materials remain external GUID references. Author once before invoking AiluBuild. Development packaging/Player gates remain per-sample and are not inferred from this profile file.
