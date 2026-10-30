# B1 IBMPlexSansSemiBold font

The unmodified IBM Plex source font and OFL 1.1 license are bundled here. `source.json` pins the official upstream
commit, source URL, generation arguments and SHA256 hashes. The atlas contains the repository ASCII charset
(95 glyphs), matching the existing native font loader.

Generate from the repository root:

```powershell
./Engine/Ext/msdf/msdf-atlas-gen.exe -font Editor/Res/Fonts/IBMPlexSansSemiBold/IBMPlexSans-SemiBold.ttf -charset Engine/Ext/msdf/charset.txt -type msdf -imageout Editor/Res/Fonts/IBMPlexSansSemiBold/atlas.png -json Editor/Res/Fonts/IBMPlexSansSemiBold/atlas.json -size 64 -pxrange 8
```

B1 selects this local atlas through EditorStyle's optional font-role URIs. Legacy styles fall back to the body font.
