# Ailu Shader Tools

VS Code support for AiluEngine's HLSL metadata comments. The extension attaches
to the existing `hlsl` language and does not replace an HLSL IntelliSense
extension.

It provides:

- Schema-driven pass key and enum value completion;
- Blend and Stencil nested completion;
- Asynchronous cross-include shader entry completion and precise F12 navigation;
- Document outline listing Pass fields and keyword groups;
- Hover documentation for metadata;
- Per-field semantic highlighting for pass metadata and Properties types/annotations;
- Structural, key, value, duplicate-field and keyword diagnostics;
- `ailupass` and `ailuinfo` snippets;
- Commands to validate, normalize legacy aliases, and insert a pass.

Build and test from this directory:

```text
npm install
npm test
npm run package
```

The schema is stored in `schema/shader_meta_schema.json`. Legacy `//info bein`,
`Nevel`, and Cull `none` aliases are accepted and reported as hints; generated
completion uses the canonical spelling.

Include navigation reads only the current file's reachable includes, with a 256-file / 64-level bound and no workspace scan. Set
`ailuShader.includeDirectories` to explicit absolute search roots for angle includes or external headers. Conditional branches and
include guards are not evaluated: missing/macro includes and cycles are information diagnostics, not compiler errors. Overloaded entry
names return all matching source locations. Closed/changed documents discard stale asynchronous results; extension disposal cancels timers.

Blend diagnostics accept the engine's existing two color factors or four color/alpha factors. No shader metadata producer is changed.
