# Engine UI controls

`Icons/UIControls.alasset` is an Engine resource, independent of the Editor mount. Runtime helpers are in
`Engine/Inc/UI/Icon.h`. Controls retain texture references; ResourceMgr supplies the shared resource.
The helpers are transient C++ UI decorations, not new reflected/serialized widget types.

Geometry follows Editor B1Controls: 24x24 viewBox, 1.6px rounded white strokes, tinted with the current visual foreground.
Down/left/right/plus/close geometry was copied from B1Controls; up/first/last/error/separator use matching strokes.
Atlas: 512x128, eight 64px cells per row, 48px glyphs, 8px transparent padding, no compression or mipmaps.
Enum order in Icon.h must match UIControls.json. SVG is the editable source; PNG is used at runtime.

Regenerate from the repository root with a fresh work directory:

```powershell
python Tools/BuildUIIconAtlas.py --work F:/AiluEngine/TestArtifacts/UIIcons_<unique-id>/atlas --browser 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe'
```

Requires Python/Pillow and a Chromium-compatible offline rasterizer. Validates RGBA transparency and nonempty glyphs.
