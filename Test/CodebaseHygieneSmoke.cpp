#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/Utils.h"
#include "Framework/Core/FnvHash.h"
#include "BuildPipeline/PackageManifest.h"
#include "Objects/JsonArchive.h"
#include "Render/Font.h"
#include "Assets/TextureImporter.h"
#include "Assets/AssetDocument.h"
#include "Src/Assets/BinaryBlob.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <initializer_list>
#include <utility>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void Check(const std::filesystem::path &root)
    {
        Require(StringUtils::Equal("Shader", "sHaDeR") && !StringUtils::Equal("Shader", "shader", false), "case comparison contract");
        Require(!StringUtils::Equal("Shader", "Shaders") && StringUtils::Equal("", ""), "case comparison length and empty input");
        Require(StringUtils::Split("a::b::::", "::") == Vector<String>{"a", "b", "", ""}, "multi-character split");
        Require(StringUtils::Split("abc", "") == Vector<String>{"abc"}, "empty delimiter terminates");
        Require(StringUtils::Split(L"a--b--", L"--") == Vector<WString>{L"a", L"b", L""}, "wide split");
        Require(StringUtils::Trim("\v\f\t hello \r\n") == "hello", "ASCII whitespace trim");
        Require(StringUtils::ToLowerAscii("ABC\xc3\x89") == "abc\xc3\x89", "ASCII conversion preserves UTF-8 bytes");
        Require(Hash::Fnv1a64("hello") == 0xa430d84680aabd0bull && Hash::Fnv1a32("hello") == 0x4f9f2cabu, "standard FNV vectors");
        Require(Hash::Fnv1a64("llo", 3u, Hash::Fnv1a64("he")) == Hash::Fnv1a64("hello"), "streaming FNV equivalence");
        Require(Hash::Fnv1a64(nullptr, 0u, 1469598103934665603ull) == 1469598103934665603ull, "historical seed remains explicit");

        const auto *dependency_enum = StaticEnum<EAssetDependencyType>();
        Require(dependency_enum != nullptr, "dependency enum reflection initialized");
        for (const auto &[name, expected] : std::initializer_list<std::pair<const char *, EAssetDependencyType>>{
                 {"kHard", EAssetDependencyType::kRuntime}, {"kSoft", EAssetDependencyType::kRuntime}, {"kEditorOnly", EAssetDependencyType::kRuntime},
                 {"kRuntime", EAssetDependencyType::kRuntime}, {"kBuild", EAssetDependencyType::kBuild}, {"kBuildAndRuntime", EAssetDependencyType::kBuildAndRuntime}})
        {
            JsonArchive dependency_reader;
            Require(dependency_reader.LoadFromString(String("{\"_guid\":\"11111111-1111-1111-1111-111111111111\",\"_type\":\"") + name + "\"}"),
                    "dependency migration JSON parses");
            AssetDependency dependency;
            dependency._type = EAssetDependencyType::kBuildAndRuntime;
            SerializerWrapper<AssetDependency>::Deserialize(&dependency, dependency_reader);
            Require(dependency._type == expected && dependency._guid.IsValid(), "dependency read preserves old runtime-only semantics");
            JsonArchive dependency_writer;
            SerializerWrapper<AssetDependency>::Serialize(&dependency, dependency_writer);
            const String written = dependency_writer.SaveToString();
            JsonArchive canonical_reader;
            Require(canonical_reader.LoadFromString(written) && canonical_reader.HasField("_type"), "serialized dependency contains type");
            String canonical_name;
            canonical_reader.BeginObject("_type");
            canonical_reader >> canonical_name;
            canonical_reader.EndObject();
            const String expected_name = expected == EAssetDependencyType::kRuntime ? "kRuntime" :
                expected == EAssetDependencyType::kBuild ? "kBuild" : "kBuildAndRuntime";
            Require(canonical_name == expected_name, "dependency serialization writes the expected canonical type");
            Require(written.find("kHard") == String::npos && written.find("kSoft") == String::npos && written.find("kEditorOnly") == String::npos,
                    "dependency serialization emits canonical enum names only");
        }
        Require(StaticEnum<EAssetDependencyType>()->GetIndexByName("kHard") == -1 &&
                    StaticEnum<EAssetDependencyType>()->GetIndexByName("kSoft") == -1 &&
                    StaticEnum<EAssetDependencyType>()->GetIndexByName("kEditorOnly") == -1, "retired enum aliases are absent from reflection");

        Vector<u8> blob;
        const String binary_text("a\0z", 3u);
        AssetBinary::AppendValue(blob, std::numeric_limits<u64>::max());
        AssetBinary::AppendString(blob, binary_text);
        size_t offset = 0u;
        u64 number = 0u;
        String decoded;
        Require(AssetBinary::ReadValue(blob, offset, number) && number == std::numeric_limits<u64>::max(), "artifact u64 bytes");
        Require(AssetBinary::ReadString(blob, offset, decoded) && decoded == binary_text && offset == blob.size(), "artifact bounded string");
        Require(!AssetBinary::ReadValue(blob, offset, number), "truncated artifact is rejected");
        offset = std::numeric_limits<size_t>::max();
        Require(!AssetBinary::ReadValue(blob, offset, number), "artifact offset overflow is rejected");

        const auto hash_path = root / "hash.bin";
        { std::ofstream output(hash_path, std::ios::binary); output << "hello"; }
        u64 size = 99u;
        Require(Build::PackageManifestReader::HashFile(hash_path.wstring(), &size) == "fnv1a64:a430d84680aabd0b" && size == 5u,
                "manifest digest remains byte compatible");
        Require(Build::PackageManifestReader::HashFile((root / "missing.bin").wstring(), &size).empty() && size == 0u,
                "missing file clears output size");

        String payload(160000u, 'x');
        payload += "\n\"\\中文";
        String key = "payload";
        JsonArchive writer;
        writer.BeginObject(key);
        writer << payload;
        writer.EndObject();
        const auto json_path = root / "large.json";
        Require(writer.Save(json_path), "large JSON save");
        JsonArchive reader;
        reader.Load(json_path);
        Require(reader.IsLoaded(), "large JSON file read crosses buffer boundaries");
        String restored;
        reader.BeginObject(key);
        reader >> restored;
        reader.EndObject();
        Require(restored == payload, "large JSON roundtrip");

        // A one-pixel PNG tagged sRGB/gAMA must retain its raw channels, including alpha.
        constexpr u8 kSrgbPng[] = {
            0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
            0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
            0x89, 0x00, 0x00, 0x00, 0x01, 0x73, 0x52, 0x47, 0x42, 0x00, 0xae, 0xce, 0x1c, 0xe9, 0x00, 0x00,
            0x00, 0x04, 0x67, 0x41, 0x4d, 0x41, 0x00, 0x00, 0xb1, 0x8f, 0x0b, 0xfc, 0x61, 0x05, 0x00, 0x00,
            0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x70, 0x68, 0x38, 0xd0, 0x00, 0x00, 0x04,
            0x85, 0x02, 0x01, 0xc3, 0x57, 0x2f, 0x36, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
            0x42, 0x60, 0x82,
        };
        const auto capture_path = root / "raw-srgb.png";
        { std::ofstream capture(capture_path, std::ios::binary); capture.write(reinterpret_cast<const char *>(kSrgbPng), sizeof(kSrgbPng)); }
        TextureArtifact image;
        Require(TextureImporter::DecodeRgba8(capture_path.wstring(), image), "capture PNG decode without GPU resources");
        Require(image._desc._width == 1u && image._desc._height == 1u && image._pixel_data.size() == 4u &&
                    image._pixel_data[0] == 64u && image._pixel_data[1] == 128u && image._pixel_data[2] == 192u && image._pixel_data[3] == 128u,
                "capture decode preserves exact sRGB-encoded RGBA8 bytes");
        Require(!TextureImporter::DecodeRgba8((root / "missing.png").wstring(), image) && image._desc._width == 0u &&
                    image._pixel_data.empty() && image._subresources.empty(), "failed capture decode clears previous output");
        Require(TextureImporter::DecodeRgba8(capture_path.wstring(), image) && image._pixel_data.size() == 4u && image._pixel_data[1] == 128u,
                "capture decode survives repeated COM initialization and missing-file failure");

        const auto atlas_path = root / "atlas.json";
        const auto bitmap_path = root / "atlas.png";
        { std::ofstream bitmap(bitmap_path, std::ios::binary); bitmap << "metadata-only font fixture"; }
        {
            std::ofstream atlas(atlas_path);
            atlas << R"({"atlas":{"width":64,"height":32,"size":16,"distanceRange":4,"yOrigin":"bottom"},)"
                  << R"("metrics":{"emSize":1,"lineHeight":1.25,"ascender":0.8,"descender":-0.2},)"
                  << R"("glyphs":[{"unicode":65,"advance":0.7,"planeBounds":{"left":0,"top":1,"right":0.5,"bottom":0},)"
                  << R"("atlasBounds":{"left":0,"top":16,"right":8,"bottom":0}}]})";
        }
        auto font = Render::Font::Create(bitmap_path, atlas_path);
        Require(font && font->_char_list.contains('A') && font->_tex_width == 64u && font->_line_height == 1.25f, "MSDF font JSON load");
        { std::ofstream atlas(atlas_path); atlas << "{}"; }
        Require(!Render::Font::Create(bitmap_path, atlas_path), "invalid font JSON is rejected");
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    Ailu::Allocator::Init();
    Ailu::LogMgr::Init();
    Ailu::TimeMgr::Init();
    Ailu::Enum::InitTypeInfo();
    Ailu::TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        const std::filesystem::path root(argv[1]);
        std::filesystem::create_directories(root);
        Check(root);
        std::cout << "CodebaseHygieneSmoke PASS\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "CodebaseHygieneSmoke FAIL: " << error.what() << '\n';
        result = 1;
    }
    Ailu::TimeMgr::Get().Finalize();
    Ailu::TimeMgr::Shutdown();
    Ailu::Allocator::Shutdown();
    Ailu::LogMgr::Get().Finalize();
    Ailu::LogMgr::Shutdown();
    return result;
}
