#pragma once
#ifndef __RENDERING_DATA_H__
#define __RENDERING_DATA_H__

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Terrain/TerrainRuntime.h"
#include "Render/DrawSubmission.h"
#include "Render/CullingTypes.h"
#include "Render/RenderFrameContext.h"
#include "Render/TextureTypes.h"
#include "Scene/WindField.h"
#include "Weather/WeatherRuntimeSnapshot.h"
#include "PostprocessSettings.h"
#include "SphericalHarmonics.h"
#include "RenderGraph/RenderGraphFwd.h"
#include "generated/RenderingData.gen.h"

namespace Ailu
{
    namespace RHI
    {
        namespace DX12
        {
            class D3DContext;
        }
    }
    namespace SceneManagement
    {
        class Scene;
    }
}

namespace Ailu::Render
{
    class Texture;
    class Texture2D;
    class Texture3D;
    class RenderTexture;
    class ConstantBuffer;
    class GPUBuffer;
    class TerrainRenderer;
    class FoliageRenderer;
    class Material;
    struct PrimitiveData;
    struct MaterialData;

    struct EnvironmentRuntimeData;

    AENUM()
    enum class ERenderLayer : u8
    {
        kDefault = 0x01,
        kSkyBox = 0x08
    };

    struct AILU_API QuailtySetting
    {
        //m
        inline static f32 s_main_light_shaodw_distance = 80.0f;
        inline static u16 s_cascade_shadow_map_count = 2;
        inline static f32 s_cascade_shadow_map_split[4] = {0.10f, 0.25f, 0.50f, 1.0f};
        inline static f32 s_shadow_fade_out_factor = 0.1f;
        inline static u32 s_cascade_shaodw_map_resolution = 2048u;
        inline static f32 s_probe_shadow_distance = 40.0f;
        inline static u32 s_probe_directional_shadow_map_resolution = 1024u;
        // 静态漫反射探针烘焙遍数。第 2 遍起会把上一遍烘出的 GI 作为间接光参与 capture，
        // 每多一遍多一次光能弹射（单遍烘焙等于零弹射，室内间接光会明显偏弱）。
        // 每遍耗时约等于探针数量帧，探针多时不要把遍数设大。
        inline static u32 s_static_probe_bake_pass_count = 3u;
    };

    class Mesh;
    class Material;
    class VertexBuffer;
    class IndexBuffer;

    struct ScenePrimitive
    {
        u32 _primitive_index = 0u;
        u32 _entity_id = 0u;
        Mesh *_mesh = nullptr;
        Material *_material = nullptr;
        VertexBuffer *_vertex_buffer = nullptr;
        IndexBuffer *_index_buffer = nullptr;
        DrawGeometryId _geometry_id = 0u;
        AABB _world_bounds{};
        u16 _submesh_index = 0u;
        u16 _flags = 0u;
        u64 _entity_identity = 0u; // Complete ECS handle, including generation; _entity_id remains the legacy GPU index.
        u32 _layer_mask = 1u;
    };

    struct RenderableObjectData
    {
        u32 _primitive_index = 0u;
        f32 _distance_to_cam;
        u16 _submesh_index;
        Mesh *_mesh;
        Material *_material;
        VertexBuffer *_vertex_buffer = nullptr;
        IndexBuffer *_index_buffer = nullptr;
        DrawGeometryId _geometry_id = 0u;
        u16 _flags = 0u;
        u32 _entity = 0u;
    };


    enum class ERenderPurpose : u8
    {
        kCamera,
        kReflectionProbe,
        kStaticDiffuseProbe
    };

enum class ERenderPath : u8
{
    kDeferred,
    kPathTracing,
    kForward
};

inline constexpr ERenderPath ResolveRenderPath(ERenderPurpose purpose, bool request_path_tracing,
                                               bool path_tracing_ready)
{
    return purpose == ERenderPurpose::kCamera && request_path_tracing && path_tracing_ready
               ? ERenderPath::kPathTracing
               : ERenderPath::kDeferred;
}

struct ResolvedRenderViewConfig
{
    ERenderPath _path = ERenderPath::kDeferred;
    ERenderPurpose _purpose = ERenderPurpose::kCamera;
    bool _is_perspective = true;
    bool _enable_shadows = true;
    bool _enable_postprocess = true;
    bool _render_sky = true;
    bool _is_scene_camera = false;
    bool _is_cubemap = false;
    bool _is_lit = true;
    bool _is_wireframe = false;
    bool _is_debug_voxel = false;
};

    enum ERenderFeature : u32
    {
        kRenderFeatureStaticDiffuseGi = 1u << 0u,
        kRenderFeatureReflectionProbe = 1u << 1u,
        kRenderFeatureEnvironmentIbl = 1u << 2u
    };

    inline constexpr u32 kDefaultRenderFeatures = kRenderFeatureStaticDiffuseGi |
                                                   kRenderFeatureReflectionProbe |
                                                   kRenderFeatureEnvironmentIbl;

    struct RenderRequest
    {
        ERenderPurpose _purpose = ERenderPurpose::kCamera;
        u32 _feature_flags = kDefaultRenderFeatures;
        bool _enable_shadows = true;
        f32 _probe_shadow_distance = 40.0f;
        // Optional per-view authoring policy; default camera/scene rendering keeps its own environment and exposure.
        bool _force_deferred_lit = false;
        bool _override_background = false;
        Vector4f _background_color{0.0f, 0.0f, 0.0f, 1.0f};
        bool _override_exposure = false;
        f32 _exposure_ev = 0.0f;
    };

    inline RenderRequest MakeCameraRenderRequest()
    {
        return RenderRequest{};
    }

    inline RenderRequest MakeReflectionProbeRenderRequest(f32 shadow_distance)
    {
        RenderRequest request;
        request._purpose = ERenderPurpose::kReflectionProbe;
        request._feature_flags = kRenderFeatureEnvironmentIbl;
        request._enable_shadows = true;
        request._probe_shadow_distance = shadow_distance;
        return request;
    }

    inline RenderRequest MakeStaticDiffuseProbeRenderRequest(f32 shadow_distance)
    {
        RenderRequest request;
        request._purpose = ERenderPurpose::kStaticDiffuseProbe;
        request._feature_flags = kRenderFeatureEnvironmentIbl;
        request._enable_shadows = true;
        request._probe_shadow_distance = shadow_distance;
        return request;
    }

    inline u64 MakeRenderViewId(u64 scene_id, u64 camera_id, ERenderPurpose purpose, u32 face_index = 0u)
    {
        u64 view_id = scene_id;
        const auto combine = [&view_id](u64 value) { view_id ^= value + 0x9e3779b97f4a7c15ull + (view_id << 6u) + (view_id >> 2u); };
        combine(camera_id);
        combine(static_cast<u64>(purpose));
        combine(face_index);
        return view_id;
    }

    enum class EDirectionalShadowMode : u8
    {
        kNone,
        kCsm,
        kSingleOrthographic
    };

    struct ShadowSet;

    class Camera;

    enum class ERenderViewType : u8
    {
        kCamera,
        kPreview
    };

    struct ViewCullInput
    {
        ViewFrustum _frustum;
        Vector3f _camera_position = Vector3f::kZero;
        u32 _layer_mask = 0u;
        bool _is_custom_vp = false;
    };

    struct ViewRenderData
    {
        u64 _camera_runtime_id = 0u;
        ObjectId _scene_id = kInvalidObjectId;
        u64 _view_id = 0u;
        Matrix4x4f _view_projection{};
        ERenderViewType _view_type = ERenderViewType::kCamera;
        u64 _frame_index = 0u;
        ViewCullInput _input;
        CullResult _cull_result;
        Vector<u32> _visible_skinned_primitives;
    };

    struct CameraData
    {
        TextureDesc _camera_color_target_desc;
        TextureDesc _camera_depth_target_desc;
    };


    struct DDGILightingData
    {
        RDG::RGHandle _irradiance_atlas_handle{};
        Ref<Texture2D> _irradiance_atlas_texture;
        RDG::RGHandle _distance_atlas_handle{};
        Ref<Texture2D> _distance_atlas_texture;
        RDG::RGHandle _probe_data_handle{};
        Ref<GPUBuffer> _probe_data;
        Matrix4x4f _local_to_world = Matrix4x4f::Identity();
        Matrix4x4f _world_to_local = Matrix4x4f::Identity();
        Vector3f _probe_spacing = Vector3f::kOne;
        u32 _probe_count_x = 0u;
        u32 _probe_count_y = 0u;
        u32 _probe_count_z = 0u;
        u32 _atlas_tiles_x = 0u;
        u32 _atlas_tiles_y = 0u;
        u32 _atlas_width = 0u;
        u32 _atlas_height = 0u;
        u32 _distance_atlas_tiles_x = 0u;
        u32 _distance_atlas_tiles_y = 0u;
        u32 _distance_atlas_width = 0u;
        u32 _distance_atlas_height = 0u;
        bool _use_visibility = true;
        f32 _probe_normal_bias = 0.1f;
        f32 _probe_view_bias = 0.1f;
        bool _use_probe_relocation = false;
        u32 _debug_mode = 4u;
        bool _enabled = false;
    };

    struct SurfelLightingData
    {
        RDG::RGHandle _buffer_handle{};
        Ref<GPUBuffer> _buffer;
        u32 _surfel_count = 0u;
    };

    class CommandBuffer;
    class Camera;

    // Optional, frame-local view publication by the cloud solar pass (no external lifetime).
    struct FogCloudSolarAtlas
    {
        RDG::RGHandle _texture{};
        Vector4f _world_to_u{};
        Vector4f _world_to_v{};
        f32 _receiver_top = 0.0f;
    };

    struct RenderGraphResources
    {
        RDG::RGHandle _raster_area_lights;
        Vector<RDG::RGHandle> _gbuffers = Vector<RDG::RGHandle>(4u);
        RDG::RGHandle _surface_primitive;
        // _color_target 始终是 _CameraColorAttachmentA：场景 Pass 在注册阶段对它 Write，在录制阶段直接绑定它。
        // 后处理链（Bloom/ToneMapping）的输出写入 _final_color，FinalBlit 使用 _final_color，
        // 这样 PostprocessStack 不会把 _color_target 改写成另一个资源，导致注册在它之前的 Pass 绑错目标。
        RDG::RGHandle         _color_target;
        RDG::RGHandle         _color_tex;
        RDG::RGHandle         _upscaled_color;
        RDG::RGHandle         _taa_color;
        RDG::RGHandle         _taa_history_color; // Jittered accumulation; _taa_color is stable presentation.
        RDG::RGHandle         _taa_opaque_color;
        RDG::RGHandle         _taa_reactive;
        RDG::RGHandle         _pre_exposure_ev;
        RDG::RGHandle         _previous_pre_exposure_ev;
        RDG::RGHandle         _final_color;
        RDG::RGHandle         _final_depth;
        RDG::RGHandle         _depth_target;
        RDG::RGHandle         _depth_tex;
        RDG::RGHandle         _motion_vector_tex;
        RDG::RGHandle         _hzb;
        RDG::RGHandle         _main_light_shadow_map;
        RDG::RGHandle         _addi_shadow_maps;
        RDG::RGHandle         _point_light_shadow_maps;
        RDG::RGHandle         _ao_tex;
        RDG::RGHandle         _ssr_tex;
        bool                  _ssr_active = false;
        RDG::RGHandle         _volumetric_fog_accum;
        RDG::RGHandle         _local_fog_source; // source function RGB, extinction per metre
        RDG::RGHandle         _atmosphere_l, _atmosphere_t;
        RDG::RGHandle         _cloud_layer_color, _cloud_layer_distance;
        bool                  _cloud_tile_history_compatible = false;
        const bool           *_cloud_layer_ready = nullptr;
        FogCloudSolarAtlas    _fog_cloud_solar_atlas{};
        RDG::RGHandle         _sky_view_lut; // fixed reference for IBL/cloud ambient
        RDG::RGHandle         _camera_sky_view_lut; // transient, per individual view
        RDG::RGHandle         _environment_sky;
        RDG::RGHandle         _environment_background;
        RDG::RGHandle         _environment_sh;
        RDG::RGHandle         _environment_diffuse;
        RDG::RGHandle         _environment_specular;
        RDG::RGHandle         _environment_transmittance_lut;
        RDG::RGHandle         _environment_mult_scatter_lut;
        DDGILightingData _ddgi_lighting{};
        SurfelLightingData _surfel_lighting{};
    };

    struct TerrainRenderInstance
    {
        u64 _entity_identity = 0u;
        ObjectId _scene_identity = kInvalidObjectId;
        Ref<const TerrainAsset> _asset;
        Guid _asset_guid;
        u64 _asset_revision = 0u;
        Vector3f _translation = Vector3f::kZero;
        Vector3f _previous_translation = Vector3f::kZero;
        u64 _instance_epoch = 0u;
        AABB _world_bounds{};
        f32 _lod_error = 2.0f;
        bool _cast_shadow = true;
        u32 _layer_mask = 1u;
        ETerrainDerivedState _state = ETerrainDerivedState::kPending;
        String _error;
    };

    struct FoliageRenderLod
    {
        Ref<Mesh> _mesh;
        Ref<Material> _material;
        u16 _submesh_index = 0u;
        f32 _screen_relative_transition = 0.0f;
        f32 _max_distance = 0.0f;
        bool _cast_shadow = true;
    };

    struct FoliageRenderLayer
    {
        Ref<Mesh> _mesh;
        Ref<Material> _material;
        u16 _submesh_index = 0u;
        f32 _cull_distance = 100.0f;
        f32 _fade_range = 15.0f;
        f32 _shadow_cull_distance = 35.0f;
        bool _cast_shadow = false;
        Vector<FoliageRenderLod> _lods;
    };

    struct FoliageChunkData
    {
        AABB _local_bounds{};
        u32 _layer_index = 0u;
        u32 _instance_offset = 0u;
        u32 _instance_count = 0u;
    };

    struct FoliageRenderPayload
    {
        u64 _revision = 0u;
        Vector<FoliageChunkData> _chunks;
        Vector<struct FoliageInstanceData> _instances;
    };

    struct FoliageRenderInstance
    {
        u64 _entity_identity = 0u;
        ObjectId _scene_identity = kInvalidObjectId;
        Matrix4x4f _world_matrix = Matrix4x4f::Identity();
        Matrix4x4f _prev_world_matrix = Matrix4x4f::Identity();
        u32 _layer_mask = 1u;
        bool _cast_shadow = true;
        bool _visible = true;
        f32 _density_scale = 1.0f;
        f32 _wind_strength = 1.0f;
        Vector<FoliageRenderLayer> _layers;
        Ref<const FoliageRenderPayload> _payload;
    };

    struct WaterRenderInstance
    {
        u64 _entity_identity = 0u;
        ObjectId _scene_identity = kInvalidObjectId;
        Matrix4x4f _world_matrix = Matrix4x4f::Identity();
        AABB _world_bounds{};
        Vector2f _size = {20.0f, 20.0f};
        u32 _grid_resolution = 64u;
        u32 _layer_mask = 1u;
        Color _shallow_color = Color(0.10f, 0.42f, 0.46f, 1.0f);
        Color _deep_color = Color(0.015f, 0.08f, 0.14f, 1.0f);
        Vector3f _absorption = {0.42f, 0.14f, 0.08f};
        f32 _refraction_strength = 0.035f;
        f32 _roughness = 0.06f;
        f32 _wave_amplitude = 0.06f;
        f32 _wave_frequency = 0.85f;
        f32 _wave_speed = 1.0f;
        f32 _normal_strength = 0.55f;
        f32 _normal_scale = 0.45f;
        f32 _wind_influence = 1.0f;
        f32 _foam_depth = 0.45f;
        f32 _foam_intensity = 0.65f;
        f32 _edge_fade_depth = 0.12f;
        f32 _wave_steepness = 0.32f;
        f32 _sss_intensity = 0.45f;
        f32 _caustics_intensity = 0.65f;
        f32 _caustics_scale = 1.1f;
        f32 _ssr_intensity = 0.85f;
        f32 _ssr_max_distance = 28.0f;
        f32 _underwater_fog_density = 0.35f;
    };

    struct SceneRenderData
    {
        GPUBuffer *_scene_primitive_buffer = nullptr;
        GPUBuffer *_material_buffer = nullptr;
        Vector<PrimitiveData> *_primitive_data = nullptr;
        const Vector<ScenePrimitive> *_scene_primitives = nullptr;
        const SceneManagement::Scene *_scene = nullptr;
        const EnvironmentRuntimeData *_environment = nullptr;
        WindFieldSnapshot _wind_field{};
        WeatherRuntimeSnapshot _weather{};
        bool _is_debug_voxel = false;
        u16 _vxgi_debug_mipmap = 0u;
        Vector4f _mainlight_world_position{};
        ConstantBuffer *_base_scene_cbuf = nullptr;
        const Vector<ScenePrimitive> *_primitives = nullptr;
        const Vector<TerrainRenderInstance> *_terrains = nullptr;
        const Vector<WaterRenderInstance> *_waters = nullptr;
        const Vector<FoliageRenderInstance> *_foliages = nullptr;
        const Vector<MaterialData> *_material_data = nullptr;
        u64 _frame_index = 0u;
    };

    // Camera, cull and shadow borrows remain valid through synchronous Graph recording/execution only.
    struct RenderViewContext
    {
        u64 _view_id = 0u;
        TerrainRenderer *_terrain_renderer = nullptr;
        FoliageRenderer *_foliage_renderer = nullptr;
        u64 _source_camera_id = 0u;
        u64 _request_sequence = 0u;
        ObjectId _scene_identity = kInvalidObjectId;
        u32 _array_slice = 0u;
        RenderRequest _request{};
        ResolvedRenderViewConfig _config{};
        bool _is_cubemap = false;
        Ref<RenderTexture> _output_texture;
        ConstantBuffer *_p_per_scene_cbuf = nullptr;
        ConstantBuffer *_p_per_camera_cbuf = nullptr;
        RTHandle _camera_color_target_handle{};
        RTHandle _camera_depth_target_handle{};
        RTHandle _final_rt_handle{};
        RTHandle _camera_opaque_tex_handle{};
        RTHandle _camera_depth_tex_handle{};
        RTHandle _motion_vector_tex_handle{};
        RenderTexture *_postprocess_input = nullptr;
        Rect _viewport{}, _scissor_rect{};
        GPUBuffer *_raster_area_light_buffer = nullptr;
        u32 _width = 0u, _height = 0u;
        bool _is_res_changed = false;
        /*
          GBuffer0 (RG, 2通道) - 存储法线 (Packed)
          GBuffer1 (RGBA, 4通道) - 存储颜色 (RGB) 和 粗糙度 (A)
          GBuffer2 (RGBA, 4通道) - 存储自发光颜色 (RGB) 和 金属度 (A)
          GBuffer3 (RGBA, 4通道) - 存储选中的 diffuse irradiance (RGB)，A 保留*/
        Vector<RTHandle> _gbuffers = Vector<RTHandle>(4u);

        const CullResult *_cull_results = nullptr;
        const ShadowSet *_shadow_set = nullptr;
        bool _render_shadow_maps = false;
        bool _hzb_history_valid = false;
        const Camera *_camera = nullptr;
        CameraData _camera_data;
        PostprocessSettings _postprocess_settings;
        EDisplayOutput _display_output = EDisplayOutput::kHdrScRgb;
        f32 _pre_exposure = 1.0f;
        //temp
    };

    struct RenderPassContext
    {
        RenderFrameContext _frame{};
        // Buffers are FrameResource-owned; arrays are SceneRenderPreparation-owned.
        SceneRenderData _scene_data{};
        RenderViewContext _view{};
        RenderGraphResources _rg_handles{};
        // 后处理之后的最终颜色：PostprocessStack 写入 _final_color，未启用后处理时回退到场景颜色 _color_target。
        // 注册顺序在后处理之后的叠加类 Pass（Gizmo / 编辑器 Debug / DDGI Debug 等）必须使用它；
        // 若写入 _color_target(_CameraColorAttachmentA)，该写入发生在 CopyColor 之后，不会进入最终画面。
        RDG::RGHandle &FinalColorHandle()
        {
            return _rg_handles._final_color.IsValid() ? _rg_handles._final_color : _rg_handles._color_target;
        }
        const RDG::RGHandle &FinalColorHandle() const
        {
            return _rg_handles._final_color.IsValid() ? _rg_handles._final_color : _rg_handles._color_target;
        }
        RDG::RGHandle &FinalDepthHandle()
        {
            return _rg_handles._final_depth.IsValid() ? _rg_handles._final_depth : _rg_handles._depth_target;
        }
        const RDG::RGHandle &FinalDepthHandle() const
        {
            return _rg_handles._final_depth.IsValid() ? _rg_handles._final_depth : _rg_handles._depth_target;
        }
    };
}// namespace Ailu

#endif// !RENDERING_DATA_H__
