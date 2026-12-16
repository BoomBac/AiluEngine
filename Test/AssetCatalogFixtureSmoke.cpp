#include "Objects/Type.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetReferences.h"
#include "BuildPipeline/PackageManifest.h"
#include "Framework/Core/StringEncoding.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/GraphicsContext.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
namespace fs = std::filesystem;

static void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 4)
        return 2;
    const Path engine_root(argv[1]), fixture(argv[2]), root(argv[3]);
    if (!root.is_absolute() || !root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    const Path project = root / "project";
    fs::copy(fixture, project, fs::copy_options::recursive);
    const auto previous_directory = fs::current_path();
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    int exit_code = 0;
    try
    {
        Vector<Guid> first_children;
        u64 first_count = 0u;
        Build::PackageManifest unknown_kind_manifest;
        AssetSystemInitConfig config;
        for (u32 iteration = 0u; iteration < 2u; ++iteration)
        {
            if (iteration == 1u)
                fs::copy_file(project / "Variants/slot-reordered/Embedded.alasset", project / "Assets/Fixture/Meshes/Embedded.alasset",
                              fs::copy_options::overwrite_existing);
            AssetSystem::Init();
            auto &resources = AssetSystem::Get();
            config._engine_root = engine_root;
            config._project_root = project;
            config._project_asset_root = project / "Assets";
            config._project_library_root = project / "Library";
            config._project_database_path = config._project_library_root / "AssetDatabase.json";
            config._mount_project = true;
            config._mount_editor = false;
            config._read_only = true;
            config._cpu_only = true;
            Require(resources.Initialize(config) == 0, "CPU-only metadata mount succeeds");
            const auto records = resources.Database().Query();
            Require(!records.empty() && resources.GetAssetRegistry().QueryResident().empty() && resources.HandlerLoadCount() == 0u,
                    "mount creates metadata only, with zero payload adapters and zero handler invocations");
            for (const auto &record : records)
            {
                const auto by_guid = resources.Database().Find(record._guid);
                Require(by_guid && by_guid->_type == record._type, "every GUID resolves without loading");
                if (!record._sub_asset)
                {
                    const auto by_uri = resources.Database().Find(record._uri);
                    Require(by_uri && by_uri->_guid == record._guid, "every physical asset URI resolves without loading");
                }
            }
            const auto mesh = resources.Database().Find("project://Fixture/Meshes/Embedded.alasset");
            const auto atlas = resources.Database().Find("project://Fixture/Sprites/Atlas.alasset");
            Require(mesh && atlas, "fixture mesh and atlas metadata exist");
            const auto mesh_children = resources.Database().Children(mesh->_guid);
            const auto atlas_children = resources.Database().Children(atlas->_guid);
            Require(mesh_children.size() == 2u && atlas_children.size() == 2u, "unloaded mesh and atlas each expose two stable children");
            for (u32 slot = 0u; slot < 2u; ++slot)
            {
                const Guid legacy(std::format("{}:EmbeddedMaterial:{}", mesh->_guid.ToString(), slot));
                const auto alias = resources.Database().Find(legacy);
                Require(alias && alias->_guid != legacy && alias->_sub_asset && alias->_sub_asset->_owner_guid == mesh->_guid,
                        "unloaded legacy material aliases resolve to canonical child identities");
                const auto alias_handle = resources.GetHandle<Object>(legacy);
                const auto canonical_handle = resources.GetHandle<Object>(alias->_guid);
                Require(alias_handle._index == canonical_handle._index && alias_handle._slot_generation == canonical_handle._slot_generation,
                        "legacy and canonical GUIDs acquire one stable handle slot without loading");
            }
            Require(resources.Database().GetDependencies(mesh->_guid)._state == EAssetDependencyState::kUnknown,
                    "an unexamined non-scene document has explicit unknown dependencies");
            const auto missing = resources.GetAssetDependencies(Guid("missing-catalog-fixture"));
            Require(missing._state == EAssetDependencyState::kError && !missing._error.empty(),
                    "an unknown GUID returns dependency error rather than a complete empty list");
            const auto metadata = resources.Database().Find("project://Scenes/Main.almap");
            Require(metadata.has_value(), "main scene has metadata");
            const auto dependencies = resources.GetAssetDependencies(metadata->_guid);
            Require(dependencies._state == EAssetDependencyState::kComplete && !dependencies._dependencies.empty(),
                    "Scene dependency query enriches typed CPU metadata");
            const auto prefab = resources.Database().Find("project://Fixture/Prefabs/Pair.alprefab");
            Require(prefab && resources.GetAssetDependencies(prefab->_guid)._state == EAssetDependencyState::kComplete,
                    "Prefab dependency query enriches typed CPU metadata");
            Require(resources.HandlerLoadCount() == 0u && resources.GetAssetRegistry().QueryResident().empty() && Render::g_pGfxContext == nullptr,
                    "dependency queries invoke zero runtime handlers and create no graphics device");
            CpuAssetPayloadStats payload;
            resources.CaptureCpuAssetPayloadStats(payload);
            Require(payload._object_count == 0u, "metadata has no runtime object payload");
            if (iteration == 0u)
            {
                first_children = mesh_children;
                first_count = resources.AssetNum();
                Build::PackageAssetRecord owner;
                owner._guid = mesh->_guid;
                owner._domain = mesh->_domain;
                owner._type = mesh->_type->FullName();
                Require(Utf8ToWide(mesh->_uri, owner._logical_path), "manifest fixture preserves the owner URI");
                unknown_kind_manifest._assets.push_back(std::move(owner));
                const auto child = resources.Database().Find(mesh_children.front());
                Require(child && child->_sub_asset, "manifest fixture uses a real CPU-indexed child");
                unknown_kind_manifest._sub_assets.push_back({child->_guid, mesh->_guid, "UnknownChildKind", child->_sub_asset->_local_id});
            }
            else
                Require(first_children == mesh_children && first_count == resources.AssetNum(), "restart and material slot reorder retain identities");
            const auto engine_records = resources.Database().Query(AssetQuery{EAssetDomain::kEngine});
            const u64 epoch = resources.Storage().MountEpoch();
            resources.UnmountProject();
            Require(resources.Database().Query(AssetQuery{EAssetDomain::kProject}).empty(), "unmount removes unloaded project records and children");
            Require(resources.Database().Query(AssetQuery{EAssetDomain::kEngine}).size() == engine_records.size(), "unmount retains engine metadata");
            Require(resources.Storage().MountEpoch() == epoch + 1u, "actual unmount advances storage epoch once");
            resources.BeginShutdown();
            resources.Drain();
            resources.ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
        AssetSystem::Init();
        config._runtime_manifest_path = root / "unknown-kind-manifest.json";
        config._runtime_manifest = &unknown_kind_manifest;
        config._runtime_manifest_data_root = project / "Assets";
        bool unknown_kind_rejected = false;
        try
        {
            AssetSystem::Get().Initialize(config);
        }
        catch (const std::runtime_error &error)
        {
            unknown_kind_rejected = StringView(error.what()).starts_with("RUNTIME_MANIFEST_SUB_ASSET_CONFLICT:");
        }
        Require(unknown_kind_rejected && AssetSystem::Get().HandlerLoadCount() == 0u && Render::g_pGfxContext == nullptr,
                "unknown manifest child kind is rejected against the CPU index without reflection fallback or GPU handlers");
        AssetSystem::Get().BeginShutdown();
        AssetSystem::Get().Drain();
        AssetSystem::Get().ReleaseRuntimeResources();
        AssetSystem::Shutdown();
        std::cout << "AssetCatalogFixtureSmoke PASS records=" << first_count << " handlers=0 payloads=0 restart=2\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetCatalogFixtureSmoke FAIL: " << error.what() << '\n';
        exit_code = 1;
    }
    if (AssetSystem::TryGet() != nullptr)
    {
        AssetSystem::Get().BeginShutdown();
        AssetSystem::Get().Drain();
        AssetSystem::Get().ReleaseRuntimeResources();
        AssetSystem::Shutdown();
    }
    JobSystem::Shutdown();
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    fs::current_path(previous_directory);
    return exit_code;
}
