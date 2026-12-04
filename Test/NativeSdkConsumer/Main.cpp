#include "Audio/Audio.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineRuntime.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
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
    static_assert(!HasLegacyRegisterResource<ResourceMgr>, "SDK must expose only complete asset/runtime registration operations");
    static_assert(!HasLegacyUnRegisterResource<ResourceMgr>, "SDK must not expose pool-only unregistration");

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

    void ExerciseResources(ResourceMgr &resources, const fs::path &wave_path, bool audio)
    {
        const auto asset_count = resources.AssetNum();
        auto persistent_clip = MakeRef<AudioClip>();
        persistent_clip->_runtime_path = wave_path.generic_string();
        const Guid persistent_guid = Guid::Generate();
        const String persistent_uri = "project://Sdk/registered-tone.alasset";
        auto persistent = MakeScope<Asset>(persistent_guid, AudioClip::StaticType(), persistent_uri);
        persistent->_p_obj = persistent_clip;
        persistent->CandidateRecord()._domain = EAssetDomain::kProject;
        auto *persistent_asset = resources.RegisterAsset(std::move(persistent));
        Check(persistent_asset != nullptr, "persistent asset single registration succeeds");
        if (persistent_asset == nullptr) throw std::runtime_error("Persistent SDK asset registration failed");
        auto persistent_handle = resources.GetOrCreateAssetHandle<AudioClip>(persistent_guid);
        Check(resources.GetAsset(persistent_guid) == persistent_asset && resources.GetAsset(persistent_uri) == persistent_asset &&
              resources.AssetNum() == asset_count + 1u, "persistent registration installs one metadata row");
        Check(resources.GetRef<AudioClip>(persistent_guid) == persistent_clip && resources.Load<AudioClip>(persistent_guid) == persistent_clip &&
              resources.GetRef<AudioClip>(persistent_uri) == persistent_clip && resources.Load<AudioClip>(persistent_uri) == persistent_clip &&
              persistent_handle.IsValid() && persistent_handle.Resolve().get() == persistent_clip.get(),
              "persistent single registration publishes GUID URI cache and handle coherently");
        Check(resources.GetAssetGuid(persistent_clip.get()) == persistent_guid && resources.GetAssetPath(persistent_clip.get()) == persistent_uri,
              "persistent single registration installs reverse identity");
        if (audio)
        {
            AudioPlayOptions options;
            options._is_3d = true;
            options._position = Vector3f(1.0f, 0.0f, 2.0f);
            options._loop = true;
            auto voice = Audio::Play(persistent_guid, options);
            Check(voice.IsValid() && Audio::GetDevice()->IsPlaying(voice), "persistent single registration plays on the real backend");
            Audio::Stop(voice);
            Check(!Audio::GetDevice()->IsValid(voice), "persistent audio voice stops before asset release");
        }
        resources.UnRegisterAsset(persistent_asset);
        Check(resources.AssetNum() == asset_count && resources.GetAsset(persistent_guid) == nullptr &&
              resources.GetRef<AudioClip>(persistent_guid) == nullptr && resources.GetRef<AudioClip>(persistent_uri) == nullptr &&
              !persistent_handle.IsValid() && !persistent_handle.Resolve(), "persistent unregistration retires metadata cache and handle");

        auto clip = MakeRef<AudioClip>();
        clip->_runtime_path = wave_path.generic_string();
        clip->Name("sdk-generated-tone");
        const auto registered = resources.RegisterRuntimeResource("runtime://sdk/tone", clip);
        Check(registered._success, "one-step registration");
        if (!registered._success) throw std::runtime_error(registered._message);
        const auto guid = registered._guid;
        auto handle = resources.GetOrCreateAssetHandle<AudioClip>(guid);
        Check(handle.IsValid() && handle.Resolve().get() == clip.get(), "stable handle publication");
        Check(resources.GetRef<AudioClip>(guid) == clip && resources.Load<AudioClip>(guid) == clip &&
              resources.GetRef<AudioClip>("runtime://sdk/tone") == clip && resources.Load<AudioClip>("runtime://sdk/tone") == clip,
              "GUID and ID lookup/load agree");
        Check(resources.GetAssetGuid(clip.get()) == guid && resources.GetAssetPath(clip.get()) == "runtime://sdk/tone", "reverse identity");
        Check(resources.GetRef<Render::Mesh>(guid) == nullptr, "wrong typed lookup rejected");
        Check(resources.AssetNum() == asset_count && resources.GetAsset("runtime://sdk/tone") == nullptr, "transient has no asset database row");
        auto other = MakeRef<AudioClip>();
        Check(resources.RegisterRuntimeResource("runtime://sdk/tone", other)._code == "runtime_id_conflict", "ID conflict rejected");
        Check(resources.RegisterRuntimeResource("runtime://sdk/other", other, guid)._code == "runtime_guid_conflict", "GUID conflict rejected");
        Check(resources.RegisterRuntimeResource("runtime://sdk/alias", clip)._code == "runtime_object_conflict", "object identity conflict rejected");
        Check(!resources.RegisterRuntimeResource("project://illegal", other)._success &&
              !resources.RegisterRuntimeResource("runtime://sdk/null", nullptr)._success, "invalid input rejected");
        Check(resources.GetRef<AudioClip>(guid) == clip && handle.Resolve().get() == clip.get(), "conflicts preserve previous publication");
        RuntimeResourceResult worker_result;
        bool worker_release = true;
        std::thread worker([&]
        {
            worker_result = resources.RegisterRuntimeResource("runtime://sdk/worker", other);
            worker_release = resources.ReleaseRuntimeResource(guid);
        });
        worker.join();
        Check(worker_result._code == "runtime_wrong_thread" && !worker_release && handle.Resolve().get() == clip.get(), "worker mutations rejected");

        const auto listener = resources.GetMutableAssetRegistry().AddPublishedListener([](const auto &) { throw std::runtime_error("listener failure"); });
        const auto rollback_guid = Guid::Generate();
        Check(resources.RegisterRuntimeResource("runtime://sdk/rollback", other, rollback_guid)._code == "runtime_publish_failed", "publication failure reported");
        resources.GetMutableAssetRegistry().RemovePublishedListener(listener);
        Check(resources.GetRef<AudioClip>(rollback_guid) == nullptr && resources.GetRef<AudioClip>("runtime://sdk/rollback") == nullptr &&
              resources.GuidToAssetPath(rollback_guid).empty(), "publication failure rolls back both lookup paths");
        const auto retry = resources.RegisterRuntimeResource("runtime://sdk/rollback", other, rollback_guid);
        Check(retry._success && resources.ReleaseRuntimeResource(retry._guid), "failed publication can retry");

        const Guid concurrent_guid = Guid::Generate();
        auto concurrent_clip = MakeRef<AudioClip>();
        concurrent_clip->Name("concurrent-generation");
        Check(resources.RegisterRuntimeResource("runtime://sdk/concurrent", concurrent_clip, concurrent_guid)._success, "seed concurrent resource");
        std::atomic<bool> running{true}, ready{false}, snapshots_valid{true};
        std::atomic<u32> snapshots{0u};
        std::thread reader([&]
        {
            while (running.load())
            {
                auto by_guid = resources.Load<AudioClip>(concurrent_guid);
                auto by_id = resources.GetRef<AudioClip>("runtime://sdk/concurrent");
                if (by_guid)
                {
                    ++snapshots;
                    if (by_guid->Name() != "concurrent-generation") snapshots_valid = false;
                }
                if (by_id && by_id->Name() != "concurrent-generation") snapshots_valid = false;
                ready = true;
            }
        });
        while (!ready.load()) std::this_thread::yield();
        resources.ReleaseRuntimeResource(concurrent_guid);
        bool mutations_valid = true;
        for (int round = 0; round < 200; ++round)
        {
            auto generation = MakeRef<AudioClip>();
            generation->Name("concurrent-generation");
            mutations_valid &= resources.RegisterRuntimeResource("runtime://sdk/concurrent", generation, concurrent_guid)._success;
            mutations_valid &= resources.ReleaseRuntimeResource(concurrent_guid);
        }
        running = false;
        reader.join();
        Check(mutations_valid && snapshots_valid.load() && snapshots.load() > 0u, "async owning snapshots survive 200 register/release interleavings");

        if (audio)
        {
            AudioPlayOptions options;
            options._is_3d = true;
            options._position = Vector3f(1.0f, 0.0f, 2.0f);
            options._loop = true;
            auto voice = Audio::Play(guid, options);
            Check(voice.IsValid() && Audio::GetDevice()->IsPlaying(voice), "real 3D audio voice starts");
            Check(resources.ReleaseRuntimeResource(guid), "release while voice holds decoder");
            Check(Audio::GetDevice()->IsPlaying(voice), "existing voice survives registration release");
            Audio::Stop(voice);
            Check(!Audio::GetDevice()->IsValid(voice), "voice stops and retires");
            Check(!Audio::Play(guid).IsValid(), "released clip cannot start another voice");
        }
        else Check(resources.ReleaseRuntimeResource(guid), "release succeeds");
        Check(!handle.IsValid() && !handle.Resolve() && resources.GuidToAssetPath(guid).empty(), "release immediately invalidates handle and identity");
        Check(!resources.ReleaseRuntimeResource(guid), "second release reports absent");
        for (int round = 0; round < 3; ++round)
        {
            const auto reopened = resources.RegisterRuntimeResource("runtime://sdk/tone", clip, guid);
            Check(reopened._success && !handle.IsValid(), "reopen retains old handle invalidity");
            if (audio)
            {
                auto voice = Audio::Play(reopened._guid);
                Check(voice.IsValid() && Audio::GetDevice()->IsPlaying(voice), "reopened resource plays");
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
                Audio::Stop(voice);
            }
            resources.ReleaseRuntimeResource(reopened._guid);
        }
        Check(resources.AssetNum() == asset_count, "asset database row count unchanged after reopen/release");
        if (audio)
        {
            auto missing = MakeRef<AudioClip>();
            missing->_runtime_path = (wave_path.parent_path() / "does-not-exist.wav").generic_string();
            auto missing_result = resources.RegisterRuntimeResource("runtime://sdk/missing", missing);
            Check(missing_result._success && !Audio::Play(missing_result._guid).IsValid(), "missing source fails on real backend");
            resources.ReleaseRuntimeResource(missing_result._guid);

        }
        auto abandoned = MakeRef<AudioClip>();
        s_shutdown_probe = abandoned;
        Check(resources.RegisterRuntimeResource("runtime://sdk/shutdown", abandoned)._success, "runtime owns a resource until shutdown");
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
            ExerciseResources(ResourceMgr::Get(), run_root / "generated.wav", audio);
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
        Check(Application::Instance() == nullptr && ResourceMgr::TryGet() == nullptr, "native runtime exits cleanly");
        Check(s_shutdown_probe.expired(), "runtime shutdown releases abandoned transient resource");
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
