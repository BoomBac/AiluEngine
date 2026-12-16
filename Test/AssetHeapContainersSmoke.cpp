#include "Assets/AnimationClipArtifact.h"
#include "Assets/MeshArtifact.h"
#include "Assets/TextureArtifact.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Texture.h"
#include "Render/RenderTexturePool.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <type_traits>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    static_assert(!std::is_move_constructible_v<Mesh>);
    static_assert(!std::is_move_assignable_v<Mesh>);
    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition) throw std::runtime_error(message);
    }

    u64 ResourceBytes()
    {
        Vector<AllocatorAllocationSnapshot> allocations;
        Allocator::Get().CaptureActiveAllocations(allocations);
        u64 bytes = 0u;
        for (const auto &allocation : allocations)
            if (allocation._tag != nullptr && StringView(allocation._tag) == "Resource") bytes += allocation._requested_size;
        return bytes;
    }

    void RequireResource(const void *data)
    {
        Vector<AllocatorAllocationSnapshot> allocations;
        Allocator::Get().CaptureActiveAllocations(allocations);
        const auto found = std::find_if(allocations.begin(), allocations.end(), [data](const auto &allocation)
        { return allocation._address == reinterpret_cast<u64>(data); });
        Require(found != allocations.end() && found->_tag != nullptr && StringView(found->_tag) == "Resource", "payload has Resource allocation tag");
    }

    void TestMesh()
    {
        Mesh borrowed;
        const std::array<Vector3f, 3> borrowed_vertices{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
        borrowed.SetVertices(std::span<const Vector3f>(borrowed_vertices));
        RequireResource(borrowed.GetVertices().data());
        Mesh mesh;
        HeapVector<Vector3f, EMemoryTag::kResource> vertices{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
        const auto *vertex_storage = vertices.data();
        mesh.SetVertices(std::move(vertices));
        Require(mesh.GetVertices().data() != vertex_storage && mesh.GetVertices().size() == 3u,
                "unowned import vertices move into Mesh-owned backing storage");
        RequireResource(mesh.GetVertices().data());
        mesh.SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>(3u, Vector3f::kUp));
        mesh.SetTangents(HeapVector<Vector4f, EMemoryTag::kResource>(3u, Vector4f{1, 0, 0, 1}));
        mesh.SetColors(HeapVector<Color, EMemoryTag::kResource>(3u, Color(1.0f)));
        mesh.SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>{{0, 0}, {1, 0}, {0, 1}});
        HeapVector<u32, EMemoryTag::kResource> indices{0u, 1u, 2u};
        const auto *index_storage = indices.data();
        mesh.AddSubmesh(std::move(indices));
        Require(mesh.GetIndices().data() != index_storage && mesh.GetIndices().size() == 3u,
                "unowned import indices move into Mesh-owned nested storage");
        RequireResource(mesh.GetIndices().data());
        const std::array<AABB, 2> bounds{AABB(Vector3f::kZero, Vector3f::kOne), AABB(Vector3f::kZero, Vector3f::kOne)};
        mesh.SetBounds(bounds);
        mesh.SetDerivedData(HeapVector<AABB, EMemoryTag::kResource>(1u), HeapVector<TriangleData, EMemoryTag::kResource>(1u),
                            HeapVector<BVHNode, EMemoryTag::kResource>(1u), HeapVector<Vector2UInt, EMemoryTag::kResource>{{0u, 1u}}, 1u);
        RequireResource(mesh.GetNormals().data());
        RequireResource(mesh.GetTangents().data());
        RequireResource(mesh.GetColors().data());
        RequireResource(mesh.GetUVs().data());
        RequireResource(mesh.BoundBox().data());
        RequireResource(mesh.GetTriangleBounds().data());
        RequireResource(mesh.GetTriangleData().data());
        RequireResource(mesh.GetBVHNodes().data());

        MeshArtifact artifact, decoded;
        Require(BuildMeshArtifact(mesh, artifact), "build mesh artifact");
        AssetArtifactKey key;
        key._artifact_version = kMeshArtifactVersion;
        Vector<u8> bytes, repeated;
        Require(SerializeMeshArtifact(artifact, key, bytes) && DeserializeMeshArtifact(bytes, key, decoded), "mesh artifact round trip");
        Require(SerializeMeshArtifact(decoded, key, repeated) && bytes == repeated, "mesh artifact canonical bytes preserved");
        auto restored = CreateMeshFromArtifact(decoded);
        Require(restored && restored->GetVertexCount() == 3u && restored->GetVertices()[1].x == 1.0f && restored->GetIndices()[2] == 2u,
                "mesh restored geometry preserved");
        RequireResource(restored->GetVertices().data());

        SkeletonMesh skinned;
        skinned.SetBoneWeights(HeapVector<Vector4f, EMemoryTag::kResource>(3u, Vector4f{1, 0, 0, 0}));
        skinned.SetBoneIndices(HeapVector<Vector4D<u32>, EMemoryTag::kResource>(3u));
        RequireResource(skinned.GetBoneWeights().data());
        RequireResource(skinned.GetBoneIndices().data());
    }

    void TestTexture()
    {
        TextureArtifact artifact, decoded;
        artifact._desc._width = artifact._desc._height = 1u;
        artifact._desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        artifact._subresources.push_back({0u, 4u});
        artifact._pixel_data = {255u, 0u, 0u, 255u};
        RequireResource(artifact._pixel_data.data());
        AssetArtifactKey key;
        key._artifact_version = kTextureArtifactVersion;
        Vector<u8> bytes, repeated;
        Require(SerializeTextureArtifact(artifact, key, bytes) && DeserializeTextureArtifact(bytes, key, decoded), "texture artifact round trip");
        Require(SerializeTextureArtifact(decoded, key, repeated) && bytes == repeated, "texture artifact canonical bytes preserved");
        TextureDesc desc;
        desc._width = desc._height = 1u;
        desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        desc._mip_num = 1u;
        Texture2D texture(desc);
        const auto *storage = decoded._pixel_data.data();
        texture.SetImportedPixelData(std::move(decoded._pixel_data), {{0u, 4u}});
        Require(texture.ImportedPixelData().data() == storage && texture.TryGetCpuMipData(0).size() == 4u, "texture backing moves and mip view remains valid");
        RequireResource(texture.ImportedPixelData().data());
        RequireResource(texture.ImportedSubresources().data());
    }

    void TestRenderTextureHandle()
    {
        static_assert(std::is_same_v<decltype(RTHandle::_id), ObjectId>);
        constexpr ObjectId kHighHandle = ObjectId{1u} << 32u;
        const RTHandle high_handle(kHighHandle);
        Require(RTHandle::Valid(high_handle) && high_handle._id == kHighHandle,
                "RenderTexture handle preserves high ObjectId bits");
        Require(!RTHandle::Valid(RTHandle{}), "zero is the invalid RenderTexture handle");
        RenderTexturePool pool;
        Require(pool.Get(high_handle) == nullptr, "unknown high RenderTexture handle does not alias a pool entry");
    }

    void TestAnimation()
    {
        AnimationClip clip;
        auto &position = clip[0].GetPositionTrack();
        position.Resize(2u);
        position.SetInterpolation(EInterpolationType::kLinear);
        position[0] = TrackHelpers::FromVector({0, 0, 0});
        position[1] = TrackHelpers::FromVector({2, 0, 0});
        position[0]._time = 0.0f;
        position[1]._time = 1.0f;
        clip.RecalculateDuration();
        RequireResource(&clip.GetTrackAtIndex(0));
        RequireResource(&position[0]);
        const auto sampled = clip[0].Evaluate(Transform{}, 0.5f, false);
        Require(std::abs(sampled._position.x - 1.0f) < 0.0001f, "animation interpolation preserved");
        clip.AddEvent({0.25f, 17u, EAnimationEventKind::kCosmetic});
        clip.SpriteTrack().AddFrame({0.0f, Guid::Generate()});
        RequireResource(clip.Events().data());
        RequireResource(clip.SpriteTrack().Frames().data());
        AnimationClipArtifact artifact, decoded;
        AssetArtifactKey key;
        key._artifact_version = kAnimationClipArtifactVersion;
        Vector<u8> bytes, repeated;
        Require(BuildAnimationClipArtifact(clip, artifact) && SerializeAnimationClipArtifact(artifact, key, bytes), "build animation artifact");
        Require(DeserializeAnimationClipArtifact(bytes, key, decoded) && SerializeAnimationClipArtifact(decoded, key, repeated) && bytes == repeated,
                "animation artifact canonical bytes preserved");
        auto restored = CreateAnimationClipFromArtifact(decoded);
        Require(restored && restored->Events().size() == 1u && restored->Events()[0]._event_id == 17u, "animation events restored");
        Require(std::abs((*restored)[0].Evaluate(Transform{}, 0.5f, false)._position.x - 1.0f) < 0.0001f, "restored keyframes sample identically");
        Skeleton skeleton;
        Joint root;
        root._self = 0u;
        root._children.push_back(1u);
        skeleton.AddJoint(root);
        RequireResource(&skeleton.GetJoint(0u));
        RequireResource(skeleton.GetJoint(0u)._children.data());
    }
}

int main()
{
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        const auto baseline = ResourceBytes();
        TestMesh();
        TestTexture();
        TestRenderTextureHandle();
        TestAnimation();
        Require(ResourceBytes() == baseline, "all scoped asset Resource allocations return to baseline");
        std::cout << "AssetHeapContainersSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetHeapContainersSmoke FAIL: " << error.what() << '\n';
        result = 1;
    }
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    LogMgr::Get().Finalize();
    LogMgr::Shutdown();
    return result;
}
