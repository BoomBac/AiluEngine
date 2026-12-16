#include "BuildPipeline/PackageManifest.h"
#include "BuildPipeline/BuildPipeline.h"
#include "BuildPipeline/RuntimeSupportFiles.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "BuildPipeline/PackageVerification.h"

#include "Assets/Documents/SceneDocuments.h"
#include "Scene/Scene.h"
#include "Framework/Common/Log.h"
#include "Assets/MeshArtifact.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/PsoRecipeArtifact.h"
#include "Render/Mesh.h"

#include <Windows.h>
#include <filesystem>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <thread>

namespace
{
    namespace fs = std::filesystem;
    using namespace Ailu;

    constexpr const char *kSceneGuid = "20000000-0000-0000-0000-000000000001";

    class SmokeBuildReporter final : public Build::IBuildReporter
    {
    public:
        explicit SmokeBuildReporter(std::ofstream &output) : _output(output) {}
        ~SmokeBuildReporter() override { ReleaseCommitLock(); }

        void OnProgress(const Build::BuildProgressEvent &event) override
        {
            _output << "reporter: " << event._stage << " " << event._completed << "/" << event._total << " "
                    << event._message << '\n';
            _output.flush();
            if (!_stage_tamper_path.empty() && event._stage == "Stage" && event._message == "Package files staged")
            {
                std::ofstream target(_stage_tamper_path, std::ios::binary | std::ios::app);
                target.put('!');
                target.flush();
                _stage_tampered = target.good();
                _stage_tamper_path.clear();
            }
            if (!_commit_lock_path.empty() && event._stage == "Verify" &&
                event._message.find("Static package checks passed; runtime not run") != String::npos)
            {
                const HANDLE handle = CreateFileW(_commit_lock_path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                                   nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                _commit_lock_error = handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
                _commit_lock_created = handle != INVALID_HANDLE_VALUE;
                _commit_lock_started = std::chrono::steady_clock::now();
                _output << "commit lock: " << _commit_lock_path.string() << " created=" << _commit_lock_created.load()
                        << " error=" << _commit_lock_error << " release_delay_ms=" << _commit_release_delay_ms << '\n';
                _output.flush();
                _commit_lock_path.clear();
                if (handle != INVALID_HANDLE_VALUE)
                {
                    if (_commit_release_delay_ms != 0u)
                    {
                        _commit_release_thread = std::thread([this, handle, delay = _commit_release_delay_ms]()
                        {
                            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
                            _commit_lock_released = CloseHandle(handle) != FALSE;
                        });
                    }
                    else
                        _commit_lock_handle = handle;
                }
            }
        }

        void OnDiagnostic(const Build::BuildDiagnostic &diagnostic) override
        {
            _output << "diagnostic: " << diagnostic._code << " " << diagnostic._message << '\n';
            _output.flush();
        }

        bool IsCancellationRequested() const override { return false; }
        void ArmStageTamper(const fs::path &path) { _stage_tamper_path = path; _stage_tampered = false; }
        bool StageTampered() const { return _stage_tampered; }
        void ArmCommitLock(const fs::path &path, u32 release_delay_ms)
        {
            ReleaseCommitLock();
            _commit_lock_path = path;
            _commit_release_delay_ms = release_delay_ms;
            _commit_lock_created = false;
            _commit_lock_released = false;
            _commit_lock_error = ERROR_SUCCESS;
        }
        void ReleaseCommitLock()
        {
            if (_commit_release_thread.joinable()) _commit_release_thread.join();
            if (_commit_lock_handle != INVALID_HANDLE_VALUE)
            {
                _commit_lock_released = CloseHandle(_commit_lock_handle) != FALSE;
                _commit_lock_handle = INVALID_HANDLE_VALUE;
            }
        }
        bool CommitLockCreated() const { return _commit_lock_created.load(); }
        bool CommitLockReleased() const { return _commit_lock_released.load(); }
        i64 CommitLockElapsedMilliseconds() const
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - _commit_lock_started).count();
        }

    private:
        std::ofstream &_output;
        fs::path _stage_tamper_path;
        bool _stage_tampered = false;
        fs::path _commit_lock_path;
        HANDLE _commit_lock_handle = INVALID_HANDLE_VALUE;
        std::thread _commit_release_thread;
        std::atomic<bool> _commit_lock_created = false;
        std::atomic<bool> _commit_lock_released = false;
        DWORD _commit_lock_error = ERROR_SUCCESS;
        u32 _commit_release_delay_ms = 0u;
        std::chrono::steady_clock::time_point _commit_lock_started;
    };

    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << message << '\n';
            std::exit(1);
        }
    }

    void PrintBuildFailure(const Build::PackageBuildResult &result)
    {
        if (!result._success)
            for (const auto &diagnostic : result._diagnostics)
                std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
    }

    void WriteText(const fs::path &path, const std::string &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        Require(output.good(), "write fixture text");
    }

    std::map<String, String> SnapshotTree(const fs::path &root)
    {
        std::map<String, String> snapshot;
        for (const auto &entry : fs::recursive_directory_iterator(root))
        {
            if (!entry.is_regular_file())
                continue;
            const String digest = Build::RuntimeSuiteReader::Sha256File(entry.path().wstring());
            Require(!digest.empty(), "hash published package file");
            snapshot.emplace(entry.path().lexically_relative(root).generic_string(), digest);
        }
        return snapshot;
    }

    Build::RuntimeSuite CopyRuntimeSuite(const fs::path &source, const fs::path &destination)
    {
        Build::RuntimeSuite suite;
        String error;
        if (!Build::RuntimeSuiteReader::Load((source / "RuntimeSuite.json").wstring(), suite, error))
        {
            std::cerr << error << '\n';
            Require(false, "load official runtime suite");
        }
        fs::create_directories(destination);
        for (const auto &file : suite._files)
        {
            const auto relative = fs::u8path(file._path);
            fs::create_directories((destination / relative).parent_path());
            fs::copy_file(source / relative, destination / relative);
        }
        fs::copy_file(source / "RuntimeSuite.json", destination / "RuntimeSuite.json");
        fs::copy_file(source / "EngineConfig.json", destination / "EngineConfig.json");
        return suite;
    }

    bool HasDiagnostic(const Build::PackageBuildResult &result, const char *text)
    {
        return std::any_of(result._diagnostics.begin(), result._diagnostics.end(), [text](const auto &diagnostic)
        {
            return diagnostic._code.find(text) != String::npos || diagnostic._message.find(text) != String::npos;
        });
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
        mesh.SetVertices(Ailu::HeapVector<Ailu::Vector3f, Ailu::EMemoryTag::kResource>{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                                                       {0.0f, 1.0f, 0.0f}});
        mesh.SetNormals(Ailu::HeapVector<Ailu::Vector3f, Ailu::EMemoryTag::kResource>(3u, {0.0f, 0.0f, 1.0f}));
        mesh.SetTangents(Ailu::HeapVector<Ailu::Math::Vector4f, Ailu::EMemoryTag::kResource>(3u, {1.0f, 0.0f, 0.0f, 1.0f}));
        mesh.SetUVs(Ailu::HeapVector<Ailu::Vector2f, Ailu::EMemoryTag::kResource>{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}});
        mesh.AddSubmesh(Ailu::HeapVector<Ailu::u32, Ailu::EMemoryTag::kResource>{0u, 1u, 2u});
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
            "dynamicReferencePolicy":"warn","shaderPolicy":"compatibility","packageFormat":"loose"}}})");
        WriteText(root / "Library/AssetDatabase.json", R"({"assets":[
            {"guid":"20000000-0000-0000-0000-000000000001","path":"project://Scenes/main.almap","type":"Ailu::SceneManagement::Scene"},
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
        SceneAssetDocument scene;
        scene._header._guid = kSceneGuid;
        scene._header._asset_type = SceneManagement::Scene::StaticType()->FullName();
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
    if (argc != 3)
    {
        std::cerr << "usage: PackageBuilderSmoke <new-artifact-directory> <official-runtime-suite-directory>\n";
        return 2;
    }
    const fs::path root = fs::absolute(fs::u8path(argv[1])).lexically_normal();
    const fs::path evidence_root = fs::path("F:/AiluEngine/TestArtifacts").lexically_normal();
    const auto evidence_relative = root.lexically_relative(evidence_root);
    Require(!evidence_relative.empty() && !evidence_relative.is_absolute() && *evidence_relative.begin() != "..",
            "artifacts stay below F:/AiluEngine/TestArtifacts");
    Require(!fs::exists(root), "artifact directory must be new");
    const fs::path official_suite = fs::absolute(fs::u8path(argv[2])).lexically_normal();
    const fs::path initial_directory = fs::current_path();
    fs::create_directories(root);
    fs::current_path(root);
    LogMgr::Init();
    CreateFixture(root);
    const auto suite = CopyRuntimeSuite(official_suite, root / "Player");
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
    request._player_path = (root / "Player" / fs::u8path(suite._player_path)).wstring();
    request._engine_config_path = (root / "Player/EngineConfig.json").wstring();
    request._output_directory = (root / "Build/Windows-x64/windows_development").wstring();
    request._build_id = "first";
    request._reporter = &reporter;

    mark_progress("before first package execution");
    const auto first = Ailu::Build::PackageBuilder::Execute(request);
    PrintBuildFailure(first);
    mark_progress("after first package execution");
    Require(first._success, "first package stage");
    Require(first._verification._success && first._verification._structure == "passed" && first._verification._runtime_suite == "passed" &&
                first._verification._dependencies == "passed" && first._verification._runtime == "not_run",
            "candidate uses shared static verification and leaves runtime unverified");
    const auto independently_verified = Build::PackageVerifier::Verify(first._package_path);
    Require(independently_verified._success && independently_verified._runtime_suite_id == first._verification._runtime_suite_id &&
                independently_verified._player_path == first._verification._player_path,
            "published package and candidate report identify the same verified Player and suite");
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
    Build::RuntimeSuite staged_suite;
    String suite_error;
    Require(Build::RuntimeSuiteReader::Load((fs::path(first._package_path) / "RuntimeSuite.json").wstring(), staged_suite, suite_error) &&
                staged_suite._suite_id == suite._suite_id,
            "package preserves and statically verifies the official runtime suite");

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
    PrintBuildFailure(second);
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
    PrintBuildFailure(no_recipe);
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
    PrintBuildFailure(corrupt_recipe);
    Require(corrupt_recipe._success, "corrupt optional recipe does not fail package");
    Require(std::any_of(corrupt_recipe._diagnostics.begin(), corrupt_recipe._diagnostics.end(),
                        [](const auto &diagnostic) { return diagnostic._code == "PSO_RECIPE_SKIPPED"; }),
            "corrupt optional recipe is diagnosed");

    const fs::path published_package(corrupt_recipe._package_path);
    auto before_runtime_failures = SnapshotTree(published_package);
    const auto source_record = root / "Player/RuntimeSuite.json";
    const String source_record_hash = Build::RuntimeSuiteReader::Sha256File(source_record.wstring());
    for (const auto &[relative_path, build_id, expected_diagnostic] :
         {std::array<const char *, 3>{"RuntimeSuite.json", "missing-suite-record", "PROVENANCE_UNKNOWN"},
          std::array<const char *, 3>{"dxil.dll", "missing-runtime-dll", "dxil.dll"},
          std::array<const char *, 3>{"Data/Inc/Render/ShaderInterop.h", "missing-interop-header", "ShaderInterop.h"}})
    {
        const auto source = root / "Player" / fs::u8path(relative_path);
        const auto retained = root / (String(build_id) + ".backup");
        fs::rename(source, retained);
        request._build_id = build_id;
        const auto rejected = Build::PackageBuilder::Execute(request);
        Require(!rejected._success && HasDiagnostic(rejected, expected_diagnostic), "runtime omission is accurately diagnosed");
        Require(SnapshotTree(published_package) == before_runtime_failures, "runtime omission preserves every published byte");
        fs::rename(retained, source);
        const auto repaired = Build::PackageBuilder::Execute(request);
        PrintBuildFailure(repaired);
        Require(repaired._success, "restoring required runtime input makes the same request succeed");
        Require(Build::RuntimeSuiteReader::Sha256File(source_record.wstring()) == source_record_hash,
                "consumer does not regenerate or rewrite the source suite record");
        // BuildInfo and the package build ID legitimately change on the successful retry.
        before_runtime_failures = SnapshotTree(published_package);
        Require(!before_runtime_failures.empty(), "repaired package remains readable");
    }

    const auto before_engine_replacement = SnapshotTree(published_package);
    const auto engine_source = root / "Player" / fs::u8path(suite._engine_path);
    {
        std::ofstream changed_engine(engine_source, std::ios::binary | std::ios::app);
        changed_engine.put('!');
        Require(changed_engine.good(), "create changed Engine bytes with unchanged embedded product identity");
    }
    request._build_id = "replaced-engine";
    const auto replaced_engine = Build::PackageBuilder::Execute(request);
    Require(!replaced_engine._success && HasDiagnostic(replaced_engine, "RUNTIME_"), "runtime Engine replacement is rejected");
    Require(SnapshotTree(published_package) == before_engine_replacement, "Engine replacement preserves every published byte");
    fs::copy_file(official_suite / fs::u8path(suite._engine_path), engine_source, fs::copy_options::overwrite_existing);
    Require(Build::PackageBuilder::Execute(request)._success, "restoring Engine bytes makes the same request succeed");

    const auto before_stage_tamper = SnapshotTree(published_package);
    request._build_id = "staged-runtime-tamper";
    reporter.ArmStageTamper(root / "Build/Windows-x64/.stage-staged-runtime-tamper/dxil.dll");
    const auto staged_tamper = Build::PackageBuilder::Execute(request);
    Require(reporter.StageTampered(), "existing Stage completion callback changes the copied candidate dependency");
    Require(!staged_tamper._success && HasDiagnostic(staged_tamper, "RUNTIME_"), "post-copy runtime validation rejects changed staged bytes");
    Require(!staged_tamper._verification._success && staged_tamper._verification._runtime == "not_run",
            "failed candidate retains the shared static-only verification outcome");
    Require(SnapshotTree(published_package) == before_stage_tamper, "post-copy failure preserves every published byte");
    request._build_id = "after-staged-runtime-tamper";
    Require(Build::PackageBuilder::Execute(request)._success, "uncorrupted candidate succeeds after the rejected staged attempt");

    request._build_id = "transient-commit-lock";
    reporter.ArmCommitLock(root / "Build/Windows-x64/.stage-transient-commit-lock", 2500u);
    mark_progress("before transient commit directory lock");
    const auto transient_lock = Build::PackageBuilder::Execute(request);
    const bool transient_released_on_return = reporter.CommitLockReleased();
    reporter.ReleaseCommitLock();
    mark_progress("after transient commit directory lock; release thread joined");
    PrintBuildFailure(transient_lock);
    Require(reporter.CommitLockCreated() && reporter.CommitLockReleased() && transient_released_on_return,
            "transient candidate directory lock was created and released before successful publication returned");
    Require(transient_lock._success && transient_lock._verification._success,
            "bounded commit retry publishes the statically verified candidate after a measured scanner-length 2500ms directory sharing denial");
    Require(Build::PackageVerifier::Verify(transient_lock._package_path)._success, "transient-lock published package independently verifies");

    const auto before_persistent_lock = SnapshotTree(published_package);
    request._build_id = "persistent-commit-lock";
    reporter.ArmCommitLock(root / "Build/Windows-x64/.stage-persistent-commit-lock", 0u);
    mark_progress("before persistent commit directory lock");
    const auto persistent_lock = Build::PackageBuilder::Execute(request);
    const i64 persistent_lock_ms = reporter.CommitLockElapsedMilliseconds();
    const bool persistent_held_on_return = !reporter.CommitLockReleased();
    reporter.ReleaseCommitLock();
    mark_progress("after persistent commit directory lock; handle explicitly released");
    progress_file << "persistent commit lock duration_ms=" << persistent_lock_ms << '\n';
    progress_file.flush();
    Require(reporter.CommitLockCreated() && persistent_held_on_return && reporter.CommitLockReleased(),
            "persistent directory sharing denial lasts through Execute and is released afterward");
    Require(!persistent_lock._success && persistent_lock._verification._success && HasDiagnostic(persistent_lock, "COMMIT_FAILED"),
            "persistent candidate directory lock fails specifically at commit after successful static verification");
    // The four-second wall-clock budget covers the measured 2.51-second real-time scanner hold without an unbounded wait.
    Require(persistent_lock_ms >= 3900 && persistent_lock_ms < 6500, "persistent commit sharing denial exhausts a bounded four-second retry budget");
    Require(SnapshotTree(published_package) == before_persistent_lock, "exhausted commit retry restores every published path and byte");
    const auto commit_diagnostic = std::find_if(persistent_lock._diagnostics.begin(), persistent_lock._diagnostics.end(),
                                               [](const auto &diagnostic) { return diagnostic._code == "COMMIT_FAILED"; });
    Require(commit_diagnostic != persistent_lock._diagnostics.end() && commit_diagnostic->_message.find("system:") != String::npos &&
                commit_diagnostic->_message.find("source=") != String::npos && commit_diagnostic->_message.find("destination=") != String::npos,
            "commit diagnostic preserves native code and exact source/destination paths");
    Require(persistent_lock._cook_success && fs::is_directory(root / "Build/Windows-x64/.stage-persistent-commit-lock"),
            "commit failure preserves successful Cook and the verified candidate");

    request._build_id = "locked-published-target";
    reporter.ArmCommitLock(published_package, 0u);
    const auto locked_target = Build::PackageBuilder::Execute(request);
    reporter.ReleaseCommitLock();
    Require(!locked_target._success && locked_target._verification._success && HasDiagnostic(locked_target, "COMMIT_BACKUP_FAILED"),
            "locked existing package fails before backup with an explicit backup diagnostic");
    Require(SnapshotTree(published_package) == before_persistent_lock, "locked target retains all previous package bytes");

    const auto publication_lock_path = published_package.parent_path() / (L"." + published_package.filename().wstring() + L".publish.lock");
    const HANDLE publication_lock = CreateFileW(publication_lock_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0u, nullptr, OPEN_ALWAYS,
                                               FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(publication_lock != INVALID_HANDLE_VALUE, "hold the same destination publication lock as another publisher");
    request._build_id = "concurrent-publisher";
    const auto concurrent_publisher = Build::PackageBuilder::Execute(request);
    CloseHandle(publication_lock);
    Require(!concurrent_publisher._success && concurrent_publisher._verification._success && HasDiagnostic(concurrent_publisher, "COMMIT_BUSY"),
            "concurrent publisher fails explicitly before moving the previous package");
    Require(SnapshotTree(published_package) == before_persistent_lock &&
                fs::is_directory(root / "Build/Windows-x64/.stage-concurrent-publisher"),
            "concurrent publisher preserves the existing package and its own verified candidate");

    request._build_id = "rollback-target-race";
    const auto previous_package = published_package.parent_path() / ".previous-rollback-target-race";
    reporter.ArmCommitLock(root / "Build/Windows-x64/.stage-rollback-target-race", 0u);
    std::atomic_bool stop_intruder = false;
    std::atomic_bool target_created = false;
    std::thread intruder([&]()
    {
        while (!stop_intruder.load())
        {
            std::error_code race_error;
            if (fs::exists(previous_package, race_error) && fs::create_directory(published_package, race_error))
            {
                WriteText(published_package / "external-owner.txt", "external publication must survive");
                target_created = true;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });
    const auto rollback_race = Build::PackageBuilder::Execute(request);
    stop_intruder = true;
    intruder.join();
    reporter.ReleaseCommitLock();
    Require(target_created && !rollback_race._success && HasDiagnostic(rollback_race, "COMMIT_FAILED") &&
                HasDiagnostic(rollback_race, "COMMIT_ROLLBACK_FAILED"), "failed rollback explicitly reports the original failure and retained previous path");
    Require(fs::is_regular_file(published_package / "external-owner.txt") && SnapshotTree(previous_package) == before_persistent_lock,
            "rollback never overwrites another owner and retains every previous package byte for recovery");
    fs::remove(published_package / "external-owner.txt");
    fs::remove(published_package);
    fs::rename(previous_package, published_package);
    request._build_id = "after-publication-failures";
    Require(Build::PackageBuilder::Execute(request)._success, "normal publication recovers after real locks and the competing target are released");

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
    WriteText(root / "result.json", "{\"passed\":true,\"scope\":\"PackageBuilder runtime suite, Cook, manifest and rollback\"}\n");
    std::cout << "PASS: PackageBuilder loose stage, manifest validation and rollback\n";
    return 0;
}
