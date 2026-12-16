#include "Animation/Clip.h"
#include "Objects/Type.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/AssetLoader.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/GraphicsContext.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    void Write(const Path &path, StringView contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        Require(stream.good(), "write isolated AnimationClip document");
    }

    String Read(const Path &path)
    {
        std::ifstream stream(path, std::ios::binary);
        return String(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    AssetSystemInitConfig MakeConfig(const Path &root, bool cache_enabled)
    {
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = false;
        if (cache_enabled)
            config._cache_root = config._project_library_root;
        fs::create_directories(config._engine_root);
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
        Write(config._project_database_path, "{\"assets\":[]}");
        return config;
    }

    Guid RegisterClip(AssetSystem &resources, const String &uri)
    {
        const Guid guid = Guid::Generate();
        const String document = "{\"_header\":{\"_format_version\":1,\"_guid\":\"" + guid.ToString() +
            "\",\"_asset_type\":\"Ailu::AnimationClip\",\"_asset_name\":\"metrics\",\"_dependencies\":[]},"
            "\"_clip_name\":\"metrics\",\"_frame_count\":0,\"_duration\":0.0,\"_frame_rate\":30.0,"
            "\"_frame_duration\":0.0,\"_is_looping\":true,\"_tracks\":[],\"_sprite_frames\":[],\"_events\":[]}";
        Write(AssetSystem::GetResSysPath(uri), document);
        const auto registered = resources.Authoring().RegisterDocument(uri, AnimationClip::StaticType());
        Require(registered._success && registered._guid == guid && !resources.GetHandle<AnimationClip>(guid).Resolve(),
                "Clip fixture registers metadata without materializing its runtime Object");
        return guid;
    }

    AssetDiagnosticEntry FindDiagnostic(AssetSystem &resources, const Guid &guid)
    {
        const auto snapshot = resources.GetAssetDiagnostics(false);
        const auto found = std::find_if(snapshot._assets.begin(), snapshot._assets.end(), [&](const AssetDiagnosticEntry &entry)
        {
            return entry._guid == guid;
        });
        if (found == snapshot._assets.end())
            throw std::runtime_error("asset diagnostic row was not registered");
        return *found;
    }

    void Pump(AssetSystem &resources, std::span<const AssetLoadTicket> tickets)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;)
        {
            resources.Tick(0.0f);
            const bool terminal = std::all_of(tickets.begin(), tickets.end(), [&](AssetLoadTicket ticket)
            {
                return resources.QueryLoad(ticket).IsTerminal();
            });
            if (terminal)
                return;
            Require(std::chrono::steady_clock::now() < deadline, "Clip load reaches terminal state before deadline");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    AssetLoadStatus Complete(AssetSystem &resources, AssetLoadTicket ticket)
    {
        Pump(resources, std::span(&ticket, 1u));
        AssetLoadStatus status = resources.QueryLoad(ticket);
        resources.ReleaseLoad(ticket);
        return status;
    }

    void RequireNoGraphicsContext()
    {
        Require(Render::g_pGfxContext == nullptr, "AnimationClip DDC metrics fixture never creates a graphics context");
    }

    void CheckCachedMetrics(const Path &root)
    {
        const auto config = MakeConfig(root, true);
        AssetSystem resources;
        Require(resources.Initialize(config) == 0, "regular writable asset storage initializes without an Application or graphics context");
        Require(resources.Storage().Cache() != nullptr, "writable non-CPU-only configuration owns the real DerivedDataCache");
        const String uri = "project://metrics/cached.alasset";
        const Guid guid = RegisterClip(resources, uri);
        const auto unloaded = FindDiagnostic(resources, guid);
        Require(!unloaded._last_load_reason && !unloaded._last_load_duration_ms && !unloaded._artifact_hit_count &&
                    !unloaded._artifact_miss_count && !unloaded._resident,
                "never-loaded identity has no fabricated load or DDC metrics");
        RequireNoGraphicsContext();

        AssetLoadTicket cold[2] = {resources.RequestLoad(guid, AnimationClip::StaticType()),
                                   resources.RequestLoad(guid, AnimationClip::StaticType())};
        const auto queue_held_since = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        const f64 held_for_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - queue_held_since).count();
        auto queued_metrics = FindDiagnostic(resources, guid);
        Require(queued_metrics._last_load_reason == EAssetUpdateReason::kInitialLoad && !queued_metrics._last_load_duration_ms,
                "accepted but unpumped requests expose their reason without a fabricated terminal duration");
        Pump(resources, cold);
        for (const auto ticket : cold)
        {
            const auto status = resources.QueryLoad(ticket);
            Require(status._state == EAssetRequestState::kReady && status._object != nullptr,
                    "coalesced cold AnimationClip load publishes a real runtime Object");
            resources.ReleaseLoad(ticket);
        }
        auto metrics = FindDiagnostic(resources, guid);
        Require(metrics._last_load_reason == EAssetUpdateReason::kInitialLoad && metrics._last_load_duration_ms &&
                    std::isfinite(*metrics._last_load_duration_ms) && *metrics._last_load_duration_ms >= held_for_ms,
                "completed latency includes the measured interval spent queued before the first owner tick");
        Require(metrics._artifact_miss_count == 1u && metrics._artifact_hit_count == 0u,
                "one canonical cold single-flight records one DDC miss and a measured zero hit count");
        RequireNoGraphicsContext();

        const auto previous_metrics = metrics;
        const auto ready_ticket = resources.RequestLoad(guid, AnimationClip::StaticType());
        Require(resources.QueryLoad(ready_ticket)._state == EAssetRequestState::kReady, "already-resident request returns immediately");
        resources.ReleaseLoad(ready_ticket);
        metrics = FindDiagnostic(resources, guid);
        Require(metrics._last_load_duration_ms == previous_metrics._last_load_duration_ms &&
                    metrics._artifact_miss_count == previous_metrics._artifact_miss_count &&
                    metrics._artifact_hit_count == previous_metrics._artifact_hit_count,
                "Ready reuse does not create a new timing sample or DDC attempt");

        Require(resources.EvictUnused() == 1u && !FindDiagnostic(resources, guid)._resident,
                "current Clip snapshot can be evicted after all request snapshot references are released");
        metrics = FindDiagnostic(resources, guid);
        Require(metrics._artifact_miss_count == 1u && metrics._last_load_reason == EAssetUpdateReason::kInitialLoad,
                "eviction preserves identity-scoped historical observations");

        auto warm = Complete(resources, resources.RequestLoad(guid, AnimationClip::StaticType()));
        Require(warm._state == EAssetRequestState::kReady, "warm AnimationClip request publishes from the actual DDC artifact");
        warm._object.reset();
        metrics = FindDiagnostic(resources, guid);
        Require(metrics._artifact_hit_count == 1u && metrics._artifact_miss_count == 1u,
                "warm request adds one verified artifact hit without erasing the cold miss");
        Require(resources.EvictUnused() == 1u, "warm exact Clip version can be released between artifact cases");

        const auto state = resources.GetHandle<AnimationClip>(guid).ReadState();
        const Path artifact_path(resources.Storage().Cache()->GetArtifactPath(guid, state._artifact_key));
        Require(fs::is_regular_file(artifact_path), "real DDC artifact exists at the key published for this Clip");
        Write(artifact_path, "corrupt artifact bytes");
        auto rejected_artifact = Complete(resources, resources.RequestLoad(guid, AnimationClip::StaticType()));
        Require(rejected_artifact._state == EAssetRequestState::kReady, "rejected DDC artifact rebuilds the source Clip successfully");
        rejected_artifact._object.reset();
        metrics = FindDiagnostic(resources, guid);
        Require(metrics._artifact_hit_count == 1u && metrics._artifact_miss_count == 2u,
                "a present but invalid artifact records a validated lookup miss rather than a hit");
        RequireNoGraphicsContext();

        Require(resources.EvictUnused() == 1u, "rejected artifact rebuild can be evicted before forced reimport");
        auto forced = Complete(resources, resources.RequestReload(guid, true, EAssetUpdateReason::kManualReimport));
        Require(forced._state == EAssetRequestState::kReady, "manual force reimport succeeds through native Clip deserialization");
        forced._object.reset();
        metrics = FindDiagnostic(resources, guid);
        Require(metrics._last_load_reason == EAssetUpdateReason::kManualReimport && metrics._last_load_duration_ms &&
                    metrics._artifact_hit_count == 1u && metrics._artifact_miss_count == 2u,
                "force reimport records its real reason without counting a DDC lookup it deliberately bypasses");
        RequireNoGraphicsContext();

        const auto cancelled_ticket = resources.RequestReload(guid, false, EAssetUpdateReason::kArtifactChanged);
        const auto pending_cancel = FindDiagnostic(resources, guid);
        Require(pending_cancel._last_load_reason == EAssetUpdateReason::kArtifactChanged && !pending_cancel._last_load_duration_ms,
                "cancelled reload replaces the reason and clears the prior attempt's duration while queued");
        const auto counts_before_cancel = pending_cancel._artifact_hit_count;
        const auto misses_before_cancel = pending_cancel._artifact_miss_count;
        resources.CancelLoad(cancelled_ticket);
        const auto cancelled = resources.QueryLoad(cancelled_ticket);
        resources.ReleaseLoad(cancelled_ticket);
        Require(cancelled._state == EAssetRequestState::kCancelled, "unstarted owner request cancels synchronously");
        metrics = FindDiagnostic(resources, guid);
        Require(metrics._last_load_reason == EAssetUpdateReason::kArtifactChanged && metrics._last_load_duration_ms &&
                    metrics._artifact_hit_count == counts_before_cancel && metrics._artifact_miss_count == misses_before_cancel,
                "cancelled request records its terminal elapsed time without issuing a DDC lookup");

        const Path clip_path = AssetSystem::GetResSysPath(uri);
        const String original_document = Read(clip_path);
        Require(!original_document.empty(), "retain the exact authored Clip document for unregister/re-register validation");

        Write(clip_path, "not a valid asset document");
        auto failed = Complete(resources, resources.RequestReload(guid, false, EAssetUpdateReason::kSourceChanged));
        Require(failed._state == EAssetRequestState::kFailed, "malformed changed source fails its normal reload attempt");
        metrics = FindDiagnostic(resources, guid);
        Require(metrics._last_load_reason == EAssetUpdateReason::kSourceChanged && metrics._last_load_duration_ms &&
                    *metrics._last_load_duration_ms >= 0.0 && metrics._artifact_hit_count == 1u && metrics._artifact_miss_count == 2u,
                "failed source attempt records its reason and terminal elapsed time without fabricating a cache lookup");
        RequireNoGraphicsContext();

        Write(clip_path, original_document);
        const auto old_handle = resources.GetHandle<AnimationClip>(guid);
        resources.Unregister(guid);
        Require(!old_handle.IsValid(), "asset unregister invalidates the exact identity generation");
        const auto registered_again = resources.Authoring().RegisterDocument(uri, AnimationClip::StaticType());
        Require(registered_again._success && registered_again._guid == guid, "the same persistent GUID can be re-registered from its source document");
        const auto replacement_handle = resources.GetHandle<AnimationClip>(guid);
        const auto replacement_metrics = FindDiagnostic(resources, guid);
        Require(replacement_handle.IsValid() && replacement_handle._slot_generation != old_handle._slot_generation &&
                    !replacement_metrics._last_load_reason && !replacement_metrics._last_load_duration_ms &&
                    !replacement_metrics._artifact_hit_count && !replacement_metrics._artifact_miss_count,
                "unregister and identity recreation reset metric history without changing the persistent GUID");
        RequireNoGraphicsContext();

        resources.ReleaseRuntimeResources();
    }

    void CheckNoCacheMetrics(const Path &root)
    {
        const auto config = MakeConfig(root, false);
        AssetSystem resources;
        Require(resources.Initialize(config) == 0 && resources.Storage().Cache() == nullptr,
                "normal writable storage without configured cache initializes with no DerivedDataCache");
        const Guid guid = RegisterClip(resources, "project://metrics/no-cache.alasset");
        auto loaded = Complete(resources, resources.RequestLoad(guid, AnimationClip::StaticType()));
        Require(loaded._state == EAssetRequestState::kReady, "Clip loads normally when the optional DDC cache is absent");
        loaded._object.reset();
        const auto metrics = FindDiagnostic(resources, guid);
        Require(metrics._last_load_reason == EAssetUpdateReason::kInitialLoad && metrics._last_load_duration_ms &&
                    !metrics._artifact_hit_count && !metrics._artifact_miss_count,
                "a load that had no DDC service reports timing and reason while leaving lookup counters unknown");
        RequireNoGraphicsContext();
        resources.ReleaseRuntimeResources();
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
        return 2;
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(2u, "AssetLoadMetrics");
    int result = 0;
    try
    {
        CheckCachedMetrics(root / "cached");
        CheckNoCacheMetrics(root / "no-cache");
        std::cout << "AssetLoadMetricsSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetLoadMetricsSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
