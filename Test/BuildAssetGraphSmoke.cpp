#include "BuildPipeline/BuildAssetGraph.h"

#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Scene/Scene.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Mesh.h"

#include <chrono>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
    namespace fs = std::filesystem;
    using namespace Ailu;

    constexpr const char *kSceneGuid = "10000000-0000-0000-0000-000000000001";
    constexpr const char *kMeshGuid = "10000000-0000-0000-0000-000000000002";
    constexpr const char *kMaterialGuid = "10000000-0000-0000-0000-000000000003";
    constexpr const char *kTextureGuid = "10000000-0000-0000-0000-000000000004";
    constexpr const char *kSpriteGuid = "10000000-0000-0000-0000-000000000006";
    constexpr const char *kBuildInputGuid = "10000000-0000-0000-0000-000000000009";
    constexpr const char *kPreviewMeshGuid = "10000000-0000-0000-0000-000000000028";
    constexpr const char *kScriptGuid = "10000000-0000-0000-0000-00000000000a";
    constexpr const char *kSpriteAssetGuid = "10000000-0000-0000-0000-000000000010";
    constexpr const char *kClipGuid = "10000000-0000-0000-0000-000000000011";
    constexpr const char *kBlendSpaceGuid = "10000000-0000-0000-0000-000000000012";
    constexpr const char *kControllerGuid = "10000000-0000-0000-0000-000000000013";
    constexpr const char *kPrefabGuid = "10000000-0000-0000-0000-000000000014";
    constexpr const char *kAudioGuid = "10000000-0000-0000-0000-000000000015";
    constexpr const char *kShaderGuid = "10000000-0000-0000-0000-000000000016";
    constexpr const char *kSkeletonGuid = "10000000-0000-0000-0000-000000000017";
    constexpr const char *kInputGuid = "10000000-0000-0000-0000-000000000018";
    constexpr const char *kGraphGuid = "10000000-0000-0000-0000-000000000019";
    constexpr const char *kWidgetGuid = "10000000-0000-0000-0000-00000000001a";
    constexpr const char *kProbeGuid = "10000000-0000-0000-0000-00000000001b";
    constexpr const char *kEmbeddedMeshGuid = "10000000-0000-0000-0000-00000000001c";
    constexpr const char *kWidgetTextureGuid = "10000000-0000-0000-0000-00000000001d";
    // Element identity GUIDs are serialized with the widget tree but are not asset references.
    constexpr const char *kWidgetElementIdentityGuid = "10000000-0000-0000-0000-0000000000fe";
    constexpr const char *kEmbeddedMaterialGuid =
        "10000000-0000-0000-0000-00000000001c:EmbeddedMaterial:source:123";

    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << message << '\n';
            std::exit(1);
        }
    }

    template<typename T>
    void SaveDocument(const fs::path &path, T &document)
    {
        JsonArchive archive;
        if constexpr (requires(T &value, FArchive &ar) { value.Serialize(ar); })
            document.Serialize(archive);
        else
        {
            for (const auto &property : document.GetType()->GetProperties())
                property.Serialize(&document, archive);
        }
        Require(archive.Save(path.wstring()), "fixture document save");
    }

    void WriteText(const fs::path &path, const std::string &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        Require(output.good(), "fixture text save");
    }

    std::string ReadText(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    void WriteAssetDatabase(const fs::path &path)
    {
        WriteText(path, R"({"assets":[
            {"guid":"10000000-0000-0000-0000-000000000001","path":"project://Scenes/main.almap","type":"Ailu::SceneManagement::Scene"},
            {"guid":"10000000-0000-0000-0000-000000000002","path":"project://Meshes/main.almesh","type":"Ailu::Render::Mesh"},
            {"guid":"10000000-0000-0000-0000-000000000003","path":"project://Materials/main.almat","type":"Ailu::Render::Material"},
            {"guid":"10000000-0000-0000-0000-000000000004","path":"project://Textures/main.altex","type":"Ailu::Render::Texture2D"},
            {"guid":"10000000-0000-0000-0000-000000000005","path":"project://Sprites/main.alatlas","type":"Ailu::Render::SpriteAtlas"},
            {"guid":"10000000-0000-0000-0000-000000000008","path":"project://Scenes/unused.almap","type":"Ailu::SceneManagement::Scene"},
            {"guid":"10000000-0000-0000-0000-000000000009","path":"project://Textures/build_input.altex","type":"Ailu::Render::Texture2D"},
            {"guid":"10000000-0000-0000-0000-000000000028","path":"project://Meshes/preview.almesh","type":"Ailu::Render::Mesh"},
            {"guid":"10000000-0000-0000-0000-00000000000a","path":"project://Scripts/main.alasset","type":"Ailu::ScriptAsset"},
            {"guid":"10000000-0000-0000-0000-000000000010","path":"project://Sprites/main.alasset","type":"Ailu::Render::Sprite"},
            {"guid":"10000000-0000-0000-0000-000000000011","path":"project://Animations/main.alclip","type":"Ailu::AnimationClip"},
            {"guid":"10000000-0000-0000-0000-000000000012","path":"project://Animations/main.alblend","type":"Ailu::BlendSpaceAsset"},
            {"guid":"10000000-0000-0000-0000-000000000013","path":"project://Animations/main.alcontroller","type":"Ailu::AnimationControllerAsset"},
            {"guid":"10000000-0000-0000-0000-000000000014","path":"project://Prefabs/main.alprefab","type":"Ailu::PrefabAssetDocument"},
            {"guid":"10000000-0000-0000-0000-000000000015","path":"project://Audio/main.alaudio","type":"Ailu::AudioClip"},
            {"guid":"10000000-0000-0000-0000-000000000016","path":"project://Shaders/main.alshader","type":"Ailu::Render::Shader"},
            {"guid":"10000000-0000-0000-0000-000000000017","path":"project://Animations/main.alskeleton","type":"Ailu::SkeletonAsset"},
            {"guid":"10000000-0000-0000-0000-000000000018","path":"project://Input/main.alinput","type":"Ailu::InputActionAsset"},
            {"guid":"10000000-0000-0000-0000-000000000019","path":"project://Graphs/main.algraph","type":"Ailu::GraphAsset"},
            {"guid":"10000000-0000-0000-0000-00000000001a","path":"project://Widgets/main.alwidget","type":"Ailu::WidgetAsset"},
            {"guid":"10000000-0000-0000-0000-00000000001b","path":"project://Probes/main.alprobe","type":"Ailu::Render::StaticDiffuseProbeData"},
            {"guid":"10000000-0000-0000-0000-00000000001c","path":"project://Meshes/embedded.almesh","type":"Ailu::Render::Mesh"},
            {"guid":"10000000-0000-0000-0000-00000000001d","path":"project://Textures/hud.altex","type":"Ailu::Render::Texture2D"}
        ]})");
    }

    void WriteBuildProfile(const fs::path &root, const char *dynamic_policy, const char *shader_policy = nullptr)
    {
        const std::string shader_policy_field = shader_policy == nullptr ? "" : std::string(",\"shaderPolicy\":\"") + shader_policy + "\"";
        WriteText(root / "Config" / "BuildProfiles.json", std::string(R"({"version":1,"profiles":{
            "windows_development":{"platform":"windows_x64","configuration":"development",
            "scenes":["project://Scenes/main.almap"],"additionalAssets":["10000000-0000-0000-0000-000000000005","10000000-0000-0000-0000-00000000000a",
            "10000000-0000-0000-0000-000000000010","10000000-0000-0000-0000-000000000011","10000000-0000-0000-0000-000000000012",
            "10000000-0000-0000-0000-000000000013","10000000-0000-0000-0000-000000000014","10000000-0000-0000-0000-000000000015",
            "10000000-0000-0000-0000-000000000016","10000000-0000-0000-0000-000000000017","10000000-0000-0000-0000-000000000018",
            "10000000-0000-0000-0000-000000000019","10000000-0000-0000-0000-00000000001a","10000000-0000-0000-0000-00000000001b",
            "10000000-0000-0000-0000-00000000001c"],
            "dynamicReferencePolicy":")") + dynamic_policy + R"(","packageFormat":"loose")" + shader_policy_field + "}}}");
    }

    void WriteProject(const fs::path &root)
    {
        WriteText(root / "Smoke.ailuproject", R"({"_file_version":1,"_project_name":"BuildGraphSmoke",
            "_project_guid":"10000000-0000-0000-0000-000000000010",
            "_startup_scene":"Assets/Scenes/main.almap"})");
        WriteBuildProfile(root, "warn");
    }

    void CreateFixture(const fs::path &root)
    {
        fs::create_directories(root / "Assets/Scenes");
        fs::create_directories(root / "Assets/Meshes");
        fs::create_directories(root / "Assets/Materials");
        fs::create_directories(root / "Assets/Textures");
        fs::create_directories(root / "Assets/Sprites");
        fs::create_directories(root / "Assets/Scripts");
        fs::create_directories(root / "Assets/Animations");
        fs::create_directories(root / "Assets/Prefabs");
        fs::create_directories(root / "Assets/Audio");
        fs::create_directories(root / "Assets/Shaders");
        fs::create_directories(root / "Assets/Input");
        fs::create_directories(root / "Assets/Graphs");
        fs::create_directories(root / "Assets/Widgets");
        fs::create_directories(root / "Assets/Probes");
        fs::create_directories(root / "Config");
        fs::create_directories(root / "Library");
        WriteProject(root);
        WriteAssetDatabase(root / "Library/AssetDatabase.json");

        SceneAssetDocument scene;
        scene._header._guid = kSceneGuid;
        scene._header._asset_type = SceneManagement::Scene::StaticType()->FullName();
        scene._header._asset_name = "main";
        SceneEntityDocument entity;
        entity._has_static_mesh_component = true;
        entity._static_mesh_component._mesh_guid = kMeshGuid;
        entity._static_mesh_component._material_guids.emplace_back(kMaterialGuid);
        entity._static_mesh_component._material_guids.emplace_back(kEmbeddedMaterialGuid);
        entity._has_sprite_renderer_component = true;
        entity._sprite_renderer_component._sprite_guid = kSpriteGuid;
        scene._entities.emplace_back(entity);
        scene._game_ui_asset_guid = kWidgetGuid;
        SaveDocument(root / "Assets/Scenes/main.almap", scene);

        MeshAssetDocument mesh;
        mesh._header._guid = kMeshGuid;
        mesh._header._asset_type = "Ailu::Render::Mesh";
        mesh._header._asset_name = "main";
        mesh._materials.emplace_back(kMaterialGuid);
        SaveDocument(root / "Assets/Meshes/main.almesh", mesh);

        MeshAssetDocument embedded_mesh;
        embedded_mesh._header._guid = kEmbeddedMeshGuid;
        embedded_mesh._header._asset_type = "Ailu::Render::Mesh";
        embedded_mesh._header._asset_name = "embedded";
        embedded_mesh._materials.emplace_back();
        MeshEmbeddedMaterialDocument embedded_material;
        embedded_material._local_id = "source:123";
        embedded_material._slot = 0u;
        embedded_material._name = "EmbeddedMaterial";
        embedded_material._source_id = 123u;
        embedded_material._texture_paths.emplace_back("embedded/albedo.png");
        embedded_mesh._embedded_materials.emplace_back(std::move(embedded_material));
        SaveDocument(root / "Assets/Meshes/embedded.almesh", embedded_mesh);

        WriteText(root / "Assets/Materials/main.almat", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000003","_asset_type":"Ailu::Render::Material","_asset_name":"main","_dependencies":[{"_guid":"10000000-0000-0000-0000-000000000009","_type":"kBuild"}]},
            "_shader_guid":"","_keywords":[],"_uint_properties":[],"_float_properties":[],
            "_vector_properties":[],"_int_vector_properties":[],
            "_texture_properties":[{"_name":"albedo","_texture_guid":"10000000-0000-0000-0000-000000000004",
                "_sampling":{"_override_sampler":false,"_sampler_desc":{"_filter":"kTrilinear","_address_u":"kRepeat","_address_v":"kRepeat","_address_w":"kRepeat",
                "_max_anisotropy":16,"_mip_bias":0,"_min_lod":0,"_max_lod":3.402823466e+38,"_border_color":{"x":0,"y":0,"z":0,"w":0}},
                "_apply_view_mip_bias":true}}],"_color_properties":[]})");

        WriteText(root / "Assets/Textures/main.altex", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000004","_asset_type":"Ailu::Render::Texture2D","_asset_name":"main","_dependencies":[]},
            "_file":"main.png","_import_setting":{"_content":"kColor","_is_srgb":true,"_generate_mipmap":true,
            "_is_readable":false,"_max_size":"k2048x2048","_compression":"kAuto","_compression_quality":"kFast"}})");

        WriteText(root / "Assets/Textures/build_input.altex", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000009","_asset_type":"Ailu::Render::Texture2D","_asset_name":"build_input","_dependencies":[]},
            "_file":"build_input.png","_import_setting":{"_content":"kColor","_is_srgb":true,"_generate_mipmap":true,
            "_is_readable":false,"_max_size":"k2048x2048","_compression":"kAuto","_compression_quality":"kFast"}})");

        MeshAssetDocument preview_mesh;
        preview_mesh._header._guid = kPreviewMeshGuid;
        preview_mesh._header._asset_type = "Ailu::Render::Mesh";
        preview_mesh._header._asset_name = "PreviewMesh";
        SaveDocument(root / "Assets/Meshes/preview.almesh", preview_mesh);

        WriteText(root / "Assets/Textures/hud.altex", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-00000000001d","_asset_type":"Ailu::Render::Texture2D","_asset_name":"hud","_dependencies":[]},
            "_file":"hud.png","_import_setting":{"_content":"kColor","_is_srgb":true,"_generate_mipmap":true,
            "_is_readable":false,"_max_size":"k2048x2048","_compression":"kAuto","_compression_quality":"kFast"}})");

        WriteText(root / "Assets/Scripts/main.alasset", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-00000000000a","_asset_type":"Ailu::ScriptAsset","_asset_name":"main","_dependencies":[]},
            "_file":"main.lua"})");
        WriteText(root / "Assets/Scripts/main.lua",
                  "local M = {}\nfunction M:on_create() ui.create_widget(self.runtime_path) end\nreturn M\n");

        WriteText(root / "Assets/Sprites/main.alasset", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000010","_asset_type":"Ailu::Render::Sprite","_asset_name":"main","_dependencies":[]},
            "_texture":"10000000-0000-0000-0000-000000000004","_uv_rect":[0,0,1,1],"_pivot":[0.5,0.5],"_size":[1,1],"_border":[0,0,0,0]})");

        WriteText(root / "Assets/Animations/main.alclip", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000011","_asset_type":"Ailu::AnimationClip","_asset_name":"main",
                "_dependencies":[{"_guid":"10000000-0000-0000-0000-000000000028","_type":"kRuntime"},
                                 {"_guid":"10000000-0000-0000-0000-000000000017","_type":"kRuntime"}]},
            "_skeleton":"10000000-0000-0000-0000-000000000017","_preview_mesh_guid":"10000000-0000-0000-0000-000000000028",
            "_sprite_frames":[{"_time":0,"_sprite":"10000000-0000-0000-0000-000000000010"}]})");

        WriteText(root / "Assets/Animations/main.alblend", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000012","_asset_type":"Ailu::BlendSpaceAsset","_asset_name":"main","_dependencies":[]},
            "_samples":[{"_clip":"10000000-0000-0000-0000-000000000011","_position":[0,0]}],"_x_range":[0,1],"_y_range":[0,1],"_is_2d":false})");

        WriteText(root / "Assets/Animations/main.alcontroller", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000013","_asset_type":"Ailu::AnimationControllerAsset","_asset_name":"main","_dependencies":[]},
            "_parameters":[],"_states":[{"_name":"main","_motion":{"_type":"kBlendSpace","_asset":"10000000-0000-0000-0000-000000000012","_parameter_index":65535,"_parameter_y_index":65535},"_speed":1,"_loop":true,"_transitions":[]}],
            "_transitions":[],"_any_state_transitions":[],"_entry_state":0})");

        WriteText(root / "Assets/Prefabs/main.alprefab", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000014","_asset_type":"Ailu::PrefabAssetDocument","_asset_name":"main","_dependencies":[]},
            "_root":"","_entities":[]})");
        WriteText(root / "Assets/Audio/main.alaudio", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000015","_asset_type":"Ailu::AudioClip","_asset_name":"main","_dependencies":[]},
            "_source_file":"main.wav","_load_mode":"kMemory","_channel_mode":"kAuto","_force_mono":false})");
        WriteText(root / "Assets/Shaders/main.alshader", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000016","_asset_type":"Ailu::Render::Shader","_asset_name":"main","_dependencies":[]},
            "_file":"main.hlsl","_vs_entry":"VSMain","_ps_entry":"PSMain"})");
        WriteText(root / "Assets/Animations/main.alskeleton", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000017","_asset_type":"Ailu::SkeletonAsset","_asset_name":"main","_dependencies":[]},"_joints":[]})");
        WriteText(root / "Assets/Input/main.alinput", R"({"_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000018","_asset_type":"Ailu::InputActionAsset","_asset_name":"main","_dependencies":[]},"_action_maps":[],"_contexts":[]})");
        WriteText(root / "Assets/Graphs/main.algraph", R"({"_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000019","_asset_type":"Ailu::GraphAsset","_asset_name":"main","_dependencies":[]},"_version":1,"_schema_type":"FlowGraphSchema","_nodes":[],"_links":[],"_comments":[]})");
        WriteText(root / "Assets/Widgets/main.alwidget", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-00000000001a","_asset_type":"Ailu::WidgetAsset","_asset_name":"main","_dependencies":[]},
            "_design_size":[1920,1080],
            "_root":{"_type_name":"Ailu::UI::Canvas","_name":"RootCanvas","_visibility":"kVisible",
                "_guid":"10000000-0000-0000-0000-0000000000ff","_children":[
                    {"_type_name":"Ailu::UI::Image","_name":"HudImage","_visibility":"kVisible",
                     "_guid":"10000000-0000-0000-0000-0000000000fe",
                     "_texture_guid":"10000000-0000-0000-0000-00000000001d","_children":[]},
                    {"_type_name":"Ailu::UI::Image","_name":"Avatar","_visibility":"kVisible",
                     "_guid":"10000000-0000-0000-0000-0000000000fd",
                     "_texture_guid":"10000000-0000-0000-0000-00000000001d","_children":[]}
                ]}})");
        WriteText(root / "Assets/Probes/main.alprobe", R"({"_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-00000000001b","_asset_type":"Ailu::Render::StaticDiffuseProbeData","_asset_name":"main","_dependencies":[]},"_grid":{},"_coefficients":[],"_revision":0})");

        WriteText(root / "Assets/Sprites/main.alatlas", R"({
            "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000005","_asset_type":"Ailu::Render::SpriteAtlas","_asset_name":"main","_dependencies":[]},
            "_texture":"10000000-0000-0000-0000-000000000004","_sprites":[{"_guid":"10000000-0000-0000-0000-000000000006",
            "_name":"main","_uv_rect":[0,0,1,1],"_pivot":[0.5,0.5],"_size":1,"_border":[0,0,0,0]}]})");
    }

    const Build::BuildAssetNode *FindNode(const Build::BuildGraphResult &result, const char *guid)
    {
        const Guid expected(guid);
        for (const auto &node : result._nodes)
            if (node._guid == expected)
                return &node;
        return nullptr;
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    Render::Mesh::ImportedMaterialInfo imported_material(0u, "EmbeddedMaterial");
    imported_material._source_id = 123u;
    Require(Render::GetImportedMaterialLocalId(imported_material) == "source:123",
            "source-based embedded material local id is stable");
    const bool preserve_artifacts = argc >= 2;
    const fs::path artifact_parent = preserve_artifacts ? fs::absolute(fs::path(argv[1])) : fs::temp_directory_path();
    const fs::path root = artifact_parent / ("BuildAssetGraphSmoke_" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path initial_directory = fs::current_path();
    fs::create_directories(root);
    fs::current_path(root);
    LogMgr::Init();
    Enum::InitTypeInfo();
    CreateFixture(root);

    Build::BuildGraphRequest request;
    request._project_file_path = (root / "Smoke.ailuproject").wstring();
    request._profile_name = "windows_development";
    request._output_directory = (root / "Intermediate/Build/GraphTest").wstring();
    const auto scene_time = fs::last_write_time(root / "Assets/Scenes/main.almap");
    const auto material_time = fs::last_write_time(root / "Assets/Materials/main.almat");
    const auto atlas_time = fs::last_write_time(root / "Assets/Sprites/main.alatlas");

    const auto first = Build::BuildAssetGraphCollector::Collect(request);
    Require(first._success, "valid graph collection");
    Require(first._profile._shader_policy == "strict", "development profile defaults to strict shader cooking");
    Require(first._stats._asset_count == 22u, "unused asset excluded and the typed resource matrix is retained");
    Require(first._stats._root_count == 16u, "scene and GUID additional asset roots are accepted");
    Require(first._stats._sub_asset_count == 2u, "sprite and embedded material sub-asset owners resolved");
    const auto *widget_node = FindNode(first, kWidgetGuid);
    Require(widget_node != nullptr, "widget asset node present");
    bool found_widget_texture = false;
    bool found_widget_avatar_texture = false;
    bool found_widget_identity_reference = false;
    for (const auto &reference : widget_node->_references)
    {
        if (reference._guid == Guid(kWidgetTextureGuid) &&
            reference._origin_field == "Root/RootCanvas/HudImage._texture_guid")
            found_widget_texture = true;
        if (reference._guid == Guid(kWidgetTextureGuid) &&
            reference._origin_field == "Root/RootCanvas/Avatar._texture_guid")
            found_widget_avatar_texture = true;
        if (reference._guid == Guid(kWidgetElementIdentityGuid))
            found_widget_identity_reference = true;
    }
    Require(found_widget_texture && found_widget_avatar_texture,
            "widget tree collects Image texture references per element with their origin path");
    Require(!found_widget_identity_reference, "widget element identity GUIDs are not asset references");
    Require(FindNode(first, kWidgetTextureGuid) != nullptr,
            "scene HUD widget texture enters the package closure through the widget tree");
    Require(widget_node->_package_required, "scene HUD widget is a runtime-required asset");
    Require(FindNode(first, kMaterialGuid) != nullptr, "material node present");
    Require(FindNode(first, kTextureGuid) != nullptr, "texture node present");
    Require(FindNode(first, kSpriteAssetGuid) != nullptr && FindNode(first, kClipGuid) != nullptr &&
                FindNode(first, kBlendSpaceGuid) != nullptr && FindNode(first, kControllerGuid) != nullptr &&
                FindNode(first, kPrefabGuid) != nullptr && FindNode(first, kAudioGuid) != nullptr &&
                FindNode(first, kShaderGuid) != nullptr && FindNode(first, kSkeletonGuid) != nullptr &&
                FindNode(first, kInputGuid) != nullptr && FindNode(first, kGraphGuid) != nullptr &&
                FindNode(first, kWidgetGuid) != nullptr && FindNode(first, kProbeGuid) != nullptr,
            "animation, prefab, audio, shader and editor-data asset types are collected");
    const auto *build_input_node = FindNode(first, kBuildInputGuid);
    Require(build_input_node != nullptr && !build_input_node->_package_required,
            "kBuild dependency is retained as build input only");
    const auto *embedded_mesh_node = FindNode(first, kEmbeddedMeshGuid);
    Require(embedded_mesh_node != nullptr && embedded_mesh_node->_embedded_materials.size() == 1u &&
                embedded_mesh_node->_embedded_materials.front()._guid == Guid(kEmbeddedMaterialGuid) &&
                embedded_mesh_node->_embedded_materials.front()._slot == 0u &&
                embedded_mesh_node->_embedded_materials.front()._texture_paths.size() == 1u,
            "embedded material uses owner-stable identity and preserves its slot/input manifest");
    const bool found_embedded_texture_input = std::any_of(
        embedded_mesh_node->_build_inputs.begin(), embedded_mesh_node->_build_inputs.end(),
        [](const WString &path) { return path == L"embedded/albedo.png"; });
    Require(found_embedded_texture_input, "embedded material texture is retained as a build input");
    bool found_dynamic_warning = false;
    for (const auto &diagnostic : first._diagnostics)
        found_dynamic_warning = found_dynamic_warning ||
            (diagnostic._code == "DYNAMIC_REF_NOT_DECLARED" && diagnostic._severity == Build::EBuildDiagnosticSeverity::kWarning);
    Require(found_dynamic_warning, "development dynamic script reference is a warning");
    const auto second = Build::BuildAssetGraphCollector::Collect(request);
    const auto third = Build::BuildAssetGraphCollector::Collect(request);
    Require(second._success && third._success && first._graph_hash == second._graph_hash &&
                first._graph_hash == third._graph_hash, "repeated graph is deterministic");
    Require(fs::last_write_time(root / "Assets/Scenes/main.almap") == scene_time &&
                fs::last_write_time(root / "Assets/Materials/main.almat") == material_time &&
                fs::last_write_time(root / "Assets/Sprites/main.alatlas") == atlas_time,
            "CPU-only scans do not modify source documents");
    Require(fs::exists(first._graph_path) && fs::exists(first._dependency_report_path), "reports written");

    const auto has_reference = [](const Build::BuildAssetNode &node, const char *guid, const char *origin, EAssetReferenceKind kind)
    {
        return std::any_of(node._references.begin(), node._references.end(), [&](const AssetReference &reference)
        {
            return reference._guid == Guid(guid) && reference._origin_field == origin && reference._kind == kind;
        });
    };
    const fs::path clip_path = root / "Assets/Animations/main.alclip";
    const auto clip_text = ReadText(clip_path);
    const auto clip_time = fs::last_write_time(clip_path);
    Build::BuildAssetNode clip_node = *FindNode(first, kClipGuid);
    Vector<Build::BuildDiagnostic> clip_diagnostics;
    Require(Build::BuildAssetGraphCollector::CollectDocumentReferences(clip_path.wstring(), clip_node, clip_diagnostics), "legacy Clip references");
    for (const auto *node : {FindNode(first, kClipGuid), static_cast<const Build::BuildAssetNode *>(&clip_node)})
    {
        Require(has_reference(*node, kPreviewMeshGuid, "Header.Dependencies", EAssetReferenceKind::kBuildInput), "legacy preview header is build input");
        Require(!has_reference(*node, kPreviewMeshGuid, "Header.Dependencies", EAssetReferenceKind::kRuntimeRequired), "legacy preview not runtime");
        Require(has_reference(*node, kSkeletonGuid, "Skeleton", EAssetReferenceKind::kRuntimeRequired), "Skeleton runtime edge retained");
        Require(has_reference(*node, kSkeletonGuid, "Header.Dependencies", EAssetReferenceKind::kRuntimeRequired), "unrelated runtime header retained");
        Require(has_reference(*node, kSpriteAssetGuid, "SpriteFrames[0]", EAssetReferenceKind::kRuntimeRequired), "Sprite runtime edge retained");
    }
    Require(ReadText(clip_path) == clip_text && fs::last_write_time(clip_path) == clip_time, "legacy correction never rewrites Clip source");
    // A real mesh consumer must still promote the same preview-only mesh to the runtime package.
    const fs::path scene_path = root / "Assets/Scenes/main.almap";
    const auto scene_text = ReadText(scene_path);
    auto runtime_mesh_scene = scene_text;
    const auto mesh_offset = runtime_mesh_scene.find(kMeshGuid);
    Require(mesh_offset != std::string::npos, "runtime mesh fixture reference exists");
    runtime_mesh_scene.replace(mesh_offset, std::strlen(kMeshGuid), kPreviewMeshGuid);
    WriteText(scene_path, runtime_mesh_scene);
    const auto runtime_preview = Build::BuildAssetGraphCollector::Collect(request);
    Require(runtime_preview._success && FindNode(runtime_preview, kPreviewMeshGuid)->_package_required, "independent runtime consumer retains preview mesh");
    WriteText(scene_path, scene_text);
    // Even when a GUID has both meanings in a Clip, only the header-origin edge is reclassified.
    auto mixed_clip = clip_text;
    const auto preview_offset = mixed_clip.find(kPreviewMeshGuid, mixed_clip.find("_preview_mesh_guid"));
    Require(preview_offset != std::string::npos, "mixed preview fixture reference exists");
    mixed_clip.replace(preview_offset, std::strlen(kPreviewMeshGuid), kSkeletonGuid);
    WriteText(clip_path, mixed_clip);
    Require(Build::BuildAssetGraphCollector::CollectDocumentReferences(clip_path.wstring(), clip_node, clip_diagnostics), "mixed Clip references");
    Require(has_reference(clip_node, kSkeletonGuid, "Header.Dependencies", EAssetReferenceKind::kBuildInput) &&
            has_reference(clip_node, kSkeletonGuid, "Skeleton", EAssetReferenceKind::kRuntimeRequired),
            "genuine runtime edge survives header correction");
    WriteText(clip_path, clip_text);

    WriteBuildProfile(root, "warn", "compatibility");
    const auto compatibility_shaders = Build::BuildAssetGraphCollector::Collect(request);
    Require(compatibility_shaders._success && compatibility_shaders._profile._shader_policy == "compatibility",
            "explicit compatibility shader policy remains supported");
    WriteBuildProfile(root, "warn", "strict");
    const auto strict_shaders = Build::BuildAssetGraphCollector::Collect(request);
    Require(strict_shaders._success && strict_shaders._profile._shader_policy == "strict", "explicit strict shader policy remains supported");

    WriteBuildProfile(root, "strict");
    const auto strict_dynamic = Build::BuildAssetGraphCollector::Collect(request);
    bool found_dynamic_error = false;
    for (const auto &diagnostic : strict_dynamic._diagnostics)
        found_dynamic_error = found_dynamic_error ||
            (diagnostic._code == "DYNAMIC_REF_NOT_DECLARED" && diagnostic._severity == Build::EBuildDiagnosticSeverity::kError);
    Require(!strict_dynamic._success && found_dynamic_error, "strict dynamic script reference fails the build");
    WriteBuildProfile(root, "warn");

    Build::BuildGraphRequest unknown_profile_request = request;
    unknown_profile_request._profile_name = "missing_profile";
    const auto unknown_profile = Build::BuildAssetGraphCollector::Collect(unknown_profile_request);
    bool found_unknown_profile = false;
    for (const auto &diagnostic : unknown_profile._diagnostics)
        found_unknown_profile = found_unknown_profile || diagnostic._code == "UNKNOWN_PROFILE";
    Require(!unknown_profile._success && found_unknown_profile, "unknown profile has stable diagnostic code");

    WriteText(root / "Config" / "BuildProfiles.json", R"({"version":1,"profiles":{
        "windows_development":{"platform":"windows_x64","configuration":"development",
        "scenes":["editor://forbidden.alasset"],"additionalAssets":[],
        "dynamicReferencePolicy":"warn","packageFormat":"loose"}}})");
    const auto editor_profile = Build::BuildAssetGraphCollector::Collect(request);
    bool found_invalid_uri = false;
    for (const auto &diagnostic : editor_profile._diagnostics)
        found_invalid_uri = found_invalid_uri || diagnostic._code == "INVALID_URI";
    Require(!editor_profile._success && found_invalid_uri, "editor URI is rejected by profile validation");
    WriteBuildProfile(root, "warn");

    const fs::path database_path = root / "Library/AssetDatabase.json";
    std::string duplicate_database = ReadText(database_path);
    const size_t database_end = duplicate_database.rfind(']');
    Require(database_end != std::string::npos, "duplicate database fixture boundary");
    duplicate_database.insert(database_end,
                               ", {\"guid\":\"10000000-0000-0000-0000-000000000001\",\"path\":\"project://Scenes/duplicate.almap\","
                               "\"type\":\"Ailu::SceneManagement::Scene\"}");
    WriteText(database_path, duplicate_database);
    const auto duplicate_guid = Build::BuildAssetGraphCollector::Collect(request);
    bool found_duplicate_guid = false;
    for (const auto &diagnostic : duplicate_guid._diagnostics)
        found_duplicate_guid = found_duplicate_guid || diagnostic._code == "DUPLICATE_GUID";
    Require(!duplicate_guid._success && found_duplicate_guid, "duplicate GUID has stable diagnostic code");
    WriteAssetDatabase(database_path);

    std::string missing_database = ReadText(database_path);
    fs::remove(database_path);
    const auto missing_database_result = Build::BuildAssetGraphCollector::Collect(request);
    bool found_missing_database = false;
    for (const auto &diagnostic : missing_database_result._diagnostics)
        found_missing_database = found_missing_database || diagnostic._code == "ASSET_DB_MISSING";
    Require(!missing_database_result._success && found_missing_database, "missing AssetDatabase has stable diagnostic code");
    WriteText(database_path, missing_database);

    std::string mismatched_scene = ReadText(root / "Assets/Scenes/main.almap");
    const size_t scene_guid_pos = mismatched_scene.find(kSceneGuid);
    Require(scene_guid_pos != std::string::npos, "header mismatch fixture GUID");
    mismatched_scene.replace(scene_guid_pos, std::strlen(kSceneGuid), "10000000-0000-0000-0000-00000000000b");
    WriteText(root / "Assets/Scenes/main.almap", mismatched_scene);
    const auto header_mismatch = Build::BuildAssetGraphCollector::Collect(request);
    bool found_header_mismatch = false;
    for (const auto &diagnostic : header_mismatch._diagnostics)
        found_header_mismatch = found_header_mismatch || diagnostic._code == "HEADER_MISMATCH";
    Require(!header_mismatch._success && found_header_mismatch, "header mismatch has stable diagnostic code");
    CreateFixture(root);

    WriteText(root / "Assets/Materials/main.almat", R"({
        "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-000000000003","_asset_type":"Ailu::Render::Material","_asset_name":"main","_dependencies":[]},
        "_shader_guid":"","_keywords":[],"_uint_properties":[],"_float_properties":[],
        "_vector_properties":[],"_int_vector_properties":[],
        "_texture_properties":[{"_name":"albedo","_texture_guid":"10000000-0000-0000-0000-00000000ffff",
            "_sampling":{"_override_sampler":false,"_sampler_desc":{"_filter":"kTrilinear","_address_u":"kRepeat","_address_v":"kRepeat","_address_w":"kRepeat",
            "_max_anisotropy":16,"_mip_bias":0,"_min_lod":0,"_max_lod":3.402823466e+38,"_border_color":{"x":0,"y":0,"z":0,"w":0}},
            "_apply_view_mip_bias":true}}],"_color_properties":[]})");
    const auto broken = Build::BuildAssetGraphCollector::Collect(request);
    Require(!broken._success, "missing reference fails collection");
    bool found_missing = false;
    bool found_missing_chain = false;
    for (const auto &diagnostic : broken._diagnostics)
    {
        found_missing = found_missing || diagnostic._code == "MISSING_GUID";
        found_missing_chain = found_missing_chain ||
            (diagnostic._code == "MISSING_GUID" && !diagnostic._reference_chain.empty());
    }
    Require(found_missing, "missing reference has stable diagnostic code");
    Require(found_missing_chain, "missing reference preserves a reference chain");

    CreateFixture(root);
    std::string widget_with_missing_texture = ReadText(root / "Assets/Widgets/main.alwidget");
    const size_t widget_texture_pos = widget_with_missing_texture.find(kWidgetTextureGuid);
    Require(widget_texture_pos != std::string::npos, "widget missing texture fixture GUID");
    widget_with_missing_texture.replace(widget_texture_pos, std::strlen(kWidgetTextureGuid),
                                        "10000000-0000-0000-0000-0000000000aa");
    WriteText(root / "Assets/Widgets/main.alwidget", widget_with_missing_texture);
    const auto broken_widget = Build::BuildAssetGraphCollector::Collect(request);
    bool found_widget_missing = false;
    bool found_widget_origin = false;
    for (const auto &diagnostic : broken_widget._diagnostics)
    {
        if (diagnostic._code != "MISSING_GUID")
            continue;
        found_widget_missing = true;
        for (const auto &origin : diagnostic._reference_chain)
            found_widget_origin = found_widget_origin || origin.find("_texture_guid") != String::npos;
    }
    Require(!broken_widget._success && found_widget_missing,
            "missing WidgetAsset image texture fails collection");
    Require(found_widget_origin, "missing widget texture diagnostic keeps its field origin");

    CreateFixture(root);
    const char *kBrushBackground = "10000000-0000-0000-0000-00000000001e";
    const char *kBrushFill = "10000000-0000-0000-0000-00000000001f";
    const char *kBrushColor = "10000000-0000-0000-0000-000000000020";
    const char *kBrushNone = "10000000-0000-0000-0000-000000000021";
    const char *kBrushDefault = "10000000-0000-0000-0000-000000000022";
    std::string brush_database = ReadText(root / "Library/AssetDatabase.json");
    for (const auto &[guid, name] : {std::pair{kBrushBackground, "brush-background"}, std::pair{kBrushFill, "brush-fill"},
                                    std::pair{kBrushColor, "brush-color"}, std::pair{kBrushNone, "brush-none"}, std::pair{kBrushDefault, "brush-default"}})
    {
        std::string texture = ReadText(root / "Assets/Textures/hud.altex");
        const auto identity = texture.find(kWidgetTextureGuid);
        Require(identity != std::string::npos, "clone independent brush texture identity");
        texture.replace(identity, std::strlen(kWidgetTextureGuid), guid);
        WriteText(root / "Assets/Textures" / (std::string(name) + ".altex"), texture);
        const std::string entry = ",{\"guid\":\"" + std::string(guid) + "\",\"path\":\"project://Textures/" + name +
            ".altex\",\"type\":\"Ailu::Render::Texture2D\"}";
        brush_database.insert(brush_database.rfind(']'), entry);
    }
    WriteText(root / "Library/AssetDatabase.json", brush_database);
    std::string brush_widget = ReadText(root / "Assets/Widgets/main.alwidget");
    const std::string brush_nodes = ", {\"_type_name\":\"Ailu::UI::ProgressBar\",\"_name\":\"BrushProgress\","
        "\"_background\":{\"_type\":4,\"_texture_guid\":\"" + std::string(kBrushBackground) +
        "\"},\"_fill\":{\"_type\":\"kNineSlice\",\"_texture_guid\":\"" + kBrushFill + "\"}},"
        "{\"_type_name\":\"Ailu::UI::ProgressBar\",\"_name\":\"InactiveProgress\","
        "\"_background\":{\"_type\":\"kColor\",\"_texture_guid\":\"" + kBrushColor +
        "\"},\"_fill\":{\"_type\":\"kNone\",\"_texture_guid\":\"" + kBrushNone + "\"}},"
        "{\"_type_name\":\"Ailu::UI::ProgressBar\",\"_name\":\"DefaultProgress\","
        "\"_background\":{\"_texture_guid\":\"" + kBrushDefault + "\"}}";
    brush_widget.insert(brush_widget.rfind(']'), brush_nodes);
    WriteText(root / "Assets/Widgets/main.alwidget", brush_widget);
    const auto brush_closure = Build::BuildAssetGraphCollector::Collect(request);
    Require(brush_closure._success && FindNode(brush_closure, kBrushBackground) && FindNode(brush_closure, kBrushFill),
            "active ProgressBar BackdropBlur and NineSlice textures enter strict package closure through actual Widget typed fields");
    const auto *brush_widget_node = FindNode(brush_closure, kWidgetGuid);
    Require(brush_widget_node != nullptr, "brush closure retains the owning Widget node");
    for (const auto &[guid, origin] : {std::pair{kBrushBackground, "Root/RootCanvas/BrushProgress._background._texture_guid"},
                                      std::pair{kBrushFill, "Root/RootCanvas/BrushProgress._fill._texture_guid"}})
    {
        const auto *texture_node = FindNode(brush_closure, guid);
        Require(texture_node && texture_node->_package_required &&
            std::any_of(brush_widget_node->_references.begin(), brush_widget_node->_references.end(), [&](const auto &reference)
            {
                return reference._guid == Guid(guid) && reference._kind == EAssetReferenceKind::kRuntimeRequired &&
                    reference._dependency_type == EAssetDependencyType::kRuntime && reference._origin_field == origin;
            }), "active brush textures remain package-required with Required runtime references and exact field origins");
    }
    for (const auto &[guid, origin] : {std::pair{kBrushColor, "Root/RootCanvas/InactiveProgress._background._texture_guid"},
                                      std::pair{kBrushNone, "Root/RootCanvas/InactiveProgress._fill._texture_guid"},
                                      std::pair{kBrushDefault, "Root/RootCanvas/DefaultProgress._background._texture_guid"}})
    {
        const auto *texture_node = FindNode(brush_closure, guid);
        Require(texture_node && texture_node->_package_required &&
            std::any_of(brush_widget_node->_references.begin(), brush_widget_node->_references.end(), [&](const auto &reference)
            {
                return reference._guid == Guid(guid) && reference._kind == EAssetReferenceKind::kOptionalRuntime &&
                    reference._dependency_type == EAssetDependencyType::kRuntime && reference._origin_field == origin;
            }) && std::none_of(brush_widget_node->_references.begin(), brush_widget_node->_references.end(), [&](const auto &reference)
            {
                return reference._guid == Guid(guid) && reference._kind == EAssetReferenceKind::kRuntimeRequired;
            }), "inactive brush textures retain package closure and exact OptionalRuntime origins without eager Required references");
    }
    Require(brush_widget_node && std::any_of(brush_widget_node->_references.begin(), brush_widget_node->_references.end(), [&](const auto &reference)
        { return reference._guid == Guid(kBrushFill) && reference._origin_field == "Root/RootCanvas/BrushProgress._fill._texture_guid"; }),
            "shared Widget extraction preserves active brush field origin in BuildGraph");
    const auto missing_brush_position = brush_widget.find(kBrushFill);
    Require(missing_brush_position != std::string::npos, "locate active brush-only texture fixture reference");
    brush_widget.replace(missing_brush_position, std::strlen(kBrushFill), "10000000-0000-0000-0000-0000000000ab");
    WriteText(root / "Assets/Widgets/main.alwidget", brush_widget);
    const auto missing_brush = Build::BuildAssetGraphCollector::Collect(request);
    bool active_brush_origin = false;
    for (const auto &diagnostic : missing_brush._diagnostics)
    {
        if (diagnostic._code != "MISSING_GUID")
        {
            continue;
        }
        for (const auto &origin : diagnostic._reference_chain)
        {
            active_brush_origin |= origin.find("Root/RootCanvas/BrushProgress._fill._texture_guid") != String::npos;
        }
    }
    Require(!missing_brush._success && active_brush_origin, "missing active brush dependency fails closure with its exact nested Widget field origin");

    CreateFixture(root);
    const char *kNestedSkeleton = "10000000-0000-0000-0000-000000000023";
    const char *kTopSkeleton = "10000000-0000-0000-0000-000000000024";
    std::string target_database = ReadText(root / "Library/AssetDatabase.json");
    for (const auto &[guid, name] : {std::pair{kNestedSkeleton, "nested-target"}, std::pair{kTopSkeleton, "top-target"}})
    {
        std::string skeleton = ReadText(root / "Assets/Animations/main.alskeleton");
        const auto identity = skeleton.find(kSkeletonGuid);
        Require(identity != std::string::npos, "clone independent Mesh target Skeleton fixture");
        skeleton.replace(identity, std::strlen(kSkeletonGuid), guid);
        WriteText(root / "Assets/Animations" / (std::string(name) + ".alskeleton"), skeleton);
        const std::string entry = ",{\"guid\":\"" + std::string(guid) + "\",\"path\":\"project://Animations/" + name +
            ".alskeleton\",\"type\":\"Ailu::SkeletonAsset\"}";
        target_database.insert(target_database.rfind(']'), entry);
    }
    WriteText(root / "Library/AssetDatabase.json", target_database);
    MeshAssetDocument target_mesh;
    JsonArchive target_archive;
    target_archive.Load(root / "Assets/Meshes/main.almesh");
    Require(target_archive.IsLoaded(), "read actual Mesh document for effective import target closure");
    target_archive >> target_mesh;
    target_mesh._skeleton = Guid::EmptyGuid();
    target_mesh._import_setting._skeleton = Guid(kNestedSkeleton);
    SaveDocument(root / "Assets/Meshes/main.almesh", target_mesh);
    const auto nested_target = Build::BuildAssetGraphCollector::Collect(request);
    const auto *nested_mesh_node = FindNode(nested_target, kMeshGuid);
    Require(nested_target._success && FindNode(nested_target, kNestedSkeleton) && !FindNode(nested_target, kTopSkeleton) && nested_mesh_node &&
                std::any_of(nested_mesh_node->_references.begin(), nested_mesh_node->_references.end(), [&](const auto &reference)
                { return reference._guid == Guid(kNestedSkeleton) && reference._origin_field == "ImportSetting.Skeleton"; }),
            "effective nested Mesh import target enters package closure with its field origin, independent of startup roots");
    target_mesh._skeleton = Guid(kTopSkeleton);
    SaveDocument(root / "Assets/Meshes/main.almesh", target_mesh);
    const auto top_target = Build::BuildAssetGraphCollector::Collect(request);
    Require(top_target._success && FindNode(top_target, kTopSkeleton) && !FindNode(top_target, kNestedSkeleton),
            "top-level Mesh Skeleton overrides the inactive nested import target in package closure");
    target_mesh._header._dependencies.emplace_back(Guid(kNestedSkeleton), EAssetDependencyType::kRuntime);
    SaveDocument(root / "Assets/Meshes/main.almesh", target_mesh);
    const auto independent_header = Build::BuildAssetGraphCollector::Collect(request);
    Require(independent_header._success && FindNode(independent_header, kTopSkeleton) && FindNode(independent_header, kNestedSkeleton),
            "effective Mesh target selection does not erase an independently authored header dependency");
    target_mesh._header._dependencies.clear();
    target_mesh._skeleton = Guid::EmptyGuid();
    target_mesh._import_setting._skeleton = Guid("10000000-0000-0000-0000-0000000000ac");
    SaveDocument(root / "Assets/Meshes/main.almesh", target_mesh);
    const auto missing_target = Build::BuildAssetGraphCollector::Collect(request);
    bool nested_target_origin = false;
    for (const auto &diagnostic : missing_target._diagnostics)
    {
        if (diagnostic._code != "MISSING_GUID")
        {
            continue;
        }
        for (const auto &origin : diagnostic._reference_chain)
        {
            nested_target_origin |= origin.find("ImportSetting.Skeleton") != String::npos;
        }
    }
    Require(!missing_target._success && nested_target_origin, "missing effective Mesh import target fails package closure with nested field origin");

    CreateFixture(root);
    std::string legacy_scene = ReadText(root / "Assets/Scenes/main.almap");
    const size_t embedded_reference_pos = legacy_scene.find(kEmbeddedMaterialGuid);
    Require(embedded_reference_pos != std::string::npos, "legacy manifest scene reference fixture");
    const size_t embedded_reference_start = embedded_reference_pos > 0u && legacy_scene[embedded_reference_pos - 1u] == ','
        ? embedded_reference_pos - 1u : embedded_reference_pos;
    size_t embedded_reference_end = embedded_reference_pos + std::strlen(kEmbeddedMaterialGuid);
    if (embedded_reference_end < legacy_scene.size() && legacy_scene[embedded_reference_end] == ',')
        ++embedded_reference_end;
    legacy_scene.erase(embedded_reference_start, embedded_reference_end - embedded_reference_start);
    WriteText(root / "Assets/Scenes/main.almap", legacy_scene);

    std::string legacy_mesh = ReadText(root / "Assets/Meshes/embedded.almesh");
    const size_t embedded_manifest_pos = legacy_mesh.find("\"_embedded_materials\"");
    Require(embedded_manifest_pos != std::string::npos, "embedded manifest fixture field");
    const size_t embedded_manifest_start = legacy_mesh.rfind(',', embedded_manifest_pos);
    Require(embedded_manifest_start != std::string::npos, "embedded manifest fixture separator");
    const size_t legacy_object_end = legacy_mesh.find_last_of('}');
    Require(legacy_object_end > embedded_manifest_start, "embedded manifest fixture object end");
    legacy_mesh.erase(embedded_manifest_start, legacy_object_end - embedded_manifest_start);
    WriteText(root / "Assets/Meshes/embedded.almesh", legacy_mesh);
    const auto legacy_warn = Build::BuildAssetGraphCollector::Collect(request);
    bool found_manifest_warning = false;
    for (const auto &diagnostic : legacy_warn._diagnostics)
        found_manifest_warning = found_manifest_warning ||
            (diagnostic._code == "EMBEDDED_MATERIAL_MANIFEST_MISSING" &&
             diagnostic._severity == Build::EBuildDiagnosticSeverity::kWarning);
    Require(legacy_warn._success && found_manifest_warning, "legacy embedded material manifest warns in development");
    WriteBuildProfile(root, "strict");
    const auto legacy_strict = Build::BuildAssetGraphCollector::Collect(request);
    bool found_manifest_error = false;
    for (const auto &diagnostic : legacy_strict._diagnostics)
        found_manifest_error = found_manifest_error ||
            (diagnostic._code == "EMBEDDED_MATERIAL_MANIFEST_MISSING" &&
             diagnostic._severity == Build::EBuildDiagnosticSeverity::kError);
    Require(!legacy_strict._success && found_manifest_error, "legacy embedded material manifest fails in strict mode");


    CreateFixture(root);
    const char *style_guid = "10000000-0000-0000-0000-00000000001e";
    const char *progress_guid = "10000000-0000-0000-0000-00000000001f";
    auto texture_document = ReadText(root / "Assets/Textures/hud.altex");
    for (const auto &[guid, name] : {std::pair{style_guid, "style"}, std::pair{progress_guid, "progress"}})
    {
        auto document = texture_document;
        document.replace(document.find(kWidgetTextureGuid), std::strlen(kWidgetTextureGuid), guid);
        WriteText(root / "Assets/Textures" / (std::string(name) + ".altex"), document);
    }
    auto database = ReadText(root / "Library/AssetDatabase.json");
    const auto end_assets = database.find_last_of(']');
    Require(end_assets != std::string::npos, "brush fixture asset array found");
    database.insert(end_assets, R"(,{"guid":"10000000-0000-0000-0000-00000000001e","path":"project://Textures/style.altex","type":"Ailu::Render::Texture2D"},
        {"guid":"10000000-0000-0000-0000-00000000001f","path":"project://Textures/progress.altex","type":"Ailu::Render::Texture2D"})");
    WriteText(root / "Library/AssetDatabase.json", database);
    WriteText(root / "Assets/Widgets/main.alwidget", R"({
        "_header":{"_format_version":1,"_guid":"10000000-0000-0000-0000-00000000001a","_asset_type":"Ailu::WidgetAsset","_asset_name":"main","_dependencies":[]},
        "_design_size":[1920,1080],"_metadata":{"_texture_guid":"10000000-0000-0000-0000-0000000000aa"},
        "_root":{"_type_name":"Ailu::UI::Canvas","_name":"RootCanvas","_guid":"10000000-0000-0000-0000-0000000000fe",
            "_style_override":{"_override_mask":0,"_background":{"_type":"kColor","_texture_guid":"10000000-0000-0000-0000-00000000001e"},
                "_metadata":{"_texture_guid":"10000000-0000-0000-0000-0000000000ab"}},
            "_children":[{"_type_name":"Ailu::UI::ProgressBar","_name":"Health","_guid":"10000000-0000-0000-0000-0000000000fd",
                "_fill":{"_type":"kTexture","_texture_guid":"10000000-0000-0000-0000-00000000001f"},"_children":[]},
                {"_type_name":"Ailu::UI::Button","_name":"Pause","_guid":"10000000-0000-0000-0000-0000000000fc",
                 "_style_override":{"_override_mask":0,"_hovered":{"_background":{"_type":"kTexture",
                     "_texture_guid":"10000000-0000-0000-0000-00000000001e"},
                     "_foreground":{"_type":"kTexture","_texture_guid":"10000000-0000-0000-0000-0000000000ad"}}},"_children":[]}]}})");
    const auto brush_graph = Build::BuildAssetGraphCollector::Collect(request);
    Require(brush_graph._success && FindNode(brush_graph, style_guid) != nullptr && FindNode(brush_graph, progress_guid) != nullptr,
            "style-only and ProgressBar-only textures independently enter the closure");
    const auto *persisted_brush_widget_node = FindNode(brush_graph, kWidgetGuid);
    bool style_origin = false, progress_origin = false, button_origin = false;
    Require(persisted_brush_widget_node != nullptr, "brush widget is in graph");
    for (const auto &reference : persisted_brush_widget_node->_references)
    {
        style_origin |= reference._guid == Guid(style_guid) && reference._origin_field == "Root/RootCanvas._style_override._background._texture_guid";
        progress_origin |= reference._guid == Guid(progress_guid) && reference._origin_field == "Root/RootCanvas/Health._fill._texture_guid";
        button_origin |= reference._guid == Guid(style_guid) && reference._origin_field == "Root/RootCanvas/Pause._style_override._hovered._background._texture_guid";
        Require(reference._guid != Guid(kWidgetElementIdentityGuid) && reference._origin_field.find("metadata") == String::npos,
                "element and arbitrary metadata GUIDs are excluded");
    }
    Require(style_origin && progress_origin && button_origin, "all real brush fields preserve exact origin paths even when masked/inactive");
    Require(FindNode(brush_graph, "10000000-0000-0000-0000-0000000000ad") == nullptr,
            "unknown Button state foreground is not a serialized resource field and cannot enter the closure");
    const auto brush_bytes = ReadText(root / "Assets/Widgets/main.alwidget");
    auto missing_brush_document = brush_bytes;
    missing_brush_document.replace(missing_brush_document.find(progress_guid), std::strlen(progress_guid), "10000000-0000-0000-0000-0000000000ac");
    WriteText(root / "Assets/Widgets/main.alwidget", missing_brush_document);
    const auto missing_brush_graph = Build::BuildAssetGraphCollector::Collect(request);
    bool missing_brush_origin = false;
    for (const auto &diagnostic : missing_brush_graph._diagnostics)
    {
        for (const auto &origin : diagnostic._reference_chain)
        {
            missing_brush_origin |= diagnostic._code == "MISSING_GUID" && origin.find("Health._fill._texture_guid") != String::npos;
        }
    }
    Require(!missing_brush_graph._success && missing_brush_origin, "missing brush resource fails with its actual field origin");
    WriteText(root / "Assets/Widgets/main.alwidget", brush_bytes);
    const auto brush_graph_again = Build::BuildAssetGraphCollector::Collect(request);
    Require(brush_graph_again._success && brush_graph_again._graph_hash == brush_graph._graph_hash &&
            ReadText(root / "Assets/Widgets/main.alwidget") == brush_bytes, "brush closure is deterministic and read-only");

    LogMgr::Shutdown();
    fs::current_path(initial_directory);
    if (!preserve_artifacts)
    {
        fs::remove_all(root);
    }
    std::cout << "PASS: BuildAssetGraph CPU-only closure, diagnostics and deterministic reports\n";
    return 0;
}
