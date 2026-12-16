#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/ShaderDocuments.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/MaterialDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetEditor.h"
#include "Assets/MeshArtifact.h"
#include "Assets/TerrainAssetDocument.h"
#include "BuildPipeline/PackageManifest.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Texture.h"
#include "Render/Mesh.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/PrefabSystem.h"
#include "Assets/PrefabAsset.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainQuery.h"

#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;

    Guid FixedGuid(u32 index) { return Guid(std::format("d2000000-0000-4000-8000-{:012x}", index)); }

    void Require(bool value, const String &message)
    {
        if (!value)
        {
            throw std::runtime_error(message);
        }
    }

    void Write(const Path &path, StringView bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        Require(output.good(), "Cannot write " + path.string());
    }

    template<typename T> void SaveDocument(const Path &path, T &document)
    {
        fs::create_directories(path.parent_path());
        JsonArchive archive;
        SerializerWrapper<T>::Serialize(&document, archive);
        Require(archive.Save(path.wstring()), "Cannot serialize " + path.string());
    }

    AssetDocumentHeader Header(u32 index, String name, String type)
    {
        AssetDocumentHeader header;
        header._guid = FixedGuid(index).ToString();
        header._asset_name = std::move(name);
        header._asset_type = std::move(type);
        return header;
    }

    f32 MainHeight(f32 x, f32 z)
    {
        const double peak_x = (double(x) - 480.0) / 180.0, peak_z = (double(z) - 580.0) / 140.0;
        return static_cast<f32>(-8.0 + .008 * x - .004 * z + 28.0 * std::exp(-(peak_x * peak_x + peak_z * peak_z)) +
                                3.0 * std::sin(double(x) / 90.0) * std::cos(double(z) / 130.0));
    }

    void SaveLayerTexture(const Path &project, u32 layer, std::array<u8, 3> rgb)
    {
        std::array<u8, 34> bytes = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 40};
        for (u32 pixel = 0; pixel < 4u; ++pixel)
        {
            bytes[18u + pixel * 4u] = rgb[2];
            bytes[19u + pixel * 4u] = rgb[1];
            bytes[20u + pixel * 4u] = rgb[0];
            bytes[21u + pixel * 4u] = 255;
        }
        const String stem = "Layer" + std::to_string(layer);
        Write(project / "Assets/Textures" / (stem + ".tga"), {reinterpret_cast<const char *>(bytes.data()), bytes.size()});
        const String document = "{\"_header\":{\"_format_version\":1,\"_guid\":\"" + FixedGuid(10u + layer).ToString() +
            "\",\"_asset_type\":\"Ailu::Render::Texture2D\",\"_asset_name\":\"" + stem +
            "\",\"_dependencies\":[]},\"_file\":\"" + stem + ".tga\",\"_import_setting\":{\"_content\":\"kColor\","
            "\"_is_srgb\":true,\"_generate_mipmap\":true,\"_is_readable\":false,\"_max_size\":\"k2048x2048\","
            "\"_compression\":\"kNone\",\"_compression_quality\":\"kFast\"}}";
        Write(project / "Assets/Textures" / (stem + ".alasset"), document);
        const auto registered = AssetSystem::Get().Authoring().RegisterDocument("project://Textures/" + stem + ".alasset");
        Require(registered._success && registered._guid == FixedGuid(10u + layer), "Texture metadata registration: " + registered._message);
    }

    Ref<TerrainAsset> Terrain(const Path &project, const String &name, u32 index, bool main_terrain)
    {
        TerrainData data;
        const u32 resolution = main_terrain ? 1025u : 129u;
        String error;
        Require(CreateFlatTerrain({resolution, resolution}, {float(resolution - 1u), float(resolution - 1u)}, -3, data, &error), error);
        data._layers.clear();
        for (u32 layer = 0u; layer < 4u; ++layer)
        {
            TerrainLayer description;
            description._guid = FixedGuid(20u + layer);
            description._name = "Layer" + std::to_string(layer);
            description._albedo = FixedGuid(10u + layer);
            description._tile_size = 16.0f;
            description._roughness = .2f + .2f * layer;
            data._layers.push_back(description);
        }
        for (u32 z = 0; z < resolution; ++z)
        {
            for (u32 x = 0; x < resolution; ++x)
            {
                f32 height = -3.0f;
                if (main_terrain)
                {
                    height = MainHeight(float(x), float(z));
                }
                else if (name == "Plane")
                {
                    height = 2.0f + .1f * x - .2f * z;
                }
                else if (name == "Saddle")
                {
                    height = x == 1u && z == 1u ? 4.0f : 0.0f;
                }
                data._heights[static_cast<size_t>(z) * resolution + x] = height;
            }
        }
        const u32 cells = resolution - 1u;
        for (u32 z = 0; z < cells; ++z)
        {
            for (u32 x = 0; x < cells; ++x)
            {
                const size_t offset = (static_cast<size_t>(z) * cells + x) * 4u;
                std::fill(data._weights.begin() + offset, data._weights.begin() + offset + 4u, 0u);
                const u32 quadrant = (x >= cells / 2u ? 1u : 0u) + (z >= cells / 2u ? 2u : 0u);
                data._weights[offset + quadrant] = 255u;
                if (main_terrain && x >= cells / 2u - 8u && x < cells / 2u + 8u)
                {
                    const u32 first = z >= cells / 2u ? 2u : 0u;
                    const u32 second_weight = ((x - (cells / 2u - 8u)) * 255u + 7u) / 15u;
                    data._weights[offset + first] = static_cast<u8>(255u - second_weight);
                    data._weights[offset + first + 1u] = static_cast<u8>(second_weight);
                }
            }
        }
        auto object = MakeRef<TerrainAsset>(name);
        Require(object->SetData(std::move(data), &error), name + ": " + error);
        // Register metadata first so production CreateAndSave preserves the fixed fixture identity.
        TerrainAssetDocument placeholder;
        placeholder._header = Header(index, name, "Ailu::TerrainAsset");
        placeholder._size = object->GetData()._size;
        placeholder._height_resolution = object->GetData()._height_resolution;
        placeholder._weight_resolution = object->GetData()._weight_resolution;
        for (const auto &layer : object->GetData()._layers)
        {
            placeholder._layers.push_back({layer._guid.ToString(), layer._name, layer._albedo.ToString(), "", "", layer._tile_size,
                                           layer._roughness, layer._normal_strength});
        }
        const String uri = "project://Terrain/" + name + ".alasset";
        SaveDocument(project / "Assets/Terrain" / (name + ".alasset"), placeholder);
        const auto registered = AssetSystem::Get().Authoring().RegisterDocument(uri);
        Require(registered._success && registered._guid == FixedGuid(index), "Terrain metadata registration: " + registered._message);
        const auto created = AssetSystem::Get().Authoring().CreateAndSave(uri, object, true);
        Require(created._success && created._guid == FixedGuid(index), "Terrain durable Authoring save: " + created._message);
        return object;
    }

    void SaveColliderMesh(const Path &project, bool capsule)
    {
        HeapVector<Vector3f, EMemoryTag::kResource> positions, normals;
        HeapVector<Vector4f, EMemoryTag::kResource> tangents;
        HeapVector<Vector2f, EMemoryTag::kResource> uvs;
        HeapVector<u32, EMemoryTag::kResource> indices;
        constexpr u32 kRings = 16u, kSegments = 24u;
        for (u32 ring = 0u; ring <= kRings; ++ring)
        {
            const f32 angle = float(ring) * 3.14159265359f / kRings;
            for (u32 segment = 0u; segment <= kSegments; ++segment)
            {
                const f32 phi = float(segment) * 6.28318530718f / kSegments;
                const Vector3f normal(std::sin(angle) * std::cos(phi), std::cos(angle), std::sin(angle) * std::sin(phi));
                Vector3f point = normal * (capsule ? .7f : 1.0f);
                if (capsule)
                {
                    point.y += ring <= kRings / 2u ? 1.0f : -1.0f;
                }
                positions.push_back(point);
                normals.push_back(normal);
                tangents.emplace_back(-std::sin(phi), 0, std::cos(phi), 1);
                uvs.emplace_back(float(segment) / kSegments, float(ring) / kRings);
            }
        }
        for (u32 ring = 0u; ring < kRings; ++ring)
        {
            for (u32 segment = 0u; segment < kSegments; ++segment)
            {
                const u32 first = ring * (kSegments + 1u) + segment, second = first + kSegments + 1u;
                indices.insert(indices.end(), {first, first + 1u, second, first + 1u, second + 1u, second});
            }
        }
        const String name = capsule ? "Capsule" : "Sphere";
        Render::Mesh mesh(name);
        const u32 vertex_count = static_cast<u32>(positions.size());
        mesh.SetVertices(std::move(positions));
        mesh.SetNormals(std::move(normals));
        mesh.SetTangents(std::move(tangents));
        mesh.SetUVs(std::move(uvs));
        mesh.AddSubmesh(indices);
        mesh.SetVerticesCount(vertex_count);
        const Vector3f extent = capsule ? Vector3f(.7f, 1.7f, .7f) : Vector3f(1);
        mesh.SetBounds(Vector<AABB>(2u, AABB(-extent, extent)));
        MeshArtifact artifact;
        AssetArtifactKey key;
        key._artifact_version = kMeshArtifactVersion;
        Vector<u8> bytes;
        Require(BuildMeshArtifact(mesh, artifact) && SerializeMeshArtifact(artifact, key, bytes), "Native mesh encoding");
        Write(project / "Assets/Meshes" / (name + ".almesh"), {reinterpret_cast<const char *>(bytes.data()), bytes.size()});
        MeshAssetDocument document;
        document._header = Header(capsule ? 32u : 31u, name, "Ailu::Render::Mesh");
        document._file = name + ".almesh";
        SaveDocument(project / "Assets/Meshes" / (name + ".alasset"), document);
        Require(AssetSystem::Get().Authoring().RegisterDocument("project://Meshes/" + name + ".alasset")._success, "Native mesh metadata");
    }

    ECS::Entity Add(Scene &scene, u32 index, const String &name, Vector3f position)
    {
        const auto entity = scene.AddObject(name, FixedGuid(index));
        scene.GetRegister().GetComponent<ECS::TransformComponent>(entity)->SetLocalPosition(position);
        return entity;
    }

    void TerrainEntity(Scene &scene, u32 index, const String &name, u32 asset, Vector3f position)
    {
        const auto entity = Add(scene, index, name, position);
        auto &component = scene.GetRegister().AddComponent<ECS::TerrainComponent>(entity);
        scene.GetRegister().GetComponent<ECS::TagComponent>(entity)->_layer_mask = 1u | 65536u;
        component._terrain.SetGuid(FixedGuid(asset));
        component._lod_error = 2;
        component._enable_collision = true;
        component._cast_shadow = true;
    }

    void Camera(Scene &scene, u32 index, const String &name, Vector3f position, Vector3f forward, bool main_camera)
    {
        const auto entity = Add(scene, index, name, position);
        auto &registry = scene.GetRegister();
        if (main_camera)
        {
            registry.GetComponent<ECS::TagComponent>(entity)->_tag = "MainCamera";
        }
        auto &camera = registry.AddComponent<ECS::CCamera>(entity)._camera;
        camera.SetLens(55.0f, 16.0f / 9.0f, .1f, 4000.0f);
        camera.SetLocalViewAxes(forward, {0, 1, 0});
    }

    void SaveScene(const Path &project, bool variants)
    {
        const String name = variants ? "Variants" : "Main";
        const u32 base = variants ? 200u : 100u;
        Scene scene(name, false);
        if (variants)
        {
            TerrainEntity(scene, base, "Flat", 3, {0, 0, 0});
            TerrainEntity(scene, base + 1u, "Plane", 4, {144, 0, 0});
            TerrainEntity(scene, base + 2u, "Saddle", 5, {288, 0, 0});
            Camera(scene, base + 3u, "MainCamera", {200, 180, -170}, {0, -.5f, 1}, true);
        }
        else
        {
            TerrainEntity(scene, base, "TerrainA", 2, {0, 0, 0});
            TerrainEntity(scene, base + 1u, "TerrainB", 2, {1100, 12, 0});
            Camera(scene, base + 2u, "MainCamera", {512, 350, -380}, {0, -.35f, 1}, true);
            Camera(scene, base + 3u, "SecondaryCamera", {1612, 320, -300}, {0, -.35f, 1}, false);
            for (u32 body = 0; body < 2u; ++body)
            {
                const bool capsule = body != 0;
                const f32 x = capsule ? 129.5f : 126.5f, z = 256.0f;
                const auto entity = Add(scene, base + 4u + body, capsule ? "DropCapsule" : "DropSphere", {x, MainHeight(x, z) + 8.0f, z});
                auto &registry = scene.GetRegister();
                registry.GetComponent<ECS::TagComponent>(entity)->_layer_mask = 1u | 65536u;
                auto &collider = registry.AddComponent<ECS::CCollider>(entity);
                collider._type = capsule ? ECS::EColliderType::kCapsule : ECS::EColliderType::kSphere;
                collider._param = capsule ? Vector3f(.7f, 2.0f, 1) : Vector3f(1, 0, 0);
                registry.AddComponent<ECS::CRigidBody>(entity)._continuous = true;
                auto &mesh = registry.AddComponent<ECS::StaticMeshComponent>(entity);
                mesh._mesh_guid = FixedGuid(capsule ? 32u : 31u);
                mesh._material_guids = {FixedGuid(30)};
            }
        }
        const auto light_entity = Add(scene, base + 10u, "Sun", {0, 400, 0});
        scene.GetRegister().GetComponent<ECS::TransformComponent>(light_entity)->SetLocalRotation(Quaternion::EulerAngles(50, -30, 0));
        auto &light = scene.GetRegister().AddComponent<ECS::LightComponent>(light_entity);
        light._type = ECS::ELightType::kDirectional;
        light._light._intensity = 3;
        light._light._intensity_unit = ECS::ELightIntensityUnit::kUnitlessLegacy;
        light._shadow._is_cast_shadow = true;
        light._shadow._constant_bias = .0001f;
        light._shadow._slope_bias = .5f;
        const auto environment = Add(scene, base + 11u, "Environment", {0, 0, 0});
        scene.GetRegister().AddComponent<ECS::EnvironmentComponent>(environment);
        auto document = MakeRef<SceneAssetDocument>();
        document->_header = Header(variants ? 41u : 40u, name, "Ailu::SceneManagement::Scene");
        String error;
        Require(EntitySerializer::BuildSceneDocument(scene, *document, &error), "Common Scene capture: " + error);
        const String uri = "project://Scenes/" + name + ".almap";
        SaveDocument(project / "Assets/Scenes" / (name + ".almap"), *document);
        Require(AssetSystem::Get().Authoring().RegisterDocument(uri)._success, "Scene metadata registration");
        const auto saved = AssetSystem::Get().Authoring().CreateAndSave(uri, document, true);
        Require(saved._success && saved._guid == FixedGuid(variants ? 41u : 40u), "Scene authoring save: " + saved._message);
    }

    // M5 supplies only original geometric test materials/Prefab assets and a prelit empty scene.
    // Terrain, paths, masks and every final placement are authored later through public MCP tools.
    void SaveM5Seed(const Path &project)
    {
        SaveColliderMesh(project, false);
        SaveColliderMesh(project, true);
        const std::array<Vector4f, 3> colors = {{{.12f, .30f, .08f, 1}, {.32f, .30f, .27f, 1}, {.60f, .36f, .20f, 1}}};
        for (u32 i = 0u; i < 3u; ++i)
        {
            MaterialAssetDocument material;
            material._header = Header(30u + i * 3u, "M5Primitive" + std::to_string(i), "Ailu::Render::Material");
            material._shader_guid = "60fb44b6-864f-4c6a-b49b-f4b26829b57d";
            material._uint_properties = {{"_cull", 0}, {"_surface", 0}, {"_MaterialID", 0}};
            material._float_properties = {{"_RoughnessValue", .8f}, {"_MetallicValue", 0}};
            material._vector_properties = {{"_AlbedoValue", colors[i]}, {"_EmissionValue", {0, 0, 0, -1}}};
            const String uri = "project://Materials/M5Primitive" + std::to_string(i) + ".alasset";
            SaveDocument(project / "Assets/Materials" / ("M5Primitive" + std::to_string(i) + ".alasset"), material);
            Require(AssetSystem::Get().Authoring().RegisterDocument(uri)._success, "M5 primitive material registration");
        }
        // A generic supplied physics probe/controller: no authored world coordinates, no teleport or mouse input.
        Write(project / "Assets/Scripts/ProbeMover.lua", R"lua(local probe = {}
function probe:on_create()
    self._body = physics3d.body(self.entity)
    self._origin = self.entity:get_transform():get_local_position()
    self._elapsed = 0
    self._direction = 1
end
function probe:on_fixed_update(dt)
    local ready, velocity = pcall(physics3d.get_velocity, self._body)
    if not ready then return end
    self._elapsed = self._elapsed + dt
    local position = self.entity:get_transform():get_local_position()
    local travel = position.x - self._origin.x
    if travel >= 20 then self._direction = -1 end
    if travel <= 0 then self._direction = 1 end
    local speed = self._elapsed > 1 and (4 * self._direction) or 0
    physics3d.set_velocity(self._body, Vec3(speed, velocity.y, 0), Vec3(0, 0, 0))
end
return probe
)lua");
        ScriptAssetDocument probe_script;
        probe_script._header = Header(38u, "ProbeMover", "Ailu::ScriptAsset");
        probe_script._file = "ProbeMover.lua";
        SaveDocument(project / "Assets/Scripts/ProbeMover.alasset", probe_script);
        Require(AssetSystem::Get().Authoring().RegisterDocument("project://Scripts/ProbeMover.alasset")._success, "M5 probe script registration");
        const std::array<String, 4> names = {"Tree", "Rock", "DwellingProxy", "ProbeBall"};
        for (u32 i = 0u; i < names.size(); ++i)
        {
            Scene source("M5PrefabSource", false);
            const auto entity = Add(source, 500u + i, names[i], {0, 0, 0});
            auto &registry = source.GetRegister();
            registry.GetComponent<ECS::TagComponent>(entity)->_layer_mask = 1u | 65536u;
            const auto mesh_entity = i == 3u ? entity : source.AddObject(names[i] + " Geometry");
            if (mesh_entity != entity)
                source.Reparent(mesh_entity, entity);
            auto *transform = registry.GetComponent<ECS::TransformComponent>(mesh_entity);
            transform->SetLocalScale(i == 0u ? Vector3f(2, 6, 2) : (i == 2u ? Vector3f(6, 4, 5) : Vector3f(1)));
            registry.GetComponent<ECS::TagComponent>(mesh_entity)->_layer_mask = 1u | 65536u;
            auto &mesh = registry.AddComponent<ECS::StaticMeshComponent>(mesh_entity);
            mesh._mesh_guid = FixedGuid(i == 0u ? 32u : 31u);
            mesh._material_guids = {FixedGuid(30u + std::min(i, 2u) * 3u)};
            if (i == 3u)
            {
                auto &collider = registry.AddComponent<ECS::CCollider>(entity);
                collider._type = ECS::EColliderType::kSphere;
                collider._param = {1, 0, 0};
                registry.AddComponent<ECS::CRigidBody>(entity)._continuous = true;
                registry.AddComponent<ECS::ScriptComponent>(entity)._script_asset = FixedGuid(38u);
            }
            auto prefab = PrefabSystem::CreatePrefabDocument(source, entity);
            Require(prefab != nullptr, "M5 primitive Prefab capture");
            const String uri = "project://Prefabs/" + names[i] + ".alasset";
            prefab->Name(names[i]);
            Require(AssetSystem::Get().Authoring().CreateAndSave(uri, prefab)._success, "M5 primitive Prefab save");
        }
        Scene scene("Main", false);
        Camera(scene, 102u, "MainCamera", {512, 350, -380}, {0, -.35f, 1}, true);
        const auto sun = Add(scene, 110u, "Sun", {0, 400, 0});
        scene.GetRegister().GetComponent<ECS::TransformComponent>(sun)->SetLocalRotation(Quaternion::EulerAngles(50, -30, 0));
        auto &light = scene.GetRegister().AddComponent<ECS::LightComponent>(sun);
        light._type = ECS::ELightType::kDirectional;
        light._light._intensity = 3;
        light._light._intensity_unit = ECS::ELightIntensityUnit::kUnitlessLegacy;
        light._shadow._is_cast_shadow = true;
        light._shadow._constant_bias = .0001f;
        light._shadow._slope_bias = .5f;
        auto document = MakeRef<SceneAssetDocument>();
        document->_header = Header(40u, "Main", "Ailu::SceneManagement::Scene");
        String error;
        Require(EntitySerializer::BuildSceneDocument(scene, *document, &error), error);
        SaveDocument(project / "Assets/Scenes/Main.almap", *document);
        Require(AssetSystem::Get().Authoring().RegisterDocument("project://Scenes/Main.almap")._success, "M5 seed scene metadata registration");
        const auto saved = AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/Main.almap", document, true);
        Require(saved._success, "M5 seed scene save: " + saved._message);
        Write(project / "M5-ASSET-LICENSE.txt", "Original test geometry and flat-color textures generated by AiluEngine fixture; no third-party artwork. "
            "Tree is a capsule, rock/dwelling proxy are spheres. These are functional test proxies, not realistic art. Terrain/placements absent in seed. "
            "ProbeBall uses ordinary Jolt dynamics and a generic Lua controller: settle1s then traverse a20m X interval back/forth at4m/s without teleport. "
            "The author must choose a supported spawn and path crossing a tile boundary. This is a physics test body, not FPS gameplay.\n");
    }

    void ShutdownResources()
    {
        if (AssetSystem::TryGet())
        {
            AssetSystem::Get().BeginShutdown();
            AssetSystem::Get().Drain();
            AssetSystem::Get().ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
    }

    void Manifest(const Path &root, const Path &repo, const Ref<TerrainAsset> &main_terrain, const String &package, const String &failure)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("passed"); writer.Bool(failure.empty());
        writer.Key("failure"); writer.String(failure.c_str());
        writer.Key("validation_level"); writer.String("CPU asset and Scene fixture preparation; GPU/Editor/Player acceptance not run");
        writer.Key("project"); writer.String((root / "project/TerrainM2.ailuproject").generic_string().c_str());
        writer.Key("engine_root"); writer.String((repo / "Engine/Res").generic_string().c_str());
        writer.Key("package"); writer.String(package.c_str());
        writer.Key("package_runtime"); writer.String("not_run");
        writer.Key("guids"); writer.StartObject();
        for (const auto &[name, index] : std::array<std::pair<const char *, u32>, 14>{{{"terrain", 2}, {"flat", 3}, {"plane", 4}, {"saddle", 5},
             {"main", 40}, {"variants", 41}, {"terrain_a", 100}, {"terrain_b", 101}, {"main_camera", 102}, {"secondary_camera", 103},
             {"sphere", 104}, {"capsule", 105}, {"sun", 110}, {"environment", 111}}})
        {
            writer.Key(name); writer.String(FixedGuid(index).ToString().c_str());
        }
        writer.EndObject();
        writer.Key("main_camera"); writer.StartObject();
        writer.Key("position"); writer.StartArray(); writer.Double(512); writer.Double(350); writer.Double(-380); writer.EndArray();
        writer.Key("forward"); writer.StartArray(); writer.Double(0); writer.Double(-.35); writer.Double(1); writer.EndArray();
        writer.Key("vertical_fov_degrees"); writer.Double(55); writer.EndObject();
        writer.Key("height_function"); writer.String("-8+.008*x-.004*z+28*exp(-((x-480)/180)^2-((z-580)/140)^2)+3*sin(x/90)*cos(z/130)");
        writer.Key("cpu_samples"); writer.StartArray();
        if (main_terrain)
        {
            for (const auto point : {Vector2f{0, 0}, Vector2f{128, 256}, Vector2f{128.25f, 255.75f}, Vector2f{480, 580},
                                     Vector2f{512, 512}, Vector2f{1024, 1024}})
            {
                TerrainSample sample;
                Require(SampleSurface(main_terrain->GetData(), point, sample), "Fixture canonical surface sample");
                writer.StartObject();
                writer.Key("x"); writer.Double(point.x); writer.Key("z"); writer.Double(point.y);
                writer.Key("height"); writer.Double(sample._position.y); writer.Key("slope_degrees"); writer.Double(sample._slope_deg);
                writer.Key("weights"); writer.StartArray();
                for (const auto weight : sample._weights)
                {
                    writer.Double(weight);
                }
                writer.EndArray(); writer.EndObject();
            }
        }
        writer.EndArray();
        writer.Key("inputs_fnv1a64"); writer.StartObject();
        Vector<Path> files;
        if (fs::exists(root / "project/Assets"))
        {
            for (const auto &entry : fs::recursive_directory_iterator(root / "project/Assets"))
            {
                if (entry.is_regular_file())
                {
                    files.push_back(entry.path());
                }
            }
        }
        std::sort(files.begin(), files.end());
        for (const auto &file : files)
        {
            const String relative = file.lexically_relative(root).generic_string();
            writer.Key(relative.c_str()); writer.String(Build::PackageManifestReader::HashFile(file.wstring()).c_str());
        }
        writer.EndObject(); writer.EndObject();
        Write(root / "FixtureManifest.json", {buffer.GetString(), buffer.GetSize()});
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    if (argc < 3 || argc > 4)
    {
        std::cerr << "usage: TerrainFixtureTool <fresh-F-output> <repo-root> [official-suite-dir]\n";
        return 2;
    }
    const Path root = fs::absolute(argv[1]).lexically_normal(), repo = fs::absolute(argv[2]).lexically_normal();
    const bool m5_seed = argc == 4 && String(argv[3]) == "--m5-seed";
    const Path suite = argc == 4 && !m5_seed ? fs::absolute(argv[3]).lexically_normal() : Path{};
    if (!root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/") || fs::exists(root) || !fs::is_regular_file(repo / "Engine/Res/assetdb.alasset"))
    {
        return 2;
    }
    fs::create_directories(root / "project/Assets");
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "TerrainFixtureBackground");
    JobSystem::Init(2u);
    Ref<TerrainAsset> main_terrain;
    String failure, package_path;
    try
    {
        const Path project = root / "project";
        Write(project / "Library/AssetDatabase.json", "{\"assets\":[]}");
        Write(project / "TerrainM2.ailuproject", R"({"_file_version":1,"_engine_version":"0.1.0","_project_name":"TerrainM2",
            "_project_guid":"d2000000-0000-4000-8000-000000000001","_startup_scene":"project://Scenes/Main.almap",
            "_asset_directory":"Assets","_config_directory":"Config","_library_directory":"Library","_build_directory":"Build"})");
        Write(project / "Config/BuildProfiles.json", R"({"version":1,"profiles":{"terrain":{
            "platform":"windows_x64","configuration":"development","scenes":["project://Scenes/Main.almap","project://Scenes/Variants.almap"],
            "additionalAssets":[],"dynamicReferencePolicy":"strict","shaderPolicy":"strict","packageFormat":"loose"}}})");
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = repo / "Engine/Res";
        config._project_root = project;
        config._project_asset_root = project / "Assets";
        config._project_library_root = project / "Library";
        config._project_database_path = project / "Library/AssetDatabase.json";
        config._cache_root = project / "Library";
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU AssetSystem initialization");
        const std::array<std::array<u8, 3>, 4> colors = m5_seed ?
            std::array<std::array<u8, 3>, 4>{{{70, 105, 40}, {115, 80, 46}, {105, 108, 110}, {230, 235, 238}}} :
            std::array<std::array<u8, 3>, 4>{{{230, 40, 25}, {30, 210, 45}, {35, 70, 230}, {240, 210, 30}}};
        for (u32 layer = 0; layer < 4u; ++layer)
        {
            SaveLayerTexture(project, layer, colors[layer]);
        }
        if (m5_seed)
        {
            Write(project / "Config/BuildProfiles.json", R"({"version":1,"profiles":{"terrain":{
                "platform":"windows_x64","configuration":"development","scenes":["project://Scenes/Main.almap"],
                "additionalAssets":[],"dynamicReferencePolicy":"strict","shaderPolicy":"strict","packageFormat":"loose"}}})");
            SaveM5Seed(project);
        }
        else
        {
            main_terrain = Terrain(project, "Main", 2u, true);
            for (const auto &[name, index] : std::array<std::pair<const char *, u32>, 3>{{{"Flat", 3}, {"Plane", 4}, {"Saddle", 5}}})
            {
                Terrain(project, name, index, false);
            }
            SaveColliderMesh(project, false);
            SaveColliderMesh(project, true);
            MaterialAssetDocument material;
            material._header = Header(30, "Occluder", "Ailu::Render::Material");
            material._shader_guid = "60fb44b6-864f-4c6a-b49b-f4b26829b57d";
            material._uint_properties = {{"_cull", 0}, {"_surface", 0}, {"_MaterialID", 0}};
            material._float_properties = {{"_RoughnessValue", .5f}, {"_MetallicValue", 0}};
            material._vector_properties = {{"_AlbedoValue", {.8f, .8f, .8f, 1}}, {"_EmissionValue", {0, 0, 0, -1}}};
            SaveDocument(project / "Assets/Materials/Occluder.alasset", material);
            Require(AssetSystem::Get().Authoring().RegisterDocument("project://Materials/Occluder.alasset")._success, "Occluder material metadata");
            SaveScene(project, false);
            SaveScene(project, true);
        }
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "Save complete fixture Catalog");
        Require(AssetSystem::Get().GetAssetRegistry().QueryResident(Render::Texture2D::StaticType()).empty(), "Preparation must not hydrate graphics textures");
        if (argc == 4 && !m5_seed)
        {
            Build::PackageBuildRequest request;
            request._project_file_path = (project / "TerrainM2.ailuproject").wstring();
            request._profile_name = "terrain";
            request._engine_asset_root = (repo / "Engine/Res").wstring();
            request._player_path = (suite / "Player.exe").wstring();
            request._engine_config_path = (suite / "EngineConfig.json").wstring();
            request._output_directory = (root / "package").wstring();
            request._build_id = "terrain-m2-fixture";
            const auto package = Build::PackageBuilder::Execute(request);
            for (const auto &diagnostic : package._diagnostics)
            {
                std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
            }
            Require(package._success && package._verification._success, "Production strict Terrain package");
            package_path = fs::path(package._package_path).generic_string();
        }
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "TerrainFixtureTool FAIL: " << failure << '\n';
    }
    try
    {
        Manifest(root, repo, main_terrain, package_path, failure);
    }
    catch (const std::exception &exception)
    {
        failure += exception.what();
    }
    main_terrain.reset();
    ShutdownResources();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    std::cout << "TerrainFixtureTool " << (failure.empty() ? "PASS" : "FAIL") << '\n';
    return failure.empty() ? 0 : 1;
}
