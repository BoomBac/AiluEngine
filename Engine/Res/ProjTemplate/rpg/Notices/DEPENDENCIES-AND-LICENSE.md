# Content attribution and dependencies

Willowmere's village uses selected Tiny Town 1.1 tiles by Kenney: grass/flowers, building walls/roofs, stone arches, trees, fences and small props. The pack was obtained from the official page https://kenney.nl/assets/tiny-town on 2026-11-29. Its license is Creative Commons Zero (CC0 1.0): https://creativecommons.org/publicdomain/zero/1.0/. The original downloaded license text is preserved verbatim in Kenney-Tiny-Town-CC0.txt. The tiles were recolored and composed into this original level; separate tree sprites reuse those tiles. Kenney's sample map is not used as the level.

The river, bridges, fountain, sun mosaic, animated ripples/leaves, hero identity ring, characters/locomotion poses, items, dialogue and quests are original repository content. No image-generation service was used. Offline authoring source is Test/TemplateRpgArt.py; the original packed CC0 tilesheet is stored in Test/Fixtures/TemplateArt/KenneyTinyTown in the engine repository. Python and Pillow are authoring tools; generated projects and Players do not need them.

Six mono 22,050 Hz PCM WAV cues are original additive synthesis with no third-party samples: dialogue G4; confirm C5; collect E5/A5; reward C5/E5/A5; quiet 140 Hz footsteps; victory G4/C5/E5/G5/C6. A sine fundamental, 20% second harmonic, short attack and exponential decay produce each note.

PixelSprite.hlsl adapts the existing AiluEngine sprite shader to use its existing point-clamp sampler. The material uses the supported SpriteBatcher ABI. Engine and SDK dependencies retain their existing terms. Repository-owner terms apply to original game content; the Kenney tiles retain CC0. No new blanket license is granted for engine code or other dependencies.
