#pragma once

#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/Containers/Map.h"
#include "Render/RenderingData.h"
#include "Render/ShaderInterop.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/StaticDiffuseProbeSystem.h"
#include "Scene/Entity.h"

namespace Ailu::Render
{
    class FrameResource;
    using SceneManagement::Scene;

    class SceneRenderPreparation final : public NonCopyable
    {
    public:
        SceneRenderPreparation();

        void ResetFrame() { _scene_render_data = {}; }
        bool IsPrepared() const { return _scene_render_data._scene != nullptr; }
        const SceneRenderData &Data() const { return _scene_render_data; }
        void Prepare(const Scene &s, FrameResource &frame_resource, RenderingData &rendering_data, const RenderRequest &request, u64 frame_index);
        void RefreshScenePrimitiveVertexBuffers(Vector<ViewRenderData> &views);
        GPUBuffer *PrepareViewLights(u64 scene_hash, u64 camera_runtime_id, const ShadowSet *shadow_set, FrameResource &frame_resource);

    private:
        void BuildScenePrimitives(const Scene &s, FrameResource &frame_resource, RenderingData &rendering_data);
        void PrepareScene(const Scene &s, FrameResource &frame_resource, RenderingData &rendering_data, const RenderRequest &request, u64 frame_index);
        void PrepareLight(const Scene &s, FrameResource &frame_resource, RenderingData &rendering_data);
        void PrepareMaterial(const Scene &s, FrameResource &frame_resource);
        void ApplyShadowSetToLightData(u64 scene_hash, const ShadowSet *shadow_set, FrameResource &frame_resource);

        Vector<ScenePrimitive> _scene_primitives;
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
        SceneRenderData _scene_render_data;
        Vector<ShaderArealLightData> _raster_area_lights;
        u32 _fixed_light_warning_mask = 0u;
        Vector<MaterialData> _material_data_cache;
        Map<u64, u32> _material_data_lut;
        StaticDiffuseProbeSystem _static_probe_system;
    };
}
