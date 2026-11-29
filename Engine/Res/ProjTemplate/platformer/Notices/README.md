# Lanternfall

An original 2D platform adventure through moonlit aqueduct ruins. The 49-metre route teaches movement, jumping, a second air jump, safe lanterns and optional high paths before the final beacon.

A / D move. SPACE jumps; release and press again for one air jump. R returns to the last lantern with collected shards intact. After victory, R starts a fresh journey. Jump buffering and a short coyote window help ordinary keyboard input.

Collect at least 6 of 13 golden light shards and reach the final beacon. Two checkpoints stand at the entrances to Sky Gardens and the Last Beacon. Falling into the red thorns loses the current attempt. High balconies hold optional shards; the lower route can complete the game. All progress is session-only.

Main.almap owns the camera, player, scene controller, physical island colliders, shard entities, checkpoint artwork and goal. The Lua controller owns gameplay progress and follows the player with the scene camera. Static terrain illustration and physical island geometry are authored together; changing a terrain route requires updating both. Physics2D collider dimensions are world metres, independent of sprite scale.

Authoring: Assets/Scripts/Platformer.lua, Assets/Scenes/Main.almap, Assets/UI/SampleHUD.alasset. Imported PNGs, sprites, InputAction, original WAV cues and typed AudioClip documents remain standard Assets resources. Config/TemplateAssetDatabase.json registers every document; Config/BuildProfiles.json declares strict dynamic-reference and shader policies. No runtime generation or downloaded content is required.

Observable events: hud_ready, jumped (1/2), double_jump, landed, collectible (count), checkpoint (1/2), died, restart, goal_reached, won (shard count), adventure_audio (cue:played/unavailable). Test/TemplateAdventureAcceptance.py in the engine repository drives the entire route with ordinary keyboard input and read-only snapshots.

The illustrated Background uses uniform 16 scale; its 3.5:1 image aspect produces the intended 56 x 16 world rectangle. Sprite::GetRenderSize supplies that aspect; do not apply it twice in Transform. PixelSprite shader/material use the existing point-clamp sampler for crisp pixels; walk poses alternate during locomotion. The compact HUD leaves the ground and thorns visible, and timed help disappears after teaching its action.

The camera keeps y=2 on the low route for clear thorn visibility, follows physical jump height above it, and clamps y to 4.8 within the illustrated sky. A 0.04-metre dead zone ignores tiny resting motion; ascent and descent are smoothed separately. Visual character squash/stretch never drives this camera.
