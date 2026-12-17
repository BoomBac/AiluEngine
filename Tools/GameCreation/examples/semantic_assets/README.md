# Semantic asset acceptance fixtures

Run through `tests/run_semantic_assets.ps1` using a new directory below
`F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3`. The runner acquires the
Desktop lock, refuses conflicting processes, and starts the Editor hidden.

`-smoke_only` exercises native import, measurement, thumbnails, source refresh,
move/delete, layout, Undo/Redo, scene persistence and capture using the repository's
licensed Kenney sample. It leaves the 30-asset semantic gate unrun.

For full acceptance, supply `-inventory <absolute manifest path>`. The manifest
must be prepared from the user's reviewed local source collection. Paths are
relative to the manifest directory. Each asset specifies a distinct glTF 2.0
source, its SHA-256, a local license notice and its SHA-256, a reviewed license
identifier, category, tags, and style. External glTF dependencies must also be
listed with their SHA-256. The importer accepts project-contained glTF sources
with supported relative dependencies. The fixture never downloads resources.

Example entry shape, with placeholders to replace with actual reviewed values

```json
{
  "version": 1,
  "assets": [
    {
      "source": "Nature/Tree.gltf",
      "sha256": "<source SHA-256>",
      "notice": "Nature/License.txt",
      "notice_sha256": "<notice SHA-256>",
      "license": "CC0-1.0",
      "category": "tree",
      "tags": ["tree", "outdoor", "lowpoly"],
      "style": "lowpoly",
      "dependencies": {"Tree.bin": "<dependency SHA-256>"}
    }
  ]
}
```

Supply 30–40 distinct sources covering tree, table and chair. Table tags should
include table, wood and indoor when the source supports those descriptions.
License and semantic labels must reflect the actual source and notice. A tree
must have measured local height 3–10 m for the full query gate. The driver
records the applied scale for furniture and uses measured bounds for placement.

The automated result still requires visual review of `semantic-park.png` and
the native preview sheet under the private project's
`.ailu/game-creation/previews/semantic`. Inspect the actual images before
recording visual acceptance. The smoke scene image is `scene.png`.

The supplied CC0 packs can be prepared reproducibly without modifying them.
Run the following with a new output directory under the M3 sources root.

```powershell
python -B Tools/GameCreation/examples/semantic_assets/prepare_kenney.py --source D:/Downloads/AiluEngine_Free_3D_Assets --output F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3/sources/<new-run>
```

The helper selects 15 KayKit trees, 9 Kenney tables and 6 Kenney chairs.
It copies KayKit glTF dependencies unchanged. Kenney GLB files are unpacked into
glTF JSON and the original binary buffer. The adapter removes only the
KHR_materials_unlit extension, so lighting response can differ in the native PBR
renderer. Original files, license notices, hashes and operations are retained
in the derived source directory and inventory. Native measured bounds remain
the authority for placement.