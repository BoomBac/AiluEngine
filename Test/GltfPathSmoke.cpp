#include "Render/Mesh.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/Log.h"
#include "Framework/Parser/GltfParser.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <format>
#include <iostream>

using Ailu::Render::Mesh;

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

    void CheckGeometry(const Ailu::Path &root)
    {
        using namespace Ailu;
        // An oblique source triangle independently exercises inverse-transpose normals and reflected tangents.
        const f32 positions[] = {0, 0, 0, 1, 0, 1, 0, 1, 1};
        const f32 normals[] = {-0.577350269f, -0.577350269f, 0.577350269f,
                               -0.577350269f, -0.577350269f, 0.577350269f,
                               -0.577350269f, -0.577350269f, 0.577350269f};
        const f32 uv0[] = {0, 0, 1, 0, 0, 1};
        const u16 indices[] = {0, 1, 2};
        {
            std::ofstream buffer(root / "geometry.bin", std::ios::binary);
            buffer.write(reinterpret_cast<const char *>(positions), sizeof(positions));
            buffer.write(reinterpret_cast<const char *>(normals), sizeof(normals));
            buffer.write(reinterpret_cast<const char *>(uv0), sizeof(uv0));
            buffer.write(reinterpret_cast<const char *>(indices), sizeof(indices));
        }
        for (bool mirrored : {false, true})
        {
            for (bool indexed : {false, true})
            {
                for (bool recalculate : {false, true})
                {
                    const Path path = root / "geometry.gltf";
                    {
                        std::ofstream file(path, std::ios::binary | std::ios::trunc);
                        file << R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"scale":[)"
                             << (mirrored ? -2 : 2) << R"(,3,4]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2})"
                             << (indexed ? ",\"indices\":3" : "") << R"(}]}],"buffers":[{"uri":"geometry.bin","byteLength":102}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},
{"buffer":0,"byteOffset":72,"byteLength":24},{"buffer":0,"byteOffset":96,"byteLength":6}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},
{"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}]})";
                    }
                    MeshImportSetting setting;
                    setting._is_recalculate_normals = recalculate;
                    GltfParser parser;
                    parser.Parser(path.wstring(), setting);
                    List<Ref<Mesh>> meshes;
                    parser.GetMeshes(meshes);
                    Expect(meshes.size() == 1, "GLTF-GEOMETRY", "one triangle imports without GPU initialization");
                    if (meshes.size() != 1) continue;
                    const auto &mesh = meshes.front();
                    const auto vertices = mesh->GetVertices();
                    const auto imported_normals = mesh->GetNormals();
                    const auto tangents = mesh->GetTangents();
                    const auto imported_indices = mesh->GetIndices(0);
                    Expect(vertices.size() == 3 && imported_normals.size() == 3 && tangents.size() == 3 && imported_indices.size() == 3,
                           "GLTF-GEOMETRY", "positions, normals, tangents and indices survive import");
                    if (vertices.size() != 3 || imported_normals.size() != 3 || tangents.size() != 3 || imported_indices.size() != 3) continue;
                    const Vector3f expected_normal = Normalize(Vector3f{mirrored ? 0.5f : -0.5f, -1.0f / 3.0f, -0.25f});
                    const Vector3f expected_tangent = Normalize(Vector3f{mirrored ? -2.0f : 2.0f, 0, -4});
                    const Vector3f geometric_normal = Normalize(CrossProduct(vertices[imported_indices[1]] - vertices[imported_indices[0]],
                                                                                 vertices[imported_indices[2]] - vertices[imported_indices[0]]));
                    Expect(DotProduct(geometric_normal, expected_normal) > 0.999f, "GLTF-WINDING",
                           "mirrored and ordinary triangles face the transformed source normal");
                    for (size_t index = 0; index < 3; ++index)
                    {
                        Expect(DotProduct(imported_normals[index], expected_normal) > 0.999f, "GLTF-NORMAL",
                               "supplied and recalculated normals agree after nonuniform node scale and Z reflection");
                        const Vector3f tangent = tangents[index].xyz;
                        Expect(DotProduct(tangent, expected_tangent) > 0.999f, "GLTF-TANGENT", "UV tangent follows transformed U axis");
                        const Vector3f bitangent = CrossProduct(imported_normals[index], tangent) * tangents[index].w;
                        Expect(DotProduct(bitangent, Vector3f{0, 3, -4}) > 0, "GLTF-TANGENT", "tangent handedness preserves increasing V");
                        Expect(tangents[index].w == (mirrored ? 1.0f : -1.0f), "GLTF-TANGENT", "node reflection changes tangent handedness once");
                    }
                }
            }
        }
        // Strip and fan remain explicitly unsupported; they must not accidentally enter the TRIANGLES winding loop.
        String unsupported_document;
        Expect(FileManager::ReadFile(root / "geometry.gltf", unsupported_document), "GLTF-MODE", "read known-valid geometry fixture");
        for (int mode : {5, 6})
        {
            const Path path = root / "unsupported.gltf";
            {
                std::ofstream file(path);
                String document = unsupported_document;
                const auto primitive_begin = document.find("\"primitives\":[{");
                if (primitive_begin != String::npos)
                    document.insert(primitive_begin + 15u, "\"mode\":" + std::to_string(mode) + ",");
                file << document;
            }
            GltfParser parser;
            parser.Parser(path.wstring(), MeshImportSetting{});
            List<Ref<Mesh>> meshes;
            parser.GetMeshes(meshes);
            Expect(meshes.empty(), "GLTF-MODE", "unsupported strip/fan is skipped rather than imported as a triangle list");
        }
    }
    void WriteGlb(const Ailu::Path &path, const Ailu::String &json_text, const Ailu::Vector<Ailu::u8> &bin_payload)
    {
        auto pad_size = [](size_t size) -> size_t
        {
            return (size + 3u) & ~size_t(3u);
        };
        const size_t json_padded_size = pad_size(json_text.size());
        const size_t bin_padded_size = pad_size(bin_payload.size());
        const Ailu::u32 total_length = static_cast<Ailu::u32>(12u + 8u + json_padded_size + 8u + bin_padded_size);

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        auto write_u32 = [&file](Ailu::u32 value)
        {
            file.write(reinterpret_cast<const char *>(&value), sizeof(value));
        };

        // GLB 2.0 header: magic "glTF", version 2, total byte length.
        write_u32(0x46546C67u);
        write_u32(2u);
        write_u32(total_length);

        // JSON chunk ("JSON"), padded with ASCII spaces.
        write_u32(static_cast<Ailu::u32>(json_padded_size));
        write_u32(0x4E4F534Au);
        file.write(json_text.data(), static_cast<std::streamsize>(json_text.size()));
        for (size_t i = json_text.size(); i < json_padded_size; ++i)
            file.put(' ');

        // BIN chunk ("BIN\0"), padded with zero bytes.
        write_u32(static_cast<Ailu::u32>(bin_padded_size));
        write_u32(0x004E4942u);
        if (!bin_payload.empty())
            file.write(reinterpret_cast<const char *>(bin_payload.data()), static_cast<std::streamsize>(bin_payload.size()));
        for (size_t i = bin_payload.size(); i < bin_padded_size; ++i)
            file.put('\0');
    }

    void CheckGlb(const Ailu::Path &root)
    {
        using namespace Ailu;
        const f32 positions[] = {0, 0, 0, 1, 0, 1, 0, 1, 1};
        const f32 normals[] = {-0.577350269f, -0.577350269f, 0.577350269f,
                               -0.577350269f, -0.577350269f, 0.577350269f,
                               -0.577350269f, -0.577350269f, 0.577350269f};
        const f32 uv0[] = {0, 0, 1, 0, 0, 1};
        const u16 indices[] = {0, 1, 2};

        Vector<u8> bin(102u, 0u);
        std::memcpy(bin.data() + 0u, positions, sizeof(positions));
        std::memcpy(bin.data() + 36u, normals, sizeof(normals));
        std::memcpy(bin.data() + 72u, uv0, sizeof(uv0));
        std::memcpy(bin.data() + 96u, indices, sizeof(indices));

        const String json_text =
                R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"name":"BinaryMesh","mesh":0,"scale":[2,3,4]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}],"buffers":[{"byteLength":102}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},{"buffer":0,"byteOffset":72,"byteLength":24},{"buffer":0,"byteOffset":96,"byteLength":6}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},{"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}]})";

        const Path glb_path = root / L"二进制模型😀.glb";
        WriteGlb(glb_path, json_text, bin);

        const auto glb_uris = GltfParser::CollectExternalDependencyUris(glb_path.wstring());
        Expect(glb_uris.empty(), "GLB-DEPS", "self-contained GLB reports no external dependency URIs");

        GltfParser parser;
        parser.Parser(glb_path.wstring(), MeshImportSetting{});
        List<Ref<Mesh>> meshes;
        parser.GetMeshes(meshes);
        Expect(meshes.size() == 1, "GLB-GEOMETRY", "GLB mesh imports without GPU initialization");
        if (meshes.size() != 1)
            return;

        const auto &mesh = meshes.front();
        const auto vertices = mesh->GetVertices();
        const auto imported_normals = mesh->GetNormals();
        const auto tangents = mesh->GetTangents();
        const auto imported_indices = mesh->GetIndices(0);
        Expect(vertices.size() == 3 && imported_normals.size() == 3 && tangents.size() == 3 && imported_indices.size() == 3,
               "GLB-GEOMETRY", "GLB positions, normals, tangents and indices survive import");
        if (vertices.size() != 3 || imported_normals.size() != 3 || tangents.size() != 3 || imported_indices.size() != 3)
            return;

        const Vector3f expected_normal = Normalize(Vector3f{-0.5f, -1.0f / 3.0f, -0.25f});
        const Vector3f expected_tangent = Normalize(Vector3f{2.0f, 0.0f, -4.0f});
        const Vector3f geometric_normal = Normalize(CrossProduct(
                vertices[imported_indices[1]] - vertices[imported_indices[0]],
                vertices[imported_indices[2]] - vertices[imported_indices[0]]));
        Expect(DotProduct(geometric_normal, expected_normal) > 0.999f, "GLB-WINDING",
               "GLB triangle faces the transformed source normal");
        for (size_t index = 0; index < 3; ++index)
        {
            Expect(DotProduct(imported_normals[index], expected_normal) > 0.999f, "GLB-NORMAL",
                   "GLB normals match transformed source normals");
            const Vector3f tangent = tangents[index].xyz;
            Expect(DotProduct(tangent, expected_tangent) > 0.999f, "GLB-TANGENT",
                   "GLB UV tangent follows transformed U axis");
            Expect(tangents[index].w == -1.0f, "GLB-TANGENT",
                   "GLB tangent handedness matches Z reflection");
        }
    }
}

int main(int argc, char **argv)
{
    namespace fs = std::filesystem;
    using namespace Ailu;

    const Path default_root(L"F:/AiluEngine/TestArtifacts/GltfPathSmoke");
    const Path m3_root(L"F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3");
    const Path parent = argc == 2 ? Path(argv[1]).lexically_normal() : default_root;
    if (argc > 2 || (argc == 2 && parent != m3_root))
        return 2;
    const auto unique_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const Path fixture_root = parent /
                              (L"AiluEngine_GltfPath_中文_😀_" + std::to_wstring(unique_id));
    const Path valid_root = fixture_root / L"有效目录";
    const Path valid_gltf = valid_root / L"场景😀.gltf";
    const Path valid_buffer = valid_root / L"数据_日本😀.bin";
    if (fs::exists(fixture_root))
        return 2;
    fs::create_directories(valid_root);
    LogMgr::Init();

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

    String budget_error;
    Expect(GltfParser::ValidateImportBudget(valid_gltf.wstring(), budget_error), "GLTF-BUDGET", "valid scene passes preflight");
    const Path budget_path = valid_root / L"budget.gltf";
    const auto write_budget = [&](const String &json)
    {
        std::ofstream file(budget_path, std::ios::binary | std::ios::trunc);
        file << json;
    };
    const String suffix = R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"accessors":[{"count":1000000}])";
    write_budget(R"({"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"children":[0]}],)" + suffix + "}");
    Expect(!GltfParser::ValidateImportBudget(budget_path.wstring(), budget_error) &&
           budget_error == "glTF node cycle or depth limit exceeded", "GLTF-BUDGET", "self cycle rejects before parser recursion");
    write_budget(R"({"scene":0,"scenes":[{"nodes":[0,0,0,0,0]}],"nodes":[{"mesh":0}],)" + suffix + "}");
    Expect(!GltfParser::ValidateImportBudget(budget_path.wstring(), budget_error) &&
           budget_error == "glTF expanded primitive or element budget exceeded", "GLTF-BUDGET", "repeated mesh counts each instance");
    String shared = R"({"scene":0,"scenes":[{"nodes":[0]}],"nodes":[)";
    for (int index = 0; index < 14; ++index)
        shared += std::format(R"({{"children":[{0},{0}]}},)", index + 1);
    String shared_suffix = suffix;
    shared_suffix.replace(shared_suffix.find("1000000"), 7u, "1");
    shared += R"({"mesh":0}],)" + shared_suffix + "}";
    write_budget(shared);
    Expect(!GltfParser::ValidateImportBudget(budget_path.wstring(), budget_error) &&
           budget_error == "glTF node instance budget exceeded", "GLTF-BUDGET", "shared DAG expansion is bounded");

    CheckGeometry(valid_root);
    CheckGlb(valid_root);
    LogMgr::Get().Finalize();
    LogMgr::Shutdown();
    if (fs::weakly_canonical(fixture_root).parent_path() != fs::weakly_canonical(parent))
        Expect(false, "IMP-05", "fixture deletion remains inside its selected root");
    else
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
