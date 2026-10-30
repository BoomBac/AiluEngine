# B1 UI font

IBM Plex Sans Regular is bundled locally for the B1 Editor preset. The unmodified source font and its OFL 1.1 license
are included. `source.json` pins the upstream commit, original downloads and SHA256 hashes.

Generate the MSDF atlas from the repository root:

```powershell
./Engine/Ext/msdf/msdf-atlas-gen.exe -font Editor/Res/Fonts/IBMPlexSans/IBMPlexSans-Regular.ttf -charset Engine/Ext/msdf/charset.txt -type msdf -imageout Editor/Res/Fonts/IBMPlexSans/atlas.png -json Editor/Res/Fonts/IBMPlexSans/atlas.json -size 64 -pxrange 8
```

This uses the existing native font loader and ASCII charset (95 glyphs). B1 also bundles the emphasis and monospace
faces in sibling IBMPlexSansSemiBold and IBMPlexMono directories. Runtime needs only local atlases and metrics; it
does not download fonts or require a system font installation. Unicode decoding remains outside this change.
