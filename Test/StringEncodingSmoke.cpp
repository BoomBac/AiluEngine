#include "Framework/Common/StringConversion.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Core/StringEncoding.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>

namespace
{
    int s_failures = 0;

    void Expect(bool condition, const char *case_id, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << case_id << ": " << message << '\n';
            ++s_failures;
        }
    }

    Ailu::String FromUtf8Literal(const char8_t *literal)
    {
        const size_t length = std::char_traits<char8_t>::length(literal);
        return Ailu::String(reinterpret_cast<const char *>(literal), length);
    }

    void ExpectRoundTrip(const Ailu::String &utf8, const char *case_id)
    {
        Ailu::WString wide = L"stale";
        Ailu::EStringConversionError error = Ailu::EStringConversionError::kPlatformFailure;
        const bool to_wide = Ailu::Utf8ToWide(utf8, wide, &error);
        Expect(to_wide && error == Ailu::EStringConversionError::kNone, case_id, "UTF-8 to UTF-16 succeeds");

        Ailu::String round_trip = "stale";
        error = Ailu::EStringConversionError::kPlatformFailure;
        const bool to_utf8 = Ailu::WideToUtf8(wide, round_trip, &error);
        Expect(to_utf8 && error == Ailu::EStringConversionError::kNone && round_trip == utf8, case_id,
               "UTF-16 to UTF-8 round trip succeeds");
    }

    void ExpectInvalidUtf8(const Ailu::String &utf8)
    {
        Ailu::WString wide = L"stale";
        Ailu::EStringConversionError error = Ailu::EStringConversionError::kNone;
        const bool converted = Ailu::Utf8ToWide(utf8, wide, &error);
        Expect(!converted && wide.empty() && error == Ailu::EStringConversionError::kInvalidSequence, "ENC-07",
               "invalid UTF-8 fails without partial output");
    }

    void ExpectInvalidUtf16(const Ailu::WString &wide)
    {
        Ailu::String utf8 = "stale";
        Ailu::EStringConversionError error = Ailu::EStringConversionError::kNone;
        const bool converted = Ailu::WideToUtf8(wide, utf8, &error);
        Expect(!converted && utf8.empty() && error == Ailu::EStringConversionError::kInvalidSequence, "ENC-08",
               "invalid UTF-16 fails without partial output");
    }
}

int main()
{
    using namespace Ailu;
    namespace fs = std::filesystem;

    const String ascii_text = FromUtf8Literal(u8"Hello");
    const String bmp_text = FromUtf8Literal(u8"中文-日本語");
    const String emoji_text = FromUtf8Literal(u8"😀");
    ExpectRoundTrip(ascii_text, "ENC-01");
    ExpectRoundTrip(bmp_text, "ENC-02");
    ExpectRoundTrip(emoji_text, "ENC-03");

    WString empty_wide = L"stale";
    String empty_utf8 = "stale";
    EStringConversionError empty_error = EStringConversionError::kPlatformFailure;
    Expect(Utf8ToWide({}, empty_wide, &empty_error) && empty_wide.empty() &&
               empty_error == EStringConversionError::kNone,
           "ENC-04", "empty UTF-8 view succeeds");
    empty_error = EStringConversionError::kPlatformFailure;
    Expect(WideToUtf8({}, empty_utf8, &empty_error) && empty_utf8.empty() &&
               empty_error == EStringConversionError::kNone,
           "ENC-04", "empty UTF-16 view succeeds");

    const String embedded_nul_utf8("a\0b", 3);
    WString embedded_nul_wide;
    Expect(Utf8ToWide(embedded_nul_utf8, embedded_nul_wide) && embedded_nul_wide.size() == 3 &&
               embedded_nul_wide[0] == L'a' && embedded_nul_wide[1] == L'\0' && embedded_nul_wide[2] == L'b',
           "ENC-05", "embedded NUL is preserved by explicit-length conversion");
    String embedded_nul_round_trip;
    Expect(WideToUtf8(embedded_nul_wide, embedded_nul_round_trip) && embedded_nul_round_trip == embedded_nul_utf8,
           "ENC-05", "embedded NUL round trips");

    const String bounded_backing = "prefix/" + bmp_text + "/suffix";
    const StringView bounded_utf8(bounded_backing.data() + 7, bmp_text.size());
    WString bounded_wide;
    String bounded_round_trip;
    Expect(Utf8ToWide(bounded_utf8, bounded_wide) && WideToUtf8(bounded_wide, bounded_round_trip) &&
               bounded_round_trip == bmp_text,
           "ENC-06", "non-zero-terminated UTF-8 subview uses its exact length");

    ExpectInvalidUtf8("\xF0\x28\x8C\xBC");
    ExpectInvalidUtf8("\xC0\xAF");
    ExpectInvalidUtf8("\x80");
    ExpectInvalidUtf8("\xED\xA0\x80");

    ExpectInvalidUtf16(WString(1, static_cast<wchar_t>(0xD800)));
    ExpectInvalidUtf16(WString(1, static_cast<wchar_t>(0xDC00)));

    const size_t oversized_length = static_cast<size_t>(std::numeric_limits<int>::max()) + 1;
    const StringView oversized_utf8(reinterpret_cast<const char *>(static_cast<uintptr_t>(1)), oversized_length);
    WString oversized_wide = L"stale";
    EStringConversionError oversized_error = EStringConversionError::kNone;
    Expect(!Utf8ToWide(oversized_utf8, oversized_wide, &oversized_error) && oversized_wide.empty() &&
               oversized_error == EStringConversionError::kInputTooLarge,
           "ENC-09", "UTF-8 input length is checked before Win32 conversion");
    const WStringView oversized_wide_view(reinterpret_cast<const wchar_t *>(static_cast<uintptr_t>(1)),
                                          oversized_length);
    String oversized_utf8_result = "stale";
    oversized_error = EStringConversionError::kNone;
    Expect(!WideToUtf8(oversized_wide_view, oversized_utf8_result, &oversized_error) &&
               oversized_utf8_result.empty() && oversized_error == EStringConversionError::kInputTooLarge,
           "ENC-09", "UTF-16 input length is checked before Win32 conversion");

    Expect(ToChar(ToWChar(emoji_text)) == emoji_text, "ENC-10", "legacy conversion wrappers remain compatible");

    const String kUtf8Text = "ASCII-\xE4\xB8\xAD\xE6\x96\x87-\xE6\x97\xa5\xE6\x9c\xac-\xF0\x9F\x98\x80";
    const String kUtf8FileName = "\xE4\xB8\xAD\xE6\x96\x87_\xE6\x97\xa5\xE6\x9c\xac_\xF0\x9F\x98\x80.txt";
    const WString wide_text = ToWChar(kUtf8Text);

    Expect(ToChar(wide_text) == kUtf8Text, "AUD-02", "UTF-8 and UTF-16 round trip");
    Expect(ToWChar(String{}).empty() && ToChar(WString{}).empty(), "AUD-02", "empty conversion");

    const String invalid_utf8 = "\xF0\x28\x8C\xBC";
    const WString invalid_result = ToWChar(invalid_utf8);
    std::cerr << "AUD-02: invalid_utf8_result=" << (invalid_result.empty() ? "empty" : "non_empty") << '\n';

    const String embedded_nul("a\0b", 3);
    const WString embedded_nul_result = ToWChar(embedded_nul);
    std::cerr << "AUD-02: embedded_nul_input_bytes=" << embedded_nul.size()
              << " converted_units=" << embedded_nul_result.size() << " (current c_str boundary)\n";

    const String asset_uri = "project://Textures/" + kUtf8FileName;
    const String normalized_asset_uri = AssetSystem::NormalizeAssetPath(asset_uri, EAssetDomain::kProject);
    Expect(normalized_asset_uri == asset_uri, "AUD-03", "logical asset URI remains UTF-8 stable");
    std::cerr << "AUD-03: uri=" << asset_uri << '\n';

    std::error_code error;
    const fs::path fixture_root = fs::temp_directory_path() /
                                  (L"AiluEngine_StringEncodingSmoke_" + std::to_wstring(GetCurrentProcessId()) +
                                   L"_" + std::to_wstring(GetTickCount64()));
    fs::create_directories(fixture_root, error);
    Expect(!error, "AUD-04", "create isolated fixture directory");

    const fs::path fixture_path = fixture_root / ToWChar(kUtf8FileName);
    std::ofstream out_file(fixture_path, std::ios::binary);
    out_file.write(kUtf8Text.data(), static_cast<std::streamsize>(kUtf8Text.size()));
    const bool write_ok = out_file.good();
    out_file.close();
    std::ifstream in_file(fixture_path, std::ios::binary);
    const bool read_open = in_file.good();
    const String read_text((std::istreambuf_iterator<char>(in_file)), std::istreambuf_iterator<char>());
    in_file.close();
    Expect(write_ok && read_open && read_text == kUtf8Text, "AUD-04",
           "native Path Unicode filename and UTF-8 file content round trip");
    const WString fixture_file = fixture_path.wstring();
    std::cerr << "AUD-04: fixture_file=" << ToChar(fixture_file) << '\n';

    const StringView bounded_path("prefix/asset.txt", 16);
    Expect(PathUtils::GetFileName(bounded_path, false) == "asset", "AUD-04", "bounded string_view filename");

    const WString unc_path = L"//server/share/dir/asset.txt";
    const WString formatted_unc_path = PathUtils::FormatFilePath(unc_path);
    std::cerr << "AUD-04: formatted_unc_path=" << ToChar(formatted_unc_path)
              << " (baseline normalization requires M2 review)\n";

    std::error_code cleanup_error;
    fs::remove_all(fixture_root, cleanup_error);
    Expect(!cleanup_error, "AUD-04", "remove isolated fixture directory");

    if (s_failures == 0)
    {
        std::cerr << "AUD-01: environment recorded by ExecPlan\n";
        std::cerr << "AUD-03: fixture values are isolated from user assets\n";
        std::cerr << "AUD-05: standalone smoke completed\n";
        std::cerr << "AUD-06: migration ownership recorded by ExecPlan\n";
        std::cerr << "StringEncodingSmoke: PASS\n";
        return 0;
    }

    std::cerr << "StringEncodingSmoke: " << s_failures << " failure(s)\n";
    return 1;
}
