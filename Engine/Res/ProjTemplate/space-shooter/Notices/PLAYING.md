# ION DRIFT

A three-stage score attack in a deep-space interception lane. Move through two formations (7 then 9 ships), then destroy the moving 48-armor Dreadnought. The second formation upgrades the interceptor to a three-shot spread. Enemy interceptors fire aimed rounds; heavy raiders fire three-round fans; the Dreadnought fires seven-round fans while crossing the screen.

| Input | Action |
| --- | --- |
| WASD | Move in both axes |
| Space / left mouse | Hold to fire |
| Left Shift | Focus movement for narrow bullet gaps |
| X | Nova: clear hostile bullets, damage all visible ships; eight damage to the Dreadnought |
| R | Restart during play, after defeat, or after victory |

Five hull points, three initial Novas, 1.25-second damage grace, one hull repaired between formations. Ten kills restore one Nova (maximum four). Consecutive kills within four seconds build a score multiplier, capped at x8; damage or inactivity breaks the chain. Cyan laser silhouettes identify player attacks; hot coral orbs identify hostile attacks. Stars scroll independently of the distant nebula and planet. Explosions expand and fade; shock rings mark damage and Nova use.

The authored `Main.almap`, `SampleHUD.alasset`, `M6InputActions.alasset` and `M6PlayerController.lua` run through the normal scene and Player path. Native Physics2D integrates moving actors/projectiles; Lua segment sweeps determine hits between physics samples. Each spawned entity belongs to the active scene. R clears transient actors, projectiles and effects while retaining the authored player and scene HUD.

Gameplay telemetry preserves `shot`, `enemy_destroyed`, `score`, `game_over`; adds `hud_ready`, `wave_started`, `wave_cleared`, `boss_started`, `boss_volley`, `boss_destroyed`, `bomb`, `nova_recharged`, `hurt`, `died`, `victory`, and `restart`. `score` is the kill count for existing acceptance consumers; the HUD score includes points and multiplier. Victory requires all three stages. These are observations of ordinary play, not controls that force a result.

`Tools/RebuildArt.cjs` regenerates original PNG and WAV content with Node standard libraries. `Tools/ConfigureSample.cjs` rebuilds their asset registration and HUD. Both are authoring utilities; Player needs neither Node nor these tools. Cook uses strict shader and dynamic-reference policies. Every runtime sprite/audio reference is a fixed typed Lua declaration and every asset is registered.

Native Player rendering, ordinary input, audio output and final strict Cook are separate acceptance steps; source and syntax checks alone do not establish those outcomes.

For Editor extension, move the nine named `Formation Slot 1..9` entities to arrange the two formations. `Dreadnought Route` position sets the boss lane center and its X scale sets horizontal travel amplitude. Lua reads these authored transforms when constructing the wave. The background, camera, interceptor and scene HUD remain normal editable assets.
