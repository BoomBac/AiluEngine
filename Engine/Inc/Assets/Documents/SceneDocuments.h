#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/ALMath.hpp"
#include "Physics/2D/Physics2DComponents.h"
#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Render/Camera.h"
#include "Render/PostprocessSettings.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/WaterComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/PrefabTypes.h"
#include "Scene/SceneStreamingTypes.h"

namespace Ailu
{
    class AssetSystem;
    class FArchive;
    namespace ECS
    {
        struct CCamera;
        struct CSkeletonMesh;
        struct CCharacterController3D;
        struct CRigidBody;
        struct CCollider;
    }
}

#include "Scene/Components/LocalVolumetricCloudComponent.h"
#include "generated/SceneDocuments.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API SceneTagComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        String _tag = "Untagged";
        APROPERTY()
        u32 _layer_mask = 1u;
        APROPERTY()
        String _source_scene_guid;
        APROPERTY()
        String _source_object_guid;
        APROPERTY()
        Guid _prefab_entity = Guid::EmptyGuid(); // Prefab-local identity, independent of the Scene entity GUID.
    };

    ASTRUCT()
    struct AILU_API SceneTransformComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Vector3f _position = Vector3f::kZero;
        APROPERTY()
        Quaternion _rotation;
        APROPERTY()
        Vector3f _scale = Vector3f::kOne;
    };

    ASTRUCT()
    struct AILU_API SceneScriptComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Guid _script_asset = Guid::EmptyGuid();
        APROPERTY()
        Vector<ECS::ScriptPropertyData> _properties;
    };

    ASTRUCT()
    struct AILU_API SceneStaticMeshComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _mesh_guid;
        APROPERTY()
        Vector<String> _material_guids;
    };

    ASTRUCT()
    struct AILU_API SceneLightDataDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Vector4f _light_color = Vector4f::kZero;
        APROPERTY()
        bool _use_color_temperature = false;
        APROPERTY()
        f32 _color_temperature_kelvin = 6500.0f;
        APROPERTY()
        Vector4f _light_param = Vector4f::kZero;
        APROPERTY()
        bool _is_two_side = false;
        APROPERTY()
        f32 _intensity = 1.0f;
        APROPERTY()
        String _intensity_unit = "kCandela";
        APROPERTY()
        f32 _range = 10.0f;
        APROPERTY()
        f32 _source_radius = 0.05f;
        APROPERTY()
        f32 _angular_radius = 0.265f;
        APROPERTY()
        f32 _spot_inner_angle = 30.0f;
        APROPERTY()
        f32 _spot_outer_angle = 45.0f;
        APROPERTY()
        f32 _area_width = 1.0f;
        APROPERTY()
        f32 _area_height = 1.0f;
        APROPERTY()
        f32 _area_disc_radius = 0.5f;
        APROPERTY()
        String _area_shape = "kRectangle";
        APROPERTY()
        String _ies_profile_guid;
        APROPERTY()
        bool _ies_absolute = true;
        APROPERTY()
        f32 _ies_multiplier = 1.f;
    };

    ASTRUCT()
    struct AILU_API SceneShadowDataDocument
    {
        GENERATED_BODY()

        APROPERTY()
        bool _is_cast_shadow = false;
        APROPERTY()
        f32 _constant_bias = 0.0f;
        APROPERTY()
        f32 _slope_bias = 0.0f;
    };

    ASTRUCT()
    struct AILU_API SceneLightComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _type;
        APROPERTY()
        SceneLightDataDocument _light;
        APROPERTY()
        u32 _light_schema_version = 0u;
        APROPERTY()
        SceneShadowDataDocument _shadow;

        void ApplyTo(ECS::LightComponent &component) const;
        void ApplyLightTo(ECS::LightComponent &component) const;
        void CaptureFrom(const ECS::LightComponent &component);
    };

    ASTRUCT()
    struct AILU_API SceneHierarchyComponentDocument
    {
        GENERATED_BODY()

        inline static const String kParentGuid = "_parent_guid";
        inline static const String kSiblingIndex = "_sibling_index";
        inline static const String kFirstChild = "_first_child";
        inline static const String kPrevSibling = "_prev_sibling";
        inline static const String kNextSibling = "_next_sibling";
        inline static const String kParent = "_parent";
        inline static const String kChildrenNum = "_children_num";
        inline static const String kInvMatrixAttach = "_inv_matrix_attach";
        inline static const String kEnabled = "_enabled";

        void Serialize(FArchive &ar);

        void Deserialize(FArchive &ar);

        APROPERTY()
        Guid _parent_guid;
        APROPERTY()
        u32 _sibling_index = 0u;
        APROPERTY()
        u64 _first_child = 0u;
        APROPERTY()
        u64 _prev_sibling = 0u;
        APROPERTY()
        u64 _next_sibling = 0u;
        APROPERTY()
        u64 _parent = 0u;
        APROPERTY()
        u32 _children_num = 0u;
        APROPERTY()
        String _inv_matrix_attach;
        bool _enabled = true;
    };

    ASTRUCT()
    struct AILU_API SceneCameraComponentDocument
    {
        GENERATED_BODY()
        void ApplyTo(ECS::CCamera &component) const;
        APROPERTY()
        String _type;
        APROPERTY()
        f32 _aspect = 1.0f;
        APROPERTY()
        f32 _far_clip = 1000.0f;
        APROPERTY()
        f32 _near_clip = 0.1f;
        APROPERTY()
        f32 _fov_h = 60.0f;
        APROPERTY()
        Render::PhysicalCameraSettings _physical_camera_settings;
        APROPERTY()
        f32 _size = 1.0f;
        APROPERTY()
        Vector3f _local_forward = Vector3f::kForward;
        APROPERTY()
        Vector3f _local_up = Vector3f::kUp;
        APROPERTY()
        Vector2f _projection_offset = Vector2f::kZero;
        APROPERTY()
        bool _reverse_projection_x = false;
        APROPERTY()
        bool _lock_aspect = false;
        APROPERTY()
        f32 _render_scale = 1.0f;
        APROPERTY()
        u8 _upsampling_filter = 0u;
        APROPERTY()
        bool _auto_texture_mip_bias = true;
    };

    ASTRUCT()
    struct AILU_API SceneLightProbeComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        f32 _size = 10.0f;
        APROPERTY()
        bool _is_update_every_tick = false;
    };

    ASTRUCT()
    struct AILU_API SceneLightProbeGroupComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Vector3Int _probe_count = Vector3Int(8, 4, 8);
        APROPERTY()
        Vector3f _size = Vector3f(10.0f, 5.0f, 10.0f);
        APROPERTY()
        String _baked_data_guid;
        APROPERTY()
        bool _draw_probes = true;
    };

    ASTRUCT()
    struct AILU_API SceneDDGIVolumeComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Vector3UInt _probe_count = Vector3UInt(8u, 4u, 8u);
        APROPERTY()
        Vector3f _probe_spacing = Vector3f(2.0f, 2.0f, 2.0f);
        APROPERTY()
        bool _draw_probes = true;
        APROPERTY()
        f32 _max_ray_distance = 50.0f;
        APROPERTY()
        bool _draw_probe_rays = false;
        APROPERTY()
        bool _use_probe_relocation = false;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _relocation_backface_threshold = 0.25f;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _random_ray_backface_threshold = 0.10f;
        APROPERTY(Range(0.0f, 0.5f))
        f32 _relocation_min_frontface_distance_ratio = 0.1f;
        APROPERTY()
        bool _draw_relocation_debug = false;
        APROPERTY()
        bool _freeze_ray_rotation = false;
        APROPERTY()
        f32 _debug_probe_radius = 0.12f;
        APROPERTY()
        f32 _debug_ray_length = 4.0f;
        APROPERTY()
        ECS::EDDGIProbeDebugMode _debug_mode = ECS::EDDGIProbeDebugMode::kHitType;
    };

    ASTRUCT()
    struct AILU_API SceneSurfelGIComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        bool _enabled = true;
        APROPERTY()
        bool _debug_draw_surfels = true;
        APROPERTY()
        bool _debug_show_irradiance = false;
        APROPERTY()
        bool _debug_opaque_disks = false;
        APROPERTY()
        f32 _debug_irradiance_exposure = 1.0f;
        APROPERTY()
        bool _debug_coverage = false;
        APROPERTY()
        f32 _base_cell_size = 0.125f;
        APROPERTY()
        u32 _cascade_count = 5u;
        APROPERTY()
        u32 _grid_resolution = 64u;
        APROPERTY()
        f32 _target_pixel_radius = 8.0f;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _spawn_coverage_threshold = 0.2f;
        APROPERTY(Range(0.5f, 3.0f))
        f32 _spawn_spacing_scale = 1.25f;
        APROPERTY(Range(1, 4096))
        u32 _max_spawn_per_frame = 512u;
        APROPERTY()
        bool _lighting_enabled = true;
        APROPERTY()
        bool _two_bounce = false;
        APROPERTY()
        u32 _rays_per_surfel = 4u;
        APROPERTY()
        u32 _max_lighting_updates_per_frame = 256u;
        APROPERTY()
        f32 _lighting_hysteresis = 0.9f; // Legacy scene field; unused by progressive accumulation.
        APROPERTY()
        f32 _lighting_max_ray_distance = 50.0f;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _spawn_normal_threshold = 0.75f;
        APROPERTY(Range(0.0f, 1.0f))
        f32 _blue_noise_strength = 0.15f;
        APROPERTY()
        u32 _max_surfel_count = 262144u;
        APROPERTY()
        i32 _debug_cascade = -1;
    };

    ASTRUCT()
    struct AILU_API SceneEnvironmentComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        ECS::EEnvironmentSource _source = ECS::EEnvironmentSource::kProceduralSky;
        APROPERTY()
        String _texture_guid;
        APROPERTY()
        String _background_texture_guid;
        APROPERTY()
        String _default_weather_preset_guid;
        APROPERTY()
        Color _sky_color = Color(0.18f, 0.32f, 0.58f, 1.0f);
        APROPERTY()
        Color _ground_color = Color(0.08f, 0.06f, 0.04f, 1.0f);
        APROPERTY()
        f32 _intensity = 1.0f;
        APROPERTY()
        f32 _rotation = 0.0f;
        APROPERTY()
        bool _render_sky = true;
        APROPERTY()
        bool _enable_ibl = true;
        APROPERTY()
        ECS::EnvironmentCloudSettings _clouds;
        APROPERTY()
        String _aerosol_weather_texture_guid;
        APROPERTY()
        u32 _cloud_coverage_mode = 1u;
        APROPERTY()
        String _cloud_coverage_texture_guid;
        APROPERTY()
        String _cloud_structure_atlas_guid;
        APROPERTY()
        String _cloud_structure_curves;
        APROPERTY()
        Vector2f _cloud_coverage_origin = Vector2f::kZero;
        APROPERTY()
        f32 _cloud_coverage_size = 33333.333f;
        APROPERTY()
        String _cloud_coverage_paint;
    };

    ASTRUCT()
    struct AILU_API SceneCharacterController3DComponentDocument
    {
        GENERATED_BODY()

        void CaptureFrom(const ECS::CCharacterController3D &component);
        Physics3DResult ApplyTo(ECS::CCharacterController3D &component) const;

        APROPERTY()
        u32 _character_schema_version = 1u;
        APROPERTY()
        f32 _radius = 0.3f;
        APROPERTY()
        f32 _cylinder_half_height = 0.6f;
        APROPERTY()
        Vector3f _center = Vector3f(0.0f, 0.9f, 0.0f);
        APROPERTY()
        f32 _step_height = 0.3f;
        APROPERTY()
        f32 _max_slope_degrees = 45.0f;
        APROPERTY()
        f32 _gravity = 9.81f;
        APROPERTY()
        f32 _max_speed = 6.0f;
        APROPERTY()
        f32 _jump_speed = 5.0f;
        APROPERTY()
        u32 _layer = 0u;
        APROPERTY()
        u32 _mask = 0xffffffffu;
    };

    ASTRUCT()
    struct AILU_API SceneRigidBodyComponentDocument
    {
        GENERATED_BODY()

        void CaptureFrom(const ECS::CRigidBody &component);
        Physics3DResult ApplyTo(ECS::CRigidBody &component) const;

        APROPERTY()
        u32 _physics_schema_version = 0u; // Absent in legacy documents; new captures explicitly write 1.
        APROPERTY()
        f32 _mass = 1.0f;
        APROPERTY()
        String _motion = "kDynamic";
        APROPERTY()
        f32 _gravity_scale = 1.0f;
        APROPERTY()
        bool _allow_sleeping = true;
        APROPERTY()
        bool _continuous = false;
    };

    ASTRUCT()
    struct AILU_API SceneRigidBody2DComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        ECS::EBody2DType _type = ECS::EBody2DType::kDynamic;
        APROPERTY()
        f32 _gravity_scale = 1.0f;
        APROPERTY()
        f32 _linear_damping = 0.0f;
        APROPERTY()
        f32 _angular_damping = 0.0f;
        APROPERTY()
        bool _fixed_rotation = false;
        APROPERTY()
        bool _continuous = false;
        APROPERTY()
        bool _allow_sleep = true;
    };

    ASTRUCT()
    struct AILU_API SceneColliderComponentDocument
    {
        GENERATED_BODY()

        void CaptureFrom(const ECS::CCollider &component);
        Physics3DResult ApplyTo(ECS::CCollider &component) const;

        APROPERTY()
        u32 _physics_schema_version = 0u;
        APROPERTY()
        String _type = "kBox";
        APROPERTY()
        bool _is_trigger = false;
        APROPERTY()
        Vector3f _center = Vector3f::kZero;
        APROPERTY()
        Vector3f _param = Vector3f(0.5f);
        APROPERTY()
        f32 _friction = 0.5f;
        APROPERTY()
        f32 _restitution = 0.0f;
        APROPERTY()
        u32 _layer = 0u;
        APROPERTY()
        u32 _mask = 0xffffffffu;
    };

    ASTRUCT()
    struct AILU_API SceneCollider2DComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        ECS::ECollisionPreset2D _preset = ECS::ECollisionPreset2D::kDefault;
        APROPERTY()
        ECS::CollisionProfile2D _collision_profile = ECS::MakeCollisionProfile2D(ECS::ECollisionPreset2D::kDefault);
        APROPERTY()
        Vector<ECS::ColliderShape2D> _shapes;
    };

    ASTRUCT()
    struct AILU_API SceneSkeletonMeshComponentDocument
    {
        GENERATED_BODY()
        void ApplyTo(ECS::CSkeletonMesh &component, AssetSystem *resources) const;
        APROPERTY()
        String _mesh_guid;
        APROPERTY()
        Vector<String> _material_guids;
        APROPERTY()
        String _anim_clip_guid;
    };

    ASTRUCT()
    struct AILU_API SceneAnimatorComponentDocument
    {
        GENERATED_BODY()

        inline static const String kControllerGuid = "_controller_guid";
        inline static const String kClipGuid = "_clip_guid";
        inline static const String kSpeed = "_speed";
        inline static const String kPlayOnAwake = "_play_on_awake";
        inline static const String kRootMotionMode = "_root_motion_mode";

        void Deserialize(FArchive &ar);

        APROPERTY()
        String _controller_guid;
        APROPERTY()
        String _clip_guid;
        APROPERTY()
        f32 _speed = 1.0f;
        APROPERTY()
        bool _play_on_awake = true;
        APROPERTY()
        u8 _root_motion_mode = 0u;
    };

    ASTRUCT()
    struct AILU_API SceneVXGIComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Vector3Int _grid_num = Vector3Int(64, 64, 64);
        APROPERTY()
        f32 _distance = 20.0f;
    };

    ASTRUCT()
    struct AILU_API ScenePostprocessVolumeComponentDocument
    {
        GENERATED_BODY()
        void ApplyTo(ECS::PostprocessVolumeComponent &component) const;
        APROPERTY()
        bool _is_global = true;
        APROPERTY()
        i32 _priority = 0;
        APROPERTY()
        f32 _blend_weight = 1.0f;
        APROPERTY()
        f32 _blend_distance = 0.0f;
        APROPERTY()
        Render::PostprocessSettings _settings;
    };

    ASTRUCT()
    struct AILU_API SceneSpriteRendererComponentDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _sprite_guid;
        APROPERTY()
        String _material_guid;
        APROPERTY()
        Vector4f _color = Vector4f(1.0f, 1.0f, 1.0f, 1.0f);
        APROPERTY()
        i32 _sorting_layer = 0;
        APROPERTY()
        i32 _order_in_layer = 0;
        APROPERTY()
        i32 _blend_mode = 0;
        APROPERTY()
        bool _flip_x = false;
        APROPERTY()
        bool _flip_y = false;
        APROPERTY()
        bool _visible = true;
    };

    ASTRUCT()
    struct AILU_API SceneVfxComponentDocument
    {
        GENERATED_BODY()
        APROPERTY()
        String _asset_guid;
        APROPERTY()
        u64 _seed_override = 0u;
        APROPERTY()
        bool _has_seed_override = false;
        APROPERTY()
        bool _play_on_awake = true;
        APROPERTY()
        f32 _playback_speed = 1.0f;
        APROPERTY()
        bool _auto_destroy = false;
        APROPERTY()
        bool _visible = true;
    };

    ASTRUCT()
    struct AILU_API SceneTerrainComponentDocument
    {
        GENERATED_BODY()
        APROPERTY()
        String _asset_guid;
        APROPERTY()
        f32 _lod_error = 2.0f;
        APROPERTY()
        bool _cast_shadow = true;
        APROPERTY()
        bool _enable_collision = true;
        APROPERTY()
        bool _visible = true;
    };

    ASTRUCT()
    struct AILU_API SceneFoliageLodDocument
    {
        GENERATED_BODY()
        APROPERTY()
        String _mesh_guid;
        APROPERTY()
        String _material_guid;
        APROPERTY()
        u16 _submesh_index = 0u;
        APROPERTY()
        f32 _screen_relative_transition = 0.0f;
        APROPERTY()
        f32 _max_distance = 0.0f;
        APROPERTY()
        bool _cast_shadow = true;
    };

    ASTRUCT()
    struct AILU_API SceneFoliageLayerDocument
    {
        GENERATED_BODY()
        APROPERTY()
        String _mesh_guid;
        APROPERTY()
        String _material_guid;
        APROPERTY()
        u16 _submesh_index = 0u;
        // Optional multi-LOD entries; legacy documents omit this and migrate to LOD0 from the fields above.
        APROPERTY()
        Vector<SceneFoliageLodDocument> _lods;
        APROPERTY()
        f32 _cull_distance = 100.0f;
        APROPERTY()
        f32 _fade_range = 15.0f;
        APROPERTY()
        f32 _shadow_cull_distance = 35.0f;
        APROPERTY()
        bool _cast_shadow = false;
    };

    ASTRUCT()
    struct AILU_API SceneFoliageBakedRecipeDocument
    {
        GENERATED_BODY()
        APROPERTY()
        String _recipe_id;
        APROPERTY()
        u64 _config_hash = 0u;
        APROPERTY()
        u64 _placement_hash = 0u;
        APROPERTY()
        u32 _layer_offset = 0u;
        APROPERTY()
        u32 _layer_count = 0u;
        APROPERTY()
        u32 _instance_count = 0u;
    };

    ASTRUCT()
    struct AILU_API SceneFoliageChunkDocument
    {
        GENERATED_BODY()
        APROPERTY()
        Vector3f _bounds_min = Vector3f::kZero;
        APROPERTY()
        Vector3f _bounds_max = Vector3f::kZero;
        APROPERTY()
        u32 _layer_index = 0u;
        APROPERTY()
        u32 _instance_offset = 0u;
        APROPERTY()
        u32 _instance_count = 0u;
        APROPERTY()
        i32 _cell_x = 0;
        APROPERTY()
        i32 _cell_z = 0;
    };

    ASTRUCT()
    struct AILU_API SceneFoliageInstanceDocument
    {
        GENERATED_BODY()
        APROPERTY()
        Vector3f _position = Vector3f::kZero;
        APROPERTY()
        u32 _packed_rot_seed = 0u;
        APROPERTY()
        Vector3f _scale = Vector3f::kOne;
        APROPERTY()
        u32 _packed_tint = 0xffffffffu;
    };

    ASTRUCT()
    struct AILU_API SceneFoliageComponentDocument
    {
        GENERATED_BODY()
        APROPERTY()
        Vector<SceneFoliageLayerDocument> _layers;
        APROPERTY()
        Vector<SceneFoliageChunkDocument> _chunks;
        APROPERTY()
        Vector<SceneFoliageInstanceDocument> _instances;
        APROPERTY()
        Vector<SceneFoliageBakedRecipeDocument> _baked_recipes;
        APROPERTY()
        f32 _chunk_size = 32.0f;
        // Optional content-addressed .ailufoliage sidecar; when present chunks/instances live in that file.
        APROPERTY()
        String _payload_uri;
        APROPERTY()
        u64 _payload_hash = 0u;
        APROPERTY()
        u64 _payload_bytes = 0u;
        APROPERTY()
        bool _visible = true;
        APROPERTY()
        bool _cast_shadow = true;
        APROPERTY()
        f32 _density_scale = 1.0f;
        APROPERTY()
        f32 _wind_strength = 1.0f;
    };

    ASTRUCT()
    struct AILU_API SceneEntityDocument
    {
        GENERATED_BODY()

        inline static const String kEntityId = "_entity_id";
        inline static const String kEntityGuid = "_entity_guid";
        inline static const String kTagComponent = "_tag_component";
        inline static const String kHasTransformComponent = "_has_transform_component";
        inline static const String kTransformComponent = "_transform_component";
        inline static const String kHasScriptComponent = "_has_script_component";
        inline static const String kScriptComponent = "_script_component";
        inline static const String kHasStaticMeshComponent = "_has_static_mesh_component";
        inline static const String kStaticMeshComponent = "_static_mesh_component";
        inline static const String kHasLightComponent = "_has_light_component";
        inline static const String kLightComponent = "_light_component";
        inline static const String kHasHierarchyComponent = "_has_hierarchy_component";
        inline static const String kHierarchyComponent = "_hierarchy_component";
        inline static const String kHasCameraComponent = "_has_camera_component";
        inline static const String kCameraComponent = "_camera_component";
        inline static const String kHasLightprobeComponent = "_has_lightprobe_component";
        inline static const String kLightprobeComponent = "_lightprobe_component";
        inline static const String kHasLightProbeGroupComponent = "_has_light_probe_group_component";
        inline static const String kLightProbeGroupComponent = "_light_probe_group_component";
        inline static const String kHasDDGIVolumeComponent = "_has_ddgi_volume_component";
        inline static const String kDDGIVolumeComponent = "_ddgi_volume_component";
        inline static const String kHasSurfelGIComponent = "_has_surfel_gi_component";
        inline static const String kSurfelGIComponent = "_surfel_gi_component";
        inline static const String kHasEnvironmentComponent = "_has_environment_component";
        inline static const String kEnvironmentComponent = "_environment_component";
        inline static const String kHasWindGlobalComponent = "_has_wind_global_component";
        inline static const String kWindGlobalComponent = "_wind_global_component";
        inline static const String kHasCharacterController3DComponent = "_has_character_controller_3d_component";
        inline static const String kCharacterController3DComponent = "_character_controller_3d_component";
        inline static const String kHasRigidbodyComponent = "_has_rigidbody_component";
        inline static const String kRigidbodyComponent = "_rigidbody_component";
        inline static const String kHasColliderComponent = "_has_collider_component";
        inline static const String kColliderComponent = "_collider_component";
        inline static const String kHasRigidBody2DComponent = "_has_rigidbody_2d_component";
        inline static const String kRigidBody2DComponent = "_rigidbody_2d_component";
        inline static const String kHasCollider2DComponent = "_has_collider_2d_component";
        inline static const String kCollider2DComponent = "_collider_2d_component";
        inline static const String kHasSkeletonMeshComponent = "_has_skeleton_mesh_component";
        inline static const String kSkeletonMeshComponent = "_skeleton_mesh_component";
        inline static const String kHasAnimatorComponent = "_has_animator_component";
        inline static const String kAnimatorComponent = "_animator_component";
        inline static const String kHasSpriteRendererComponent = "_has_sprite_renderer_component";
        inline static const String kSpriteRendererComponent = "_sprite_renderer_component";
        inline static const String kHasVfxComponent = "_has_vfx_component";
        inline static const String kVfxComponent = "_vfx_component";
        inline static const String kHasTerrainComponent = "_has_terrain_component";
        inline static const String kTerrainComponent = "_terrain_component";
        inline static const String kHasWaterSurfaceComponent = "_has_water_surface_component";
        inline static const String kWaterSurfaceComponent = "_water_surface_component";
        inline static const String kHasFoliageComponent = "_has_foliage_component";
        inline static const String kFoliageComponent = "_foliage_component";
        inline static const String kHasVxgiComponent = "_has_vxgi_component";
        inline static const String kVxgiComponent = "_vxgi_component";
        inline static const String kLocalVolumetricCloudComponent = "_local_volumetric_cloud_component";
        inline static const String kHasLocalVolumetricCloudComponent = "_has_local_volumetric_cloud_component";
        inline static const String kLocalFogVolumeComponent = "_local_fog_volume_component";
        inline static const String kHasLocalFogVolumeComponent = "_has_local_fog_volume_component";
        inline static const String kHasPostprocessVolumeComponent = "_has_postprocess_volume_component";
        inline static const String kPostprocessVolumeComponent = "_postprocess_volume_component";
        inline static const String kDisabledComponents = "_disabled_components";
        inline static const String kStreamingSettings = "_streaming_settings";

        void Serialize(FArchive &ar);

        void Deserialize(FArchive &ar);

        APROPERTY()
        u64 _entity_id = 0u;
        APROPERTY()
        Guid _entity_guid;
        APROPERTY()
        SceneTagComponentDocument _tag_component;
        Vector<String> _disabled_components;
        Vector<String> _unknown_component_fields;
        APROPERTY()
        EntityStreamingSettings _streaming_settings;
        APROPERTY()
        bool _has_transform_component = false;
        APROPERTY()
        SceneTransformComponentDocument _transform_component;
        APROPERTY()
        bool _has_script_component = false;
        APROPERTY()
        SceneScriptComponentDocument _script_component;
        APROPERTY()
        bool _has_static_mesh_component = false;
        APROPERTY()
        SceneStaticMeshComponentDocument _static_mesh_component;
        APROPERTY()
        bool _has_light_component = false;
        APROPERTY()
        SceneLightComponentDocument _light_component;
        APROPERTY()
        bool _has_hierarchy_component = false;
        APROPERTY()
        SceneHierarchyComponentDocument _hierarchy_component;
        APROPERTY()
        bool _has_camera_component = false;
        APROPERTY()
        SceneCameraComponentDocument _camera_component;
        APROPERTY()
        bool _has_lightprobe_component = false;
        APROPERTY()
        SceneLightProbeComponentDocument _lightprobe_component;
        APROPERTY()
        bool _has_light_probe_group_component = false;
        APROPERTY()
        SceneLightProbeGroupComponentDocument _light_probe_group_component;
        APROPERTY()
        bool _has_ddgi_volume_component = false;
        APROPERTY()
        SceneDDGIVolumeComponentDocument _ddgi_volume_component;
        APROPERTY()
        bool _has_surfel_gi_component = false;
        APROPERTY()
        SceneSurfelGIComponentDocument _surfel_gi_component;
        APROPERTY()
        bool _has_environment_component = false;
        APROPERTY()
        SceneEnvironmentComponentDocument _environment_component;
        APROPERTY()
        bool _has_wind_global_component = false;
        APROPERTY()
        ECS::WindGlobalComponent _wind_global_component;
        APROPERTY()
        bool _has_water_surface_component = false;
        APROPERTY()
        ECS::WaterSurfaceComponent _water_surface_component;
        APROPERTY()
        bool _has_character_controller_3d_component = false;
        APROPERTY()
        SceneCharacterController3DComponentDocument _character_controller_3d_component;
        APROPERTY()
        bool _has_rigidbody_component = false;
        APROPERTY()
        SceneRigidBodyComponentDocument _rigidbody_component;
        APROPERTY()
        bool _has_collider_component = false;
        APROPERTY()
        SceneColliderComponentDocument _collider_component;
        APROPERTY()
        bool _has_rigidbody_2d_component = false;
        APROPERTY()
        SceneRigidBody2DComponentDocument _rigidbody_2d_component;
        APROPERTY()
        bool _has_collider_2d_component = false;
        APROPERTY()
        SceneCollider2DComponentDocument _collider_2d_component;
        APROPERTY()
        bool _has_skeleton_mesh_component = false;
        APROPERTY()
        SceneSkeletonMeshComponentDocument _skeleton_mesh_component;
        APROPERTY()
        bool _has_animator_component = false;
        APROPERTY()
        SceneAnimatorComponentDocument _animator_component;
        APROPERTY()
        bool _has_vxgi_component = false;
        APROPERTY()
        SceneVXGIComponentDocument _vxgi_component;
        APROPERTY()
        bool _has_local_volumetric_cloud_component = false;
        APROPERTY()
        ECS::LocalVolumetricCloudComponent _local_volumetric_cloud_component;
        APROPERTY()
        bool _has_local_fog_volume_component = false;
        APROPERTY()
        ECS::LocalFogVolumeComponent _local_fog_volume_component;
        APROPERTY()
        bool _has_postprocess_volume_component = false;
        APROPERTY()
        ScenePostprocessVolumeComponentDocument _postprocess_volume_component;
        APROPERTY()
        bool _has_sprite_renderer_component = false;
        APROPERTY()
        SceneSpriteRendererComponentDocument _sprite_renderer_component;
        APROPERTY()
        bool _has_vfx_component = false;
        APROPERTY()
        SceneVfxComponentDocument _vfx_component;
        APROPERTY()
        bool _has_terrain_component = false;
        APROPERTY()
        SceneTerrainComponentDocument _terrain_component;
        APROPERTY()
        bool _has_foliage_component = false;
        APROPERTY()
        SceneFoliageComponentDocument _foliage_component;
    };

    ASTRUCT()
    struct AILU_API ScenePhysics3DCollisionDocument
    {
        GENERATED_BODY()

        ScenePhysics3DCollisionDocument()
        {
            const Physics3DCollisionConfig defaults;
            CaptureFrom(defaults);
        }
        void CaptureFrom(const Physics3DCollisionConfig &configuration);
        Physics3DResult ApplyTo(Physics3DCollisionConfig &configuration) const;
        void Serialize(FArchive &ar);
        void Deserialize(FArchive &ar);

        APROPERTY()
        u32 _schema_version = 1u;
        APROPERTY()
        Vector<String> _names;
        APROPERTY()
        Vector<u32> _masks;
    };

    ACLASS()
    class AILU_API SceneAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        inline static constexpr u32 kEntityGuidSceneFormatVersion = 2u;
        inline static constexpr u32 kSceneRootFormatVersion = 4u;
        inline static constexpr u32 kCurrentSceneFormatVersion = kSceneRootFormatVersion;
        inline static const String kHeader = "_header";
        inline static const String kSceneFormatVersion = "_scene_format_version";
        inline static const String kEntities = "_entities";
        inline static const String kGameUIAssetGuid = "_game_ui_asset_guid";
        inline static const String kPrefabInstances = "_prefab_instances";
        inline static const String kPhysics3DCollision = "_physics3d_collision";
        inline static const String kStreamingEnabled = "_streaming_enabled";
        inline static const String kStreamingBudget = "_streaming_budget";
        inline static const String kStreamingGroups = "_streaming_groups";

        void Serialize(FArchive &ar);

        void Deserialize(FArchive &ar);

        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        u32 _scene_format_version = 1u;
        APROPERTY()
        Vector<SceneEntityDocument> _entities;
        APROPERTY()
        bool _streaming_enabled = false;
        APROPERTY()
        SceneStreamingBudget _streaming_budget;
        APROPERTY()
        Vector<SceneStreamingConfigurationGroup> _streaming_groups;
        APROPERTY()
        ScenePhysics3DCollisionDocument _physics3d_collision;
        APROPERTY()
        String _game_ui_asset_guid;
        APROPERTY()
        Vector<SceneManagement::PrefabInstance> _prefab_instances;
    };

    // Validate before creating any entities; failed loads leave the input document and source file intact.
    AILU_API bool ValidateScenePhysics3DDocument(const SceneEntityDocument &document, bool supported_character_parent = true,
                                              bool entity_enabled_in_hierarchy = true);
    AILU_API bool ValidateScenePhysics3DHierarchy(const SceneAssetDocument &document);
    class PrefabAssetDocument;
    AILU_API bool ValidatePrefabPhysics3DHierarchy(const PrefabAssetDocument &document, bool supported_root = true, bool root_enabled = true);
}
