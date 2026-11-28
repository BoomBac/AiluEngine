#include "BuildPipeline/RuntimeSuite.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <windows.h>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Build;
    namespace fs = std::filesystem;
    u32 s_check_count = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_check_count;
        if (!condition)
            throw std::runtime_error(message);
        std::cout << "PASS: " << message << std::endl;
    }

    void WriteText(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output.good())
            throw std::runtime_error("Could not write runtime fixture");
    }

    void AppendByte(const fs::path &path)
    {
        std::ofstream output(path, std::ios::binary | std::ios::app);
        output.put('!');
        if (!output.good())
            throw std::runtime_error("Could not change runtime fixture");
    }

    void CopySuite(const fs::path &source, const fs::path &destination, const RuntimeSuite &suite)
    {
        fs::create_directories(destination);
        for (const auto &file : suite._files)
        {
            const auto relative = fs::u8path(file._path);
            fs::create_directories((destination / relative).parent_path());
            fs::copy_file(source / relative, destination / relative);
        }
        fs::copy_file(source / "RuntimeSuite.json", destination / "RuntimeSuite.json");
    }

    void ChangeEmbeddedConfiguration(const fs::path &binary, const char *configuration)
    {
        String identity;
        String error;
        Require(RuntimeSuiteReader::ReadIdentity(binary.wstring(), identity, error), "read Engine identity before configuration negative control");
        rapidjson::Document document;
        document.Parse(identity.c_str());
        Require(!document.HasParseError() && document.IsObject() && document.HasMember("configuration"), "configuration fixture has identity schema");
        document["configuration"].SetString(configuration, document.GetAllocator());
        rapidjson::StringBuffer text;
        rapidjson::Writer<rapidjson::StringBuffer> writer(text);
        Require(document.Accept(writer), "serialize configuration negative control");
        const auto module = LoadLibraryExW(binary.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        Require(module != nullptr, "map configuration fixture without executing code");
        const auto resource = FindResourceW(module, L"AILU_BUILD_IDENTITY", RT_RCDATA);
        const DWORD resource_size = resource != nullptr ? SizeofResource(module, resource) : 0u;
        const auto loaded_resource = resource != nullptr ? LoadResource(module, resource) : nullptr;
        const auto *resource_data = loaded_resource != nullptr ? static_cast<const char *>(LockResource(loaded_resource)) : nullptr;
        String resource_bytes;
        if (resource_data != nullptr && resource_size > 0u && resource_size < 16u * 1024u * 1024u)
            resource_bytes.assign(resource_data, resource_size);
        FreeLibrary(module);
        Require(!resource_bytes.empty(), "read complete original identity resource bytes");
        Require(text.GetSize() <= resource_bytes.size(), "configuration negative control fits the existing resource extent");
        std::ifstream input(binary, std::ios::binary);
        Require(input.good(), "read isolated Engine file for bounded resource replacement");
        String file_bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        input.close();
        const auto resource_offset = file_bytes.find(resource_bytes);
        Require(resource_offset != String::npos && file_bytes.find(resource_bytes, resource_offset + 1u) == String::npos,
                "complete resource bytes identify exactly one file extent");
        String replacement(text.GetString(), text.GetSize());
        replacement.resize(resource_bytes.size(), ' ');
        file_bytes.replace(resource_offset, resource_bytes.size(), replacement);
        WriteText(binary, file_bytes);
        String changed_identity;
        Require(RuntimeSuiteReader::ReadIdentity(binary.wstring(), changed_identity, error), "read the modified identity through the static PE API");
        rapidjson::Document changed_document;
        changed_document.Parse(changed_identity.c_str());
        Require(!changed_document.HasParseError() && changed_document.HasMember("configuration") &&
                    changed_document["configuration"].IsString() && String(changed_document["configuration"].GetString()) == configuration,
                "static PE identity observes the actual Debug or non-Debug negative control");
    }

    void WriteReport(const fs::path &root, bool passed, const char *error)
    {
        rapidjson::StringBuffer text;
        rapidjson::Writer<rapidjson::StringBuffer> writer(text);
        writer.StartObject();
        writer.Key("passed"); writer.Bool(passed);
        writer.Key("checks"); writer.Uint(s_check_count);
        writer.Key("error"); writer.String(error);
        writer.EndObject();
        WriteText(root / "report.json", String(text.GetString(), text.GetSize()));
    }
}

int main(int argc, char **argv)
{
    if (argc != 3)
    {
        std::cerr << "usage: RuntimeSuiteSmoke <new-artifact-directory> <official-runtime-suite-directory>\n";
        return 2;
    }
    fs::path root;
    bool created_root = false;
    try
    {
        root = fs::absolute(fs::u8path(argv[1])).lexically_normal();
        const auto relative = root.lexically_relative(fs::path("F:/AiluEngine/TestArtifacts").lexically_normal());
        Require(!relative.empty() && !relative.is_absolute() && *relative.begin() != "..", "evidence stays under F:/AiluEngine/TestArtifacts");
        Require(!fs::exists(root), "evidence directory is new");
        fs::create_directories(root);
        created_root = true;
        const auto official = fs::absolute(fs::u8path(argv[2])).lexically_normal();
        const auto official_record = official / "RuntimeSuite.json";
        const String official_hash = RuntimeSuiteReader::Sha256File(official_record.wstring());
        RuntimeSuite suite;
        String error;
        Require(RuntimeSuiteReader::Load(official_record.wstring(), suite, error), "official target suite validates statically");
        Require(suite._files.size() == 8u, "official runtime suite declares all eight required files");
        const auto fixture = root / "suite";
        CopySuite(official, fixture, suite);
        const auto record = fixture / "RuntimeSuite.json";
        const auto player = fixture / fs::u8path(suite._player_path);
        const auto engine = fixture / fs::u8path(suite._engine_path);
        RuntimeSuite loaded;
        Require(RuntimeSuiteReader::Load(record.wstring(), loaded, error) && loaded._suite_id == suite._suite_id,
                "copied suite keeps its exact producer identity");
        Vector<String> missing;
        Require(RuntimeSuiteReader::InspectEngineImports(player.wstring(), engine.wstring(), missing, error) && missing.empty(),
                "official Player Engine imports are all exported by the declared Engine");

        fs::rename(record, fixture / "RuntimeSuite.record-backup");
        Require(!RuntimeSuiteReader::Load(record.wstring(), loaded, error) && error.find("PROVENANCE_UNKNOWN") != String::npos,
                "missing record reports unknown provenance instead of trusting directory contents");
        fs::rename(fixture / "RuntimeSuite.record-backup", record);
        for (const char *relative_path : {"dxil.dll", "Data/Inc/Render/ShaderInterop.h", "Data/Inc/Render/ShaderFeatureInterop.h"})
        {
            const auto omitted = fixture / fs::u8path(relative_path);
            const auto backup = omitted.parent_path() / (omitted.filename().string() + ".omitted");
            fs::rename(omitted, backup);
            Require(!RuntimeSuiteReader::Load(record.wstring(), loaded, error) && error.find(omitted.filename().string()) != String::npos,
                    "missing mandatory dependency or interop header reports its path");
            fs::rename(backup, omitted);
        }

        const String opposite_engine = suite._engine_path == "Engine_d.dll" ? "Engine.dll" : "Engine_d.dll";
        fs::copy_file(engine, fixture / fs::u8path(opposite_engine));
        Require(RuntimeSuiteReader::Load(record.wstring(), loaded, error), "opposite-configuration neighbor cannot override the declared Engine");
        Require(!RuntimeSuiteProducer::Seal(fixture.wstring(), suite._player_path, opposite_engine, error),
                "producer rejects selecting the wrong Engine import DLL name");
        fs::remove(fixture / fs::u8path(opposite_engine));

        String original_identity;
        String changed_identity;
        Require(RuntimeSuiteReader::ReadIdentity(engine.wstring(), original_identity, error), "read original Engine embedded identity");
        AppendByte(engine);
        Require(RuntimeSuiteReader::ReadIdentity(engine.wstring(), changed_identity, error) && changed_identity == original_identity,
                "same-product Engine byte replacement retains identical source metadata");
        Require(RuntimeSuiteReader::InspectEngineImports(player.wstring(), engine.wstring(), missing, error) && missing.empty(),
                "byte-replaced Engine still has the same exports, so import presence alone is insufficient");
        String player_identity;
        String engine_identity;
        Require(!RuntimeSuiteReader::ValidatePair(player.wstring(), engine.wstring(), player_identity, engine_identity, error),
                "embedded link-time Engine digest rejects the same-product byte replacement");
        Require(!RuntimeSuiteReader::Load(record.wstring(), loaded, error), "unchanged suite record rejects replaced bytes");
        const String record_hash = RuntimeSuiteReader::Sha256File(record.wstring());
        Require(!RuntimeSuiteProducer::Seal(fixture.wstring(), suite._player_path, suite._engine_path, error),
                "rehashing and resealing mixed files cannot bypass the embedded Player Engine binding");
        Require(RuntimeSuiteReader::Sha256File(record.wstring()) == record_hash, "rejected producer attempt does not overwrite the prior record");
        fs::copy_file(official / fs::u8path(suite._engine_path), engine, fs::copy_options::overwrite_existing);
        ChangeEmbeddedConfiguration(engine, suite._configuration == "Debug" ? "Release" : "Debug");
        Require(!RuntimeSuiteReader::ValidatePair(player.wstring(), engine.wstring(), player_identity, engine_identity, error),
                "Debug and non-Debug component identities cannot form a suite");
        fs::copy_file(official / fs::u8path(suite._engine_path), engine, fs::copy_options::overwrite_existing);

        const auto malformed_player = root / "malformed-player.exe";
        WriteText(malformed_player, "not a PE");
        Require(!RuntimeSuiteReader::InspectEngineImports(malformed_player.wstring(), engine.wstring(), missing, error),
                "truncated non-PE input is rejected without executing it");
        std::array<char, 64> malformed_dos{};
        malformed_dos[0] = 'M'; malformed_dos[1] = 'Z';
        malformed_dos[60] = static_cast<char>(0xFF); malformed_dos[61] = static_cast<char>(0xFF);
        malformed_dos[62] = static_cast<char>(0xFF); malformed_dos[63] = static_cast<char>(0x7F);
        WriteText(malformed_player, String(malformed_dos.data(), malformed_dos.size()));
        Require(!RuntimeSuiteReader::InspectEngineImports(malformed_player.wstring(), engine.wstring(), missing, error),
                "out-of-file PE offsets are rejected with bounded reads");
        Require(RuntimeSuiteReader::Load(record.wstring(), loaded, error), "restored fixture validates again");
        Require(RuntimeSuiteReader::Sha256File(official_record.wstring()) == official_hash, "frozen official suite source remains unchanged");
        WriteReport(root, true, "");
        std::cout << "RuntimeSuiteSmoke PASS (" << s_check_count << " checks)\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        if (created_root)
            WriteReport(root, false, error.what());
        return 1;
    }
}
