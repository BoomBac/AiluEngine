#include "BuildPipeline/RuntimeSuite.h"
#include "BuildPipeline/PackageManifest.h"
#include "Framework/Common/Utils.h"
#include "Framework/Common/Log.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/istreamwrapper.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <iostream>
#include <fstream>
#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>

namespace
{
    class ManifestLogScope
    {
    public:
        explicit ManifestLogScope(const std::filesystem::path &data_root) : _previous_directory(std::filesystem::current_path())
        {
            std::filesystem::current_path(data_root);
            auto *previous_output = std::cout.rdbuf(std::cerr.rdbuf());
            try { Ailu::LogMgr::Init(); }
            catch (...) { std::cout.rdbuf(previous_output); std::filesystem::current_path(_previous_directory); throw; }
            std::cout.rdbuf(previous_output);
        }
        ~ManifestLogScope()
        {
            Ailu::LogMgr::Shutdown();
            std::error_code error;
            std::filesystem::current_path(_previous_directory, error);
        }
    private:
        std::filesystem::path _previous_directory;
    };

    // Source documents are intentional for mutable development suites; release packages use PackageBuilder/Cook.
    bool WriteDocumentManifest(const std::filesystem::path &data_root, const Ailu::String &startup_scene, Ailu::String &error)
    {
        using namespace Ailu;
        using namespace Ailu::Build;
        namespace fs = std::filesystem;
        try
        {
            const fs::path root = fs::canonical(data_root);
            ManifestLogScope log_scope(root);
            rapidjson::Document document(rapidjson::kObjectType);
            auto &allocator = document.GetAllocator();
            auto text = [&allocator](const String &value) { return rapidjson::Value(value.data(), static_cast<rapidjson::SizeType>(value.size()), allocator); };
            rapidjson::Value assets(rapidjson::kArrayType), support(rapidjson::kArrayType);
            std::set<Guid> guids;
            String startup_guid;
            Vector<fs::path> paths;
            for (const auto *domain : {L"Engine", L"Project", L"Inc"})
                if (fs::exists(root / domain))
                    for (const auto &entry : fs::recursive_directory_iterator(root / domain))
                        if (entry.is_regular_file()) paths.emplace_back(entry.path());
            std::sort(paths.begin(), paths.end());
            for (const auto &path : paths)
            {
                const auto relative = path.lexically_relative(root);
                const auto canonical_relative = fs::canonical(path).lexically_relative(root);
                if (canonical_relative.empty() || *canonical_relative.begin() == L"..")
                    throw std::runtime_error("Document fixture contains an external file alias");
                const String payload = ToChar(relative.generic_wstring());
                const String domain = *relative.begin() == L"Engine" ? "engine" : (*relative.begin() == L"Project" ? "project" : "");
                const bool is_asset = !domain.empty() && path.filename() != L"assetdb.alasset" &&
                    (path.extension() == L".alasset" || path.extension() == L".almap");
                u64 size = 0u;
                const String hash = PackageManifestReader::HashFile(path.wstring(), &size);
                if (hash.empty()) throw std::runtime_error("Could not hash fixture file: " + payload);
                rapidjson::Value file(rapidjson::kObjectType);
                file.AddMember("path", text(payload), allocator);
                file.AddMember("role", text(is_asset ? "primary" : "support"), allocator);
                file.AddMember("size", size, allocator);
                file.AddMember("hash", text(hash), allocator);
                if (!is_asset) { support.PushBack(std::move(file), allocator); continue; }
                std::ifstream source(path, std::ios::binary);
                rapidjson::IStreamWrapper stream(source);
                rapidjson::Document asset_document;
                asset_document.ParseStream(stream);
                if (asset_document.HasParseError() || !asset_document.IsObject() || !asset_document.HasMember("_header") ||
                    !asset_document["_header"].IsObject())
                    throw std::runtime_error("Missing fixture asset header: " + payload);
                const auto &header = asset_document["_header"];
                if (!header.HasMember("_guid") || !header["_guid"].IsString() || !header.HasMember("_asset_type") || !header["_asset_type"].IsString())
                    throw std::runtime_error("Invalid fixture asset identity: " + payload);
                const String guid_text(header["_guid"].GetString(), header["_guid"].GetStringLength());
                bool valid_guid = guid_text.size() == 36u && guid_text != "00000000-0000-0000-0000-000000000000";
                for (size_t index = 0u; valid_guid && index < guid_text.size(); ++index)
                {
                    const char character = guid_text[index];
                    valid_guid = index == 8u || index == 13u || index == 18u || index == 23u ? character == '-' :
                        (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') || (character >= 'A' && character <= 'F');
                }
                const Guid guid(guid_text);
                if (!valid_guid || !guids.emplace(guid).second)
                    throw std::runtime_error("Invalid or duplicate fixture GUID: " + payload);
                const String type(header["_asset_type"].GetString(), header["_asset_type"].GetStringLength());
                if (type.empty()) throw std::runtime_error("Empty fixture asset type: " + payload);
                const String logical_path = domain + "://" + payload.substr(payload.find('/') + 1u);
                if (logical_path == startup_scene && domain == "project" && type == "Ailu::SceneManagement::Scene") startup_guid = guid_text;
                rapidjson::Value asset(rapidjson::kObjectType), files(rapidjson::kArrayType);
                asset.AddMember("guid", text(guid_text), allocator);
                asset.AddMember("domain", text(domain), allocator);
                asset.AddMember("type", text(type), allocator);
                asset.AddMember("logicalPath", text(logical_path), allocator);
                asset.AddMember("payload", text(payload), allocator);
                asset.AddMember("format", text("document-v1"), allocator);
                asset.AddMember("size", size, allocator);
                asset.AddMember("hash", text(hash), allocator);
                files.PushBack(std::move(file), allocator);
                asset.AddMember("files", std::move(files), allocator);
                assets.PushBack(std::move(asset), allocator);
            }
            if (startup_guid.empty()) throw std::runtime_error("Startup scene must name a staged project Scene document");
            document.AddMember("version", 1u, allocator);
            document.AddMember("buildId", text("development-document-fixture"), allocator);
            document.AddMember("platform", text("windows_x64"), allocator);
            document.AddMember("startupSceneGuid", text(startup_guid), allocator);
            document.AddMember("strictShaders", false, allocator);
            document.AddMember("assets", std::move(assets), allocator);
            document.AddMember("runtimeSupportFiles", std::move(support), allocator);
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            document.Accept(writer);
            const auto output_path = root / L"Manifest.json";
            std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
            output.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
            output.close();
            if (!output) throw std::runtime_error("Could not write document manifest");
            PackageManifest manifest;
            return PackageManifestReader::Load(output_path.wstring(), root.wstring(), manifest, error);
        }
        catch (const std::exception &exception) { error = exception.what(); return false; }
    }
}

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    using namespace Ailu::Build;
    bool passed = false;
    String error;
    Vector<String> missing;
    RuntimeSuite suite;
    if (argc == 5 && std::wstring(argv[1]) == L"seal")
        passed = RuntimeSuiteProducer::Seal(argv[2], ToChar(argv[3]), ToChar(argv[4]), error);
    else if (argc == 4 && std::wstring(argv[1]) == L"document-manifest")
        passed = WriteDocumentManifest(argv[2], ToChar(argv[3]), error);
    else if (argc == 4 && std::wstring(argv[1]) == L"inspect")
        passed = RuntimeSuiteReader::InspectEngineImports(argv[2], argv[3], missing, error);
    else if (argc == 3 && std::wstring(argv[1]) == L"validate")
        passed = RuntimeSuiteReader::Load(argv[2], suite, error);
    else
    {
        std::cerr << "AiluRuntimeSuite seal <suite-root> <player-name> <engine-name>\n"
                     "AiluRuntimeSuite document-manifest <Data-directory> <project://startup-scene>\n"
                     "AiluRuntimeSuite inspect <Player.exe> <Engine.dll>\n"
                     "AiluRuntimeSuite validate <RuntimeSuite.json>\n";
        return 2;
    }

    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(passed);
    writer.Key("error"); writer.String(error.data(), static_cast<rapidjson::SizeType>(error.size()));
    writer.Key("missingImports"); writer.StartArray();
    for (const auto &symbol : missing)
        writer.String(symbol.data(), static_cast<rapidjson::SizeType>(symbol.size()));
    writer.EndArray();
    if (!suite._suite_id.empty())
    {
        writer.Key("suiteId"); writer.String(suite._suite_id.c_str());
        writer.Key("configuration"); writer.String(suite._configuration.c_str());
        writer.Key("fileCount"); writer.Uint64(suite._files.size());
    }
    writer.EndObject();
    std::cout << buffer.GetString() << '\n';
    return passed && std::cout.good() ? 0 : 3;
}
