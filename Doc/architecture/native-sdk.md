# Native SDK consumption

The Engine DLL and import library are built as one suite. A native game uses matching public headers, architecture,
Debug/Release configuration and MSVC runtime; mixing previously built DLLs with changed C++ layouts is unsupported.
The standalone fixture at `Test/NativeSdkConsumer` imports the Engine DLL/library explicitly and compiles against only
`Engine/Inc`. It does not inherit the repository's test include paths, FBX SDK headers, FBX compile definitions or FBX link
library. AssetSystem's public header includes importer interfaces/settings; concrete parser factories remain implementation
includes. FBX is still a runtime dependency of the current all-in-one Engine DLL. This change does not produce a stripped
runtime or a relocatable, versioned binary SDK distribution.

RHI Binding/Pipeline value types remain backend-independent, but their non-template normalization, validation, canonical
hashing and byte serialization are exported Engine algorithms rather than header-only definitions. A native consumer
using these algorithms links the matching Engine library. Standalone value tests that intentionally do not link Engine
compile the corresponding `Engine/Src/RHI/Types` implementations explicitly; Pipeline also requires FormatInfo.cpp.
Lua event-template consumers opt into `Framework/Script/ScriptSystemLua.h`; the ordinary ScriptSystem declaration does not
provide those template bodies or full sol2 types. See [C++ compilation boundaries](cpp-build-boundaries.md).

Vector float/double ToString formatting helpers are exported by Engine as well as supplied by the standalone Math static library.
The native SDK continues to require only the matching Engine import library for these calls; it does not rely on inheriting the repository's
Engine→AiluMath CMake dependency. VectorFormatEngineSmoke links the raw Engine import library to check this boundary, while VectorFormatSmoke
links Ailu::Math directly. Public Vector signatures, precision and generic formatting fallback remain unchanged.

## Runtime ownership and initialization

Initialize LogMgr before Application. Set `Application::SetAppCachePath` and explicit resource/user roots before initialization.
`ApplicationInitContext` can select `kNone` for CPU-only scenes or `kOffscreen` for a windowless GPU host. Use the Application
finalizer pattern in the fixture so handled C++ exceptions finalize the runtime before member destruction.
With `_require_project=false`, Application creates base services only. A native Application subclass that subsequently needs
SceneMgr, scripts, audio or physics calls protected `GetEngineRuntime()->InitializeProjectServices(context)` explicitly. EngineRuntime owns
these services and tears them down with Application. `SceneMgr::Get` diagnoses a missing initialization step rather than
dereferencing a null service. A standalone CPU `Scene(name, false)` can be used without project services.

The game owns its RenderPipeline. After successful graphics Application initialization, construct a pipeline and call
`RenderPipeline::Register(pipeline.get())` before entering SceneMgr play mode or ticking capture-producing scene systems.
`RenderPipeline::Get` throws a descriptive `logic_error` if this ordering is violated. CPU-only scenes use
`Scene(name, false)` and need no pipeline. Stop submissions and wait for GPU work before destroying a game's pipeline.
Its destructor clears the active registration when it owns it. Release game-owned scene/resource references before
Application finalization; Application/EngineRuntime own subsystem teardown and the allocator lifecycle.

`Application::PushLayer(AL_NEW(GameLayer))` transfers ownership on successful insertion. LayerStack calls `OnDetach` and
`AL_DELETE` at shutdown. `PopLayer`/`PopOverLayer` detach without deleting and return destruction responsibility to the caller.
Null and duplicate pushes throw at insertion. Debug also rejects ordinary `new` or stack-storage layers with the `AL_NEW`
contract in the diagnostic, before ownership transfer. Release clients must still obey that allocator contract.

## Generated audio

```cpp
auto clip = MakeRef<AudioClip>();
clip->_runtime_path = generated_wav_utf8;
auto registered = AssetSystem::Get().RegisterRuntimeResource("runtime://game/shot", clip);
if (!registered._success)
    throw std::runtime_error(registered._message);
AudioPlayOptions options;
options._is_3d = true;
options._position = shot_position;
auto voice = Audio::Play(registered._guid, options);
// At round teardown: stop playback, release identity, then delete any caller-owned source file.
Audio::Stop(voice);
AssetSystem::Get().ReleaseRuntimeResource(registered._guid);
```

The call requires the main thread of an active Application. An independent AssetSystem must be used serially on its owner
thread. There are no document/database writes. A retained shared reference remains usable after release, but the released
GUID cannot start another voice. Reopening the same ID/GUID yields a fresh handle generation. Detailed ownership and
failure behavior are in [asset-system.md](asset-system.md#transient-runtime-resources).

For a persistent loaded asset, construct `Asset(guid, AudioClip::StaticType(), "project://Audio/shot.alasset")`, set `_p_obj`
to the loaded clip and its `_domain` to `kProject`, then call `RegisterAsset` once. That operation installs metadata, cache,
reverse identity and AssetRegistry publication together; GUID/URI lookup, owning load and handles immediately agree.
Updating an existing asset retains its `Asset*` identity. `UnRegisterAsset` retires its metadata, cache and handle together.
Persistence to disk remains an explicit asset save operation. Generated clips without documents use the runtime entry above.
The public pool-only `RegisterResource`/`UnRegisterResource` methods are removed; no second registration step is supported.

## Failure evidence

Native hosts can catch C++ exceptions at their top-level boundary, log the exception together with exported
`StackTrace::Capture()`, then call `LogMgr::Flush()` before returning an error. Flush persists buffered appender tails and is
safe when LogMgr is unavailable. It does not install process-global exception handlers or guarantee recovery after memory
corruption. Default engine assertions flush the existing tail and append the assertion location/message plus a symbolized
stack to `FileAppender_log.txt` before the debug break. Available PDBs determine symbol/source detail; module paths and
relative offsets plus addresses remain present when symbols cannot be loaded. StackTrace owns a dedicated real process
handle for its DbgHelp session, avoiding collisions with a host's existing pseudo-handle session. It bounds frame count and
serializes its DbgHelp calls. Place matching PDBs beside the copied suite, or set the host's symbol search path explicitly.

## Independent regression

Set `AILU_SDK_TEST_ROOT` to a task directory under `F:/AiluEngine/TestArtifacts`, and `AILU_SDK_TEST_ENGINE_DLL` /
`AILU_SDK_TEST_ENGINE_LIB` to the matching Debug suite. From `Test/NativeSdkConsumer`, configure with `cmake --preset debug`
and build with `cmake --build --preset build-debug`. The `NativeSdkHeaders` target independently compiles the public surface;
the executable links only the imported Engine library. `Run.ps1` stages the suite's runtime dependency DLLs and records
separate CPU, handled-exception and fatal-assertion subprocess evidence. Optional `-Audio` and `-Graphics` exercise the real
audio backend and offscreen scene play; audio is not claimed from a Null backend or from a compile-only result.

The consumer statically rejects a public pool-only registration surface and checks persistent single-registration lookup,
cache, reverse identity and handle publication/unregistration. It also checks transient identity conflicts, listener-failure rollback/retry, worker mutation rejection, repeated reopen/release,
old-handle invalidity, database-row isolation, abandoned-resource shutdown, Layer ownership and missing-pipeline diagnostics.
An owning-reference reader also runs concurrently with 200 registration/release cycles; transient mutation never rebuilds
the persistent pool lookup tables. Legacy reference-returning identity getters retain their owning-thread/registration-lifetime contract.
Audio additionally checks persistent single-registration playback, real 3D transient voice playback, stop/reopen and missing-source failure.
These checks do not constitute independent listening, spatial localization, visual or performance acceptance.

`Framework/Parser/AssetParser.h` declares the exported CreateMeshParser factory using only IParser/ImportSettings. Concrete Fbx/Gltf construction
belongs to Engine/Src/Framework/Parser/AssetParser.cpp; native header consumers do not need SDK implementation headers for this declaration.
The factory retains the existing supported enum mapping and unique_ptr/virtual-destructor ownership contract.
