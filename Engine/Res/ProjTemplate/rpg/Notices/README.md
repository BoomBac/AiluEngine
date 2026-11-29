# Willowmere: The Last Light

An original top-down 2D exploration RPG set around a village plaza, western apothecary and Moonflower garden, two river crossings, an eastern Sun Shrine and an old ferry landing.

WASD moves. E interacts with the nearest named person or item. ENTER selects the focused dialogue choice; TAB or arrow navigation selects the other native button. ESC declines and restores gameplay. I opens or closes the satchel. Dialogue blocks ordinary movement. Progress is session-only.

Main quest: speak with Elias beside the village fountain. Accept his request, follow the central bridge east and then the path north to the shrine. Rowan can explain the village's history. Take the Sun Token from the altar, then return it to Elias to restore dawn.

Optional branch: Mira at the western apothecary needs a Moonflower for the night watch. Gather one in the garden directly south of her shop, return it and receive the Willow Charm. The charm increases walking speed and changes Elias's ending acknowledgement. The southern bridge and ferry stone hold optional history. The HUD and satchel show each actual task and item state.

Authoring: Main.almap owns every NPC/item transform and the Dock interaction marker. Lua reads those scene transforms for interaction and prompts, so moving a named NPC or item in the Editor moves its interaction location. The static village illustration, river bounds and house collision rectangles form one authored level; rearranging buildings or bridges also requires updating that illustration and Walkable in Controller.lua. Assets/UI contains a compact retained HUD, an optional satchel and native blocking dialogue with focus and cancel handling. The HUD is hidden during dialogue. Trees, flowing river ripples, falling leaves and alternating character walk poses animate through ordinary scene sprites. A pale ring under the blue-cloaked traveler identifies the player.

The background Room entity uses uniform 13.5 scale: Sprite::GetRenderSize supplies the image aspect, producing 24 x 13.5 world metres. Assets/Materials/PixelSprite.alasset uses the matching point-sampled sprite shader. Do not multiply the image aspect into Transform scale a second time.

All PNGs, sprites, original WAV cues and typed AudioClip documents use standard Assets resources. Config/TemplateAssetDatabase.json and strict Config/BuildProfiles.json register every resource. No runtime art generation, outside path or network access is needed.

Observable events include hud_ready, dialogue_opened, dialogue_declined, quest_accepted, side_quest_accepted, item_received, item_consumed, inventory_opened, location_discovered, side_quest_complete, lore_discovered, quest_complete, won (dawn/kindness), adventure_audio. The engine repository's Test/TemplateAdventureAcceptance.py exercises the main quest, optional branch, satchel and both bridges with ordinary keyboard input.

Art attribution: Tiny Town 1.1 by Kenney, CC0; recolored tiles and original level composition. See DEPENDENCIES-AND-LICENSE.md and Kenney-Tiny-Town-CC0.txt.
