#include "Render/Vfx/SnowPrecipitationExposure.h"

#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Shader.h"
#include "Render/ShaderInterop.h"
#include "Render/Texture.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Scene.h"

#include <cmath>
#include <chrono>
#include <map>
#include <vector>

namespace Ailu::Render
{
    namespace
    {
        constexpr f32 kAnchorStep = 8.0f;
        constexpr f32 kVerticalStep = 4096.0f;
        constexpr f32 kVerticalExtent = 8192.0f;

        struct DrawItem
        {
            Ref<Mesh> _mesh;
            Math::Matrix4x4f _world;
            u16 _submesh;
        };

        // Comparing actual ready geometry avoids caching an empty atlas during asynchronous mesh arrival.
        struct GeometryStamp
        {
            const Mesh *_mesh;
            u64 _mesh_geometry_revision;
            Math::Matrix4x4f _world;
            u16 _submesh;
            bool operator==(const GeometryStamp &other) const
            {
                if (_mesh!=other._mesh || _mesh_geometry_revision!=other._mesh_geometry_revision || _submesh!=other._submesh)
                    return false;
                // Render-world version is not a physical geometry identity: compare actual
                // values so weather/editor interpolation ticks cannot dirty a static atlas.
                for (u32 i=0;i<4;++i)
                    for (u32 j=0;j<4;++j)
                        if (_world[i][j]!=other._world[i][j]) return false;
                return true;
            }
        };

        struct ExposureCache
        {
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
            Ref<RenderTexture> _height;
            Ref<RenderTexture> _depth;
            std::vector<GeometryStamp> _geometry;
            Vector4f _bounds{};
            f32 _min_y = 0.0f;
            const Shader *_shader = nullptr;
            bool _valid = false;
        };
    }

    struct SnowPrecipitationExposure::Impl
    {
        std::map<u64, ExposureCache> _maps;
        AssetRef<Shader> _shader_asset;
    };

    SnowPrecipitationExposure::SnowPrecipitationExposure() : _impl(MakeScope<Impl>()) {}
    SnowPrecipitationExposure::~SnowPrecipitationExposure() = default;

    void SnowPrecipitationExposure::ReleaseScene(u64 scene_id)
    {
        _impl->_maps.erase(scene_id);
    }

    void SnowPrecipitationExposure::Reset()
    {
        _impl->_maps.clear();
        _impl->_shader_asset.Reset();
    }

    bool SnowPrecipitationExposure::Record(RDG::RenderGraph &graph, const SceneManagement::Scene &scene,
                                            const Vector3f &world_anchor, f32 extent_m, SnowExposureMap &out)
    {
        out = {};
        if (!std::isfinite(world_anchor.x) || !std::isfinite(world_anchor.y) ||
            !std::isfinite(world_anchor.z) || !std::isfinite(extent_m) ||
            extent_m < kAnchorStep * 2.0f || extent_m > 4096.0f)
            return false;

        std::erase_if(_impl->_maps, [](const auto &item)
        {
            const auto ref = item.second._scene.lock();
            return !ref || ref->_scene == nullptr;
        });

        if (!_impl->_shader_asset.IsAssigned())
        {
            auto *assets = AssetSystem::TryGet();
            if (!assets || assets->IsCpuOnly())
                return false;
            _impl->_shader_asset = assets->Load<Shader>("Shaders/hlsl/snow_precipitation_exposure.alasset");
        }
        const auto shader = _impl->_shader_asset.Get();
        if (!shader)
            return false;
        const auto pass_index = shader->FindPass("SnowPrecipitationExposure");
        if (pass_index < 0)
            return false;

        // Fixed-size scene-world domain, quantized instead of following the camera every frame.
        const f32 cx = std::floor(world_anchor.x / kAnchorStep) * kAnchorStep;
        const f32 cz = std::floor(world_anchor.z / kAnchorStep) * kAnchorStep;
        const f32 min_y = std::floor(world_anchor.y / kVerticalStep) * kVerticalStep - kVerticalStep;
        const Vector4f bounds(cx - extent_m * 0.5f, cz - extent_m * 0.5f, extent_m, extent_m);

        const auto signature_start=std::chrono::steady_clock::now();
        const auto &registry = scene.GetRegister();
        const auto &meshes = registry.View<ECS::StaticMeshComponent>();
        std::vector<GeometryStamp> geometry;
        std::vector<DrawItem> draws;
        geometry.reserve(meshes.size());
        draws.reserve(meshes.size());
        for (u32 i = 0u; i < meshes.size(); ++i)
        {
            const auto entity = registry.GetEntity<ECS::StaticMeshComponent>(i);
            const auto &renderable = meshes[i];
            if (!scene.IsEntityEnabled(entity) ||
                !registry.IsComponentEnabled<ECS::StaticMeshComponent>(entity) ||
                !renderable._p_mesh || !renderable._p_mesh->GetVertexBuffer())
                continue;
            const auto *transform = registry.GetComponent<ECS::StaticMeshComponent, ECS::TransformComponent>(i);
            if (!transform)
                continue;
            const auto &world = transform->GetRenderWorldMatrix();
            for (u16 submesh = 0u; submesh < renderable._p_mesh->SubmeshCount(); ++submesh)
            {
                const auto material = submesh < renderable._p_mats.size() ? renderable._p_mats[submesh] : nullptr;
                // Transparent materials are not solid blockers. Alpha-tested opaque geometry is conservatively solid.
                if (material && material->SurfaceType() == ESurfaceType::kTransparent)
                    continue;
                ++out._tested_submeshes;
                // The scene's ready render bounds are authoritative. Fallback to transformed
                // local mesh bounds only for standalone fixtures which have not populated them.
                const u32 bound_index=static_cast<u32>(submesh)+1u;
                if (bound_index<renderable._p_mesh->BoundBox().size())
                {
                    const auto aabb=bound_index<renderable._transformed_aabbs.size()
                        ? renderable._transformed_aabbs[bound_index]
                        : renderable._p_mesh->GetBoundBox(static_cast<u16>(bound_index))*world;
                    if (aabb._max.x<bounds.x || aabb._min.x>bounds.x+bounds.z ||
                        aabb._max.z<bounds.y || aabb._min.z>bounds.y+bounds.w ||
                        aabb._max.y<min_y || aabb._min.y>min_y+kVerticalExtent)
                        continue;
                }
                ++out._included_submeshes;
                geometry.push_back(GeometryStamp{renderable._p_mesh.get(),renderable._p_mesh->GeometryRevision(),world,submesh});
                draws.push_back(DrawItem{renderable._p_mesh, world, submesh});
            }
        }

        auto &cache = _impl->_maps[scene.ID()];
        cache._scene = scene.LifetimeReference();
        const bool same_bounds = cache._bounds.x == bounds.x && cache._bounds.y == bounds.y &&
            cache._bounds.z == bounds.z && cache._bounds.w == bounds.w;
        const bool unchanged=cache._valid && same_bounds && cache._min_y == min_y &&
            cache._shader == shader.get() && cache._geometry == geometry;
        out._signature_cpu_ms=std::chrono::duration<f64,std::milli>(std::chrono::steady_clock::now()-signature_start).count();
        if (unchanged)
        {
            out._height = cache._height;
            out._height_handle = graph.Import(cache._height.get());
            out._bounds = cache._bounds;
            return out._height_handle.IsValid();
        }

        if (!cache._height)
            cache._height = RenderTexture::Create(kResolution, kResolution, "Weather/SnowExposureHeight", ERenderTargetFormat::kRFloat, false, true, false);
        if (!cache._depth)
            cache._depth = RenderTexture::Create(kResolution, kResolution, "Weather/SnowExposureDepth", ERenderTargetFormat::kDepth);
        if (!cache._height || !cache._depth)
            return false;

        const auto height = cache._height;
        const auto depth = cache._depth;
        const auto material = MakeRef<Material>(shader.get(), "Weather/SnowExposureMaterial");
        material->SetVector("_SnowExposureBounds", bounds);
        material->SetVector("_SnowExposureVertical", Vector4f(min_y, 1.0f / kVerticalExtent, 0.0f, 0.0f));
        RDG::RGHandle height_handle{}, depth_handle{};
        graph.AddPass("Weather/SnowExposure", RDG::PassDesc{},
            [&height_handle, &depth_handle, height, depth](RDG::RenderGraphBuilder &builder)
            {
                height_handle = builder.Write(builder.Import(height.get()));
                depth_handle = builder.Write(builder.Import(depth.get()), EResourceUsage::kDSV);
            },
            [height, depth, material, draws = std::move(draws), pass_index](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
            {
                cmd->SetRenderTarget(height.get(), depth.get());
                cmd->ClearRenderTarget(Color(kEmptyHeight, 0.0f, 0.0f, 0.0f), kZFar, 0u);
                for (const auto &draw : draws)
                    cmd->DrawMesh(draw._mesh.get(), material.get(), draw._world, draw._submesh, static_cast<u16>(pass_index), 1u);
            });
        cache._geometry = std::move(geometry);
        cache._bounds = bounds;
        cache._min_y = min_y;
        cache._shader = shader.get();
        cache._valid = height_handle.IsValid() && depth_handle.IsValid();

        out._height = height;
        out._height_handle = height_handle;
        out._bounds = bounds;
        out._rebuilt = cache._valid;
        return cache._valid;
    }
}
