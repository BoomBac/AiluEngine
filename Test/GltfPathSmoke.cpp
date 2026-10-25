#include "Framework/Common/FileManager.h"
#include "Framework/Common/Path.h"
#include "Framework/Parser/GltfParser.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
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

    void WriteGltf(const Ailu::Path &path, const Ailu::String &buffer_uri)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "{\"asset\":{\"version\":\"2.0\"},"
                "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],"
                "\"nodes\":[{\"name\":\"三角形😀\",\"mesh\":0}],"
                "\"meshes\":[{\"name\":\"中文网格\",\"primitives\":[{"
                "\"attributes\":{\"POSITION\":0},\"indices\":1,\"mode\":4}]}],"
                "\"buffers\":[{\"uri\":\"" << buffer_uri << "\",\"byteLength\":42}],"
                "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
                "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6}],"
                "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
                "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
    }
}

int main()
{
    namespace fs = std::filesystem;
    using namespace Ailu;

    const auto unique_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const Path fixture_root = fs::temp_directory_path() /
                              (L"AiluEngine_GltfPath_中文_😀_" + std::to_wstring(unique_id));
    const Path valid_root = fixture_root / L"有效目录";
    const Path valid_gltf = valid_root / L"场景😀.gltf";
    const Path valid_buffer = valid_root / L"数据_日本😀.bin";
    fs::create_directories(valid_root);

    Vector<u8> buffer(42u, 0u);
    const f32 positions[] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const u16 indices[] = {0u, 1u, 2u};
    std::memcpy(buffer.data(), positions, sizeof(positions));
    std::memcpy(buffer.data() + sizeof(positions), indices, sizeof(indices));
    Expect(FileManager::WriteFile(valid_buffer, false, buffer.data(), buffer.size()), "IMP-05",
           "Unicode glTF buffer can be written through native Path");
    WriteGltf(valid_gltf, FromUtf8Literal(u8"数据_日本😀.bin"));

    Path resolved_buffer;
    Expect(GltfParser::TryResolveExternalDependencyPath(valid_gltf.wstring(), FromUtf8Literal(u8"数据_日本😀.bin"),
                                                        resolved_buffer) &&
               resolved_buffer == valid_buffer,
           "IMP-05", "glTF UTF-8 URI resolves to the expected native Unicode buffer path");
    auto [resolved_data, resolved_size] = FileManager::ReadFile(resolved_buffer);
    Expect(resolved_data != nullptr && resolved_size == buffer.size() &&
               std::memcmp(resolved_data, buffer.data(), buffer.size()) == 0,
           "IMP-05", "resolved glTF buffer is readable byte-for-byte through native Path");
    AL_FREE(resolved_data);

    const auto uris = GltfParser::CollectExternalDependencyUris(valid_gltf.wstring());
    Expect(uris.size() == 1u && uris.front() == FromUtf8Literal(u8"数据_日本😀.bin"), "IMP-05",
           "glTF external dependency URI remains UTF-8 and unmodified");

    const Path escape_gltf = valid_root / L"越界.gltf";
    WriteGltf(escape_gltf, FromUtf8Literal(u8"../数据_日本😀.bin"));
    Path escaped_path = valid_buffer;
    Expect(!GltfParser::TryResolveExternalDependencyPath(escape_gltf.wstring(), FromUtf8Literal(u8"../数据_日本😀.bin"),
                                                         escaped_path) &&
               escaped_path.empty(),
           "IMP-06", "glTF URI traversal beyond the import directory is rejected");

    fs::remove_all(fixture_root);
    Expect(!fs::exists(fixture_root), "IMP-05", "isolated glTF fixture is removed");

    if (s_failures == 0)
    {
        std::cerr << "GltfPathSmoke: PASS\n";
        return 0;
    }

    std::cerr << "GltfPathSmoke: " << s_failures << " failure(s)\n";
    return 1;
}
