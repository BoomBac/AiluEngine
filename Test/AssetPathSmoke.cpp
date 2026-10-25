#include "Framework/Common/ResourceMgr.h"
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
        {"project://a//b/../c/", "project://a//b/../c/", EAssetDomain::kEngine, EAssetDomain::kProject},
        {"PROJECT://a", "", EAssetDomain::kEngine, EAssetDomain::kEngine},
        {"runtime/item", "runtime/item", EAssetDomain::kRuntime, EAssetDomain::kRuntime},
    };
    int failures = 0;
    String uri;
    Path native;
    const String invalid_inputs[] = {"../outside", "project://../outside", "C:/native", "//server/share",
        "unknown://asset", String("project://a\0b", 14), "project://\xFF", "project://dir/C:/file"};
    for (const auto &input : invalid_inputs)
    {
        uri = "stale";
        native = L"stale";
        if (ResourceMgr::TryNormalizeAssetUri(input, uri) || !uri.empty() ||
            ResourceMgr::TryResolveAssetUri(input, native) || !native.empty())
        {
            std::cerr << "FAIL strict logical URI rejection\n";
            ++failures;
        }
    }
    if (!ResourceMgr::TryNormalizeAssetUri("project://中文/日本語_😀/../item/", uri) ||
        uri != "project://中文/日本語_😀/../item/")
        ++failures;
    for (size_t index = 0; index < std::size(kCases); ++index)
    {
        const auto &key_case = kCases[index];
        const auto normalized = ResourceMgr::NormalizeAssetPath(key_case._input, key_case._default_domain);
        if (normalized != key_case._expected ||
            ResourceMgr::GetAssetPathDomain(normalized, key_case._default_domain) != key_case._expected_domain ||
            ResourceMgr::NormalizeAssetPath(normalized, key_case._default_domain) != normalized)
        {
            std::cerr << "FAIL URI case " << index << '\n';
            ++failures;
        }
    }
    const auto engine_root = ResourceMgr::EngineResRootPath();
    const auto editor_root = ResourceMgr::EditorResRootPath();
    ResourceMgr::ConfigEngineResRoot(L"C:/AiluKeyBaseline/Engine/");
    ResourceMgr::ConfigEditorResRoot(L"C:/AiluKeyBaseline/Editor/");
    if (!ResourceMgr::TryResolveAssetUri("editor://中文_😀.alasset", native) ||
        native != Path(L"C:/AiluKeyBaseline/Editor/中文_😀.alasset"))
        ++failures;
    if (ResourceMgr::GetResSysPath("engine://中文.alasset") != L"C:/AiluKeyBaseline/Engine/中文.alasset" ||
        ResourceMgr::GetResSysPath("editor://日本語.alasset") != L"C:/AiluKeyBaseline/Editor/日本語.alasset" ||
        ResourceMgr::GetResSysPath("relative.alasset") != L"C:/AiluKeyBaseline/Engine/relative.alasset" ||
        ResourceMgr::GetResSysPath("C:/Outside/😀.alasset") != L"C:/Outside/😀.alasset")
    {
        std::cerr << "FAIL legacy mount resolution\n";
        ++failures;
    }
    ResourceMgr::ConfigEngineResRoot(engine_root);
    ResourceMgr::ConfigEditorResRoot(editor_root);
    std::cout << "UTF-8 asset URI regression: " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
