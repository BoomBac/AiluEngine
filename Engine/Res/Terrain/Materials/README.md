# Default Terrain Materials

These engine textures provide immediately usable albedo and tangent-space normal inputs for Terrain painting. Their maximum dimension is 2048 pixels; the Rock063 source maps are 2048×1024.

| Material | Use | ambientCG source |
|---|---|---|
| Grass001 | Short green grass | https://ambientcg.com/view?id=Grass001 |
| Ground048 | Photogrammetry dirt/soil | https://ambientcg.com/view?id=Ground048 |
| Rock063 | Weathered, mossy rock | https://ambientcg.com/view?id=Rock063 |
| Ground083 | Beige wet sand/riverbank soil | https://ambientcg.com/view?id=Ground083 |

All source materials are released under Creative Commons CC0 1.0 Universal. The license permits copying and redistributing the raw files, including in a game project, and does not require attribution. See https://docs.ambientcg.com/license/.

Only each material's `Color` and `NormalGL` maps are included. Color maps import as sRGB `kColor`; OpenGL normal maps import as linear `kNormal` with mipmaps and the engine's BC5 normal-map compression. The native Terrain shader uses a positive-green tangent-space convention, matching these `NormalGL` maps.

The texture assets are registered under `engine://Terrain/Materials/`. In the Terrain Editor's **Settings → Material layers** section, choose an Albedo/Normal pair for each layer, then use the Paint tool to test layer blending. Add Layer remains a separate explicit authoring step.
