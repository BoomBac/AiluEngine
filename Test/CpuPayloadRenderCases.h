#pragma once

#include "Framework/Common/CpuPayload.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Render/Font.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"
#include "Render/RayTracing/RayTracingShader.h"
#include <type_traits>
#include <array>

namespace Ailu::CpuPayloadTests
{
    struct RenderPayloadMeshFixture : Render::Mesh
    {
        void TrimSubmesh(size_t count) { _submeshes[0]._indices.resize(count); }
    };

    inline void CheckRenderPayload(void (*check)(bool, const char *))
    {
        using namespace Render;
        static_assert(std::is_base_of_v<ICpuPayloadProvider, Mesh> && std::is_base_of_v<ICpuPayloadProvider, SkeletonMesh>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, Texture2D> && std::is_base_of_v<ICpuPayloadProvider, Texture3D>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, CubeMap> && std::is_base_of_v<ICpuPayloadProvider, RenderTexture>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, Sprite> && std::is_base_of_v<ICpuPayloadProvider, SpriteAtlas>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, Font> && std::is_base_of_v<ICpuPayloadProvider, RayTracingShader>);

        RenderPayloadMeshFixture mesh;
        const auto empty_mesh = mesh.GetCpuPayloadUsage();
        auto mesh_name = CpuPayloadUsage::Known("Object name fixture");
        mesh_name.AddString(mesh.Name());
        check(empty_mesh._available && empty_mesh._used_bytes == mesh_name._used_bytes && empty_mesh._capacity_bytes == mesh_name._capacity_bytes,
              "Empty Mesh owns only its retained external object name");
        HeapVector<Vector3f, EMemoryTag::kResource> vertices;
        vertices.reserve(11u);
        vertices.resize(11u);
        mesh.SetVertices(std::move(vertices));
        const std::array<Vector3f, 3> retained_vertices{};
        mesh.SetVertices(retained_vertices);
        const auto vertex_usage = mesh.GetCpuPayloadUsage();
        check(vertex_usage._used_bytes == empty_mesh._used_bytes + 3u * sizeof(Vector3f) &&
                  vertex_usage._capacity_bytes == empty_mesh._capacity_bytes + 11u * sizeof(Vector3f),
              "Mesh payload preserves actual retained capacity instead of span size");
        HeapVector<u32, EMemoryTag::kResource> indices;
        indices.reserve(9u);
        indices.assign({0u, 1u, 2u, 0u, 1u, 2u, 0u, 1u, 2u});
        mesh.AddSubmesh(std::move(indices));
        mesh.TrimSubmesh(3u);
        const auto submesh_usage = mesh.GetCpuPayloadUsage();
        check(submesh_usage._used_bytes == vertex_usage._used_bytes + sizeof(Mesh::Submesh) + 3u * sizeof(u32) &&
                  submesh_usage._capacity_bytes >= vertex_usage._capacity_bytes + sizeof(Mesh::Submesh) + 9u * sizeof(u32),
              "Mesh payload includes nested index buffers and their separate retained capacity");
        mesh.Clear();
        const auto cleared_mesh = mesh.GetCpuPayloadUsage();
        check(cleared_mesh._used_bytes == empty_mesh._used_bytes && cleared_mesh._capacity_bytes >= vertex_usage._capacity_bytes,
              "Mesh clear releases nested payload while reporting retained outer capacity");

        SkeletonMesh skinned;
        const auto empty_skin = skinned.GetCpuPayloadUsage();
        HeapVector<Vector4f, EMemoryTag::kResource> weights(7u);
        weights.reserve(7u);
        skinned.SetBoneWeights(std::move(weights));
        const std::array<Vector4f, 2> retained_weights{};
        skinned.SetBoneWeights(retained_weights);
        const auto skin_usage = skinned.GetCpuPayloadUsage();
        check(skin_usage._used_bytes == empty_skin._used_bytes + 2u * sizeof(Vector4f) &&
                  skin_usage._capacity_bytes == empty_skin._capacity_bytes + 7u * sizeof(Vector4f),
              "SkeletonMesh payload adds its own bone stream without following SkeletonAsset");

        TextureDesc texture_desc(8u, 4u, ERenderTargetFormat::kDefault, ETextureDimension::kTex2D);
        Texture2D texture(texture_desc);
        const auto initial_texture = texture.GetCpuPayloadUsage();
        check(initial_texture._available && initial_texture._used_bytes >= 8u * 4u * 4u, "Texture2D counts actual allocated CPU pixels");
        texture.MipmapLevel(2u);
        check(texture.GetCpuPayloadUsage()._used_bytes == initial_texture._used_bytes,
              "Texture CPU allocation size remains independent of mutable mip authoring metadata");
        texture.MipmapLevel(1u);
        HeapVector<u8, EMemoryTag::kResource> imported_pixels(128u);
        imported_pixels.reserve(256u);
        HeapVector<TextureSubresourceData, EMemoryTag::kResource> subresources(1u);
        subresources[0] = {0u, 128u};
        texture.SetImportedPixelData(std::move(imported_pixels), std::move(subresources));
        const auto imported_texture = texture.GetCpuPayloadUsage();
        check(imported_texture._used_bytes == initial_texture._used_bytes + 128u + sizeof(TextureSubresourceData) &&
                  imported_texture._capacity_bytes >= initial_texture._capacity_bytes + 256u + sizeof(TextureSubresourceData),
              "Imported texture counts independent retained staging bytes and subresource metadata");
        texture.Release();
        const auto released_texture = texture.GetCpuPayloadUsage();
        const u64 released_raw_bytes = 128u + sizeof(u8 *) + sizeof(u64) + 1u;
        check(released_texture._used_bytes + released_raw_bytes == imported_texture._used_bytes &&
                  released_texture._used_bytes >= 128u + sizeof(TextureSubresourceData),
              "Texture release stops counting raw pixel allocations but retains physically owned imported vectors");
        CubeMap cube(4u, false);
        check(cube.GetCpuPayloadUsage()._used_bytes >= 6u * 4u * 4u * 4u, "Cube CPU payload counts all six allocated faces");
        TextureDesc volume_desc(4u, 4u, ERenderTargetFormat::kDefault, ETextureDimension::kTex3D);
        volume_desc._depth = 2u;
        Texture3D volume(volume_desc);
        check(volume.GetCpuPayloadUsage()._used_bytes >= 4u * 4u * 2u * 4u, "Texture3D CPU payload includes its allocated depth slices");

        auto sprite = MakeRef<Sprite>();
        SpriteAtlas atlas;
        const auto empty_atlas = atlas.GetCpuPayloadUsage();
        atlas.Sprites().reserve(5u);
        atlas.Sprites().push_back(sprite);
        atlas.Sprites().push_back(sprite);
        const auto atlas_usage = atlas.GetCpuPayloadUsage();
        check(sprite->GetCpuPayloadUsage()._available && sprite->GetCpuPayloadUsage()._used_bytes > 0u &&
                  atlas_usage._used_bytes == empty_atlas._used_bytes + 2u * sizeof(Ref<Sprite>) &&
                  atlas_usage._capacity_bytes == empty_atlas._capacity_bytes + 5u * sizeof(Ref<Sprite>),
              "SpriteAtlas counts owned reference slots and excludes duplicated referenced Sprite payload");

        Font font{};
        check(font.GetCpuPayloadUsage()._used_bytes == 0u, "Empty Font reports known zero owned table payload");
        font._char_list.emplace('A', FontChar{});
        font._kerning_list['A']['V'] = -1.0f;
        font._pages.resize(1u);
        const auto font_usage = font.GetCpuPayloadUsage();
        check(font_usage._available && font_usage._used_bytes >= sizeof(FontChar) + sizeof(Font::Page) + sizeof(f32),
              "Font payload includes glyph values, nested kerning entries and page storage");
        RayTracingShader ray_shader;
        const auto ray_usage = ray_shader.GetCpuPayloadUsage();
        check(ray_usage._available && ray_usage._used_bytes == 2u * RayTracingShader::kCBufferSize,
              "RayTracingShader reports retained CPU constant arrays without fabricating GPU shader-table bytes");
    }
}
