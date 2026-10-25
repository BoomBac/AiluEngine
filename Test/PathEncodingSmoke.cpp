#include "Framework/Common/FileManager.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/FileWatcher.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>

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
}

int main()
{
    using namespace Ailu;

    Expect(PathUtils::IsLogicalAssetUri("engine://Shaders/default.hlsl"), "PATH-09", "engine URI scheme");
    Expect(PathUtils::IsLogicalAssetUri("editor://Icons/中文.png"), "PATH-09", "editor URI scheme");
    Expect(PathUtils::IsLogicalAssetUri("project://Textures/😀.png"), "PATH-09", "project URI scheme");

    Expect(!PathUtils::IsLogicalAssetUri("ENGINE://Shaders/default.hlsl"), "PATH-09",
           "logical URI scheme matching remains case-sensitive");
    Expect(!PathUtils::IsLogicalAssetUri("project:/Textures/asset.png"), "PATH-09", "single slash is not a URI");
    Expect(!PathUtils::IsLogicalAssetUri("C:/Project/Textures/asset.png"), "PATH-09",
           "native drive path is not a logical URI");
    Expect(!PathUtils::IsLogicalAssetUri("//server/share/Textures/asset.png"), "PATH-09",
           "UNC path is not a logical URI");

    const Path native_path = Path(L"C:\\Project\\Textures\\中文_😀.png");
    Expect(native_path.is_absolute(), "PATH-01", "native Path remains an explicit filesystem path");
    Expect(PathUtils::IsSystemPath(Path(L"C:\\Project")), "PATH-06", "drive-absolute Path is a system path");
    Expect(!PathUtils::IsSystemPath(Path(L"C:Project")), "PATH-06", "drive-relative Path is not absolute");
    Expect(PathUtils::IsSystemPath(Path(L"//server/share/asset.txt")), "PATH-04", "UNC Path is absolute");

    const String utf8_path = FromUtf8Literal(u8"Assets/中文_😀.png");
    Path converted_path = Path(L"stale");
    Expect(PathUtils::TryPathFromUtf8(utf8_path, converted_path), "PATH-01", "UTF-8 path conversion succeeds");
    String round_trip_path = "stale";
    Expect(PathUtils::TryPathToUtf8(converted_path, round_trip_path) && round_trip_path == utf8_path, "PATH-01",
           "native Path converts back to the same UTF-8 bytes");

    const String invalid_utf8_path("Assets/\xF0\x28\x8C\xBC.png");
    converted_path = Path(L"stale");
    Expect(!PathUtils::TryPathFromUtf8(invalid_utf8_path, converted_path) && converted_path.empty(), "PATH-02",
           "invalid UTF-8 path is rejected without output");

    const String embedded_nul_path("Assets/a\0b.png", sizeof("Assets/a\0b.png") - 1);
    converted_path = Path(L"stale");
    Expect(!PathUtils::TryPathFromUtf8(embedded_nul_path, converted_path) && converted_path.empty(), "PATH-02",
           "embedded NUL path is rejected without output");

    const WString unc_path = L"\\\\server\\share\\dir\\asset.txt";
    Expect(PathUtils::FormatFilePath(unc_path) == L"//server/share/dir/asset.txt", "PATH-04",
           "UNC root keeps its two leading separators");
    const WString device_path = L"\\\\?\\C:\\dir\\asset.txt";
    Expect(PathUtils::FormatFilePath(device_path) == L"//?/C:/dir/asset.txt", "PATH-05",
           "device namespace keeps its UNC-like prefix");
    Expect(PathUtils::FormatFilePath(L"C:\\dir\\asset.txt") == L"C:/dir/asset.txt", "PATH-06",
           "drive path separators normalize without changing the root");

    const String bounded_backing = "dir.with.dot/file.ext";
    const StringView bounded_view(bounded_backing.data(), bounded_backing.size());
    Expect(PathUtils::GetFileName(bounded_view, false) == "file" &&
               PathUtils::GetFileName(bounded_view, true) == "file.ext",
           "PATH-07", "bounded filename view does not read past its end");
    Expect(PathUtils::GetFileName("dir.with.dot/.hidden", false) == ".hidden" &&
               PathUtils::GetFileName("dir.with.dot/file", false) == "file" &&
               PathUtils::GetFileName("dir.with.dot/", false).empty(),
           "PATH-08", "filename and extension rules ignore parent directory dots");

    String normalized_uri;
    Expect(PathUtils::NormalizeLogicalAssetUri("project://Textures/./中文/../😀.png", normalized_uri) &&
               normalized_uri == "project://Textures/😀.png",
           "PATH-09", "logical URI normalizes segments without constructing a native Path");
    Expect(!PathUtils::NormalizeLogicalAssetUri("project://../../escape", normalized_uri) && normalized_uri.empty(),
           "PATH-10", "logical URI cannot escape its root");
    Expect(!PathUtils::NormalizeLogicalAssetUri("assets://Textures/file.png", normalized_uri), "PATH-10",
           "unknown URI scheme is rejected");

    namespace fs = std::filesystem;
    const auto unique_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const Path fixture_root = fs::temp_directory_path() /
                              (L"AiluEngine_PathEncodingSmoke_" + std::to_wstring(unique_id));
    std::cerr << "PATH-03: create directory\n";
    FileManager::CreateDirectory(fixture_root);
    FileWatchService watcher;
    watcher.AddDirectory(fixture_root);
    watcher.Snapshot();
    Path unicode_name;
    const String utf8_name = FromUtf8Literal(u8"中文_日本_😀.txt");
    const bool name_converted = PathUtils::TryPathFromUtf8(utf8_name, unicode_name);
    const Path unicode_file = fixture_root / unicode_name;
    const String file_content = FromUtf8Literal(u8"UTF-8 内容 😀\n");
    std::cerr << "PATH-03: write file\n";
    Expect(name_converted && FileManager::WriteFile(unicode_file, false, file_content) &&
               FileManager::Exist(unicode_file),
           "PATH-03", "native Path Unicode filename write succeeds");
    const WString normalized_unicode_file = PathUtils::FormatFilePath(unicode_file.wstring());
    const auto added_events = watcher.PollChanges();
    const auto added_it = std::find_if(added_events.begin(), added_events.end(), [&](const FileChangeEvent &event) {
        return event._type == FileChangeType::kAdded && event._path == normalized_unicode_file;
    });
    Expect(added_it != added_events.end(), "PATH-11", "watcher reports a Unicode file addition");

    String read_content;
    std::cerr << "PATH-03: read file\n";
    Expect(FileManager::ReadFile(unicode_file, read_content) && read_content == file_content, "PATH-03",
           "native Path UTF-8 file content round trips byte-for-byte");
    const String modified_content = file_content + "modified\n";
    Expect(FileManager::WriteFile(unicode_file, false, modified_content), "PATH-11",
           "native Path modification succeeds");
    fs::last_write_time(unicode_file, fs::last_write_time(unicode_file) + std::chrono::seconds(1));
    const auto modified_events = watcher.PollChanges();
    const auto modified_it = std::find_if(modified_events.begin(), modified_events.end(),
                                           [&](const FileChangeEvent &event) {
                                               return event._type == FileChangeType::kModified &&
                                                      event._path == normalized_unicode_file;
                                           });
    Expect(modified_it != modified_events.end(), "PATH-11", "watcher reports a Unicode file modification");

    const Path copied_file = fixture_root / L"copy.txt";
    String copied_content;
    std::cerr << "PATH-03: copy file\n";
    Expect(FileManager::CopyFile(unicode_file, copied_file) && FileManager::ReadFile(copied_file, copied_content) &&
               copied_content == modified_content,
           "PATH-03", "native Path copy preserves file content");
    watcher.PollChanges();
    const Path legacy_file = fixture_root / L"旧接口.txt";
    String legacy_content;
    Expect(FileManager::WriteFile(legacy_file, false, file_content) &&
               FileManager::ReadFile(legacy_file, legacy_content) && legacy_content == file_content,
           "PATH-12", "native Path FileManager preserves Unicode");
    watcher.PollChanges();
    Expect(FileManager::Exist(unicode_file), "PATH-12", "native Path existence check preserves Unicode");
    const Path renamed_file = fixture_root / L"改名.txt";
    fs::rename(unicode_file, renamed_file);
    const WString normalized_renamed_file = PathUtils::FormatFilePath(renamed_file.wstring());
    const auto renamed_events = watcher.PollChanges();
    const auto renamed_it = std::find_if(renamed_events.begin(), renamed_events.end(),
                                         [&](const FileChangeEvent &event) {
                                             return event._type == FileChangeType::kRenamed &&
                                                    event._path == normalized_renamed_file &&
                                                    event._old_path == normalized_unicode_file;
                                         });
    Expect(renamed_it != renamed_events.end(), "PATH-11", "watcher reports a Unicode file rename");

    fs::remove(renamed_file);
    const auto removed_events = watcher.PollChanges();
    const auto removed_it = std::find_if(removed_events.begin(), removed_events.end(),
                                         [&](const FileChangeEvent &event) {
                                             return event._type == FileChangeType::kRemoved &&
                                                    event._path == normalized_renamed_file;
                                         });
    Expect(removed_it != removed_events.end(), "PATH-11", "watcher reports a Unicode file removal");

    FileChangeDispatcher dispatcher;
    int path_dispatch_count = 0;
    int extension_dispatch_count = 0;
    dispatcher.RegisterPathHandler(renamed_file.wstring(), [&](const FileChangeEvent &event) {
        path_dispatch_count += event._path == normalized_renamed_file ? 1 : 0;
    });
    dispatcher.RegisterExtensionHandler(L".TXT", [&](const FileChangeEvent &event) {
        extension_dispatch_count += event._path == normalized_renamed_file ? 1 : 0;
    });
    dispatcher.Dispatch(FileChangeEvent{FileChangeType::kModified, normalized_renamed_file, L""});
    Expect(path_dispatch_count == 1 && extension_dispatch_count == 1, "PATH-11",
           "native Path dispatcher keys match native watcher paths");

    std::cerr << "PATH-03: cleanup\n";
    FileManager::DeleteDirectory(fixture_root);
    Expect(!fs::exists(fixture_root), "PATH-03", "isolated Unicode fixture is removed");

    if (s_failures == 0)
    {
        std::cerr << "PathEncodingSmoke: PASS\n";
        return 0;
    }

    std::cerr << "PathEncodingSmoke: " << s_failures << " failure(s)\n";
    return 1;
}
