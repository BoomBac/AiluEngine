#include "Objects/JsonArchive.h"
#include <fstream>
#include "AssetHandlerFixture.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/MaterialDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetStorage.h"
#include "Physics3DDeliveryFixture.h"
#include "Assets/AssetHandlers.h"
#include "Assets/MeshArtifact.h"
#include "BuildPipeline/PackageManifest.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Project/ProjectManager.h"
#include <iostream>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Tests::Physics3DDelivery;
    namespace fs = std::filesystem;

    void Text(const fs::path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        Check(!fs::exists(path), "Refuse to overwrite fixture " + path.string());
        std::ofstream output(path, std::ios::binary);
        output << text;
        Check(output.good(), "Write " + path.string());
    }
    template<class T> void Save(const fs::path &path, T &value)
    {
        Check(!fs::exists(path), "Refuse to overwrite " + path.string());
        JsonArchive archive;
        SerializerWrapper<T>::Serialize(&value, archive);
        Check(archive.Save(path.wstring()), "Save document " + path.string());
    }
    void Mesh(const fs::path &path, bool sphere, bool capsule)
    {
        HeapVector<Vector3f, EMemoryTag::kResource> positions, normals;
        HeapVector<Vector4f, EMemoryTag::kResource> tangents;
        HeapVector<Vector2f, EMemoryTag::kResource> uvs;
        HeapVector<u32, EMemoryTag::kResource> indices;
        auto vertex = [&](Vector3f position, Vector3f normal, Vector2f uv)
        {
            positions.push_back(position);
            normals.push_back(normal);
            tangents.emplace_back(1, 0, 0, 1);
            uvs.push_back(uv);
        };
        if (!sphere && !capsule)
        {
            for (u32 axis = 0; axis < 3; ++axis)
                for (float sign : {-1.0f, 1.0f})
                {
                    const u32 base = static_cast<u32>(positions.size());
                    Vector3f normal(0);
                    normal[axis] = sign;
                    for (u32 corner = 0; corner < 4; ++corner)
                    {
                        Vector3f point(0);
                        point[axis] = sign * 0.5f;
                        point[(axis + 1) % 3] = corner == 0 || corner == 3 ? -0.5f : 0.5f;
                        point[(axis + 2) % 3] = corner < 2 ? -0.5f : 0.5f;
                        vertex(point, normal, {float(corner == 1 || corner == 2), float(corner > 1)});
                    }
                    if (sign > 0) indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
                    else indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
                }
        }
        else
        {
            constexpr u32 kRings = 16, kSegments = 24;
            for (u32 ring = 0; ring <= kRings; ++ring)
            {
                const float angle = float(ring) * 3.14159265359f / float(kRings);
                const float radius = capsule ? 0.3f : 0.5f;
                for (u32 segment = 0; segment <= kSegments; ++segment)
                {
                    const float phi = float(segment) * 6.28318530718f / float(kSegments);
                    const Vector3f normal(std::sin(angle) * std::cos(phi), std::cos(angle), std::sin(angle) * std::sin(phi));
                    Vector3f point = normal * radius;
                    if (capsule) point.y += ring <= kRings / 2 ? 0.4f : -0.4f;
                    vertex(point, normal, {float(segment) / kSegments, float(ring) / kRings});
                }
            }
            for (u32 ring = 0; ring < kRings; ++ring)
                for (u32 segment = 0; segment < kSegments; ++segment)
                {
                    const u32 first = ring * (kSegments + 1) + segment, second = first + kSegments + 1;
                    indices.insert(indices.end(), {first, first + 1, second, first + 1, second + 1, second});
                }
        }
        Render::Mesh mesh(path.stem().string());
        const u32 vertex_count = static_cast<u32>(positions.size());
        mesh.SetVertices(std::move(positions));
        mesh.SetNormals(std::move(normals));
        mesh.SetTangents(std::move(tangents));
        mesh.SetUVs(std::move(uvs));
        mesh.AddSubmesh(indices);
        mesh.SetVerticesCount(vertex_count);
        const Vector3f half_extents = capsule ? Vector3f(0.3f, 0.7f, 0.3f) : Vector3f(0.5f);
        mesh.SetBounds(Vector<AABB>(2, AABB(-half_extents, half_extents)));
        MeshArtifact artifact;
        AssetArtifactKey key;
        key._artifact_version = kMeshArtifactVersion;
        Vector<u8> bytes;
        Check(BuildMeshArtifact(mesh, artifact) && SerializeMeshArtifact(artifact, key, bytes), "Build exact fixture mesh");
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Check(output.good(), "Write fixture mesh");
    }
    void Generate(const fs::path &root)
    {
        fs::create_directories(root / "Assets/Scenes");
        fs::create_directories(root / "Assets/Meshes");
        fs::create_directories(root / "Assets/Materials");
        Text(root / "JoltDelivery.ailuproject", R"({"_file_version":1,"_project_name":"JoltDelivery",
            "_project_guid":"6f81b4c3-9c89-4155-b360-000000000001","_startup_scene":"project://Scenes/JoltDelivery.almap",
            "_build_directory":"Build"})");
        Text(root / "Config/BuildProfiles.json", R"({"version":1,"profiles":{"windows_development":{
            "platform":"windows_x64","configuration":"development","scenes":["project://Scenes/JoltDelivery.almap"],
            "additionalAssets":[],"dynamicReferencePolicy":"warn","packageFormat":"loose"}}})");
        String database = "{\"assets\":[{\"guid\":\"" + String(kSceneGuid) +
            "\",\"path\":\"project://Scenes/JoltDelivery.almap\",\"type\":\"Ailu::SceneManagement::Scene\"}";
        for (u32 index = 0; index < 3; ++index)
        {
            const String name = index == 0 ? "Cube" : index == 1 ? "Sphere" : "Capsule";
            const String guid = index == 0 ? kCubeGuid : index == 1 ? kSphereGuid : kCapsuleGuid;
            Mesh(root / "Assets/Meshes" / (name + ".almesh"), index == 1, index == 2);
            MeshAssetDocument mesh;
            mesh._header._guid = guid;
            mesh._header._asset_type = "Ailu::Render::Mesh";
            mesh._header._asset_name = name;
            mesh._file = name + ".almesh";
            Save(root / "Assets/Meshes" / (name + ".alasset"), mesh);
            database += ",{\"guid\":\"" + guid + "\",\"path\":\"project://Meshes/" + name + ".alasset\",\"type\":\"Ailu::Render::Mesh\"}";
        }
        MaterialAssetDocument material;
        material._header._guid = kMaterialGuid;
        material._header._asset_type = "Ailu::Render::Material";
        material._header._asset_name = "Delivery";
        material._shader_guid = "60fb44b6-864f-4c6a-b49b-f4b26829b57d";
        material._uint_properties = {{"_cull", 0}, {"_surface", 0}, {"_MaterialID", 0}};
        material._float_properties = {{"_RoughnessValue", 0.75f}, {"_MetallicValue", 0}};
        material._vector_properties = {{"_AlbedoValue", {0.35f, 0.65f, 0.9f, 1}}, {"_EmissionValue", {0, 0, 0, -1}}};
        Save(root / "Assets/Materials/Delivery.alasset", material);
        database += ",{\"guid\":\"" + String(kMaterialGuid) + "\",\"path\":\"project://Materials/Delivery.alasset\",\"type\":\"Ailu::Render::Material\"}]}";
        Text(root / "Library/AssetDatabase.json", database);
        auto scene = CreateDocument();
        Save(root / "Assets/Scenes/JoltDelivery.almap", scene);
    }
}

int main(int argc, char **argv)
{
    std::cout << std::unitbuf << std::setprecision(9);
    const fs::path root = fs::current_path();
    if (root.generic_wstring().find(L"F:/AiluEngine/TestArtifacts/") != 0 || argc < 3)
    {
        std::cerr << "Run from F:/AiluEngine/TestArtifacts/<unique-run> with: Physics3DDeliverySmoke generate engine_res | "
                     "run engine_res | package engine_res Player.exe EngineConfig.json\n";
        return 2;
    }
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    ProjectManager::Init();
    int exit_code = 0;
    try
    {
        const String mode = argv[1];
        const fs::path project_root = root / "Project";
        if (mode == "generate")
        {
            AssetSystem resources;
            Generate(project_root);
        }
        else if (mode == "package")
        {
            Check(argc == 5, "package requires engine_res Player.exe EngineConfig.json");
            Build::PackageBuildRequest request;
            request._project_file_path = (project_root / "JoltDelivery.ailuproject").wstring();
            request._profile_name = "windows_development";
            request._engine_asset_root = fs::absolute(argv[2]).wstring();
            request._player_path = fs::absolute(argv[3]).wstring();
            request._engine_config_path = fs::absolute(argv[4]).wstring();
            request._output_directory = (root / "Package").wstring();
            request._build_id = "jolt-m5-delivery";
            const auto result = Build::PackageBuilder::Execute(request);
            for (const auto &diagnostic : result._diagnostics) std::cout << diagnostic._code << ' ' << diagnostic._message << '\n';
            Check(result._success, "Production PackageBuilder failed; preserve stage/report diagnostics");
            std::cout << "PACKAGE " << fs::path(result._package_path).string() << '\n';
        }
        else
        {
            Check(mode == "run", "Unknown mode");
            Check(ProjectManager::Get().OpenProject((project_root / "JoltDelivery.ailuproject").wstring()), "Open fixture project");
            AssetSystemInitConfig resource_config;
            resource_config._engine_root = fs::absolute(argv[2]);
            resource_config._editor_root = root / "EditorRes";
            resource_config._project_root = ProjectManager::Get().CurrentProject().RootDirectory();
            resource_config._project_asset_root = ProjectManager::Get().CurrentProject().AssetDirectory();
            resource_config._project_library_root = ProjectManager::Get().CurrentProject().LibraryDirectory();
            resource_config._project_database_path = resource_config._project_library_root / "AssetDatabase.json";
            resource_config._cache_root = resource_config._project_library_root;
            resource_config._mount_project = true;
            resource_config._cpu_only = true;
            resource_config._validate_builtin_roots = false;
            AssetSystem resources;
            Check(resources.Initialize(resource_config) == 0, "CPU ResourceMgr init");
            Physics3DRuntime runtime;
            Require(runtime.Initialize());
            {
                SceneAssetHandler handler;
                AssetLoadContext context;
                context._resource_mgr = &resources;
                const auto record = Test::ReadFixtureRecord(project_root / "Assets/Scenes/JoltDelivery.almap",
                                                            "project://Scenes/JoltDelivery.almap", SceneAssetDocument::StaticType());
                context._record = &record;
                context._storage = &resources.Storage();
                context._system_path = (project_root / "Assets/Scenes/JoltDelivery.almap").wstring();
                auto asset = Test::LoadFixtureCandidate(static_cast<IAssetHandler &>(handler), context);
                Check(static_cast<bool>(asset), "Load shared scene asset through production SceneAssetHandler");
                const auto document = std::dynamic_pointer_cast<SceneAssetDocument>(asset._object);
                const auto instance = document ? SceneManagement::SceneMgr::InstantiateDocument(*document, false) : nullptr;
                auto *scene = instance.get();
                Check(scene != nullptr, "Scene asset type");
                scene->EnablePhysics3D(runtime);
                scene->SetPhysics3DSimulating(true);
                Runner runner(*scene, argc > 3 ? fs::absolute(argv[3]) : root / "Cpu");
                for (u32 step = 0; step < kSteps; ++step) scene->FixedUpdate(kStep);
                runner.Validate();
                std::cout << "PASS shared_asset fixed_steps=600 body_count=" << kBodyCount << '\n';
            }
            Require(runtime.Shutdown());
            Check(runtime.GetWorldCount() == 0 && Physics3DRuntime::GetLiveSdkAllocationCount() == 0, "Physics lifetime leak");
            resources.BeginShutdown();
            resources.Drain();
            resources.ReleaseRuntimeResources();
            std::cout << "ZERO worlds=0 sdk_allocations=0 sdk_errors=" << Physics3DRuntime::GetSdkErrorCount() << '\n';
        }
    }
    catch (const std::exception &error) { std::cerr << "FAIL " << error.what() << '\n'; exit_code = 1; }
    ProjectManager::Shutdown();
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
