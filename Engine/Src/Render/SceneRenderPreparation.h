#pragma once

#include "Framework/Common/NonCopyable.h"
#include "Framework/Common/LinearAllocator.h"
#include "Framework/Core/Containers/Map.h"
#include <set>
#include "Render/RenderingData.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Render/ShaderInterop.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/StaticDiffuseProbeSystem.h"
#include "Scene/EntityTypes.h"

namespace Ailu::Render
{
    class FrameResource;
    using SceneManagement::Scene;

    class SceneRenderPreparation final : public NonCopyable
    {
    public:
        SceneRenderPreparation();

        void ResetFrame() { _scene_render_data = {}; }
        bool IsPrepared(const Scene &scene, u64 frame_index) const { return _scene_render_data._scene == &scene && _prepared_frame == frame_index; }
        const SceneRenderData &Data() const { return _scene_render_data; }
        void Prepare(const Scene &s, FrameResource &frame_resource, const EnvironmentRuntimeData &environment, u64 frame_index);
        void BindGlobals(FrameResource &frame_resource) const;
        void RefreshScenePrimitiveVertexBuffers(Vector<ViewRenderData> &views);
        GPUBuffer *PrepareViewLights(u64 scene_hash, u64 camera_runtime_id, const ShadowSet *shadow_set,
                                    FrameResource &frame_resource, ConstantBuffer &view_scene_cbuf);

    private:
        void BuildScenePrimitives(const Scene &s, FrameResource &frame_resource);
        void PrepareTerrains(const Scene &scene, FrameResource &frame_resource, u64 frame_index);
        void PrepareWaters(const Scene &scene);
        void PrepareFoliages(const Scene &scene, FrameResource &frame_resource, u64 frame_index);
        void PrepareScene(const Scene &s, FrameResource &frame_resource, u64 frame_index);
        void PrepareLight(const Scene &s, FrameResource &frame_resource);
        void PrepareMaterial(const Scene &s, FrameResource &frame_resource);
        void ApplyShadowSetToLightData(const ShadowSet *shadow_set, ConstantBuffer &view_scene_cbuf,
                                      Vector<ShaderArealLightData> &view_area_lights);

        // Batch-owned output storage, retained across frames. Only the caller allocates; workers fill reserved ranges.
        LinearAllocator _primitive_build_scratch{256u * 1024u};
        Vector<ScenePrimitive> _scene_primitives;
        Vector<TerrainRenderInstance> _terrains;
        Vector<WaterRenderInstance> _waters;
        Vector<FoliageRenderInstance> _foliages;
        struct FoliagePayloadCache
        {
            u64 _revision = 0u;
            u64 _last_frame = ~0ull;
            Ref<const FoliageRenderPayload> _payload;
        };
        HashMap<ECS::Entity, FoliagePayloadCache> _foliage_cache;
        ObjectId _foliage_scene_identity = kInvalidObjectId;
        struct TerrainBounds
        {
            std::weak_ptr<const TerrainAsset> _asset;
            Guid _guid;
            u64 _revision = 0u;
            u64 _content_hash = 0u;
            Math::Vector2UInt _resolution = {0u, 0u};
            Vector<std::pair<f32, f32>> _height_block_ranges;
            f32 _minimum = 0.0f;
            f32 _maximum = 0.0f;
        };
        struct TerrainHistory
        {
            Guid _asset_guid;
            u64 _asset_revision = 0u;
            u64 _epoch = 0u;
            u64 _last_frame = ~0ull;
            Vector3f _translation = Vector3f::kZero;
            f32 _lod_error = 2.0f;
            u32 _layer_mask = 1u;
            bool _cast_shadow = true;
            bool _active = false;
        };
        HashMap<ObjectId, TerrainBounds> _terrain_bounds;
        HashMap<ECS::Entity, TerrainHistory> _terrain_history;
        ObjectId _terrain_scene_identity = kInvalidObjectId;
        Vector<PrimitiveData> _primitive_data;
        Vector<PrimitiveGIData> _primitive_gi_data;
        Vector<StaticDiffuseProbeGroupData> _static_diffuse_probe_groups;
        Vector<StaticDiffuseProbeSHData> _static_diffuse_probe_data;
        struct PrimitiveGIState
        {
            SphericalHarmonicsL2 _sh;
            Vector3f _anchor = Vector3f::kZero;
            u64 _revision = 0u;
            bool _valid = false;
        };
        HashMap<ECS::Entity, PrimitiveGIState> _gi_cache;
        EnvironmentRuntimeData _environment{};
        SceneRenderData _scene_render_data;
        u64 _prepared_frame = ~0ull;
        Vector<ShaderArealLightData> _raster_area_lights;
        u32 _fixed_light_warning_mask = 0u;
        std::set<Guid> _ies_warned_profiles;
        Vector<MaterialData> _material_data_cache;
        Map<u64, u32> _material_data_lut;
        StaticDiffuseProbeSystem _static_probe_system;
    };
}
