#include "Framework/Common/Path.h"
#include "Render/Mesh.h"
#include "Assets/AssetArtifact.h"
#include "Framework/Interface/ImportSettings.h"
#include "Assets/MeshArtifact.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Parser/FbxParser.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using Ailu::Render::Mesh;

using namespace Ailu;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void WriteFixture(const Path &path, bool skinned)
    {
        auto *manager = FbxManager::Create();
        auto *settings = FbxIOSettings::Create(manager, IOSROOT);
        manager->SetIOSettings(settings);
        auto *scene = FbxScene::Create(manager, "SharedVertices");
        auto *node = FbxNode::Create(scene, "SharedVertices");
        scene->GetRootNode()->AddChild(node);
        auto *mesh = FbxMesh::Create(scene, "SharedVertices");
        node->SetNodeAttribute(mesh);
        mesh->InitControlPoints(4);
        const FbxVector4 vertices[] = {{0, 0, 0}, {2, 0, 0}, {0, 3, 0}, {-4, 0, 0}};
        auto *normal = mesh->CreateElementNormal();
        normal->SetMappingMode(FbxGeometryElement::eByControlPoint);
        normal->SetReferenceMode(FbxGeometryElement::eDirect);
        auto *uv = mesh->CreateElementUV("UVMap");
        uv->SetMappingMode(FbxGeometryElement::eByControlPoint);
        uv->SetReferenceMode(FbxGeometryElement::eDirect);
        for (int index = 0; index < 4; ++index)
        {
            mesh->GetControlPoints()[index] = vertices[index];
            normal->GetDirectArray().Add(FbxVector4(0, 0, 1));
            uv->GetDirectArray().Add(FbxVector2(vertices[index][0], vertices[index][1]));
            const String name = "Material" + std::to_string(index);
            node->AddMaterial(FbxSurfaceLambert::Create(scene, name.c_str()));
        }
        auto *materials = mesh->CreateElementMaterial();
        materials->SetMappingMode(FbxGeometryElement::eByPolygon);
        materials->SetReferenceMode(FbxGeometryElement::eIndexToDirect);
        // Slot 1 is empty; slot 2 reuses every vertex; slot 3 mixes reused and new vertices.
        const int triangles[][3] = {{0, 1, 2}, {0, 1, 2}, {0, 2, 3}};
        const int slots[] = {0, 2, 3};
        for (int triangle = 0; triangle < 3; ++triangle)
        {
            mesh->BeginPolygon(slots[triangle]);
            for (int index : triangles[triangle])
            {
                mesh->AddPolygon(index);
            }
            mesh->EndPolygon();
        }
        if (skinned)
        {
            auto *joint = FbxNode::Create(scene, "RootJoint");
            auto *skeleton = FbxSkeleton::Create(scene, "RootJoint");
            skeleton->SetSkeletonType(FbxSkeleton::eRoot);
            joint->SetNodeAttribute(skeleton);
            scene->GetRootNode()->AddChild(joint);
            auto *cluster = FbxCluster::Create(scene, "Weights");
            cluster->SetLink(joint);
            cluster->SetLinkMode(FbxCluster::eNormalize);
            for (int index = 0; index < 4; ++index)
            {
                cluster->AddControlPointIndex(index, 1.0);
            }
            cluster->SetTransformMatrix(node->EvaluateGlobalTransform());
            cluster->SetTransformLinkMatrix(joint->EvaluateGlobalTransform());
            auto *skin = FbxSkin::Create(scene, "Skin");
            skin->AddCluster(cluster);
            mesh->AddDeformer(skin);
        }
        auto *exporter = FbxExporter::Create(manager, "Exporter");
        const bool initialized = exporter->Initialize(path.string().c_str(), -1, settings);
        const bool exported = initialized && exporter->Export(scene);
        manager->Destroy();
        Require(exported, "export shared-vertex FBX fixture");
    }

    void CheckBounds(const Render::Mesh &mesh)
    {
        Require(mesh.BoundBox().size() == mesh.SubmeshCount() + 1u, "one overall AABB plus one AABB per final submesh");
        AABB overall = AABB::Infinity();
        for (u16 slot = 0; slot < mesh.SubmeshCount(); ++slot)
        {
            AABB expected = AABB::Infinity();
            for (u32 index : mesh.GetIndices(slot))
            {
                Require(index < mesh.GetVertices().size(), "valid final vertex index");
                AABB::Encapsulate(expected, mesh.GetVertices()[index]);
            }
            AABB::Encapsulate(overall, expected._min);
            AABB::Encapsulate(overall, expected._max);
            expected._min -= 0.01f;
            expected._max += 0.01f;
            const auto &actual = mesh.GetBoundBox(slot + 1u);
            for (u32 axis = 0; axis < 3; ++axis)
            {
                Require(std::abs(actual._min[axis] - expected._min[axis]) < 0.0001f &&
                            std::abs(actual._max[axis] - expected._max[axis]) < 0.0001f,
                        "submesh bounds include every indexed vertex in final compacted order");
            }
        }
        overall._min -= 0.01f;
        overall._max += 0.01f;
        for (u32 axis = 0; axis < 3; ++axis)
        {
            Require(std::abs(mesh.GetBoundBox()._min[axis] - overall._min[axis]) < 0.0001f &&
                        std::abs(mesh.GetBoundBox()._max[axis] - overall._max[axis]) < 0.0001f,
                    "overall bounds contain the complete indexed geometry");
        }
    }

    void CheckImport(const Path &path, bool fixture, bool skinned)
    {
        FbxParser parser;
        parser.Parser(path.wstring(), MeshImportSetting{});
        List<Ref<Render::Mesh>> meshes;
        parser.GetMeshes(meshes);
        Require(meshes.size() == 1u, "one mesh imports");
        auto &mesh = *meshes.front();
        CheckBounds(mesh);
        if (fixture)
        {
            Require(mesh.SubmeshCount() == 3u && mesh.GetVertexCount() == 4u, "three compacted submeshes share four deduplicated vertices");
            Require((dynamic_cast<Render::SkeletonMesh *>(&mesh) != nullptr) == skinned, "static and skinned deduplication branches exercised");
            Require(mesh.GetIndices(0)[0] == mesh.GetIndices(1)[0] && mesh.GetIndices(0)[1] == mesh.GetIndices(1)[1] &&
                        mesh.GetIndices(0)[2] == mesh.GetIndices(1)[2], "second submesh reuses all first-submesh vertices");
        }
        else
        {
            Require(mesh.SubmeshCount() == 2u, "Kenney rug imports both material submeshes");
        }
        mesh.BuildDerivedData();
        MeshArtifact artifact, restored;
        Require(BuildMeshArtifact(mesh, artifact), "build indexed mesh artifact");
        AssetArtifactKey key;
        key._importer_version = kMeshImporterVersion;
        key._artifact_version = kMeshArtifactVersion;
        Vector<u8> bytes;
        Require(SerializeMeshArtifact(artifact, key, bytes) && DeserializeMeshArtifact(bytes, key, restored), "artifact serialization round trip");
        auto restored_mesh = CreateMeshFromArtifact(restored);
        Require(restored_mesh != nullptr, "restore imported mesh");
        CheckBounds(*restored_mesh);
        std::cout << path.filename().string() << ": submeshes=" << mesh.SubmeshCount() << " bounds=" << mesh.BoundBox().size() << '\n';
    }
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3)
        return 2;
    const Path output(argv[1]);
    if (!output.is_absolute() || std::filesystem::exists(output))
        return 2;
    std::filesystem::create_directories(output);
    std::filesystem::current_path(output);
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        for (bool skinned : {false, true})
        {
            const Path source = output / (skinned ? "shared-skinned.fbx" : "shared-static.fbx");
            WriteFixture(source, skinned);
            CheckImport(source, true, skinned);
        }
        if (argc == 3)
            CheckImport(Path(argv[2]), false, false);
        std::cout << "FbxSubmeshBoundsSmoke PASS\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "FbxSubmeshBoundsSmoke FAIL: " << error.what() << '\n';
        result = 1;
    }
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    return result;
}
