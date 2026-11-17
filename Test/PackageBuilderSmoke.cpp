#include "BuildPipeline/PackageManifest.h"
#include "BuildPipeline/BuildPipeline.h"
#include "BuildPipeline/RuntimeSupportFiles.h"

#include "Assets/AssetDocument.h"
#include "Framework/Common/Log.h"
#include "Assets/MeshArtifact.h"
#include "Objects/JsonArchive.h"
#include "Render/PsoRecipeArtifact.h"

#include <filesystem>
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>

namespace
{
    namespace fs = std::filesystem;
    using namespace Ailu;

    constexpr const char *kSceneGuid = "20000000-0000-0000-0000-000000000001";

    class SmokeBuildReporter final : public Build::IBuildReporter
    {
    public:
        explicit SmokeBuildReporter(std::ofstream &output) : _output(output) {}

        void OnProgress(const Build::BuildProgressEvent &event) override
        {
            _output << "reporter: " << event._stage << " " << event._completed << "/" << event._total << " "
                    << event._message << '\n';
            _output.flush();
        }

        void OnDiagnostic(const Build::BuildDiagnostic &diagnostic) override
        {
            _output << "diagnostic: " << diagnostic._code << " " << diagnostic._message << '\n';
            _output.flush();
        }

        bool IsCancellationRequested() const override { return false; }

    private:
        std::ofstream &_output;
    };

    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << message << '\n';
            std::exit(1);
        }
    }

    void WriteText(const fs::path &path, const std::string &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        Require(output.good(), "write fixture text");
    }

    void WriteTextureFixture(const fs::path &path)
    {
        const std::array<Ailu::u8, 18> header{0u, 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u,
                                              0u, 0u, 0u, 2u, 0u, 2u, 0u, 32u, 8u};
        const std::array<Ailu::u8, 16> pixels{0u, 0u, 255u, 255u, 0u, 255u, 0u, 255u,
                                               255u, 0u, 0u, 255u, 255u, 255u, 255u, 255u};
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(header.data()), static_cast<std::streamsize>(header.size()));
        file.write(reinterpret_cast<const char *>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        Require(file.good(), "write texture fixture");
    }

    void WriteMeshFixture(const fs::path &path)
    {
        Ailu::Render::Mesh mesh("package_mesh");
        mesh.SetVertices(Ailu::Vector<Ailu::Vector3f>{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                                                       {0.0f, 1.0f, 0.0f}});
        mesh.SetNormals(Ailu::Vector<Ailu::Vector3f>(3u, {0.0f, 0.0f, 1.0f}));
        mesh.SetTangents(Ailu::Vector<Ailu::Math::Vector4f>(3u, {1.0f, 0.0f, 0.0f, 1.0f}));
        mesh.SetUVs(Ailu::Vector<Ailu::Vector2f>{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}});
        mesh.AddSubmesh(Ailu::Vector<Ailu::u32>{0u, 1u, 2u});
        mesh.SetVerticesCount(3u);
        mesh.SetBounds(Ailu::Vector<Ailu::AABB>(2u,
                                                Ailu::AABB(Ailu::Vector3f::kZero, Ailu::Vector3f(1.0f, 1.0f, 0.0f))));
        Ailu::MeshArtifact artifact;
        Ailu::AssetArtifactKey key;
        key._artifact_version = Ailu::kMeshArtifactVersion;
        Ailu::Vector<Ailu::u8> bytes;
        Require(Ailu::BuildMeshArtifact(mesh, artifact) && Ailu::SerializeMeshArtifact(artifact, key, bytes),
                "build mesh source fixture");
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(file.good(), "write mesh fixture");
    }

    void WriteRecipeFixture(const fs::path &root)
    {
        Ailu::Render::PsoRecipeSet recipes;
        auto &record = recipes._records.emplace_back();
        record._pipeline_type = Ailu::Render::EPsoRecipePipelineType::kCompute;
        record._logical_shader_uri = "engine://Shaders/test.alasset";
        record._shader_domain = "engine";
        record._pass_or_kernel_name = "main";
        record._state._canonical_bytes = {1u, 2u, 3u};
        Ailu::Vector<Ailu::u8> bytes;
        String error;
        Require(Ailu::Render::SerializePsoRecipeSet(recipes, bytes, &error), "serialize recipe fixture");
        fs::create_directories(root / "Library/PSO");
        std::ofstream file(root / "Library/PSO/recipes.bin", std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(file.good(), "write recipe fixture");
    }

    template<typename T>
    void SaveDocument(const fs::path &path, T &document)
    {
        JsonArchive archive;
        if constexpr (requires(T &value, FArchive &ar) { value.Serialize(ar); })
            document.Serialize(archive);
        else
        {
            for (const auto &property : document.GetType()->GetProperties())
                property.Serialize(&document, archive);
        }
        Require(archive.Save(path.wstring()), "save fixture document");
    }

    void CreateFixture(const fs::path &root)
    {
        fs::create_directories(root / "Assets/Scenes");
        fs::create_directories(root / "Assets/Textures");
        fs::create_directories(root / "Assets/Meshes");
        fs::create_directories(root / "Assets/Animations");
        fs::create_directories(root / "Config");
        fs::create_directories(root / "Library");
        fs::create_directories(root / "EngineRes/Shaders");
        fs::create_directories(root / "Player");
        WriteText(root / "BuildSmoke.ailuproject", R"({"_file_version":1,"_project_name":"PackageSmoke",
            "_project_guid":"20000000-0000-0000-0000-000000000010",
            "_startup_scene":"project://Scenes/main.almap","_build_directory":"Build"})");
        WriteText(root / "Config/BuildProfiles.json", R"({"version":1,"profiles":{
            "windows_development":{"platform":"windows_x64","configuration":"development",
            "scenes":["project://Scenes/main.almap"],"additionalAssets":[
            "20000000-0000-0000-0000-000000000002","20000000-0000-0000-0000-000000000003",
            "20000000-0000-0000-0000-000000000004"],
            "dynamicReferencePolicy":"warn","packageFormat":"loose"}}})");
        WriteText(root / "Library/AssetDatabase.json", R"({"assets":[
            {"guid":"20000000-0000-0000-0000-000000000001","path":"project://Scenes/main.almap","type":"Ailu::Scene"},
            {"guid":"20000000-0000-0000-0000-000000000002","path":"project://Textures/cooked.alasset","type":"Ailu::Render::Texture2D"},
            {"guid":"20000000-0000-0000-0000-000000000003","path":"project://Meshes/cooked.alasset","type":"Ailu::Render::Mesh"},
            {"guid":"20000000-0000-0000-0000-000000000004","path":"project://Animations/cooked.alclip","type":"Ailu::AnimationClip"}]})");
        WriteText(root / "EngineRes/assetdb.alasset", R"({"assets":[]})");
        WriteText(root / "EngineRes/Shaders/test.hlsl", "float4 main() : SV_Target { return 1; }\n");
        WriteRecipeFixture(root);
        for (const char *relative : Build::kRuntimeInitializationFiles)
        {
            const fs::path support_path = root / "EngineRes" / relative;
            fs::create_directories(support_path.parent_path());
            WriteText(support_path, "runtime support fixture");
        }
        WriteText(root / "Player/Player.exe", "player");
        WriteText(root / "Player/Engine.dll", "engine");
        WriteText(root / "Player/EngineConfig.json", "{}\n");

        SceneAssetDocument scene;
        scene._header._guid = kSceneGuid;
        scene._header._asset_type = "Ailu::Scene";
        scene._header._asset_name = "main";
        SaveDocument(root / "Assets/Scenes/main.almap", scene);
        WriteTextureFixture(root / "Assets/Textures/cooked.tga");
        WriteText(root / "Assets/Textures/cooked.alasset", R"({
            "_header":{"_format_version":1,"_guid":"20000000-0000-0000-0000-000000000002",
                       "_asset_type":"Ailu::Render::Texture2D","_asset_name":"cooked","_dependencies":[]},
            "_file":"cooked.tga","_import_setting":{"_content":"kColor","_is_srgb":true,
            "_generate_mipmap":true,"_is_readable":false,"_max_size":"k2048x2048",
            "_compression":"kNone","_compression_quality":"kFast"}})");
        WriteMeshFixture(root / "Assets/Meshes/cooked.almesh");
        WriteText(root / "Assets/Meshes/cooked.alasset", R"({
            "_header":{"_format_version":1,"_guid":"20000000-0000-0000-0000-000000000003",
                       "_asset_type":"Ailu::Render::Mesh","_asset_name":"cooked","_dependencies":[]},
            "_file":"cooked.almesh","_materials":[],"_import_setting":{}})");
        WriteText(root / "Assets/Animations/cooked.alclip", R"({
            "_header":{"_format_version":1,"_guid":"20000000-0000-0000-0000-000000000004",
                       "_asset_type":"Ailu::AnimationClip","_asset_name":"cooked","_dependencies":[]},
            "_clip_name":"cooked","_frame_count":2,"_duration":1.0,"_frame_rate":2.0,
            "_frame_duration":0.5,"_is_looping":false,"_tracks":[],"_sprite_frames":[],"_events":[]})");
    }
}

int main(int argc, char **argv)
{
    const bool preserve_artifacts = argc >= 2;
    const fs::path artifact_parent = preserve_artifacts ? fs::absolute(fs::path(argv[1])) : fs::temp_directory_path();
    const fs::path root = artifact_parent /
        ("PackageBuilderSmoke_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path initial_directory = fs::current_path();
    if (!preserve_artifacts)
        fs::remove_all(root);
    fs::create_directories(root);
    fs::current_path(root);
    LogMgr::Init();
    CreateFixture(root);
    std::ofstream progress_file(root / "smoke-progress.log", std::ios::binary | std::ios::trunc);
    const auto mark_progress = [&progress_file](const char *stage)
    {
        progress_file << stage << '\n';
        progress_file.flush();
    };

    Ailu::Build::PackageBuildRequest request;
    SmokeBuildReporter reporter(progress_file);
    request._project_file_path = (root / "BuildSmoke.ailuproject").wstring();
    request._profile_name = "windows_development";
    request._engine_asset_root = (root / "EngineRes").wstring();
    request._player_path = (root / "Player/Player.exe").wstring();
    request._engine_config_path = (root / "Player/EngineConfig.json").wstring();
    request._output_directory = (root / "Build/Windows-x64/windows_development").wstring();
    request._build_id = "first";
    request._reporter = &reporter;

    mark_progress("before first package execution");
    const auto first = Ailu::Build::PackageBuilder::Execute(request);
    mark_progress("after first package execution");
    Require(first._success, "first package stage");
    Require(first._cook_rebuilt_count == 4u && first._cook_cache_hit_count == 0u &&
                first._cook_compatibility_count == 1u,
            "first package cold-cooks typed assets and keeps scene compatibility");
    Require(fs::exists(first._cook_report_path), "first package writes cook report");
    Require(fs::exists(fs::path(first._package_path) / "Data/manifest.json"), "manifest staged");
    Require(fs::exists(fs::path(first._package_path) / "Data/Project/Scenes/main.almap"), "scene staged");
    Require(fs::exists(fs::path(first._package_path) / "Data/Cooked/project/Textures/cooked.alasset.artifact"),
            "cooked texture staged");
    Require(fs::exists(fs::path(first._package_path) / "Data/Cooked/project/Meshes/cooked.alasset.artifact"),
            "cooked mesh staged");
    Require(fs::exists(fs::path(first._package_path) / "Data/Cooked/project/Animations/cooked.alclip.artifact"),
            "cooked animation staged");
    Require(!fs::exists(fs::path(first._package_path) / "Data/Project/Textures/cooked.tga"),
            "cooked texture source is excluded");
    Require(fs::exists(fs::path(first._package_path) / "Data/Project/Meshes/cooked.almesh"),
            "durable mesh sidecar remains staged");
    Require(fs::exists(fs::path(first._package_path) / "Data/Project/PSO/recipes.bin"),
            "validated PSO Recipe is staged");
    Require(!fs::exists(fs::path(first._package_path) / "Data/Project/AssetDatabase.json"),
            "development AssetDatabase is not staged");

    Ailu::Build::PackageManifest manifest;
    Ailu::String error;
    Require(Ailu::Build::PackageManifestReader::Load(first._manifest_path,
                                                     (fs::path(first._package_path) / "Data").wstring(), manifest, error),
            "manifest parses and verifies");
    Require(manifest._startup_scene_guid == Ailu::Guid(kSceneGuid), "startup GUID is preserved");
    const auto font = std::find_if(manifest._runtime_support_files.begin(), manifest._runtime_support_files.end(),
                                  [](const auto &file) { return file._path == "Engine/Fonts/msdf/Open_Sans/atlas.png"; });
    Require(font != manifest._runtime_support_files.end() && font->_size > 0u && !font->_hash.empty(),
            "native UI font is included in manifest integrity verification");
    Require(manifest._has_pso_recipe && manifest._pso_recipe._record_count == 1u,
            "manifest validates the PSO Recipe record count");
    Require(!Ailu::Build::PackageManifestReader::IsSafeDataPath("../outside"), "traversal is rejected");
    Require(!Ailu::Build::PackageManifestReader::IsSafeDataPath("C:/outside"), "absolute path is rejected");

    const auto packaged_recipe = fs::path(first._package_path) / "Data/Project/PSO/recipes.bin";
    const auto recipe_backup = root / "recipe-payload.backup";
    fs::copy_file(packaged_recipe, recipe_backup);
    WriteText(packaged_recipe, "corrupt packaged recipe");
    Ailu::Build::PackageManifest runtime_manifest;
    const auto package_data = (fs::path(first._package_path) / "Data").wstring();
    Require(!Ailu::Build::PackageManifestReader::Load(first._manifest_path, package_data, runtime_manifest, error),
            "build verification rejects a corrupted recipe");
    Require(Ailu::Build::PackageManifestReader::Load(first._manifest_path, package_data, runtime_manifest, error, true) &&
                !runtime_manifest._has_pso_recipe,
            "runtime skips a corrupt optional recipe without discarding required assets");
    fs::remove(packaged_recipe);
    Require(Ailu::Build::PackageManifestReader::Load(first._manifest_path, package_data, runtime_manifest, error, true) &&
                !runtime_manifest._has_pso_recipe,
            "runtime skips a missing optional recipe");
    fs::copy_file(recipe_backup, packaged_recipe);
    request._build_id = "second";
    mark_progress("before second package execution");
    const auto second = Ailu::Build::PackageBuilder::Execute(request);
    mark_progress("after second package execution");
    Require(second._success, "second package stage");
    Require(second._cook_cache_hit_count == 4u && second._cook_rebuilt_count == 0u,
            "second package reuses all cook cache entries");
    Require(fs::exists(root / "Build/Windows-x64/.previous-second/Data/manifest.json"),
            "previous successful package is retained");

    fs::remove(root / "Library/PSO/recipes.bin");
    request._build_id = "no-recipe";
    mark_progress("before package without recipe");
    const auto no_recipe = Ailu::Build::PackageBuilder::Execute(request);
    mark_progress("after package without recipe");
    Require(no_recipe._success, "package without optional recipe succeeds");
    Ailu::Build::PackageManifest no_recipe_manifest;
    Require(Ailu::Build::PackageManifestReader::Load(no_recipe._manifest_path,
                                                     (fs::path(no_recipe._package_path) / "Data").wstring(),
                                                     no_recipe_manifest, error),
            "manifest without recipe parses");
    Require(!no_recipe_manifest._has_pso_recipe, "optional recipe can be absent");

    fs::create_directories(root / "Library/PSO");
    WriteText(root / "Library/PSO/recipes.bin", "corrupt recipe");
    request._build_id = "corrupt-recipe";
    mark_progress("before package with corrupt optional recipe");
    const auto corrupt_recipe = Ailu::Build::PackageBuilder::Execute(request);
    mark_progress("after package with corrupt optional recipe");
    Require(corrupt_recipe._success, "corrupt optional recipe does not fail package");
    Require(std::any_of(corrupt_recipe._diagnostics.begin(), corrupt_recipe._diagnostics.end(),
                        [](const auto &diagnostic) { return diagnostic._code == "PSO_RECIPE_SKIPPED"; }),
            "corrupt optional recipe is diagnosed");

    fs::remove(root / "EngineRes/Fonts/msdf/Open_Sans/atlas.png");
    request._build_id = "missing-font";
    mark_progress("before missing font package");
    const auto missing_font = Ailu::Build::PackageBuilder::Execute(request);
    mark_progress("after missing font package");
    Require(!missing_font._success, "missing native UI font fails the build");
    Require(std::any_of(missing_font._diagnostics.begin(), missing_font._diagnostics.end(), [](const auto &diagnostic)
                        { return diagnostic._code == "MISSING_PAYLOAD"; }), "missing font has a payload diagnostic");
    Require(fs::exists(fs::path(second._package_path) / "Data/Engine/Fonts/msdf/Open_Sans/atlas.png"),
            "missing font does not damage the published package");
    WriteText(root / "EngineRes/Fonts/msdf/Open_Sans/atlas.png", "runtime support fixture");
    fs::remove(root / "Assets/Scenes/main.almap");
    request._build_id = "failed";
    mark_progress("before missing payload package");
    const auto failed = Ailu::Build::PackageBuilder::Execute(request);
    mark_progress("after missing payload package");
    Require(!failed._success, "missing payload fails the build");
    Require(fs::exists(fs::path(second._package_path) / "Data/manifest.json"),
            "failed build preserves last successful package");

    LogMgr::Shutdown();
    fs::current_path(initial_directory);
    if (!preserve_artifacts)
        fs::remove_all(root);
    std::cout << "PASS: PackageBuilder loose stage, manifest validation and rollback\n";
    return 0;
}
