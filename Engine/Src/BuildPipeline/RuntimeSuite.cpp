#include "BuildPipeline/RuntimeSuite.h"

#include "Framework/Common/Utils.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <Windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>

#pragma comment(lib, "bcrypt.lib")

namespace Ailu::Build
{
    namespace
    {
        namespace fs = std::filesystem;
        using JsonDocument = rapidjson::Document;
        using JsonValue = rapidjson::Value;

        bool Fail(String &error, const char *code, const String &message)
        {
            error = String(code) + ": " + message;
            return false;
        }

        String Lower(String text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
            return text;
        }

        bool IsHash(const String &text)
        {
            return text.size() == 64u && std::all_of(text.begin(), text.end(), [](char value)
            {
                return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
            });
        }

        class Sha256 final
        {
        public:
            Sha256()
            {
                DWORD required = 0u;
                ULONG object_length = 0u;
                if (BCryptOpenAlgorithmProvider(&_algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0u) < 0 ||
                    BCryptGetProperty(_algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_length), sizeof(object_length), &required, 0u) < 0)
                    return;
                _object.resize(object_length);
                if (BCryptCreateHash(_algorithm, &_hash, _object.data(), object_length, nullptr, 0u, 0u) < 0)
                    _hash = nullptr;
            }

            ~Sha256()
            {
                if (_hash != nullptr) BCryptDestroyHash(_hash);
                if (_algorithm != nullptr) BCryptCloseAlgorithmProvider(_algorithm, 0u);
            }

            bool Update(const void *data, size_t size)
            {
                return _hash != nullptr && size <= std::numeric_limits<ULONG>::max() &&
                    BCryptHashData(_hash, reinterpret_cast<PUCHAR>(const_cast<void *>(data)), static_cast<ULONG>(size), 0u) >= 0;
            }

            String Finish()
            {
                std::array<unsigned char, 32u> digest{};
                if (_hash == nullptr || BCryptFinishHash(_hash, digest.data(), static_cast<ULONG>(digest.size()), 0u) < 0)
                    return {};
                constexpr char kHex[] = "0123456789abcdef";
                String text;
                text.reserve(digest.size() * 2u);
                for (const auto value : digest)
                {
                    text.push_back(kHex[value >> 4u]);
                    text.push_back(kHex[value & 15u]);
                }
                return text;
            }

        private:
            BCRYPT_ALG_HANDLE _algorithm = nullptr;
            BCRYPT_HASH_HANDLE _hash = nullptr;
            Vector<unsigned char> _object;
        };

        String HashText(const String &text)
        {
            Sha256 hash;
            return hash.Update(text.data(), text.size()) ? hash.Finish() : String{};
        }

        bool ParseJson(const String &text, JsonDocument &document)
        {
            document.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
            return !document.HasParseError() && document.IsObject();
        }

        String JsonString(const JsonValue &object, const char *name)
        {
            if (!object.IsObject() || !object.HasMember(name) || !object[name].IsString())
                return {};
            return String(object[name].GetString(), object[name].GetStringLength());
        }

        bool WriteCanonical(rapidjson::Writer<rapidjson::StringBuffer> &writer, const JsonValue &value)
        {
            if (value.IsObject())
            {
                std::map<String, const JsonValue *> members;
                for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member)
                    if (!members.emplace(String(member->name.GetString(), member->name.GetStringLength()), &member->value).second)
                        return false;
                writer.StartObject();
                for (const auto &[name, item] : members)
                {
                    writer.Key(name.data(), static_cast<rapidjson::SizeType>(name.size()));
                    if (!WriteCanonical(writer, *item)) return false;
                }
                return writer.EndObject();
            }
            if (value.IsArray())
            {
                writer.StartArray();
                for (const auto &item : value.GetArray())
                    if (!WriteCanonical(writer, item)) return false;
                return writer.EndArray();
            }
            return value.Accept(writer);
        }

        String Canonical(const JsonValue &value)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            return WriteCanonical(writer, value) ? String(buffer.GetString(), buffer.GetSize()) : String{};
        }

        String SuiteJson(const RuntimeSuite &suite, bool include_id)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("schema"); writer.Uint(suite._version);
            writer.Key("producer"); writer.String("ailu-cmake-targets-v1");
            if (include_id) { writer.Key("suiteId"); writer.String(suite._suite_id.c_str()); }
            writer.Key("player"); writer.String(suite._player_path.c_str());
            writer.Key("engine"); writer.String(suite._engine_path.c_str());
            writer.Key("configuration"); writer.String(suite._configuration.c_str());
            writer.Key("playerIdentity"); writer.RawValue(suite._player_identity.data(), suite._player_identity.size(), rapidjson::kObjectType);
            writer.Key("engineIdentity"); writer.RawValue(suite._engine_identity.data(), suite._engine_identity.size(), rapidjson::kObjectType);
            writer.Key("files"); writer.StartArray();
            for (const auto &file : suite._files)
            {
                writer.StartObject();
                writer.Key("path"); writer.String(file._path.c_str());
                writer.Key("role"); writer.String(file._role.c_str());
                writer.Key("sha256"); writer.String(file._sha256.c_str());
                writer.Key("size"); writer.Uint64(file._size);
                writer.EndObject();
            }
            writer.EndArray(); writer.EndObject();
            return String(buffer.GetString(), buffer.GetSize());
        }

        bool SafeFile(const fs::path &root, const String &relative, fs::path &path, String &error)
        {
            if (relative.empty() || relative.front() == '/' || relative.back() == '/' || relative.find('\\') != String::npos ||
                relative.find(':') != String::npos || relative.find("//") != String::npos || relative.find('\0') != String::npos)
                return Fail(error, "RUNTIME_SUITE_PATH_INVALID", relative);
            std::error_code root_error;
            const auto absolute_root = fs::absolute(root, root_error).lexically_normal();
            if (root_error) return Fail(error, "RUNTIME_SUITE_PATH_INVALID", ToChar(root.wstring()));
            path = absolute_root;
            Vector<fs::path> pieces;
            for (const auto &part : fs::path(ToWChar(relative)))
            {
                if (part == L"." || part == L".." || part.empty() || part.wstring().back() == L'.' || part.wstring().back() == L' ')
                    return Fail(error, "RUNTIME_SUITE_PATH_INVALID", relative);
                pieces.push_back(part);
            }
            // A normal-looking root can itself be below a junction. Reject aliases throughout its ancestry as well.
            fs::path root_component = absolute_root.root_path();
            DWORD attributes = GetFileAttributesW(root_component.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                return Fail(error, "RUNTIME_SUITE_PATH_INVALID", ToChar(root_component.wstring()));
            for (const auto &part : absolute_root.relative_path())
            {
                root_component /= part;
                attributes = GetFileAttributesW(root_component.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                    return Fail(error, "RUNTIME_SUITE_PATH_INVALID", ToChar(root_component.wstring()));
            }
            for (const auto &part : pieces)
            {
                path /= part;
                attributes = GetFileAttributesW(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES)
                    return Fail(error, "RUNTIME_SUITE_FILE_MISSING", ToChar(path.wstring()));
                if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                    return Fail(error, "RUNTIME_SUITE_PATH_INVALID", ToChar(path.wstring()));
            }
            std::error_code ec;
            if (!fs::is_regular_file(path, ec) || ec)
                return Fail(error, "RUNTIME_SUITE_FILE_MISSING", ToChar(path.wstring()));
            return true;
        }

        Vector<RuntimeSuiteFile> RequiredFiles(const String &engine_name)
        {
            Vector<RuntimeSuiteFile> files = {
                {"Player.exe", "player"}, {engine_name, "engine"}, {"dxcompiler.dll", "dependency"}, {"dxil.dll", "dependency"},
                {"WinPixEventRuntime.dll", "dependency"}, {"libfbxsdk.dll", "dependency"},
                {"Data/Inc/Render/ShaderInterop.h", "support"}, {"Data/Inc/Render/ShaderFeatureInterop.h", "support"}};
            std::sort(files.begin(), files.end(), [](const auto &left, const auto &right) { return left._path < right._path; });
            return files;
        }

        class PeImage final
        {
        public:
            bool Load(const WString &path, bool require_dll, String &error)
            {
                std::ifstream input(fs::path(path), std::ios::binary | std::ios::ate);
                const auto length = input ? input.tellg() : std::streampos(-1);
                if (length <= 0 || static_cast<u64>(length) > 1024ull * 1024ull * 1024ull)
                    return Fail(error, "RUNTIME_PE_INVALID", ToChar(path));
                _bytes.resize(static_cast<size_t>(length));
                input.seekg(0);
                if (!input.read(reinterpret_cast<char *>(_bytes.data()), static_cast<std::streamsize>(_bytes.size())))
                    return Fail(error, "RUNTIME_PE_INVALID", ToChar(path));
                const auto *dos = At<IMAGE_DOS_HEADER>(0u);
                if (dos == nullptr || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0)
                    return Fail(error, "RUNTIME_PE_INVALID", ToChar(path));
                const auto nt_offset = static_cast<size_t>(dos->e_lfanew);
                const auto *signature = At<DWORD>(nt_offset);
                const auto *header = At<IMAGE_FILE_HEADER>(nt_offset + sizeof(DWORD));
                if (signature == nullptr || *signature != IMAGE_NT_SIGNATURE || header == nullptr ||
                    header->Machine != IMAGE_FILE_MACHINE_AMD64 || ((header->Characteristics & IMAGE_FILE_DLL) != 0u) != require_dll)
                    return Fail(error, "RUNTIME_PE_ARCHITECTURE_MISMATCH", ToChar(path) + " requires AMD64 " + (require_dll ? "DLL" : "EXE"));
                const auto optional_offset = nt_offset + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER);
                const auto *optional = At<IMAGE_OPTIONAL_HEADER64>(optional_offset);
                if (optional == nullptr || header->SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) || optional->Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
                    optional->NumberOfRvaAndSizes < IMAGE_NUMBEROF_DIRECTORY_ENTRIES)
                    return Fail(error, "RUNTIME_PE_INVALID", ToChar(path));
                _optional = *optional;
                const auto section_offset = optional_offset + header->SizeOfOptionalHeader;
                if (header->NumberOfSections == 0u || header->NumberOfSections > 96u ||
                    At<IMAGE_SECTION_HEADER>(section_offset, header->NumberOfSections) == nullptr)
                    return Fail(error, "RUNTIME_PE_INVALID", ToChar(path));
                const auto *sections = At<IMAGE_SECTION_HEADER>(section_offset, header->NumberOfSections);
                _sections.assign(sections, sections + header->NumberOfSections);
                return true;
            }

            template<typename T> const T *At(size_t offset, size_t count = 1u) const
            {
                if (offset > _bytes.size() || count > (_bytes.size() - offset) / sizeof(T)) return nullptr;
                return reinterpret_cast<const T *>(_bytes.data() + offset);
            }

            template<typename T> const T *Rva(u64 rva, size_t count = 1u) const
            {
                if (rva > std::numeric_limits<DWORD>::max()) return nullptr;
                if (rva < _optional.SizeOfHeaders)
                {
                    if (count > (static_cast<u64>(_optional.SizeOfHeaders) - rva) / sizeof(T)) return nullptr;
                    return At<T>(static_cast<size_t>(rva), count);
                }
                for (const auto &section : _sections)
                {
                    if (rva < section.VirtualAddress) continue;
                    const u64 delta = rva - section.VirtualAddress;
                    if (delta >= section.SizeOfRawData || count > (static_cast<u64>(section.SizeOfRawData) - delta) / sizeof(T)) continue;
                    return At<T>(static_cast<size_t>(section.PointerToRawData + delta), count);
                }
                return nullptr;
            }

            bool Text(u64 rva, String &text) const
            {
                text.clear();
                for (size_t index = 0u; index < 65536u; ++index)
                {
                    const char *value = Rva<char>(rva + index);
                    if (value == nullptr) return false;
                    if (*value == '\0') return true;
                    text.push_back(*value);
                }
                return false;
            }

            bool Imports(const String &engine_name, Vector<String> &imports, String &error) const
            {
                const auto directory = _optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
                if (directory.VirtualAddress == 0u || directory.Size < sizeof(IMAGE_IMPORT_DESCRIPTOR))
                    return Fail(error, "RUNTIME_ENGINE_IMPORT_MISSING", engine_name);
                bool found = false;
                bool terminated = false;
                for (size_t index = 0u; index < directory.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR); ++index)
                {
                    const auto *descriptor = Rva<IMAGE_IMPORT_DESCRIPTOR>(static_cast<u64>(directory.VirtualAddress) + index * sizeof(IMAGE_IMPORT_DESCRIPTOR));
                    if (descriptor == nullptr) return Fail(error, "RUNTIME_PE_IMPORT_INVALID", engine_name);
                    if (descriptor->Name == 0u) { terminated = true; break; }
                    String name;
                    if (!Text(descriptor->Name, name)) return Fail(error, "RUNTIME_PE_IMPORT_INVALID", engine_name);
                    const String lower_name = Lower(name);
                    if (lower_name != "engine.dll" && lower_name != "engine_d.dll") continue;
                    if (lower_name != Lower(engine_name) || found)
                        return Fail(error, "RUNTIME_ENGINE_NAME_MISMATCH", "Player imports " + name + " but selected " + engine_name);
                    found = true;
                    const u64 thunk_rva = descriptor->OriginalFirstThunk != 0u ? descriptor->OriginalFirstThunk : descriptor->FirstThunk;
                    if (thunk_rva == 0u) return Fail(error, "RUNTIME_PE_IMPORT_INVALID", name);
                    bool thunk_terminated = false;
                    for (size_t thunk_index = 0u; thunk_index <= _bytes.size() / sizeof(ULONGLONG); ++thunk_index)
                    {
                        const auto *thunk = Rva<ULONGLONG>(thunk_rva + thunk_index * sizeof(ULONGLONG));
                        if (thunk == nullptr) return Fail(error, "RUNTIME_PE_IMPORT_INVALID", name);
                        if (*thunk == 0u) { thunk_terminated = true; break; }
                        if (IMAGE_SNAP_BY_ORDINAL64(*thunk))
                            imports.push_back("#" + std::to_string(IMAGE_ORDINAL64(*thunk)));
                        else
                        {
                            String symbol;
                            if (!Text(*thunk + sizeof(WORD), symbol) || symbol.empty())
                                return Fail(error, "RUNTIME_PE_IMPORT_INVALID", name);
                            imports.push_back(std::move(symbol));
                        }
                    }
                    if (!thunk_terminated) return Fail(error, "RUNTIME_PE_IMPORT_INVALID", name);
                }
                if (!terminated) return Fail(error, "RUNTIME_PE_IMPORT_INVALID", engine_name);
                return found ? true : Fail(error, "RUNTIME_ENGINE_IMPORT_MISSING", engine_name);
            }

            bool Exports(std::set<String> &exports, String &error) const
            {
                const auto directory = _optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
                const auto *header = Rva<IMAGE_EXPORT_DIRECTORY>(directory.VirtualAddress);
                if (directory.VirtualAddress == 0u || directory.Size < sizeof(IMAGE_EXPORT_DIRECTORY) || header == nullptr)
                    return Fail(error, "RUNTIME_PE_EXPORT_INVALID", "Engine export directory is missing or invalid");
                const auto *functions = Rva<DWORD>(header->AddressOfFunctions, header->NumberOfFunctions);
                const auto *names = Rva<DWORD>(header->AddressOfNames, header->NumberOfNames);
                const auto *ordinals = Rva<WORD>(header->AddressOfNameOrdinals, header->NumberOfNames);
                if (functions == nullptr || (header->NumberOfNames != 0u && (names == nullptr || ordinals == nullptr)))
                    return Fail(error, "RUNTIME_PE_EXPORT_INVALID", "Engine export table is truncated");
                for (u32 index = 0u; index < header->NumberOfFunctions; ++index)
                    if (functions[index] != 0u) exports.insert("#" + std::to_string(static_cast<u64>(header->Base) + index));
                for (u32 index = 0u; index < header->NumberOfNames; ++index)
                {
                    String name;
                    if (ordinals[index] >= header->NumberOfFunctions || !Text(names[index], name) || name.empty())
                        return Fail(error, "RUNTIME_PE_EXPORT_INVALID", "Engine named export is invalid");
                    if (functions[ordinals[index]] != 0u) exports.insert(std::move(name));
                }
                return true;
            }

        private:
            Vector<unsigned char> _bytes;
            IMAGE_OPTIONAL_HEADER64 _optional{};
            Vector<IMAGE_SECTION_HEADER> _sections;
        };

        bool MatchIdentity(const JsonValue &identity, const char *component, String &error)
        {
            if (!identity.IsObject() || !identity.HasMember("schema") || !identity["schema"].IsUint() || identity["schema"].GetUint() != 1u ||
                JsonString(identity, "component") != component)
                return Fail(error, "RUNTIME_IDENTITY_INVALID", component);
            for (const char *field : {"productVersion", "architecture", "configuration", "compiler", "buildOptions", "buildId"})
                if (JsonString(identity, field).empty()) return Fail(error, "RUNTIME_IDENTITY_INVALID", String(component) + "." + field);
            return true;
        }
    }

    String RuntimeSuiteReader::Sha256File(const WString &path, u64 *size)
    {
        if (size != nullptr) *size = 0u;
        std::ifstream input(fs::path(path), std::ios::binary);
        if (!input) return {};
        Sha256 hash;
        Vector<char> buffer(1024u * 1024u);
        u64 total = 0u;
        while (input)
        {
            input.read(buffer.data(), buffer.size());
            const auto count = input.gcount();
            if (count > 0 && !hash.Update(buffer.data(), static_cast<size_t>(count))) return {};
            total += static_cast<u64>(count);
        }
        if (!input.eof()) return {};
        String digest = hash.Finish();
        if (!digest.empty() && size != nullptr) *size = total;
        return digest;
    }

    bool RuntimeSuiteReader::ReadIdentity(const WString &path, String &identity_json, String &error)
    {
        identity_json.clear();
        std::error_code path_error;
        const auto identity_path = fs::absolute(fs::path(path), path_error).lexically_normal();
        if (path_error) return Fail(error, "RUNTIME_IDENTITY_UNREADABLE", ToChar(path));
        const HMODULE module = LoadLibraryExW(identity_path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (module == nullptr)
            return Fail(error, "RUNTIME_IDENTITY_UNREADABLE", ToChar(path));
        const HRSRC resource = FindResourceW(module, L"AILU_BUILD_IDENTITY", RT_RCDATA);
        const DWORD size = resource != nullptr ? SizeofResource(module, resource) : 0u;
        const HGLOBAL handle = resource != nullptr ? LoadResource(module, resource) : nullptr;
        const void *bytes = handle != nullptr ? LockResource(handle) : nullptr;
        String text;
        if (bytes != nullptr && size > 0u && size <= 1024u * 1024u)
            text.assign(static_cast<const char *>(bytes), size);
        FreeLibrary(module);
        while (!text.empty() && text.back() == '\0') text.pop_back();
        if (text.empty())
            return Fail(error, "RUNTIME_SUITE_PROVENANCE_UNKNOWN", ToChar(path) + " has no embedded build identity; rebuild package_player");
        JsonDocument document;
        if (!ParseJson(text, document) || (identity_json = Canonical(document)).empty())
            return Fail(error, "RUNTIME_IDENTITY_INVALID", ToChar(path));
        return true;
    }

    bool RuntimeSuiteReader::InspectEngineImports(const WString &player, const WString &engine, Vector<String> &missing, String &error)
    {
        missing.clear();
        error.clear();
        const auto with_paths = [&error, &player, &engine]()
        {
            error += "\nPlayer: " + ToChar(player) + "\nEngine: " + ToChar(engine);
            return false;
        };
        PeImage player_image;
        PeImage engine_image;
        if (!player_image.Load(player, false, error) || !engine_image.Load(engine, true, error)) return with_paths();
        Vector<String> imports;
        std::set<String> exports;
        if (!player_image.Imports(fs::path(engine).filename().string(), imports, error) || !engine_image.Exports(exports, error)) return with_paths();
        for (const auto &symbol : imports)
            if (!exports.contains(symbol)) missing.push_back(symbol);
        if (!missing.empty())
        {
            String detail = "Engine is missing " + std::to_string(missing.size()) + " required Player imports";
            for (const auto &symbol : missing) detail += "\n" + symbol;
            Fail(error, "RUNTIME_ENGINE_IMPORTS_MISSING", detail);
            return with_paths();
        }
        return true;
    }

    bool RuntimeSuiteReader::ValidatePair(const WString &player, const WString &engine, String &player_identity, String &engine_identity, String &error)
    {
        Vector<String> missing;
        if (!InspectEngineImports(player, engine, missing, error) || !ReadIdentity(player, player_identity, error) ||
            !ReadIdentity(engine, engine_identity, error)) return false;
        JsonDocument player_document;
        JsonDocument engine_document;
        if (!ParseJson(player_identity, player_document) || !ParseJson(engine_identity, engine_document) ||
            !MatchIdentity(player_document, "Player", error) || !MatchIdentity(engine_document, "Engine", error)) return false;
        const String configuration = JsonString(player_document, "configuration");
        if (configuration != "Debug" && configuration != "Release" && configuration != "RelWithDebInfo" && configuration != "MinSizeRel")
            return Fail(error, "RUNTIME_CONFIGURATION_INVALID", configuration);
        const String expected_name = configuration == "Debug" ? "Engine_d.dll" : "Engine.dll";
        if (Lower(fs::path(engine).filename().string()) != Lower(expected_name))
            return Fail(error, "RUNTIME_ENGINE_NAME_MISMATCH", "Expected " + expected_name + " for " + configuration);
        if (!player_document.HasMember("requiredEngine") || !player_document["requiredEngine"].IsObject())
            return Fail(error, "RUNTIME_SUITE_PROVENANCE_UNKNOWN", "Player has no requiredEngine binding; rebuild package_player");
        const auto &required = player_document["requiredEngine"];
        for (const char *field : {"productVersion", "configuration", "architecture", "compiler", "buildOptions"})
        {
            const String expected = JsonString(required, field);
            if (expected.empty() || expected != JsonString(engine_document, field) || expected != JsonString(player_document, field))
                return Fail(error, "RUNTIME_COMPONENT_MISMATCH", String("Player.requiredEngine.") + field + " differs from actual Engine or Player");
        }
        const String expected_hash = JsonString(required, "binarySha256");
        if (!IsHash(expected_hash))
            return Fail(error, "RUNTIME_SUITE_PROVENANCE_UNKNOWN", "Player lacks a linked Engine SHA256; rebuild the official package_player target");
        if (Sha256File(engine) != expected_hash)
            return Fail(error, "RUNTIME_ENGINE_BINDING_MISMATCH", "Selected Engine bytes differ from Player's linked Engine SHA256: " + ToChar(engine));
        return true;
    }

    bool RuntimeSuiteProducer::Seal(const WString &suite_root, const String &player_name, const String &engine_name, String &error)
    {
        error.clear();
        if (player_name != "Player.exe" || (engine_name != "Engine_d.dll" && engine_name != "Engine.dll"))
            return Fail(error, "RUNTIME_SUITE_PATH_INVALID", "Official runtime filenames are required");
        RuntimeSuite suite;
        suite._player_path = player_name;
        suite._engine_path = engine_name;
        const fs::path root(suite_root);
        fs::path player;
        fs::path engine;
        if (!SafeFile(root, player_name, player, error) || !SafeFile(root, engine_name, engine, error) ||
            !RuntimeSuiteReader::ValidatePair(player.wstring(), engine.wstring(), suite._player_identity, suite._engine_identity, error)) return false;
        JsonDocument identity;
        if (!ParseJson(suite._player_identity, identity)) return Fail(error, "RUNTIME_IDENTITY_INVALID", player_name);
        suite._configuration = JsonString(identity, "configuration");
        suite._files = RequiredFiles(engine_name);
        for (auto &file : suite._files)
        {
            fs::path path;
            if (!SafeFile(root, file._path, path, error)) return false;
            if (file._role == "dependency")
            {
                PeImage image;
                if (!image.Load(path.wstring(), true, error)) return false;
            }
            file._sha256 = RuntimeSuiteReader::Sha256File(path.wstring(), &file._size);
            if (file._sha256.empty() || file._size == 0u)
                return Fail(error, "RUNTIME_SUITE_HASH_FAILED", ToChar(path.wstring()));
        }
        suite._suite_id = HashText(SuiteJson(suite, false));
        if (suite._suite_id.empty()) return Fail(error, "RUNTIME_SUITE_HASH_FAILED", "suite metadata");
        const fs::path path = root / L"RuntimeSuite.json";
        const String text = SuiteJson(suite, true) + "\n";
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.flush();
        if (!output.good()) return Fail(error, "RUNTIME_SUITE_WRITE_FAILED", ToChar(path.wstring()));
        output.close();
        if (!output.good()) return Fail(error, "RUNTIME_SUITE_WRITE_FAILED", ToChar(path.wstring()));
        return true;
    }

    bool RuntimeSuiteReader::Load(const WString &record_path, RuntimeSuite &suite, String &error)
    {
        error.clear();
        std::error_code ec;
        const fs::path record = fs::absolute(fs::path(record_path), ec).lexically_normal();
        if (ec) return Fail(error, "RUNTIME_SUITE_PATH_INVALID", ToChar(record_path));
        const fs::path root = record.parent_path();
        if (!fs::is_regular_file(record, ec) || ec)
            return Fail(error, "RUNTIME_SUITE_PROVENANCE_UNKNOWN", ToChar(record_path) + " is missing; rebuild the official package_player target");
        fs::path checked_record;
        if (!SafeFile(root, record.filename().string(), checked_record, error)) return false;
        const auto length = fs::file_size(record, ec);
        if (ec || length == 0u || length > 4u * 1024u * 1024u)
            return Fail(error, "RUNTIME_SUITE_RECORD_INVALID", ToChar(record_path));
        std::ifstream input(record, std::ios::binary);
        String text(static_cast<size_t>(length), '\0');
        if (!input.read(text.data(), static_cast<std::streamsize>(text.size())))
            return Fail(error, "RUNTIME_SUITE_RECORD_INVALID", ToChar(record_path));
        JsonDocument document;
        if (!ParseJson(text, document) || Canonical(document).empty() || !document.HasMember("schema") || !document["schema"].IsUint() ||
            document["schema"].GetUint() != 1u || JsonString(document, "producer") != "ailu-cmake-targets-v1")
            return Fail(error, "RUNTIME_SUITE_RECORD_INVALID", ToChar(record_path));
        RuntimeSuite candidate;
        candidate._suite_id = JsonString(document, "suiteId");
        candidate._configuration = JsonString(document, "configuration");
        candidate._player_path = JsonString(document, "player");
        candidate._engine_path = JsonString(document, "engine");
        if (!IsHash(candidate._suite_id) || candidate._player_path != "Player.exe" ||
            (candidate._engine_path != "Engine_d.dll" && candidate._engine_path != "Engine.dll") ||
            !document.HasMember("files") || !document["files"].IsArray() || !document.HasMember("playerIdentity") ||
            !document["playerIdentity"].IsObject() || !document.HasMember("engineIdentity") || !document["engineIdentity"].IsObject())
            return Fail(error, "RUNTIME_SUITE_RECORD_INVALID", ToChar(record_path));
        candidate._player_identity = Canonical(document["playerIdentity"]);
        candidate._engine_identity = Canonical(document["engineIdentity"]);
        const auto required_files = RequiredFiles(candidate._engine_path);
        if (document["files"].Size() != required_files.size())
            return Fail(error, "RUNTIME_SUITE_RECORD_INVALID", "Expected the complete eight-file runtime suite");
        for (const auto &value : document["files"].GetArray())
        {
            if (!value.IsObject() || !value.HasMember("size") || !value["size"].IsUint64())
                return Fail(error, "RUNTIME_SUITE_RECORD_INVALID", "Invalid file record");
            candidate._files.push_back({JsonString(value, "path"), JsonString(value, "role"), JsonString(value, "sha256"), value["size"].GetUint64()});
        }
        std::sort(candidate._files.begin(), candidate._files.end(), [](const auto &left, const auto &right) { return left._path < right._path; });
        for (size_t index = 0u; index < required_files.size(); ++index)
        {
            const auto &file = candidate._files[index];
            if (file._path != required_files[index]._path || file._role != required_files[index]._role || !IsHash(file._sha256) || file._size == 0u)
                return Fail(error, "RUNTIME_SUITE_RECORD_INVALID", "Missing, duplicate or unexpected file/role: " + file._path);
        }
        if (HashText(SuiteJson(candidate, false)) != candidate._suite_id)
            return Fail(error, "RUNTIME_SUITE_RECORD_HASH_MISMATCH", ToChar(record_path));
        for (const auto &file : candidate._files)
        {
            fs::path path;
            if (!SafeFile(root, file._path, path, error)) return false;
            u64 size = 0u;
            const String hash = Sha256File(path.wstring(), &size);
            if (hash != file._sha256 || size != file._size)
                return Fail(error, "RUNTIME_SUITE_FILE_HASH_MISMATCH", ToChar(path.wstring()));
            if (file._role == "dependency")
            {
                PeImage image;
                if (!image.Load(path.wstring(), true, error)) return false;
            }
        }
        String player_identity;
        String engine_identity;
        if (!ValidatePair((root / ToWChar(candidate._player_path)).wstring(), (root / ToWChar(candidate._engine_path)).wstring(),
                          player_identity, engine_identity, error)) return false;
        JsonDocument actual_player;
        if (!ParseJson(player_identity, actual_player) || candidate._configuration != JsonString(actual_player, "configuration") ||
            candidate._player_identity != player_identity || candidate._engine_identity != engine_identity)
            return Fail(error, "RUNTIME_SUITE_IDENTITY_MISMATCH", "Suite identities differ from the actual binary resources");
        suite = std::move(candidate);
        return true;
    }
}
