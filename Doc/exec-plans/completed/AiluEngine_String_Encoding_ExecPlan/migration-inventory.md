# M0 String / Path / Unicode Migration Inventory

## Baseline identity

- Base SHA: `8961d3c145e0b2668af300b6d27a42bda704eb6f`
- Working tree at audit start: clean (`git status --short` produced no entries).
- Configure presets: `develop`, `debug`, `player-debug`, `player-release`, `release`.
- Build presets: `build-debug`, `build-debug-smoke`, `build-player-debug`, `build-player-release`,
  `build-release`, `build-develop`.
- Required build command: `cmake --build --preset build-debug`.
- Audit scope: `Engine/Inc`, `Engine/Src`, `Editor`, `Player`, `Plugins`, `Test`; excluded `Engine/Ext`,
  generated files, and build output.

## Static baseline

The following commands were run from the repository root. Counts are matching lines, not unique symbols:

```text
rg -n --no-heading --glob '!Engine/Ext/**' --glob '!**/generated/**' --glob '!build/**' \
  'String|WString|std::string|std::wstring' Engine/Inc Engine/Src Editor Player Plugins Test
6513

rg -n --no-heading --glob '!Engine/Ext/**' --glob '!**/generated/**' --glob '!build/**' \
  'ToWChar|ToChar' Engine/Inc Engine/Src Editor Player Plugins Test
392

rg -n --no-heading --glob '!Engine/Ext/**' --glob '!**/generated/**' --glob '!build/**' \
  'std::filesystem::path|generic_string|generic_wstring|u8string' Engine/Inc Engine/Src Editor Player Plugins Test
136

rg -n --no-heading --glob '!Engine/Ext/**' --glob '!**/generated/**' --glob '!build/**' \
  'CreateFileA|CreateFileW' Engine/Inc Engine/Src Editor Player Plugins Test
5
```

The complete high-risk API inventory is in [`audit-matrix.csv`](audit-matrix.csv). Unknown third-party
`char*` inputs remain `THIRD_PARTY_UNKNOWN`; M0 does not infer their encoding.

## Confirmed call chains

### Logical asset URI

`ResourceMgr::NormalizeAssetPath` → `_asset_looktable` / `_asset_db` → `GetAsset`, `GuidToAssetPath`,
`RegisterAsset` → `SaveAssetDB` writes `ToChar(NormalizeAssetPath(...))` into JSON. The current key and
serialized value are wide in the resource layer but UTF-8 at the JSON boundary.

### Native system path

`ResourceMgr::GetResSysPath` → `PathUtils::FormatFilePath` → `std::filesystem::path` / `FileManager`.
Windows paths are currently carried as `WString`; conversion to UTF-8 is performed only for selected
callers and must not be replaced by an ACP-based `std::string` path.

### Asset document persistence

`SerializerWrapper<WString>` → `ToChar` → archive `String`; reverse load uses `ToWChar`. `AssetDocumentHeader`
already stores `_guid`, `_asset_type`, `_asset_name`, and dependency metadata as `String`, so M3 must preserve
the existing JSON field names, GUID text, dependency values, and document version.

### File watcher and shader dependency

`FileWatchService` stores native `std::filesystem::path`, emits `FileChangeEvent::_path` as `WString`, then
`ResourceReloadService` and `Render::NormalizeShaderDependencyPath` normalize wide native paths for reload and
shader cache keys. This is a native-path boundary, not a logical asset URI boundary.

## Baseline risks intentionally not fixed in M0

- `Utils.h` conversions use NUL-terminated Win32 conversion calls; embedded NUL and invalid UTF-8 behavior are
  recorded by `StringEncodingSmoke` and require the M1 error contract.
- `PathUtils::GetFileName(string_view, true)` constructs from `.data()` without the view length; bounded views
  therefore require a dedicated M2 regression before changing the implementation.
- `PathUtils::NormalizePathSeparators` collapses repeated separators, which can change an UNC root. UNC handling
  is an M2 path contract, not an M0 formatting change.
- `Asset::_addi_info` is semantically mixed across asset handlers and cannot be classified from its field name.
- FBX and other third-party `char*` values remain unknown until the corresponding SDK/API contract is verified.
- `UI/Basic.cpp` uses a first-byte operation for text input; Unicode editing is explicitly deferred to M5.

## M0 ownership map

| Area | Current owner | M1/M2+ target owner | Compatibility gate |
| --- | --- | --- | --- |
| UTF-8/UTF-16 conversion | `Utils.h` inline adapters | explicit checked conversion helpers | invalid input and embedded NUL cases |
| Logical asset URI | `ResourceMgr` wide key APIs | UTF-8 `AssetPath` adapter | GUID, database, dependency, DDC equality |
| Native file path | `std::filesystem::path` plus `WString` APIs | `Path`/`SystemPath` boundary | CJK, emoji, UNC and relative path behavior |
| JSON persistence | archive `String` with WString adapter | preserve schema and bytes | old asset load and golden values |
| Win32/DXC | `WString` at `*W`/DXC calls | retain UTF-16 boundary | no ACP conversion and lifetime-safe temporaries |
| UI text editing | mixed log/UI strings | M5 Unicode text events | code-point/UTF-8 boundary, clipboard and selection |

## M0 fixture set

- [`Fixtures/asset_document_baseline.json`](Fixtures/asset_document_baseline.json): isolated logical URI,
  GUID, dependency and cache-key reference values; it is not a user asset.
- [`Fixtures/path_cases.json`](Fixtures/path_cases.json): ASCII, CJK, Japanese, emoji, spaces, URI, UNC,
  dot-segment and trailing-separator cases.
- `StringEncodingSmoke`: creates a unique temporary directory, exercises a Unicode filename and UTF-8 content,
  then removes only that directory.

