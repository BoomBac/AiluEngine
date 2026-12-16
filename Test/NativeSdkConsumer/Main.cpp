#include "Framework/Common/LogAppender.h"
#include "Audio/Audio.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/Application.h"
#include "Framework/Events/Layer.h"
#include "Framework/Common/EngineRuntime.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/StackTrace.h"
#include "Render/GraphicsContext.h"
#include "Scene/Scene.h"

#include <chrono>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <Windows.h>
#include <DbgHelp.h>

using namespace Ailu;
namespace fs = std::filesystem;

namespace
{
    template<typename T>
    concept HasLegacyRegisterResource = requires(T &resources, const String &path, Ref<Object> object) { resources.RegisterResource(path, object); };
    template<typename T>
    concept HasLegacyUnRegisterResource = requires(T &resources, const String &path) { resources.UnRegisterResource(path); };
    static_assert(!HasLegacyRegisterResource<AssetSystem>, "SDK must not expose a global resource registration pool");
    static_assert(!HasLegacyUnRegisterResource<AssetSystem>, "SDK must not expose pool-only unregistration");
    template<typename T>
    concept HasTransientResourcePool = requires(T &resources, const String &path, Ref<Object> object)
    {
        resources.RegisterRuntimeResource(path, object);
    };
    static_assert(!HasTransientResourcePool<AssetSystem>, "Generated resources must remain with their actual caller/consumer owner");

    int s_failures = 0;
    int s_detach_count = 0;
    Weak<AudioClip> s_shutdown_probe;

    void Check(bool passed, const char *name)
    {
        std::cout << (passed ? "PASS " : "FAIL ") << name << std::endl;
        if (!passed) ++s_failures;
    }

    class ConsumerLayer final : public Layer
    {
    public:
        void OnDetach() override { ++s_detach_count; }
    };

    class ConsumerApplication final : public Application
    {
    public:
        bool StartGameServices(const ApplicationInitContext &context) { return GetEngineRuntime()->InitializeProjectServices(context); }
    };

    void ProbeSymbols(const fs::path &binary_dir)
    {
        auto module = LoadLibraryW(L"dbghelp.dll");
        auto initialize = reinterpret_cast<decltype(&SymInitialize)>(GetProcAddress(module, "SymInitialize"));
        auto resolve = reinterpret_cast<decltype(&SymFromAddr)>(GetProcAddress(module, "SymFromAddr"));
        auto cleanup = reinterpret_cast<decltype(&SymCleanup)>(GetProcAddress(module, "SymCleanup"));
        for (const bool dedicated : {false, true})
        {
            auto process = dedicated ? OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, GetCurrentProcessId()) : GetCurrentProcess();
            SetLastError(0);
            const auto initialized = initialize(process, binary_dir.string().c_str(), TRUE);
            std::cout << "dedicated=" << dedicated << " SymInitialize=" << initialized << " error=" << GetLastError() << std::endl;
            alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 1024]{};
            auto *symbol = reinterpret_cast<SYMBOL_INFO *>(storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 1023;
            SetLastError(0);
            const auto resolved = resolve(process, reinterpret_cast<DWORD64>(&ProbeSymbols), nullptr, symbol);
            std::cout << "SymFromAddr=" << resolved << " error=" << GetLastError() << " name=" << symbol->Name << std::endl;
            if (initialized) cleanup(process);
            if (dedicated && process != nullptr) CloseHandle(process);
        }
        FreeLibrary(module);
    }

    template<typename F>
    bool Rejects(F operation, const char *expected)
    {
        try { operation(); }
        catch (const std::exception &error)
        {
            std::cout << "DIAGNOSTIC " << error.what() << std::endl;
            return String(error.what()).find(expected) != String::npos;
        }
        return false;
    }

    void WriteWave(const fs::path &path)
    {
        std::ofstream file(path, std::ios::binary);
        auto integer = [&file](u32 value, u32 bytes)
        {
            for (u32 i = 0u; i < bytes; ++i) file.put(static_cast<char>((value >> (i * 8u)) & 255u));
        };
        constexpr u32 kSamples = 24000u;
        file.write("RIFF", 4); integer(36u + kSamples * 2u, 4); file.write("WAVEfmt ", 8);
        integer(16, 4); integer(1, 2); integer(1, 2); integer(48000, 4); integer(96000, 4); integer(2, 2); integer(16, 2);
        file.write("data", 4); integer(kSamples * 2u, 4);
        for (u32 i = 0u; i < kSamples; ++i)
            integer(static_cast<u16>(static_cast<i16>(std::sin(i * 6.283185307179586 * 440.0 / 48000.0) * 1000.0)), 2);
        if (!file) throw std::runtime_error("Failed to write generated WAV");
    }

    void ExerciseResources(AssetSystem &resources, const fs::path &wave_path, bool audio)
    {
        const auto asset_count = resources.AssetNum();
        const fs::path project = wave_path.parent_path() / "sdk-project";
        fs::create_directories(project / "Assets/Sdk");
        fs::create_directories(project / "Library");
        {
            std::ofstream database(project / "Library/AssetDatabase.json", std::ios::binary);
            database << "{\"assets\":[]}";
            Check(database.good(), "isolated SDK project database created");
        }
        AssetSystemProjectMountConfig mount;
        mount._project_root = project;
        mount._project_asset_root = project / "Assets";
        mount._project_library_root = project / "Library";
        mount._project_database_path = project / "Library/AssetDatabase.json";
        mount._cache_root = project / "Library";
        Check(resources.MountProject(mount) == 0, "SDK mounts explicit isolated project roots");

        const String uri = "project://Sdk/registered-tone.alasset";
        auto first = MakeRef<AudioClip>();
        first->_runtime_path = PathUtils::ToUtf8(wave_path);
        const auto created = resources.Authoring().CreateAndSave(uri, first);
        Check(created._success, "persistent SDK clip is saved through common authoring");
        if (!created)
        {
            throw std::runtime_error("Persistent SDK asset creation failed: " + created._message);
        }
        const Guid guid = created._guid;
        const auto record = resources.Database().Find(guid);
        auto handle = resources.GetHandle<AudioClip>(guid);
        const auto old_snapshot = handle.Resolve();
        Check(record && record->_uri == uri && record->_type == AudioClip::StaticType() &&
              resources.GetHandle<AudioClip>(uri).ResolveMutableSnapshot() == first && old_snapshot.get() == first.get(),
              "persistent metadata/current/handle share one identity");
        Check(resources.GetAssetGuid(first.get()) == guid && resources.GetAssetPath(first.get()) == uri,
              "persistent current has nonowning reverse identity");
        auto replacement = MakeRef<AudioClip>();
        replacement->_runtime_path = PathUtils::ToUtf8(wave_path);
        const auto replaced = resources.Authoring().Create(uri, replacement, true);
        Check(replaced._success && replaced._guid == guid && handle.Resolve().get() == replacement.get() && old_snapshot.get() == first.get(),
              "publishing V2 retains exact V1 snapshot and stable handle identity");
        Check(resources.GetAssetGuid(first.get()).IsEmpty(), "old snapshot is not falsely indexed as current");
        Check(!resources.Authoring().Create(uri, first, false)._success && handle.Resolve().get() == replacement.get(),
              "non-overwriting creation preserves the current version");

        std::atomic<bool> running{true};
        std::atomic<bool> ready{false};
        std::atomic<bool> snapshots_valid{true};
        std::atomic<bool> uri_query_rejected{false};
        std::atomic<u32> snapshots{0u};
        std::thread reader([&]
        {
            try
            {
                resources.GetHandle<AudioClip>(uri).ResolveMutableSnapshot();
            }
            catch (const std::logic_error &)
            {
                uri_query_rejected = true;
            }
            while (running.load())
            {
                const auto snapshot = handle.ResolveMutableSnapshot();
                if (!snapshot || snapshot->GetType() != AudioClip::StaticType())
                {
                    snapshots_valid = false;
                }
                else
                {
                    ++snapshots;
                }
                ready = true;
            }
        });
        while (!ready.load())
        {
            std::this_thread::yield();
        }
        bool publications_valid = true;
        for (int round = 0; round < 200; ++round)
        {
            auto current = MakeRef<AudioClip>();
            current->_runtime_path = PathUtils::ToUtf8(wave_path);
            publications_valid = resources.Authoring().Create(uri, current, true)._success && publications_valid;
        }
        running = false;
        reader.join();
        Check(publications_valid && snapshots_valid && snapshots > 0u && uri_query_rejected,
              "worker resolves exact snapshots during200 owner publications without Catalog access");
        Check(resources.Authoring().Save(guid), "latest persistent current saves after publication");
        if (audio)
        {
            AudioPlayOptions options;
            options._is_3d = true;
            options._loop = true;
            options._position = Vector3f(1.0f, 0.0f, 2.0f);
            const auto voice = Audio::Play(guid, options);
            Check(voice.IsValid() && Audio::GetDevice()->IsPlaying(voice), "persistent SDK clip plays on the real backend");
            Audio::Stop(voice);
        }
        Check(resources.Authoring().Delete(guid) && !handle.IsValid() && !handle.Resolve() &&
              !resources.Database().Find(guid) && old_snapshot.get() == first.get(),
              "persistent deletion invalidates handle immediately while old exact snapshot survives");
        const auto reopened = resources.Authoring().CreateAndSave(uri, replacement);
        Check(reopened._success && !handle.IsValid() && resources.GetHandle<AudioClip>(reopened._guid).IsValid(),
              "slot reuse cannot revive an old handle");
        Check(resources.Authoring().Delete(reopened._guid), "SDK deletes its second persistent document");

        auto owned = MakeRef<AudioClip>();
        owned->_runtime_path = PathUtils::ToUtf8(wave_path);
        s_shutdown_probe = owned;
        Check(resources.GetAssetGuid(owned.get()).IsEmpty() && resources.GetAssetPath(owned.get()).empty(),
              "generated clip has caller ownership and no fabricated asset identity");
        if (audio)
        {
            AudioPlayOptions options;
            options._is_3d = true;
            options._loop = true;
            const auto voice = Audio::Play(owned, options);
            Check(voice.IsValid() && Audio::GetDevice()->IsPlaying(voice), "owned generated AudioClip starts without registration");
            owned.reset();
            Check(!s_shutdown_probe.expired() && Audio::GetDevice()->IsPlaying(voice), "voice retains its exact generated clip after caller release");
            Audio::Stop(voice);
            Check(s_shutdown_probe.expired(), "stopping the voice releases its generated clip owner");
            auto missing = MakeRef<AudioClip>();
            missing->_runtime_path = PathUtils::ToUtf8(wave_path.parent_path() / "does-not-exist.wav");
            Check(!Audio::Play(missing).IsValid(), "missing owned source fails on the real backend");
        }
        else
        {
            owned.reset();
            Check(s_shutdown_probe.expired(), "unregistered generated clip ends with its actual caller owner");
        }
        Check(resources.AssetNum() == asset_count && fs::is_regular_file(wave_path),
              "generated audio adds no Catalog rows and authoring deletion preserves external source");
        resources.UnmountProject();
        Check(resources.AssetNum() == asset_count, "isolated SDK project unmount preserves builtin Catalog");
    }

}

int main(int argc, char **argv)
{
    if (argc < 3) { std::cerr << "NativeSdkConsumer <absolute-artifact-root> <engine-res-root> [--audio|--graphics|--fatal-assert|--throw|--symbols]\n"; return 2; }
    const fs::path run_root = fs::absolute(argv[1]);
    fs::create_directories(run_root);
    fs::current_path(run_root);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const String mode = argc > 3 ? argv[3] : "";
    SetEnvironmentVariableW(L"_NT_SYMBOL_PATH", fs::path(argv[0]).parent_path().c_str());
    LogMgr::Init();
    if (mode == "--throw" || mode == "--fatal-assert") LogMgr::Get().AddAppender(new FileAppender);
    LOG_INFO("SDK diagnostic tail marker");
    if (mode == "--fatal-assert") { AL_ASSERT_FAIL("SDK intentional fatal assertion"); return 9; }
    if (mode == "--symbols") { ProbeSymbols(fs::path(argv[0]).parent_path()); LogMgr::Shutdown(); return 0; }
    try
    {
        if (mode == "--throw") throw std::runtime_error("SDK intentional host exception");
        Application::SetAppCachePath((run_root / "Cache").wstring());
        ApplicationInitContext context;
        context._require_project = false;
        context._graphics_mode = mode == "--graphics" ? EApplicationGraphicsMode::kOffscreen : EApplicationGraphicsMode::kNone;
        context._runtime_engine_root = fs::path(argv[2]).wstring();
        context._enable_audio = false;
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = 320;
        desc._window_height = desc._gameview_height = 200;
        ConsumerApplication app;
        if (app.Initialize(desc, context) != 0) throw std::runtime_error("Native consumer Application initialization failed");
        struct AppFinalizer
        {
            Application *_app;
            ~AppFinalizer() { if (_app != nullptr) _app->Finalize(); }
        } finalizer{&app};
        if (mode == "--graphics")
        {
            Check(Rejects([] { SceneManagement::SceneMgr::Get(); }, "InitializeProjectServices"), "base host missing scene services diagnosed");
            Check(app.StartGameServices(context), "native host explicitly starts scene services");
        }
        {
            Check(Rejects([] { Render::RenderPipeline::Get(); }, "no pipeline registered"), "missing pipeline produces call-point diagnostic");
            Scope<Render::RenderPipeline> pipeline;
            if (mode == "--graphics")
            {
                pipeline = MakeScope<Render::RenderPipeline>();
                Render::RenderPipeline::Register(pipeline.get());
            }
            auto scene = MakeRef<SceneManagement::Scene>("sdk-scene", mode == "--graphics");
            auto entity = scene->AddObject("sdk-player");
            Check(scene->IsValidEntity(entity) && !scene->GetEntityGuid(entity).IsEmpty(), "external scene/entity creation");
            if (mode == "--graphics")
            {
                SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
                SceneManagement::SceneMgr::Get().EnterPlayMode();
                Check(SceneManagement::SceneMgr::Get().IsPlaying(), "registered pipeline permits scene play");
                SceneManagement::SceneMgr::Get().ExitPlayMode();
                SceneManagement::SceneMgr::Get().CloseTemporaryScene();
            }
            Check(Rejects([&app] { app.PushLayer(nullptr); }, "null"), "null Layer rejected");
#ifdef _DEBUG
            auto ordinary = new ConsumerLayer;
            Check(Rejects([&app, ordinary] { app.PushLayer(ordinary); }, "AL_NEW"), "ordinary new Layer rejected before ownership transfer");
            delete ordinary;
#endif
            auto *layer = AL_NEW(ConsumerLayer);
            app.PushLayer(layer);
            Check(Rejects([&app, layer] { app.PushLayer(layer); }, "already owned"), "duplicate Layer rejected");
            WriteWave(run_root / "generated.wav");
            const bool audio = mode == "--audio";
            if (audio) Audio::Initialize();
            ExerciseResources(AssetSystem::Get(), run_root / "generated.wav", audio);
            if (audio) Audio::Shutdown();
            scene.reset();
            if (pipeline)
            {
                Render::g_pGfxContext->WaitForGpu();
                pipeline.reset();
                Check(Render::RenderPipeline::Instance() == nullptr, "pipeline destruction clears registration");
            }
        }
        app.Finalize();
        finalizer._app = nullptr;
        Check(s_detach_count == 1, "application owns and destroys successful Layer exactly once");
        Check(Application::Instance() == nullptr && AssetSystem::TryGet() == nullptr, "native runtime exits cleanly");
        Check(s_shutdown_probe.expired(), "caller/voice generated owners do not outlive runtime shutdown");
        LogMgr::Flush();
        LogMgr::Shutdown();
        std::cout << "Native SDK consumer: " << s_failures << " failures\n";
        return s_failures == 0 ? 0 : 1;
    }
    catch (const std::exception &error)
    {
        LOG_ERROR("Native SDK host boundary: {}\n{}", error.what(), StackTrace::Capture(128u));
        LogMgr::Flush();
        LogMgr::Shutdown();
        std::cerr << error.what() << '\n';
        return 3;
    }
}
