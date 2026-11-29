# Third-party PBR texture sources

- Asset: [concrete_floor_painted](https://polyhaven.com/a/concrete_floor_painted)
- Authors: Rob Tuytel
- Provider: Poly Haven. License: [CC0](https://polyhaven.com/license), permitting use and redistribution in other engines and commercial projects.
- Source resolution: 1024 x 1024. Downloaded 2026-11-29. Source JPGs are preserved in the task evidence directory.
- Processing: lossless PNG conversion of the downloaded Diffuse and OpenGL tangent normal JPGs; ARM green channel extracted to RGB grayscale roughness PNG. No generated imagery or source logos/previews are included.
- Import: sRGB diffuse; linear normal/roughness; mipmaps enabled. One tiling repetition represents 2 m on the original glTF floor mesh. Standard PBR material multiplies scalar roughness by its map.

| Distributed file | SHA-256 |
| --- | --- |
| `PaintedConcreteDiffuse.png` | `20c6dd471a566ca1b9721ad6de9963917b8908ae73cadd91fe912a0464965657` |
| `PaintedConcreteNormal.png` | `2d34f40187b52d2665a6b20b5b67ffec83bf288429c6bb4049d20391a402bad7` |
| `PaintedConcreteRoughness.png` | `8160e5d4224b0118061e9d1c11e5f6e07006876253be413f518e7936b4b35792` |
