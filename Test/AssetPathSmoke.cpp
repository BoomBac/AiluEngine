#include "Framework/Common/AssetSystem.h"
#include <iostream>

// UTF-8 URI identity, strict validation and native mount-resolution regression.
int main()
{
    using namespace Ailu;
    struct KeyCase
    {
        const char *_input;
        const char *_expected;
        EAssetDomain _default_domain;
        EAssetDomain _expected_domain;
    };
    const KeyCase kCases[] = {
        {"", "", EAssetDomain::kEngine, EAssetDomain::kEngine},
        {"engine://Shaders/default.hlsl", "engine://Shaders/default.hlsl",
         EAssetDomain::kProject, EAssetDomain::kEngine},
        {"editor://Icons/中文_😀.png", "editor://Icons/中文_😀.png",
         EAssetDomain::kEngine, EAssetDomain::kEditor},
        {"project://Textures/日本語.alasset", "project://Textures/日本語.alasset",
         EAssetDomain::kEngine, EAssetDomain::kProject},
        {"Textures\\中文.alasset", "project://Textures/中文.alasset",
         EAssetDomain::kProject, EAssetDomain::kProject},
        {"Res/item.alasset", "engine://Res/item.alasset", EAssetDomain::kEngine, EAssetDomain::kEngine},
        {"project:///Textures/a.alasset", "project://Textures/a.alasset",
         EAssetDomain::kEngine, EAssetDomain::kProject},
        {"project://a//b/../c/", "project://a/c/", EAssetDomain::kEngine, EAssetDomain::kProject},
        {"PROJECT://a", "", EAssetDomain::kEngine, EAssetDomain::kEngine},
        {"runtime/item", "runtime/item", EAssetDomain::kRuntime, EAssetDomain::kRuntime},
    };
    int failures = 0;
    String uri;
    Path native;
    AssetStorage storage;
    AssetSystemInitConfig config;
    config._engine_root = L"C:/AiluKeyBaseline/Engine/";
    config._editor_root = L"C:/AiluKeyBaseline/Editor/";
    config._cpu_only = true;
    config._validate_builtin_roots = false;
    String storage_error;
    if (!storage.Configure(config, storage_error))
    {
        return 1;
    }
    const String invalid_inputs[] = {"../outside", "project://../outside", "C:/native", "//server/share",
        "unknown://asset", String("project://a\0b", 14), "project://\xFF", "project://dir/C:/file"};
    for (const auto &input : invalid_inputs)
    {
        uri = "stale";
        native = L"stale";
        if (AssetSystem::TryNormalizeAssetUri(input, uri) || !uri.empty() ||
            storage.Resolve(input, native) || !native.empty())
        {
            std::cerr << "FAIL strict logical URI rejection\n";
            ++failures;
        }
    }
    if (!AssetSystem::TryNormalizeAssetUri("project://中文/日本語_😀/../item/", uri) ||
        uri != "project://中文/item/")
        ++failures;
    for (size_t index = 0; index < std::size(kCases); ++index)
    {
        const auto &key_case = kCases[index];
        const auto normalized = AssetSystem::NormalizeAssetPath(key_case._input, key_case._default_domain);
        if (normalized != key_case._expected ||
            AssetSystem::GetAssetPathDomain(normalized, key_case._default_domain) != key_case._expected_domain ||
            AssetSystem::NormalizeAssetPath(normalized, key_case._default_domain) != normalized)
        {
            std::cerr << "FAIL URI case " << index << '\n';
            ++failures;
        }
    }
    if (!storage.Resolve("editor://中文_😀.alasset", native) ||
        native != Path(L"C:/AiluKeyBaseline/Editor/中文_😀.alasset"))
        ++failures;
    if (storage.ResolvePath("engine://中文.alasset") != L"C:/AiluKeyBaseline/Engine/中文.alasset" ||
        storage.ResolvePath("editor://日本語.alasset") != L"C:/AiluKeyBaseline/Editor/日本語.alasset" ||
        storage.ResolvePath("relative.alasset") != L"C:/AiluKeyBaseline/Engine/relative.alasset" ||
        storage.ResolvePath("C:/Outside/😀.alasset") != L"C:/Outside/😀.alasset")
    {
        std::cerr << "FAIL legacy mount resolution\n";
        ++failures;
    }
    const u64 initial_epoch = storage.MountEpoch();
    if (initial_epoch == 0u || !storage.Configure(config, storage_error) || storage.MountEpoch() != initial_epoch ||
        !storage.IsReadOnly(EAssetDomain::kEngine) || !storage.IsReadOnly(EAssetDomain::kEditor) || storage.Cache() != nullptr ||
        AssetSystem::TryGet() != nullptr)
    {
        std::cerr << "FAIL pure storage configuration and unchanged mount epoch\n";
        ++failures;
    }
    AssetSystemProjectMountConfig mount;
    if (storage.MountProject(mount, storage_error) || storage_error.empty() || storage.MountEpoch() != initial_epoch)
    {
        std::cerr << "FAIL invalid mount preserves storage\n";
        ++failures;
    }
    mount._project_root = L"C:/AiluKeyBaseline/工程_😀";
    mount._project_asset_root = mount._project_root / L"Assets";
    mount._project_library_root = mount._project_root / L"Library";
    mount._project_database_path = mount._project_library_root / L"AssetDatabase.json";
    mount._read_only = true;
    if (!storage.MountProject(mount, storage_error) || storage.MountEpoch() != initial_epoch + 1u ||
        !storage.IsReadOnly(EAssetDomain::kProject) || storage.ProjectRoot() != mount._project_root ||
        !storage.Resolve("project://中文/日本語.alasset", native) || native != mount._project_asset_root / L"中文/日本語.alasset")
    {
        std::cerr << "FAIL explicit read-only Unicode project mount\n";
        ++failures;
    }
    if (storage.MountProject(mount, storage_error) || storage.MountEpoch() != initial_epoch + 1u)
    {
        std::cerr << "FAIL duplicate mount preserves epoch\n";
        ++failures;
    }
    const Path engine_root = storage.Root(EAssetDomain::kEngine);
    const Path editor_root = storage.Root(EAssetDomain::kEditor);
    storage.UnmountProject();
    storage.UnmountProject();
    if (storage.MountEpoch() != initial_epoch + 2u || !storage.ProjectRoot().empty() ||
        !storage.ProjectLibraryRoot().empty() || storage.Resolve("project://中文.alasset", native) || !native.empty() ||
        storage.Root(EAssetDomain::kEngine) != engine_root || storage.Root(EAssetDomain::kEditor) != editor_root)
    {
        std::cerr << "FAIL project-only unmount and no-op epoch\n";
        ++failures;
    }
    config._runtime_manifest_path = L"C:/AiluKeyBaseline/Package/Data/manifest.json";
    config._engine_root = L"C:/AiluKeyBaseline/Package/Data/Engine";
    config._editor_root.clear();
    config._mount_editor = false;
    config._read_only = true;
    if (!storage.Configure(config, storage_error) || storage.ManifestPath() != config._runtime_manifest_path ||
        storage.ResolvePath("engine://Shaders/default.hlsl") != config._engine_root / L"Shaders/default.hlsl" ||
        storage.FindMount(EAssetDomain::kEditor) != nullptr || storage.Cache() != nullptr || AssetSystem::TryGet() != nullptr)
    {
        std::cerr << "FAIL source-independent strict package location\n";
        ++failures;
    }
    std::cout << "UTF-8 asset URI regression: " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
