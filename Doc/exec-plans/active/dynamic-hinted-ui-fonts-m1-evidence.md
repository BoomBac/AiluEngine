# Dynamic hinted UI fonts — M1 evidence

Parent: [dynamic-hinted-ui-fonts.md](dynamic-hinted-ui-fonts.md).

2026-10-30: M1 PASS. Earlier sandbox/automatic-approval timeouts were resolved after explicit user approval.
The parent plan contains the accepted ownership, thread, coordinate, cache, resource budget and upload contracts.

Evidence: `F:/AiluEngine/TestArtifacts/DynamicHintedUIFont_20261030_01/`.

- `build-m1-smoke.log`, `smoke-m1.log`, `smoke-m1-final.log`: PASS, exit 0. Three Plex faces x two hint modes,
  10.5px = 672/64, valid metrics/space, cache identity, invalid-file/size rollback, source revision, wrong-thread
  rejection, bounded sizes, 20 lifecycles and retained face/size references beyond service destruction.
- `build-m1-final.log`: full Debug build PASS, exit 0, with UIManager ownership and license deployment.
- `build-m1-player.log`: explicit Player build PASS, exit 0 (target is EXCLUDE_FROM_ALL).
- Editor/Test/Player runtime directories contain original FTL.TXT, LICENSE.TXT and NOTICE.txt.
  Engine/Res includes these files; strict package runtime-support allowlist includes them as well.
- Static FreeType 2.13.3 private Engine link; no additional runtime DLL. Download SHA256 matches the pinned CMake hash.
- `git diff --check`: PASS; git's existing LF/CRLF normalization warnings do not indicate whitespace errors.

UIManager owns FontRasterCache, declared before role font members. FontRasterSize retains face bytes/library
through shared ownership and owns a separate native FT_Face. Application stops event/render work and waits for GPU
before layers/runtime destruction; EngineRuntime drains before UI shutdown, resource release and graphics shutdown.
UIManager destroys widget roots in its destructor body. All native FreeType use/destruction stays on the owner thread.

SetPixelData only copies CPU bytes; DX12 UploadImpl recreates resources/descriptors. M3 must use immutable texture
versions, preserve references in recorded/cached draw data, and retire via existing submit-fence resource registry.
No repeated live-atlas mutation is authorized by the current Texture2D API.

M1 does not establish atlas, GPU, visual, native input or DPI acceptance. Those gates remain in M2–M4.
