#include "BuildPipeline/BuildVerification.h"
#include "BuildPipeline/BuildPipeline.h"
#include "BuildPipeline/PackageVerification.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/Log.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <windows.h>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Build;
    namespace fs = std::filesystem;
    u32 s_check_count = 0u;
    constexpr const char *kMissingGuid = "29999999-0000-0000-0000-000000000099";

    void Require(bool condition, const char *message)
    {
        ++s_check_count;
        if (!condition) throw std::runtime_error(message);
        std::cout << "PASS: " << message << std::endl;
    }

    String ReadFile(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Could not read fixture file");
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    void WriteFile(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.flush();
        if (!output.good()) throw std::runtime_error("Could not write fixture file");
    }

    rapidjson::Document ReadJson(const fs::path &path)
    {
        const auto text = ReadFile(path);
        rapidjson::Document document;
        document.Parse(text.data(), text.size());
        if (document.HasParseError() || !document.IsObject()) throw std::runtime_error("Invalid fixture JSON");
        return document;
    }

    void WriteJson(const fs::path &path, const rapidjson::Document &document)
    {
        rapidjson::StringBuffer text;
        rapidjson::Writer<rapidjson::StringBuffer> writer(text);
        if (!document.Accept(writer)) throw std::runtime_error("Could not serialize fixture JSON");
        WriteFile(path, String(text.GetString(), text.GetSize()));
    }

    std::map<String, String> Snapshot(const fs::path &root)
    {
        std::map<String, String> files;
        for (const auto &entry : fs::recursive_directory_iterator(root))
        {
            if (!entry.is_regular_file()) continue;
            const auto hash = RuntimeSuiteReader::Sha256File(entry.path().wstring());
            if (hash.empty()) throw std::runtime_error("Could not hash verification fixture");
            files.emplace(entry.path().lexically_relative(root).generic_string(), hash);
        }
        return files;
    }

    bool SameOutcome(const PackageVerificationResult &left, const PackageVerificationResult &right)
    {
        return left._success == right._success && left._canceled == right._canceled && left._structure == right._structure &&
               left._runtime_suite == right._runtime_suite && left._dependencies == right._dependencies && left._runtime == right._runtime &&
               left._runtime_suite_id == right._runtime_suite_id && left._player_path == right._player_path;
    }

    bool HasDiagnostic(const PackageVerificationResult &result, const String &text)
    {
        return std::any_of(result._diagnostics.begin(), result._diagnostics.end(), [&text](const auto &diagnostic)
        {
            return diagnostic._code.find(text) != String::npos || diagnostic._message.find(text) != String::npos ||
                   String(diagnostic._reference_chain.empty() ? "" : diagnostic._reference_chain.back()).find(text) != String::npos;
        });
    }

    void Record(const fs::path &path, const PackageVerificationResult &result)
    {
        rapidjson::StringBuffer text;
        rapidjson::Writer<rapidjson::StringBuffer> writer(text);
        writer.StartObject();
        writer.Key("success"); writer.Bool(result._success);
        writer.Key("canceled"); writer.Bool(result._canceled);
        writer.Key("structure"); writer.String(result._structure.c_str());
        writer.Key("runtimeSuite"); writer.String(result._runtime_suite.c_str());
        writer.Key("staticDependencies"); writer.String(result._dependencies.c_str());
        writer.Key("runtime"); writer.String(result._runtime.c_str());
        writer.Key("diagnostics"); writer.StartArray();
        for (const auto &diagnostic : result._diagnostics)
        {
            writer.StartObject();
            writer.Key("code"); writer.String(diagnostic._code.c_str());
            writer.Key("message"); writer.String(diagnostic._message.c_str());
            writer.EndObject();
        }
        writer.EndArray(); writer.EndObject();
        WriteFile(path, String(text.GetString(), text.GetSize()));
    }

    class Edits final
    {
    public:
        void Track(const fs::path &path) { _originals.try_emplace(path, ReadFile(path)); }
        void Restore()
        {
            for (const auto &[path, original] : _originals) WriteFile(path, original);
            _originals.clear();
        }
    private:
        std::map<fs::path, String> _originals;
    };

    class CancelReporter final : public IBuildReporter
    {
    public:
        void OnProgress(const BuildProgressEvent &) override {}
        void OnDiagnostic(const BuildDiagnostic &) override {}
        bool IsCancellationRequested() const override { return true; }
    };

    void RehashPrimary(rapidjson::Document &manifest, const fs::path &package, const String &payload)
    {
        u64 size = 0u;
        const auto hash = PackageManifestReader::HashFile((package / "Data" / fs::u8path(payload)).wstring(), &size);
        for (auto &asset : manifest["assets"].GetArray())
        {
            if (String(asset["payload"].GetString()) != payload) continue;
            asset["size"].SetUint64(size);
            asset["hash"].SetString(hash.c_str(), manifest.GetAllocator());
            for (auto &file : asset["files"].GetArray())
            {
                if (String(file["path"].GetString()) != payload) continue;
                file["size"].SetUint64(size);
                file["hash"].SetString(hash.c_str(), manifest.GetAllocator());
            }
        }
    }

    void ChangeConfiguration(const fs::path &path)
    {
        const auto module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        Require(module != nullptr, "map isolated Engine configuration fixture without executing it");
        const auto resource = FindResourceW(module, L"AILU_BUILD_IDENTITY", RT_RCDATA);
        const auto handle = resource != nullptr ? LoadResource(module, resource) : nullptr;
        const auto *data = handle != nullptr ? static_cast<const char *>(LockResource(handle)) : nullptr;
        const auto size = resource != nullptr ? SizeofResource(module, resource) : 0u;
        const String original = data != nullptr ? String(data, size) : String{};
        FreeLibrary(module);
        Require(!original.empty(), "configuration fixture has actual embedded identity data");
        rapidjson::Document identity;
        identity.Parse(original.data(), original.size());
        Require(!identity.HasParseError() && identity.IsObject(), "configuration fixture identity parses");
        identity["configuration"].SetString(identity["configuration"] == "Debug" ? "Release" : "Debug", identity.GetAllocator());
        rapidjson::StringBuffer text;
        rapidjson::Writer<rapidjson::StringBuffer> writer(text);
        Require(identity.Accept(writer) && text.GetSize() <= original.size(), "changed identity fits the original resource extent");
        auto bytes = ReadFile(path);
        const auto offset = bytes.find(original);
        Require(offset != String::npos && bytes.find(original, offset + 1u) == String::npos, "embedded resource has a unique file extent");
        String replacement(text.GetString(), text.GetSize());
        replacement.resize(original.size(), ' ');
        bytes.replace(offset, original.size(), replacement);
        WriteFile(path, bytes);
    }
}

int main(int argc, char **argv)
{
    if (argc != 3)
    {
        std::cerr << "usage: PackageVerificationSmoke <new-artifact-directory> <valid-package>\n";
        return 2;
    }
    fs::path root;
    try
    {
        root = fs::absolute(fs::u8path(argv[1])).lexically_normal();
        const auto relative = root.lexically_relative(fs::path("F:/AiluEngine/TestArtifacts"));
        Require(!relative.empty() && !relative.is_absolute() && *relative.begin() != "..", "evidence remains under TestArtifacts");
        Require(!fs::exists(root), "artifact directory is new");
        const auto source = fs::absolute(fs::u8path(argv[2])).lexically_normal();
        fs::create_directories(root);
        fs::current_path(root);
        LogMgr::Init();
        const auto source_before = Snapshot(source);
        const auto package = root / "package";
        fs::copy(source, package, fs::copy_options::recursive);
        const auto before = Snapshot(package);
        const auto valid = PackageVerifier::Verify(package.wstring());
        Record(root / "valid.json", valid);
        Require(valid._success && valid._structure == "passed" && valid._runtime_suite == "passed" && valid._dependencies == "passed" &&
                    valid._runtime == "not_run", "valid package passes static phases and never claims runtime success");
        Require(Snapshot(package) == before, "successful static verification does not write the package");
        BuildRequest request;
        request._command = EBuildCommand::kVerify;
        request._package_directory = package.wstring();
        request._build_id = "m2-api-consistency";
        const auto pipeline = BuildPipeline::Execute(request);
        const auto editor = Editor::BuildVerification::VerifyPackage(package.wstring());
        Require(pipeline._success && SameOutcome(valid, pipeline._verification) && SameOutcome(valid, editor),
                "direct verifier, independent Verify and Editor backend agree on identical bytes");
        const auto report = root / "editor-report.json";
        Require(BuildPipeline::WriteReport(request, pipeline, report.wstring()), "write compatibility report outside package");
        WString editor_package;
        WString editor_player;
        String error;
        Require(Editor::BuildVerification::ReadPublishedPackageReport(report.wstring(), editor_package, editor_player, error) &&
                    fs::equivalent(fs::path(editor_player), fs::path(valid._player_path)), "Editor resolves the explicitly verified Player");
        WriteFile(root / "old-report.json", "{\"schema\":1,\"success\":true,\"exitCode\":0,\"package\":\"legacy\"}");
        Require(!Editor::BuildVerification::ReadPublishedPackageReport((root / "old-report.json").wstring(), editor_package, editor_player, error),
                "Editor does not promote a legacy success report without static verification fields");
        CancelReporter canceled;
        const auto canceled_result = PackageVerifier::Verify(package.wstring(), &canceled);
        Require(!canceled_result._success && canceled_result._canceled && canceled_result._runtime == "not_run", "cancellation remains a static non-success");
        Require(Snapshot(package) == before, "canceled verification leaves every package byte unchanged");
        Require(!PackageVerifier::IsReportPathSafe(package.wstring(), (package / "BuildInfo.json").wstring(), error), "metadata report overwrite is rejected");
        Require(!PackageVerifier::IsReportPathSafe(package.wstring(), (package / "new-report.json").wstring(), error), "new report inside package is rejected");
        Require(PackageVerifier::IsReportPathSafe(package.wstring(), (root / "outside-report.json").wstring(), error), "outside report path is accepted");

        const auto manifest_path = package / "Data/manifest.json";
        const auto player_config_path = package / "player.json";
        auto baseline_manifest = ReadJson(manifest_path);
        String scene_payload;
        for (const auto &asset : baseline_manifest["assets"].GetArray())
            if (String(asset["guid"].GetString()) == baseline_manifest["startupSceneGuid"].GetString()) scene_payload = asset["payload"].GetString();
        Require(!scene_payload.empty(), "fixture declares the startup scene payload");
        const auto scene_path = package / "Data" / fs::u8path(scene_payload);
        const auto suite = ReadJson(package / "RuntimeSuite.json");
        const auto player_path = package / fs::u8path(suite["player"].GetString());
        const auto engine_path = package / fs::u8path(suite["engine"].GetString());
        auto negative = [&](const char *name, const std::function<void(Edits &)> &change, const char *diagnostic = nullptr)
        {
            Edits edits;
            change(edits);
            const auto changed_bytes = Snapshot(package);
            const auto result = PackageVerifier::Verify(package.wstring());
            Record(root / (String(name) + ".json"), result);
            Require(!result._success && result._runtime == "not_run", name);
            if (diagnostic != nullptr) Require(HasDiagnostic(result, diagnostic), "failure identifies its missing or incompatible input");
            if (diagnostic != nullptr && (String(diagnostic) == kMissingGuid || String(diagnostic) == "PACKAGE_SUBASSET_IDENTITY_INVALID"))
                Require(result._structure == "passed" && result._runtime_suite == "passed" && result._dependencies == "failed",
                        "self-consistent package bytes reach the static dependency failure phase");
            Require(Snapshot(package) == changed_bytes, "failed verification is read-only");
            edits.Restore();
            Require(PackageVerifier::Verify(package.wstring())._success, "restoring fixture makes the same static request succeed");
        };
        negative("missing-player", [&](Edits &edits) { edits.Track(player_path); fs::remove(player_path); });
        fs::copy_file(player_path, package / "unrelated.exe");
        negative("unrelated-exe-is-not-player", [&](Edits &edits) { edits.Track(player_path); fs::remove(player_path); });
        fs::remove(package / "unrelated.exe");
        negative("missing-engine", [&](Edits &edits) { edits.Track(engine_path); fs::remove(engine_path); });
        negative("wrong-architecture", [&](Edits &edits)
        {
            edits.Track(engine_path);
            auto bytes = ReadFile(engine_path);
            const auto pe_offset = *reinterpret_cast<const u32 *>(bytes.data() + 0x3Cu);
            Require(pe_offset + 6u < bytes.size(), "architecture fixture has a bounded PE header");
            bytes[pe_offset + 4u] = 0x4c; bytes[pe_offset + 5u] = 0x01;
            WriteFile(engine_path, bytes);
            Vector<String> missing;
            Require(!RuntimeSuiteReader::InspectEngineImports(player_path.wstring(), engine_path.wstring(), missing, error) &&
                        error.find("ARCHITECTURE") != String::npos, "static import inspection identifies the wrong PE architecture");
        });
        negative("wrong-component-configuration", [&](Edits &edits)
        {
            edits.Track(engine_path);
            ChangeConfiguration(engine_path);
            String player_identity;
            String engine_identity;
            Require(!RuntimeSuiteReader::ValidatePair(player_path.wstring(), engine_path.wstring(), player_identity, engine_identity, error) &&
                        error.find("configuration") != String::npos, "component configuration mismatch has a specific static diagnostic");
        });
        negative("damaged-payload", [&](Edits &edits) { edits.Track(scene_path); WriteFile(scene_path, "damaged payload"); });
        negative("missing-startup-payload", [&](Edits &edits) { edits.Track(scene_path); fs::remove(scene_path); });
        negative("manifest-traversal", [&](Edits &edits)
        {
            edits.Track(player_config_path);
            auto document = ReadJson(player_config_path);
            document["manifest"].SetString("../outside.json", document.GetAllocator());
            WriteJson(player_config_path, document);
        });
        negative("startup-guid-missing", [&](Edits &edits)
        {
            edits.Track(manifest_path);
            auto document = ReadJson(manifest_path);
            document["startupSceneGuid"].SetString(kMissingGuid, document.GetAllocator());
            WriteJson(manifest_path, document);
        });
        negative("startup-type-wrong", [&](Edits &edits)
        {
            edits.Track(manifest_path);
            auto document = ReadJson(manifest_path);
            for (auto &asset : document["assets"].GetArray())
                if (String(asset["payload"].GetString()) == scene_payload) asset["type"].SetString("Ailu::Render::Texture2D", document.GetAllocator());
            WriteJson(manifest_path, document);
        });
        negative("required-header-dependency-missing", [&](Edits &edits)
        {
            edits.Track(scene_path); edits.Track(manifest_path);
            auto scene = ReadJson(scene_path);
            rapidjson::Value dependency(rapidjson::kObjectType);
            dependency.AddMember("_guid", rapidjson::Value(kMissingGuid, scene.GetAllocator()), scene.GetAllocator());
            dependency.AddMember("_type", "kRuntime", scene.GetAllocator());
            scene["_header"]["_dependencies"].PushBack(dependency, scene.GetAllocator());
            WriteJson(scene_path, scene);
            auto manifest = ReadJson(manifest_path);
            RehashPrimary(manifest, package, scene_payload);
            WriteJson(manifest_path, manifest);
        }, kMissingGuid);
        negative("required-scene-ui-dependency-missing", [&](Edits &edits)
        {
            edits.Track(scene_path); edits.Track(manifest_path);
            auto scene = ReadJson(scene_path);
            scene["_game_ui_asset_guid"].SetString(kMissingGuid, scene.GetAllocator());
            WriteJson(scene_path, scene);
            auto manifest = ReadJson(manifest_path);
            RehashPrimary(manifest, package, scene_payload);
            WriteJson(manifest_path, manifest);
        }, kMissingGuid);
        {
            Edits edits;
            edits.Track(scene_path); edits.Track(manifest_path);
            auto scene = ReadJson(scene_path);
            rapidjson::Value dependency(rapidjson::kObjectType);
            dependency.AddMember("_guid", rapidjson::Value(kMissingGuid, scene.GetAllocator()), scene.GetAllocator());
            dependency.AddMember("_type", "kBuild", scene.GetAllocator());
            scene["_header"]["_dependencies"].PushBack(dependency, scene.GetAllocator());
            WriteJson(scene_path, scene);
            auto manifest = ReadJson(manifest_path);
            RehashPrimary(manifest, package, scene_payload);
            WriteJson(manifest_path, manifest);
            const auto build_only = PackageVerifier::Verify(package.wstring());
            Record(root / "build-only-dependency.json", build_only);
            Require(build_only._success, "build-only dependency does not become a required runtime asset");
            edits.Restore();
        }
        negative("subasset-owner-missing", [&](Edits &edits)
        {
            edits.Track(manifest_path);
            auto document = ReadJson(manifest_path);
            rapidjson::Value sub_asset(rapidjson::kObjectType);
            sub_asset.AddMember("guid", "29999999-0000-0000-0000-000000000098", document.GetAllocator());
            sub_asset.AddMember("ownerGuid", rapidjson::Value(kMissingGuid, document.GetAllocator()), document.GetAllocator());
            sub_asset.AddMember("type", "SubAsset", document.GetAllocator());
            sub_asset.AddMember("selector", "fixture", document.GetAllocator());
            document["subAssets"].PushBack(sub_asset, document.GetAllocator());
            WriteJson(manifest_path, document);
        }, kMissingGuid);
        negative("subasset-not-in-existing-owner", [&](Edits &edits)
        {
            edits.Track(manifest_path);
            auto document = ReadJson(manifest_path);
            rapidjson::Value sub_asset(rapidjson::kObjectType);
            sub_asset.AddMember("guid", "29999999-0000-0000-0000-000000000098", document.GetAllocator());
            sub_asset.AddMember("ownerGuid", rapidjson::Value(document["startupSceneGuid"], document.GetAllocator()), document.GetAllocator());
            sub_asset.AddMember("type", "SubAsset", document.GetAllocator());
            sub_asset.AddMember("selector", "fixture", document.GetAllocator());
            document["subAssets"].PushBack(sub_asset, document.GetAllocator());
            WriteJson(manifest_path, document);
            PackageManifest manifest;
            String manifest_error;
            Require(PackageManifestReader::Load(manifest_path.wstring(), (package / "Data").wstring(), manifest, manifest_error),
                    "strict manifest load accepts a unique sub-asset GUID with an existing owner before membership verification");
        }, "PACKAGE_SUBASSET_IDENTITY_INVALID");
        negative("build-info-schema-unsupported", [&](Edits &edits)
        {
            const auto path = package / "BuildInfo.json";
            edits.Track(path);
            auto document = ReadJson(path);
            document["version"].SetUint(999u);
            WriteJson(path, document);
        });
        {
            const auto record_path = package / "RuntimeSuite.json";
            const auto bytes = ReadFile(record_path);
            fs::remove(record_path);
            const auto legacy = PackageVerifier::Verify(package.wstring());
            Record(root / "legacy-unknown.json", legacy);
            Require(!legacy._success && legacy._runtime_suite == "unknown" && legacy._runtime == "not_run",
                    "missing legacy provenance is unknown rather than silently trusted");
            WriteFile(record_path, bytes);
        }
        WriteFile(package / "ready.json", "{\"ready\":true,\"first_frame\":true}");
        WriteFile(package / "old-frame.png", "unrelated old image evidence");
        const auto with_old_evidence = Snapshot(package);
        const auto stale_evidence = PackageVerifier::Verify(package.wstring());
        Require(stale_evidence._success && stale_evidence._runtime == "not_run", "old ready logs and PNGs do not claim a verified runtime");
        Require(Snapshot(package) == with_old_evidence, "ignoring stale runtime evidence remains read-only");
        for (const auto &entry : fs::recursive_directory_iterator(package))
            if (entry.is_regular_file()) fs::permissions(entry.path(), fs::perms::owner_write, fs::perm_options::remove);
        const auto read_only = PackageVerifier::Verify(package.wstring());
        Require(read_only._success && Snapshot(package) == with_old_evidence, "read-only payloads verify without changing their bytes");
        for (const auto &entry : fs::recursive_directory_iterator(package))
            if (entry.is_regular_file()) fs::permissions(entry.path(), fs::perms::owner_write, fs::perm_options::add);
        Require(Snapshot(source) == source_before, "source delivery remains byte-for-byte unchanged");
        LogMgr::Shutdown();
        WriteFile(root / "report.json", "{\"passed\":true,\"checks\":" + std::to_string(s_check_count) + ",\"runtime\":\"not_run\"}\n");
        std::cout << "PackageVerificationSmoke PASS (" << s_check_count << " checks)\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        if (!root.empty() && fs::exists(root)) WriteFile(root / "failure.txt", error.what());
        return 1;
    }
}
