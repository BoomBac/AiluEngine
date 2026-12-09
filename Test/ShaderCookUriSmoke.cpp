#include "BuildPipeline/ShaderCook.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/GraphicsContext.h"
#include "Render/ShaderArtifact.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace Ailu;
namespace fs = std::filesystem;

static void Require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}

static void WriteShader(const fs::path &path)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << "#pragma kernel CS\nRWStructuredBuffer<uint> result:register(u0);\n"
              "[numthreads(1,1,1)] void CS(uint3 id:SV_DispatchThreadID){result[id.x]=7;}\n";
    Require(output.good(), "write shader fixture");
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
    {
        std::cerr << "Usage: ShaderCookUriSmoke <fresh-absolute-artifact-directory>\n";
        return 2;
    }
    const fs::path root(argv[1]);
    if (!root.is_absolute() || fs::exists(root))
    {
        std::cerr << "Artifact directory must be absolute and fresh\n";
        return 2;
    }
    fs::create_directories(root);
    fs::current_path(root);
    LogMgr::Init();
    LogMgr::Get().Initialize();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        Require(AssetSystem::TryGet() == nullptr && Render::g_pGfxContext == nullptr, "cook starts without project mounts or graphics");
        const fs::path engine_root = root / L"Engine";
        const fs::path project_root = root / L"Project";
        const fs::path output_root = root / L"Cook/Data";
        const fs::path engine_source = engine_root / L"Sources/\u5171\u4eab.hlsl";
        const fs::path project_source = project_root / L"Sources/\u9879\u76ee.hlsl";
        WriteShader(engine_source);
        fs::create_directories(engine_root / L"Sources/sub");
        WriteShader(project_source);
        WriteShader(project_root / L"Materials/local.hlsl");
        WriteShader(project_root / L"fallback.hlsl");
        std::error_code link_error;
        fs::create_directory_symlink(engine_root / L"Sources", engine_root / L"Alias", link_error);
        if (link_error)
            throw std::runtime_error("cannot create required same-root shader directory symlink: " + link_error.message());
        fs::create_directory_symlink(engine_root / L"Sources", project_root / L"Outside", link_error);
        if (link_error)
            throw std::runtime_error("cannot create required cross-root shader directory symlink: " + link_error.message());

        Build::BuildGraphResult graph;
        const auto add_node = [&](EAssetDomain domain, const WString &logical_path, const WString &input)
        {
            Build::BuildAssetNode node;
            node._domain = domain;
            node._type = "Ailu::Render::ComputeShader";
            node._logical_path = logical_path;
            node._build_inputs.push_back(input);
            graph._nodes.push_back(std::move(node));
        };
        add_node(EAssetDomain::kProject, L"project://Materials/Engine.alasset", L"engine://Sources/\u5171\u4eab.hlsl");
        add_node(EAssetDomain::kProject, L"project://Materials/EngineAlias.alasset", L"engine://Sources/sub/../\u5171\u4eab.hlsl");
        add_node(EAssetDomain::kProject, L"project://Materials/EngineLink.alasset", L"engine://Alias/\u5171\u4eab.hlsl");
        add_node(EAssetDomain::kEngine, L"engine://Materials/Project.alasset", L"project://Sources/\u9879\u76ee.hlsl");
        add_node(EAssetDomain::kProject, L"project://Materials/Local.alasset", L"local.hlsl");
        add_node(EAssetDomain::kProject, L"project://Materials/Fallback.alasset", L"fallback.hlsl");
        Vector<Build::PackageShaderRecord> shaders;
        String error;
        const bool cooked = Build::CookPackageShaders(engine_root.wstring(), project_root.wstring(), graph, output_root.wstring(), shaders, error);
        Require(cooked, error.c_str());
        Require(shaders.size() == 5u, "five logical shader sources cook, preserving a same-root directory alias");
        std::map<String, u32> expected{
            {"engine://Sources/\xe5\x85\xb1\xe4\xba\xab.hlsl", 0u},
            {"engine://Alias/\xe5\x85\xb1\xe4\xba\xab.hlsl", 0u},
            {"project://Sources/\xe9\xa1\xb9\xe7\x9b\xae.hlsl", 0u},
            {"project://Materials/local.hlsl", 0u},
            {"project://fallback.hlsl", 0u}};
        for (const auto &shader : shaders)
        {
            const auto found = expected.find(shader._logical_path);
            Require(found != expected.end() && ++found->second == 1u, "shader key follows the resolved source domain and UTF-8 path");
            Require(shader._variants.size() == 1u, "each source compiles one real compute variant");
            const auto &variant = shader._variants.front();
            Require(variant._type == static_cast<u32>(Render::EShaderArtifactType::kCompute) && variant._file._size > 0u,
                    "cooked variant has compute artifact payload");
            u64 artifact_size = 0u;
            const String artifact_hash = Build::PackageManifestReader::HashFile((output_root / variant._file._path).wstring(), &artifact_size);
            Require(artifact_hash == variant._file._hash && artifact_size == variant._file._size, "cooked payload matches its manifest size and hash");
        }

        const WString rejected_inputs[] = {
            L"engine://../outside.hlsl", L"project://Sources/../../outside.hlsl", L"editor://Sources/missing.hlsl",
            L"runtime://Sources/missing.hlsl", L"unknown://Sources/missing.hlsl", L"project://C:/outside.hlsl",
            L"../../outside.hlsl", L"project://Outside/\u5171\u4eab.hlsl", engine_source.wstring()};
        u32 rejected_count = 0u;
        for (const auto &input : rejected_inputs)
        {
            graph._nodes.clear();
            add_node(EAssetDomain::kProject, L"project://Materials/Rejected.alasset", input);
            Vector<Build::PackageShaderRecord> rejected_shaders;
            error.clear();
            Require(!Build::CookPackageShaders(engine_root.wstring(), project_root.wstring(), graph, output_root.wstring(), rejected_shaders, error),
                    "invalid URI, traversal or native cross-root input is rejected");
            Require(error.find("invalid shader input URI") != String::npos || error.find("shader input escapes root") != String::npos,
                    "rejection comes from URI/root validation before shader compilation");
            ++rejected_count;
        }
        Require(AssetSystem::TryGet() == nullptr && Render::g_pGfxContext == nullptr, "cook does not create project mounts or graphics");
        std::cout << "ShaderCookUriSmoke PASS shaders=" << shaders.size() << " rejected=" << rejected_count << '\n';
    }
    catch (const std::exception &exception)
    {
        std::cerr << "ShaderCookUriSmoke FAIL: " << exception.what() << '\n';
        exit_code = 1;
    }
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
