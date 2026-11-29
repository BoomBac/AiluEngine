# REACTOR LOCKDOWN

An overhead arena score attack inside a reactor containment hall. Secure three breaches (6, 9 and 12 drones). Rust-orange seekers close the distance; larger sentries maintain range, orbit and fire three-round bursts. Four raised coolant machines break lines of fire and divide the hall into outer lanes and a central cross corridor. Enemy steering redirects toward the corridor when machinery blocks pursuit.

| Input | Action |
| --- | --- |
| WASD | Move independently of aim |
| Arrow keys | Aim in eight directions and fire continuously |
| Left mouse | Aim at the cursor and shoot; arrows take priority |
| Space | Fire along the last aim direction |
| X | Detonate a local 4.6-unit blast and clear hostile rounds |
| R | Restart at any time, including victory/defeat |
| Gamepad sticks | Left movement / right aim; bindings provided, physical-controller validation separate |

Five hull points and three bombs. Consecutive kills within four seconds build a score multiplier to x8; damage or inactivity breaks it. Ten kills restore a bomb, capped at four. Clearing a breach repairs one hull point. Damage grants 1.25 seconds of grace. Machinery blocks movement and rounds. Watch the upper HUD for hull, score, multiplier, bomb reserve, current breach and remaining hostiles. Cyan rounds are friendly, coral orbs hostile. Warm impact sparks, expanding rings and damage blinking distinguish gameplay states.

`Main.almap`, `Shooter.lua`, `SampleInput.alasset` and the scene-owned retained `SampleHUD.alasset` use the ordinary Scene/Physics2D/Lua/GameUI path. Movement and projectile integration use native Physics2D; Lua segment sweeps account for damage between physics samples, with cover queries matching the authored arena machinery. Scene ownership handles teardown; R explicitly removes transient combat entities and resets the existing player/HUD.

Gameplay telemetry preserves `hud_ready`, `shot`, `enemy_destroyed`, `score`, `hurt`, `died`, `victory`, `restart`; adds `wave_started`, `wave_cleared`, `bomb`, `nova_recharged` and `game_over`. `score` remains kill count for acceptance consumers; the HUD displays awarded points with multiplier. Victory requires clearing all three breaches.

`Tools/RebuildArt.cjs` deterministically regenerates original PNG/WAV assets using only Node standard libraries. `Tools/ConfigureSample.cjs` regenerates asset registration and retained HUD. Runtime references are fixed typed Lua values, and Cook keeps strict dynamic-reference/shader policies. Player does not require Node. Mouse aiming is designed for the native Player viewport; arrow aiming also works independently of mouse viewport coordinates.

Native rendering, input, physical gamepad, audio output and strict Cook are separate acceptance steps; source and syntax checks do not establish those outcomes.

For Editor extension, move or scale `Coolant Stack 1..4`: each is an independent visible Sprite entity, and the controller derives the cover rectangle from that same entity's transform. `Spawn Gate 1..4` positions define enemy entry lanes. Layout and collision queries therefore share the authored scene, rather than maintaining a separate table of fixed world coordinates in Lua.
