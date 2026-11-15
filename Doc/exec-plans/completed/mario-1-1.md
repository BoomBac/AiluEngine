# ExecPlan: Mario 1-1 Playable Level (2D Platformer)

**Status: completed (2026-11-15).**

## Purpose

在 `F:\AiluEngine\TestArtifacts\ai-native-engine\m6\project` 中复刻一个可游玩的 Super Mario Bros World 1-1
风格关卡：横向卷轴、跳跃、踩敌人、金币/问号块、水管、楼梯、旗杆。美术资源从网络下载；引擎当前未提供的
2D 平台游戏能力允许暂不实现，但必须在 fixture、代码和文档中记录缺口。

## Scope

- 新增 mario-1-1 fixture（含下载/派生纹理，放在测试产物根目录 `fixtures\mario-1-1\`，不进引擎 checkout）：
  关卡布局、纹理、Lua 脚本、输入资产、生成/构建脚本。
- 在目标项目生成 `project://Scenes/Mario11.almap` 及所需 Texture/Sprite/Script/Input 资产。
- 玩家移动/跳跃/踩敌人、Goomba 巡逻、金币/问号块、旗杆通关、相机跟随、最小 HUD。
- 通过 MCP/automation 在目标项目中构建并保存，不手工摆场景。
- 验证：Debug 构建、关卡构建、Play mode 移动/跳跃/踩敌/通关、截图证据。
- 缺口记录：tilemap、sprite flipbook、Lua 资源按路径加载、UI/文本、音频导入、parallax、管道/旗杆动画等。

## Non-goals

- 不复制 Nintendo 原版位图/音频；使用 CC0 Kenney "New Platformer Pack" 风格替代。
- 不实现完整 SMB 规则（变大/火焰花/星星/1UP/隐藏块/多条命/存档点/计时器/分数规则）。
- 不修改 Engine 的 2D 渲染/物理架构来新增 tilemap 或动画系统；缺口记录后留待后续。
- 不实现 3D、联网、音频混音或移动端。

## Architecture constraints

- 内容通过 `game.recipe.apply` 和 `asset.create` 生成，遵循 `Doc/architecture/content-authoring.md`。
- 运行时玩法只使用公开 Lua bindings：`ScriptEntity` / `ScriptTransform` / `ScriptRigidBody2D` /
  `ScriptCollider2D` / `ScriptCamera` / `ScriptInput` / `ScriptPhysics2D` / `gameplay.emit_event`。
- 2D 物理仍是 Box2D、1 unit = 1 meter、gravity -9.8；动态体变换由 `Physics2DSystem` 回写 ECS。
- 精灵按 `SpriteRendererComponent` 的 `_sorting_layer` / `_order_in_layer` 排序；不使用 legacy `RenderObject`。
- 不新增全局 singleton；关卡控制器为普通实体脚本。
- 临时/测试产物写入 `F:\AiluEngine\TestArtifacts\ai-native-engine\mario-1-1\`。

## Relevant files

- `F:\AiluEngine\TestArtifacts\ai-native-engine\fixtures\mario-1-1\` (fixture: README, layout, recipe
  generator, recipe, scripts, textures, tools; external because it carries downloaded/derived art)
- `Test/RunMarioAuthoring.ps1` (MCP authoring driver)
- `Test/RunMarioPlayModeSmoke.ps1` (Play-mode smoke)
- `Test/RunMarioMechanicsSmoke.ps1` (coin / stomp / flag mechanics smoke)
- `<fixtures-root>/mario-1-1/tools/prepare_mechanics_scenes.py` (test scene copies)
- `Doc/architecture/content-authoring.md`, `e2e-game-acceptance.md`

## Milestones

1. **Research & assets**: download CC0 Kenney assets; extract 1-1 layout; record engine gaps. ✅
2. **Fixture & build**: generate recipe; build `Mario11.almap` in the target project. ✅
3. **Gameplay**: player physics/jump/animation; camera follow; Goomba patrol/stomp; coin blocks; flag. ✅
4. **Polish & HUD**: sprite HUD, labels, background/decoration, sorting. ✅
5. **Validation**: Play-mode smoke, mechanics smoke, captures, camera sweep. ✅
6. **Docs & gaps**: README, ASSET_LICENSE, architecture docs, gap list. ✅

## Progress

- [x] Assets downloaded, verified and licensed (Kenney CC0; 54 source PNGs + TTF, 16 derived PNGs)
- [x] 1-1 layout extracted to world units (223.675 units; exact rects, approximated enemies/coins/decorations)
- [x] Engine gap report (`TestArtifacts\ai-native-engine\mario-1-1\gaps-research.md`)
- [x] Recipe + authoring driver (183 entities, 51 sprite assets, 47 textures)
- [x] Scene generated in the target `m6/project`
- [x] Gameplay scripts (movement, jump, animation, camera, enemies, coins, blocks, flag, HUD)
- [x] Play-mode validation (move/jump/camera, bottom non-black)
- [x] Mechanics validation (coin box, stomp, flag)
- [x] Docs/regressions/full build

## Decision Log

- **D-01**: Use Kenney "New Platformer Pack" (CC0) instead of Nintendo art. The level *layout* is extracted
  from a public Pygame recreation; art is replaced.
- **D-02**: 1 tile = 1 world unit = 1 meter; 40 reference pixels = 1 tile; y=0 is the ground surface.
- **D-03**: No tilemap. Use precomposed 2-row ground strip textures (30 tiles max) plus individual tile
  sprites for interactive/edge features; one static box collider per ground strip.
- **D-04**: Lua cannot load asset values by path. Use hidden template entities for animation frames and
  sprite swaps, as M6 did for projectiles.
- **D-05**: Camera and HUD are world-space entities updated by Lua; no runtime UI/text API.
- **D-06**: Audio is not wired. `asset.create` has no audio kind; the pack's WAV/MP3 are not imported.
- **D-07**: Missing art (pipes, flagpole, castle) is approximated with generated PNGs composed from the
  Kenney tile/font set; recorded in the license.
- **D-08**: The flag is lowered 0.65 units below the reference pole tip so it fits the 20x12 view.
- **D-09**: Increase the stomp AABB vertical window to 1.35 units; the player center is ~0.925 above a
  Goomba's center when standing on it, so the original 0.9 window missed valid stomps.
- **D-10**: Validate the saved `.almap` JSON for required entities; `editor.observe` returns at most 128
  entities and the level has 183.
- **D-11**: Use `editor.apply_transaction` for camera-transform sweeps; `scene.set_property` declares
  `value` as an object and rejects vector arrays at the MCP schema layer.

## Surprises & Discoveries

- The Kenney native tile grid is **64 px**, not 67; the asset curation pass generated the ground strips at
  64 px and the pipes/castle at 67 px. Both are aligned by world size, not by pixel snapping.
- `SpriteRendererComponent._blend_mode` expects an enum string (`kAlpha`/`kAdditive`/...), not an integer.
  The recipe initially failed with `command_failed: failed to write property`; removing the field fixed it.
- `scene.set_property` requires `value` to be a JSON object; a Vector3 array is rejected before the
  transaction. `editor.apply_transaction` accepts the same array inside its operation arguments.
- `editor.observe` caps at 128 entities; the builder must read the saved scene for larger levels.
- The reference stairs are collision lips, not solid columns. The fixture uses solid columns from the
  ground to `top_y` for stable platforming; the visual is one stretched block per column.
- Goombas walk off ledges (as in SMB); the controller hides them below y=-4.
- `kPlayer` ignores `kTrigger`/`kPickup` presets (research). Coins and the flag use distance checks, not
  trigger colliders.
- Dynamic bodies cannot be teleported with the current Lua API (`ScriptRigidBody2D` has no SetPosition).
  Death/failure freezes the player; restart Play. Mechanics tests use separate scene copies.
- The `m6/project` now hosts both M6 and Mario content. `M6.EndToEnd` must still run on a fresh project
  because it creates the M6 assets and refuses existing ones.

## Moving-camera FPS collapse (follow-up fix)

Reported after the level was playable: holding `A`/`D` dropped the frame rate from ~105 fps to ~17 fps.

Diagnosis (Debug Editor, 929x583 GameView, `Mario11.almap`):

- `Application::LogicLoop` wall-clock breakdown showed `UpdateLayers` (editor panels) growing from 0.4 ms to
  16–48 ms per frame while the player moved; `Application::Render` stayed at 10–16 ms.
- A per-panel timing dump in `DockManager` pinned it to `WorldOutline`: 0.23 ms at rest, 22–58 ms while moving.
- Cause: every Lua transform write calls `Scene::MarkEdited()`, which bumps `Scene::EditRevision()`.
  `WorldOutline::Update` rebuilt all rows (`TreeView::Refresh`) whenever the edit revision changed, so a moving
  camera (5 transform writes per frame) rebuilt the 183-row hierarchy every frame. Runtime mutation is not an
  authoring edit; the panel must follow `StructureRevision` while playing.
- Control experiments: 183 sprites hidden still dropped to 27 fps, 26-entity scene gave 66 fps, and
  `_render_scale = 0.25` changed nothing, so the cost was CPU-side editor work, not rendering.

Fix: `Editor/Src/Widgets/WorldOutline.cpp` only refreshes on structure changes during Play mode. The durable rule
is recorded in `Doc/architecture/editor-runtime-boundary.md` (Panel refresh during Play mode).

A second leak found while investigating: camera-dependent render caches were keyed by `Camera::HashCode()`, which
changes with the camera transform. `FrameResource::GetCameraCB`, the area-light buffer, `RenderPipeline`'s
`_cam_hash`, TemporalAA/AutoExposure/VolumetricClouds/VolumetricFog histories now use the stable
`Camera::RuntimeId()`, so a moving camera no longer allocates GPU constant buffers and drops history every frame.

Measured (same probe, `FpsProbe.ps1`):

| Build | Idle fps | Holding D fps |
| --- | --- | --- |
| Before | 104.67 | 17.33 |
| Camera identity only | 106.67 | 17.33 |
| + WorldOutline play-mode refresh fix | 112.00 | 114.00 |

Tooling cleanup that came out of the same investigation:

- `EditorMain` now carries only generic host options (`--automation-grant`, `--plugin`). The M1/M5/M6 specific
  `--m1-plugin` / `--m5-plugin` / `--m6-fixture` options were removed; `AutomationBatchRunner` resolves the probe
  plugin, agent plugin and M6 fixture by build convention and logs what it found.
- A temporary diagnostic rewrite of `Engine/Src/Framework/Common/Application.cpp` also removed the
  `!_automatic_scene_update` early-out in `UpdateScenes`, which made every scripted gameplay run advance with
  wall-clock frames in addition to explicit `gameplay.step` calls; M3 returned `x≈6.6` instead of `6.0` and
  `M4.Reload` `x≈68.8` instead of `≈6.0`. The guard is restored and the contract is documented in
  `Doc/architecture/runtime-lifecycle.md` ("Deterministic gameplay run").

## Stomped-walker Lua crash (follow-up fix)

`MarioLevel.lua:352` raised `attempt to index a nil value (field 'entity')` after a stomp. The corpse branch
dropped `walker.entity` after the 0.45 s flatten timer, but the walker stayed `dead = true`, so the next frame
re-entered the same branch and indexed the nil reference. The pit-fall branch had the same latent path through
its 999 s timer.

Fix: the dead branch only removes the corpse while `walker.entity ~= nil`, and the pit branch hides the walker
and drops the reference immediately. `RunMarioMechanicsSmoke.ps1` now waits past the corpse timer and asserts
`corpse_hidden` plus `no_lua_error` (reproduced as a failing check against the pre-fix script).

Re-authoring an existing project also surfaced a preview bug: `PlanRecipe` inspected `Asset::As<T>()` on an
asset-database record whose runtime object was never loaded and reported a bogus `asset_conflict`. The resolver
now materializes such assets before the type/content checks, so `game.recipe.preview`/`apply` work on a project
that already owns the recipe assets, and `RunMarioAuthoring.ps1` refreshes changed script sources through
`asset.write_script` (`script_refreshed` in its report).

## Second-Play jump regression (follow-up fix)

Reported after the level was playable: the first Play session jumps, later Play sessions do not, while
movement keeps working.

Cause: `MarioLevel.lua` only calls `input:load_action_asset(...)` when the actions are missing, so the second
Play skips it and calls `input:push_context("MarioGameplay")` on a still-active context.
`InputSystem::PushContext(name)` created a fresh instance each time (dedupe only compared pointers), so the
same action maps were updated twice per frame; `InputAction::ResetFrameState()` in the second pass cleared
the `_performed_this_frame` flag set by the first, and jump (`WasPerformedThisFrame`) became a no-op.

Fix: `InputSystem::PushContext(name)` re-activates an already active same-name context instead of stacking a
second instance. Rule documented in `Doc/architecture/runtime-lifecycle.md` ("Input action contexts").
`RunMarioPlayModeSmoke.ps1` now performs Play → Stop → Play and asserts `second_play_jump_rise`, which
reproduced the failure before the fix (`jump_rise 1.645` then `0.0`; after the fix all cycles jump).


## Validation

| Check | Result | Evidence |
| --- | --- | --- |
| Authoring into target `m6/project` | passed, 183 entities, 47 textures | `mario-1-1\authoring-target\authoring-report.json` |
| Editor Play mode move/jump/camera | PASS, moved 4.14, jump_y 1.70, camera_x 11.89, bottom ratio 1.0 | `mario-1-1\target-play-smoke\play-report.json`, `play-final.png` |
| Full-level camera sweep | 12 captures x=10..213 | `mario-1-1\target-sweep\sweep_*.png` |
| Coin box | block empty + HUD digit 1 | `mario-1-1\mechanics\mechanics-report.json` |
| Stomp | Goomba flat + HUD digit 1 | same |
| Flag | flag_off + COURSE CLEAR visible | same |
| Debug build | passed (engine unchanged by Mario content) | `F:\AiluEngine\TestArtifacts\ai-native-engine\m6\build-debug.log` |
| M6 regressions | passed on a fresh project copy | `mario-1-1\regression-scene-guard\m6\{e2e,repair,reload}\result.json` |
| Moving-camera FPS (after fix) | PASS, idle 112.0 / holding D 114.0 | `mario-1-1\fps-probe\final2\fps-report.json` |
| Play mode after FPS fix | PASS, moved 5.23, jump_y 1.74, camera_x 12.98, bottom ratio 1.0 | `mario-1-1\play-smoke-final2\play-report.json` |
| Mechanics after FPS fix | coin/stomp/flag all passed | `mario-1-1\mechanics-final2\mechanics-report.json` |
| M0/M1/M2/M3/M5 after FPS fix | all passed (no plugin CLI flags) | `mario-1-1\regression-scene-guard\m{0,1,2,3,5}\result.json` |
| M4 after FPS fix | all 4 passed on a fresh project copy | `mario-1-1\regression-scene-guard\m4\*\result.json` |

## Outcomes

Delivered:

- `<fixtures-root>/mario-1-1/` reproducible fixture (layout, recipe generator, recipe, assets, Lua, tests);
  `AILU_E2E_FIXTURES` points at the fixtures root for the M6 batch fixture.
- `project://Scenes/Mario11.almap` in `F:\AiluEngine\TestArtifacts\ai-native-engine\m6\project`:
  1-1 layout, ground/pits, pipes, bricks/question blocks, staircase, coins, 16 Goombas + 1 Koopa,
  flagpole/castle, HUD, follow camera, CC0 art.
- Play-mode controls A/D, Shift run, Space/W/Up jump; stomp, question blocks, coins, flag clear.
- Authoring/play/mechanics drivers and 12-view sweep evidence.
- Complete gap list in the fixture README, architecture docs and gap report.

Known follow-ups:

- Add tilemap/tileset and 2D flipbook authoring before extending the level.
- Add Lua asset loading by path/GUID, runtime UI/text, and audio import/automation.
- Add dynamic-body teleport (`ScriptRigidBody2D::SetPosition`) to support death/respawn without scene reload.
- Replace the stretched stair columns with per-tile step textures; add flagpole slide/castle walk-in.
- Add checkpoints, timer/score rules, power-ups, breakable bricks, one-way platforms, pipe warps and
  Koopa shell behavior if a fuller SMB clone is required.
