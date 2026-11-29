#include "BuildPipeline/BuildVerification.h"

#include "Framework/Common/Utils.h"

#include <Ext/rapidjson/inc/document.h>

#include <Windows.h>
#include <cwchar>
#include <exception>
#include <filesystem>
#include <fstream>

namespace Ailu::Editor::BuildVerification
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

        String ReadString(const JsonValue &value, const char *name)
        {
            if (!value.IsObject() || !value.HasMember(name) || !value[name].IsString())
                return {};
            String result(value[name].GetString(), value[name].GetStringLength());
            return result.find('\0') == String::npos ? result : String{};
        }

        bool ReadObject(const fs::path &path, JsonDocument &document, String &error)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            const auto length = input ? input.tellg() : std::streampos(-1);
            if (length <= 0 || static_cast<u64>(length) > 4u * 1024u * 1024u)
                return Fail(error, "EDITOR_BUILD_REPORT_INVALID", "Missing or oversized metadata: " + ToChar(path.wstring()));
            String text(static_cast<size_t>(length), '\0');
            input.seekg(0);
            if (!input.read(text.data(), static_cast<std::streamsize>(text.size())))
                return Fail(error, "EDITOR_BUILD_REPORT_INVALID", "Metadata could not be read: " + ToChar(path.wstring()));
            document.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
            if (document.HasParseError() || !document.IsObject())
                return Fail(error, "EDITOR_BUILD_REPORT_INVALID", "Metadata is not a valid JSON object: " + ToChar(path.wstring()));
            return true;
        }

        bool UnaliasedPath(const fs::path &path)
        {
            fs::path current = path.root_path();
            DWORD attributes = GetFileAttributesW(current.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                return false;
            for (const auto &part : path.relative_path())
            {
                current /= part;
                attributes = GetFileAttributesW(current.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                    return false;
            }
            return true;
        }

        bool SamePath(const fs::path &left, const fs::path &right)
        {
            return _wcsicmp(left.c_str(), right.c_str()) == 0;
        }
    }

    Build::PackageVerificationResult VerifyPackage(const WString &package_directory, Build::IBuildReporter *reporter, const String &build_id)
    {
        return Build::PackageVerifier::Verify(package_directory, reporter, build_id);
    }

    bool ReadPublishedPackageReport(const WString &report_path, WString &package_path, WString &player_path, String &error)
    {
        package_path.clear();
        player_path.clear();
        error.clear();
        try
        {
            JsonDocument report;
            if (!ReadObject(fs::path(report_path), report, error))
                return false;
            if (!report.HasMember("schema") || !report["schema"].IsUint() || report["schema"].GetUint() != 1u ||
                !report.HasMember("success") || !report["success"].IsBool() || !report["success"].GetBool() ||
                !report.HasMember("exitCode") || !report["exitCode"].IsInt() || report["exitCode"].GetInt() != 0)
                return Fail(error, "EDITOR_BUILD_REPORT_INVALID", "A successful schema 1 build report is required");
            if (!report.HasMember("verification") || !report["verification"].IsObject())
                return Fail(error, "EDITOR_BUILD_REPORT_PROVENANCE_UNKNOWN", "Static verification results are missing; rebuild the package");
            const auto &verification = report["verification"];
            if (!verification.HasMember("success") || !verification["success"].IsBool() || !verification["success"].GetBool() ||
                !verification.HasMember("canceled") || !verification["canceled"].IsBool() || verification["canceled"].GetBool() ||
                ReadString(verification, "structure") != "passed" || ReadString(verification, "runtimeSuite") != "passed" ||
                ReadString(verification, "staticDependencies") != "passed" || ReadString(verification, "runtime") != "not_run")
                return Fail(error, "EDITOR_BUILD_REPORT_INVALID", "Static checks must pass and runtime must remain not_run");

            const String package_text = ReadString(report, "package");
            const String player_text = ReadString(verification, "player");
            const String suite_id = ReadString(verification, "runtimeSuiteId");
            const fs::path package = fs::path(ToWChar(package_text)).lexically_normal();
            const fs::path player = fs::path(ToWChar(player_text)).lexically_normal();
            if (package_text.empty() || player_text.empty() || suite_id.empty() || !package.is_absolute() || !player.is_absolute())
                return Fail(error, "EDITOR_BUILD_REPORT_INVALID", "Absolute package/Player paths and the runtime suite identity are required");
            std::error_code ec;
            if (!fs::is_directory(package, ec) || ec || !UnaliasedPath(package))
                return Fail(error, "EDITOR_BUILD_REPORT_PATH_INVALID", "Package directory is missing or aliased: " + package_text);

            JsonDocument record;
            const fs::path record_path = package / L"RuntimeSuite.json";
            if (!UnaliasedPath(record_path))
                return Fail(error, "EDITOR_BUILD_REPORT_PATH_INVALID", "RuntimeSuite.json is missing or aliased: " + ToChar(record_path.wstring()));
            if (!ReadObject(record_path, record, error))
                return false;
            if (!record.HasMember("schema") || !record["schema"].IsUint() || record["schema"].GetUint() != 1u ||
                ReadString(record, "producer") != "ailu-cmake-targets-v1" || ReadString(record, "suiteId") != suite_id ||
                ReadString(record, "player") != "Player.exe")
                return Fail(error, "EDITOR_BUILD_REPORT_PROVENANCE_UNKNOWN", "Report does not identify the package's declared runtime suite Player");
            const String top_level_suite_id = ReadString(report, "runtimeSuiteId");
            if (!top_level_suite_id.empty() && top_level_suite_id != suite_id)
                return Fail(error, "EDITOR_BUILD_REPORT_INVALID", "Conflicting report runtime suite identities");
            const fs::path expected_player = package / L"Player.exe";
            if (!SamePath(player, expected_player) || !fs::is_regular_file(player, ec) || ec || !UnaliasedPath(player))
                return Fail(error, "EDITOR_BUILD_REPORT_PATH_INVALID", "Report must select the package's exact declared Player.exe: " + player_text);
            package_path = package.wstring();
            player_path = player.wstring();
            return true;
        }
        catch (const std::exception &exception)
        {
            return Fail(error, "EDITOR_BUILD_REPORT_INVALID", exception.what());
        }
    }
}
