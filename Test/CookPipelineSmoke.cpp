#include "BuildPipeline/CookPipeline.h"
#include "Assets/AnimationClipArtifact.h"
#include "Assets/MeshArtifact.h"
#include "Assets/TextureArtifact.h"
#include "Framework/Common/Utils.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
    namespace fs = std::filesystem;

    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << message << '\n';
            std::exit(1);
        }
    }

    void WriteText(const fs::path &path, const char *text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << text;
        Require(file.good(), "write cook fixture");
    }

    void WriteTextureFixture(const fs::path &path, Ailu::u8 first_blue = 0u, bool include_id = false)
    {
        std::array<Ailu::u8, 18> header{static_cast<Ailu::u8>(include_id ? 1u : 0u), 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u,
                                        0u, 0u, 0u, 2u, 0u, 2u, 0u, 32u, 8u};
        const std::array<Ailu::u8, 16> pixels{first_blue, 0u, 255u, 255u, 0u, 255u, 0u, 255u,
                                              255u, 0u, 0u, 255u, 255u, 255u, 255u, 255u};
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(header.data()), static_cast<std::streamsize>(header.size()));
        if (include_id)
            file.put('\0');
        file.write(reinterpret_cast<const char *>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
        Require(file.good(), "write texture fixture");
    }

    void WriteMeshFixture(const fs::path &path)
    {
        Ailu::Render::Mesh mesh("cook_mesh");
        mesh.SetVertices(Ailu::HeapVector<Ailu::Vector3f, Ailu::EMemoryTag::kResource>{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                                                       {0.0f, 1.0f, 0.0f}});
        mesh.SetNormals(Ailu::HeapVector<Ailu::Vector3f, Ailu::EMemoryTag::kResource>(3u, {0.0f, 0.0f, 1.0f}));
        mesh.SetTangents(Ailu::HeapVector<Ailu::Math::Vector4f, Ailu::EMemoryTag::kResource>(3u, {1.0f, 0.0f, 0.0f, 1.0f}));
        mesh.SetUVs(Ailu::HeapVector<Ailu::Vector2f, Ailu::EMemoryTag::kResource>{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}});
        mesh.AddSubmesh(Ailu::HeapVector<Ailu::u32, Ailu::EMemoryTag::kResource>{0u, 1u, 2u});
        mesh.SetVerticesCount(3u);
        mesh.SetBounds(Ailu::Vector<Ailu::AABB>(2u,
                                                Ailu::AABB(Ailu::Vector3f::kZero, Ailu::Vector3f(1.0f, 1.0f, 0.0f))));
        Ailu::MeshArtifact artifact;
        Ailu::AssetArtifactKey key;
        key._artifact_version = Ailu::kMeshArtifactVersion;
        Ailu::Vector<Ailu::u8> bytes;
        Require(Ailu::BuildMeshArtifact(mesh, artifact) && Ailu::SerializeMeshArtifact(artifact, key, bytes),
                "build mesh source fixture");
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(file.good(), "write mesh fixture");
    }

    Ailu::Vector<Ailu::u8> ReadBinary(const fs::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        return Ailu::Vector<Ailu::u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

}

int main(int argc, char **argv)
{
    const bool preserve_artifacts = argc >= 2;
    const fs::path artifact_parent = preserve_artifacts ? fs::absolute(fs::path(argv[1])) : fs::temp_directory_path();
    const fs::path root = artifact_parent /
        ("CookPipelineSmoke_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!preserve_artifacts)
        fs::remove_all(root);
    WriteText(root / "Assets/Scenes/main.almap", "scene-v1\n");
    WriteText(root / "Assets/Scenes/main.bin", "sidecar-v1\n");
    WriteTextureFixture(root / "Assets/Textures/cooked.tga");
    WriteMeshFixture(root / "Assets/Meshes/cooked.almesh");
    WriteText(root / "Assets/Textures/cooked.alasset", R"({
        "_header": {"_format_version": 1, "_guid": "40000000-0000-0000-0000-000000000002",
                    "_asset_type": "Ailu::Render::Texture2D", "_asset_name": "cooked", "_dependencies": []},
        "_file": "cooked.tga",
        "_import_setting": {"_content": "kColor", "_is_srgb": true, "_generate_mipmap": true,
                             "_is_readable": false, "_max_size": "k2048x2048", "_compression": "kNone",
                             "_compression_quality": "kFast"}
    })");
    WriteText(root / "Assets/Meshes/cooked.alasset", R"({
        "_header": {"_format_version": 1, "_guid": "40000000-0000-0000-0000-000000000003",
                    "_asset_type": "Ailu::Render::Mesh", "_asset_name": "cooked", "_dependencies": []},
        "_file": "cooked.almesh", "_materials": [], "_import_setting": {}
    })");
    WriteText(root / "Assets/Animations/cooked.alclip", R"({
        "_header": {"_format_version": 1, "_guid": "40000000-0000-0000-0000-000000000004",
                    "_asset_type": "Ailu::AnimationClip", "_asset_name": "cooked", "_dependencies": []},
        "_clip_name": "cooked", "_frame_count": 2, "_duration": 1.0, "_frame_rate": 2.0,
        "_frame_duration": 0.5, "_is_looping": false,
        "_root_motion": {"_enabled": true, "_root_bone_name": "Root", "_translation_mode": "kXYZ",
                         "_rotation_mode": "kFull"},
        "_tracks": [{"_joint_index": 3, "_position_keys": [
            {"_time": 0.0, "_value": [0.0, 0.0, 0.0]},
            {"_time": 1.0, "_value": [1.0, 0.0, 0.0]}], "_rotation_keys": [], "_scale_keys": []}],
        "_sprite_frames": [], "_events": [{"_time": 0.5, "_event_id": 7, "_kind": "kGameplay"}]
    })");

    Ailu::Build::BuildGraphResult graph;
    graph._profile._platform = "windows_x64";
    graph._profile._configuration = "development";
    Ailu::Build::BuildAssetNode &node = graph._nodes.emplace_back();
    node._guid = Ailu::Guid("40000000-0000-0000-0000-000000000001");
    const Ailu::Guid scene_guid = node._guid;
    node._type = "Ailu::SceneManagement::Scene";
    node._logical_path = L"project://Scenes/main.almap";
    node._build_inputs.emplace_back(L"main.bin");
    Ailu::Build::BuildAssetNode &texture_node = graph._nodes.emplace_back();
    texture_node._guid = Ailu::Guid("40000000-0000-0000-0000-000000000002");
    const Ailu::Guid texture_guid = texture_node._guid;
    texture_node._type = "Ailu::Render::Texture2D";
    texture_node._logical_path = L"project://Textures/cooked.alasset";
    texture_node._build_inputs.emplace_back(L"cooked.tga");
    Ailu::Build::BuildAssetNode &mesh_node = graph._nodes.emplace_back();
    mesh_node._guid = Ailu::Guid("40000000-0000-0000-0000-000000000003");
    const Ailu::Guid mesh_guid = mesh_node._guid;
    mesh_node._type = "Ailu::Render::Mesh";
    mesh_node._logical_path = L"project://Meshes/cooked.alasset";
    mesh_node._build_inputs.emplace_back(L"cooked.almesh");
    Ailu::Build::BuildAssetNode &animation_node = graph._nodes.emplace_back();
    animation_node._guid = Ailu::Guid("40000000-0000-0000-0000-000000000004");
    const Ailu::Guid animation_guid = animation_node._guid;
    animation_node._type = "Ailu::AnimationClip";
    animation_node._logical_path = L"project://Animations/cooked.alclip";

    Ailu::Build::CookRequest request;
    request._project_asset_root = (root / "Assets").wstring();
    request._project_library_root = (root / "Library").wstring();
    request._intermediate_root = (root / "Intermediate").wstring();
    request._platform = graph._profile._platform;
    request._configuration = graph._profile._configuration;

    const auto first = Ailu::Build::CookPipeline::Execute(graph, request);
    Require(first._success && first._stats._rebuilt_count == 4u, "first cook rebuilds all payloads");
    Require(first._stats._cache_hit_count == 0u && first._stats._compatibility_count == 1u &&
                first._stats._cooked_count == 3u,
            "first cook reports cold texture, mesh and animation payloads");
    const auto first_texture = std::find_if(first._records.begin(), first._records.end(),
                                            [&texture_guid](const auto &record)
                                            { return record._guid == texture_guid; });
    Require(first_texture != first._records.end() && first_texture->_is_cooked && first_texture->_has_artifact_key &&
                first_texture->_reason == Ailu::Build::ECookReason::kPayloadMissing,
            "typed asset reports a cold cooked artifact");
    const auto require_cooked = [&first](const Ailu::Guid &guid, const char *message)
    {
        const auto record = std::find_if(first._records.begin(), first._records.end(),
                                         [&guid](const auto &value) { return value._guid == guid; });
        Require(record != first._records.end() && record->_is_cooked && record->_has_artifact_key &&
                    record->_reason == Ailu::Build::ECookReason::kPayloadMissing,
                message);
    };
    require_cooked(mesh_guid, "mesh asset reports a cold cooked artifact");
    require_cooked(animation_guid, "animation asset reports a cold cooked artifact");
    const auto load_record = [&first](const Ailu::Guid &guid)
    {
        return std::find_if(first._records.begin(), first._records.end(),
                            [&guid](const auto &value) { return value._guid == guid; });
    };
    const auto texture_payload = load_record(texture_guid);
    const auto mesh_payload = load_record(mesh_guid);
    const auto animation_payload = load_record(animation_guid);
    Ailu::TextureArtifact texture_artifact;
    Ailu::MeshArtifact mesh_artifact;
    Ailu::AnimationClipArtifact animation_artifact;
    const bool texture_payload_valid = texture_payload != first._records.end() &&
        Ailu::DeserializeTextureArtifact(ReadBinary(texture_payload->_payload_path), texture_payload->_artifact_key,
                                         texture_artifact);
    Require(texture_payload_valid,
            "runtime can read cooked texture payload");
    const bool mesh_payload_valid = mesh_payload != first._records.end() &&
        Ailu::DeserializeMeshArtifact(ReadBinary(mesh_payload->_payload_path), mesh_payload->_artifact_key, mesh_artifact);
    Require(mesh_payload_valid && mesh_artifact._positions.size() == 3u && mesh_artifact._submeshes.size() == 1u,
            "runtime can read cooked mesh payload");
    const bool animation_payload_valid = animation_payload != first._records.end() &&
        Ailu::DeserializeAnimationClipArtifact(ReadBinary(animation_payload->_payload_path),
                                               animation_payload->_artifact_key, animation_artifact);
    Require(animation_payload_valid && animation_artifact._desc._frame_count == 2u &&
                animation_artifact._desc._event_count == 1u && animation_artifact._desc._root_motion._enabled &&
                animation_artifact._desc._root_motion._root_bone_name == "Root" &&
                animation_artifact._desc._root_motion._translation_mode == Ailu::ERootMotionTranslationMode::kXYZ &&
                animation_artifact._desc._root_motion._rotation_mode == Ailu::ERootMotionRotationMode::kFull,
            "runtime can read cooked animation payload");
    Require(fs::exists(first._records.front()._payload_path), "cook payload exists");
    Require(fs::exists(first._report_path), "cook report exists");

    const auto second = Ailu::Build::CookPipeline::Execute(graph, request);
    Require(second._success && second._stats._cache_hit_count == 4u && second._stats._cooked_count == 3u &&
                second._stats._compatibility_count == 1u,
            "unchanged cook hits typed and compatibility cache entries");
    Require(std::all_of(second._records.begin(), second._records.end(), [](const auto &record)
                        { return record._reason == Ailu::Build::ECookReason::kCacheHit; }),
            "cache hit reason is explicit");

    WriteTextureFixture(root / "Assets/Textures/cooked.tga", 1u, true);
    const auto third = Ailu::Build::CookPipeline::Execute(graph, request);
    Require(third._success && third._stats._rebuilt_count == 1u && third._stats._cache_hit_count == 3u,
            "changed texture source only rebuilds the changed payload");
    const auto changed_texture = std::find_if(third._records.begin(), third._records.end(),
                                              [&texture_guid](const auto &record) { return record._guid == texture_guid; });
    Require(changed_texture != third._records.end() && changed_texture->_reason == Ailu::Build::ECookReason::kPayloadMissing,
            "changed texture creates a new cache key");
    WriteText(root / "Assets/Scenes/main.almap", "scene-v2\n");
    const auto fourth = Ailu::Build::CookPipeline::Execute(graph, request);
    Require(fourth._success && fourth._stats._rebuilt_count == 1u && fourth._stats._cache_hit_count == 3u,
            "changed scene only rebuilds the changed payload");
    const auto scene_record = std::find_if(fourth._records.begin(), fourth._records.end(),
                                           [&scene_guid](const auto &record) { return record._guid == scene_guid; });
    Require(scene_record != fourth._records.end() && scene_record->_reason == Ailu::Build::ECookReason::kPayloadMissing,
            "changed source creates a new cache key");

    if (!preserve_artifacts)
        fs::remove_all(root);
    std::cout << "PASS: CookPipeline key, atomic cache and hit/miss reason smoke\n";
    return 0;
}
