#pragma once
#ifndef __ASSET_DOCUMENT_H__
#define __ASSET_DOCUMENT_H__

#include "Animation/AnimationEvent.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Interface/IParser.h"
#include "Graph/GraphTypes.h"
#include "Objects/JsonArchive.h"
#include "Objects/Object.h"
#include "Objects/SerializeSpecializations.h"
#include "AssetCommon.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Render/PostprocessSettings.h"
#include "Render/StaticDiffuseProbeData.h"
#include "Scene/Component.h"
#include "Scene/PrefabTypes.h"
#include "generated/AssetDocument.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API AssetDocumentHeader
    {
        GENERATED_BODY()

        APROPERTY()
        u32 _format_version = kSerializedAssetDocumentVersion;
        APROPERTY()
        String _guid;
        APROPERTY()
        String _asset_type;
        APROPERTY()
        String _asset_name;
        APROPERTY()
        Vector<AssetDependency> _dependencies;
    };

    AILU_API bool LoadAssetDocumentHeader(const WString &sys_path, AssetDocumentHeader &header);

    ASTRUCT()
    struct AILU_API AssetNamedUIntProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        u32 _value = 0u;
    };

    ASTRUCT()
    struct AILU_API AssetNamedFloatProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        f32 _value = 0.0f;
    };

    ASTRUCT()
    struct AILU_API AssetNamedVectorProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        Vector4f _value = Vector4f::kZero;
    };

    ASTRUCT()
    struct AILU_API AssetNamedIntVectorProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        Vector4Int _value = Vector4Int::kZero;
    };

    ASTRUCT()
    struct AILU_API AssetTextureBinding
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        String _texture_guid;
        APROPERTY()
        Render::TextureSamplingSettings _sampling;
    };

    ACLASS()
    class AILU_API AssetHeaderProbeDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
    };

    ACLASS()
    class AILU_API ShaderAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        String _vs_entry;
        APROPERTY()
        String _ps_entry;
    };

    ACLASS()
    class AILU_API ComputeShaderAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        String _kernel;
    };

    ACLASS()
    class AILU_API ScriptAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
    };

    ACLASS()
    class AILU_API Texture2DAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        TextureImportSetting _import_setting;
    };

    ASTRUCT()
    struct AILU_API SkeletonJointDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        u16 _parent = Joint::kInvalidJointIndex;
        APROPERTY()
        Matrix4x4f _inverse_bind_pose = Matrix4x4f::Identity();
        APROPERTY()
        Transform _bind_local_transform;
    };

    ACLASS()
    class AILU_API SkeletonAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector<SkeletonJointDocument> _joints;
    };

    ASTRUCT()
    struct AILU_API MeshEmbeddedMaterialDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _local_id;
        APROPERTY()
        String _binding_key;
        APROPERTY()
        Vector<u16> _legacy_slots;
        APROPERTY()
        u16 _slot = 0u;
        APROPERTY()
        String _name;
        APROPERTY()
        u64 _source_id = 0u;
        APROPERTY()
        Vector<String> _texture_paths;
        APROPERTY()
        Color _diffuse = Color(1.0f);
        APROPERTY()
        Color _specular = Color(1.0f);
        APROPERTY()
        Color _emissive = Color(0.0f);
        APROPERTY()
        f32 _roughness = 1.0f;
    };

    ACLASS()
    class AILU_API MeshAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        String _inner_file_name;
        APROPERTY()
        MeshImportSetting _import_setting;
        APROPERTY()
        Guid _skeleton = Guid::EmptyGuid();
        //按 submesh 顺序记录导入时生成的材质资产，空字符串表示该槽位没有对应资产
        APROPERTY()
        Vector<String> _materials;
        //导入材质没有独立资产时，记录 owner 下稳定的 embedded identity 和源纹理输入
        APROPERTY()
        Vector<MeshEmbeddedMaterialDocument> _embedded_materials;
        APROPERTY()
        u32 _material_identity_version = 0u;
    };

    ACLASS()
    class AILU_API MaterialAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _shader_guid;
        APROPERTY()
        Vector<String> _keywords;
        APROPERTY()
        Vector<AssetNamedUIntProperty> _uint_properties;
        APROPERTY()
        Vector<AssetNamedFloatProperty> _float_properties;
        APROPERTY()
        Vector<AssetNamedVectorProperty> _vector_properties;
        APROPERTY()
        Vector<AssetNamedIntVectorProperty> _int_vector_properties;
        APROPERTY()
        Vector<AssetTextureBinding> _texture_properties;
        APROPERTY()
        Vector<String> _color_properties;
    };

    ASTRUCT()
    struct AILU_API AnimationVectorKeyDocument
    {
        GENERATED_BODY()

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        Vector3f _value = Vector3f::kZero;
    };

    ASTRUCT()
    struct AILU_API AnimationQuaternionKeyDocument
    {
        GENERATED_BODY()

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        Quaternion _value;
    };

    ASTRUCT()
    struct AILU_API AnimationClipTrackDocument
    {
        GENERATED_BODY()

        APROPERTY()
        u16 _joint_index = 0u;
        APROPERTY()
        Vector<AnimationVectorKeyDocument> _position_keys;
        APROPERTY()
        Vector<AnimationQuaternionKeyDocument> _rotation_keys;
        APROPERTY()
        Vector<AnimationVectorKeyDocument> _scale_keys;
    };

    ASTRUCT()
    struct AILU_API AnimationSpriteFrameDocument
    {
        GENERATED_BODY()

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        Guid _sprite = Guid::EmptyGuid();
    };

    ASTRUCT()
    struct AILU_API AnimationEventDocument
    {
        GENERATED_BODY()

        // Preserve only the historical empty-object enum encoding; canonical values remain strict.
        void Deserialize(FArchive &ar);

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        u32 _event_id = 0u;
        APROPERTY()
        EAnimationEventKind _kind = EAnimationEventKind::kCosmetic;
    };

    ACLASS()
    class AILU_API AnimationClipAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _clip_name;
        APROPERTY()
        u32 _frame_count = 0u;
        APROPERTY()
        f32 _duration = 0.0f;
        APROPERTY()
        f32 _frame_rate = 30.0f;
        APROPERTY()
        f32 _frame_duration = 0.0f;
        APROPERTY()
        bool _is_looping = true;
        APROPERTY()
        RootMotionSettings _root_motion;
        APROPERTY()
        Guid _skeleton = Guid::EmptyGuid();
        APROPERTY()
        Guid _preview_mesh_guid = Guid::EmptyGuid();
        APROPERTY()
        Vector<AnimationClipTrackDocument> _tracks;
        APROPERTY()
        Vector<AnimationSpriteFrameDocument> _sprite_frames;
        APROPERTY()
        Vector<AnimationEventDocument> _events;
    };

    ACLASS()
    class AILU_API AnimationControllerAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector<AnimationParameterDesc> _parameters;
        APROPERTY()
        Vector<AnimationState> _states;
        APROPERTY()
        Vector<AnimationTransition> _transitions;
        APROPERTY()
        Vector<u16> _any_state_transitions;
        APROPERTY()
        u16 _entry_state = kInvalidAnimationState;
    };

    ACLASS()
    class AILU_API BlendSpaceAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector<BlendSpaceSample> _samples;
        APROPERTY()
        Vector2f _x_range = Vector2f(0.0f, 1.0f);
        APROPERTY()
        Vector2f _y_range = Vector2f(0.0f, 1.0f);
        APROPERTY()
        bool _is_2d = false;
    };

    ACLASS()
    class AILU_API SpriteAssetDocument : public Object
    {
        GENERATED_BODY()
    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Guid _texture = Guid::EmptyGuid();
        APROPERTY()
        Vector4f _uv_rect = {0.0f,0.0f,1.0f,1.0f};
        APROPERTY()
        Vector2f _pivot = {0.5f,0.5f};
        APROPERTY()
        Vector2f _size = Vector2f::kOne;
        //九宫格slice,RLBT，靠近边界的像素不会被拉伸
        APROPERTY()
        Vector4f _border = Vector4f::kZero;
    };

    ASTRUCT()
    struct AILU_API SpriteAtlasEntryDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Guid _guid = Guid::EmptyGuid();

        APROPERTY()
        String _name;

        APROPERTY()
        Vector4f _uv_rect = {0.0f, 0.0f, 1.0f, 1.0f};

        APROPERTY()
        Vector2f _pivot = {0.5f, 0.5f};

        APROPERTY()
        f32 _size = 1.0f;

        APROPERTY()
        Vector4f _border = Vector4f::kZero;
    };

    ACLASS()
    class AILU_API SpriteAtlasAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;

        APROPERTY()
        Guid _texture = Guid::EmptyGuid();

        APROPERTY()
        Vector<SpriteAtlasEntryDocument> _sprites;
    };

    ASTRUCT()
    struct AILU_API InputProcessorDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _type;
        APROPERTY()
        Vector4f _params = Vector4f::kZero;
    };

    ASTRUCT()
    struct AILU_API InputInteractionDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _type;
        APROPERTY()
        Vector4f _params = Vector4f::kZero;
    };

    ASTRUCT()
    struct AILU_API InputBindingDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        String _control_path;
        APROPERTY()
        String _groups;
        APROPERTY()
        Vector<InputProcessorDocument> _processors;
        APROPERTY()
        Vector<InputInteractionDocument> _interactions;
        APROPERTY()
        bool _is_composite = false;
        APROPERTY()
        bool _is_part_of_composite = false;
        APROPERTY()
        String _composite_part_name;
    };

    ASTRUCT()
    struct AILU_API InputActionDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        u32 _id = 0u;
        APROPERTY()
        u8 _action_type = 0u;
        APROPERTY()
        u8 _value_type = 0u;
        APROPERTY()
        u8 _merge_strategy = 0u;
        APROPERTY()
        Vector<InputBindingDocument> _bindings;
        APROPERTY()
        String _composite_type;
        APROPERTY()
        Vector4f _composite_params = Vector4f::kZero;
        APROPERTY()
        Vector<InputBindingDocument> _composite_bindings;
    };

    ASTRUCT()
    struct AILU_API InputActionMapDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        u32 _id = 0u;
        APROPERTY()
        Vector<InputActionDocument> _actions;
    };

    ASTRUCT()
    struct AILU_API InputContextDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        i32 _priority = 0;
        APROPERTY()
        bool _consume_input = true;
        APROPERTY()
        bool _block_lower_contexts = false;
        APROPERTY()
        bool _active = false;
        APROPERTY()
        Vector<String> _action_map_names;
    };

    ACLASS()
    class AILU_API InputActionAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector<InputActionMapDocument> _action_maps;
        APROPERTY()
        Vector<InputContextDocument> _contexts;
    };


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

    enum class EEntityStreamingPolicy : u8
    {
        kAlwaysLoaded = 0u,
        kDistance = 1u,
        kManual = 2u,
        kInherit = 3u
    };

    ASTRUCT()
    struct AILU_API SceneStreamingBudget
    {
        GENERATED_BODY()

        void Serialize(FArchive &ar)
        {
            SerializerWrapper<u8>::Serialize(&_default_policy, ar, &kDefaultPolicy);
            SerializerWrapper<u32>::Serialize(&_max_concurrent_groups, ar, &kMaxConcurrentGroups);
            SerializerWrapper<u32>::Serialize(&_max_entity_creations_per_frame, ar, &kMaxEntityCreations);
            SerializerWrapper<u32>::Serialize(&_max_entity_destructions_per_frame, ar, &kMaxEntityDestructions);
            SerializerWrapper<f32>::Serialize(&_integration_budget_ms, ar, &kIntegrationBudget);
            SerializerWrapper<f32>::Serialize(&_scan_interval_seconds, ar, &kScanInterval);
            SerializerWrapper<f32>::Serialize(&_default_load_distance, ar, &kDefaultLoadDistance);
            SerializerWrapper<f32>::Serialize(&_default_unload_distance, ar, &kDefaultUnloadDistance);
        }

        void Deserialize(FArchive &ar)
        {
            auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
            if (json_ar == nullptr || json_ar->HasField(kDefaultPolicy))
                SerializerWrapper<u8>::Deserialize(&_default_policy, ar, &kDefaultPolicy);
            if (json_ar == nullptr || json_ar->HasField(kMaxConcurrentGroups))
                SerializerWrapper<u32>::Deserialize(&_max_concurrent_groups, ar, &kMaxConcurrentGroups);
            if (json_ar == nullptr || json_ar->HasField(kMaxEntityCreations))
                SerializerWrapper<u32>::Deserialize(&_max_entity_creations_per_frame, ar, &kMaxEntityCreations);
            if (json_ar == nullptr || json_ar->HasField(kMaxEntityDestructions))
                SerializerWrapper<u32>::Deserialize(&_max_entity_destructions_per_frame, ar, &kMaxEntityDestructions);
            if (json_ar == nullptr || json_ar->HasField(kIntegrationBudget))
                SerializerWrapper<f32>::Deserialize(&_integration_budget_ms, ar, &kIntegrationBudget);
            if (json_ar == nullptr || json_ar->HasField(kScanInterval))
                SerializerWrapper<f32>::Deserialize(&_scan_interval_seconds, ar, &kScanInterval);
            if (json_ar == nullptr || json_ar->HasField(kDefaultLoadDistance))
                SerializerWrapper<f32>::Deserialize(&_default_load_distance, ar, &kDefaultLoadDistance);
            if (json_ar == nullptr || json_ar->HasField(kDefaultUnloadDistance))
                SerializerWrapper<f32>::Deserialize(&_default_unload_distance, ar, &kDefaultUnloadDistance);
        }

        inline static const String kDefaultPolicy = "_default_policy";
        inline static const String kMaxConcurrentGroups = "_max_concurrent_groups";
        inline static const String kMaxEntityCreations = "_max_entity_creations_per_frame";
        inline static const String kMaxEntityDestructions = "_max_entity_destructions_per_frame";
        inline static const String kIntegrationBudget = "_integration_budget_ms";
        inline static const String kScanInterval = "_scan_interval_seconds";
        inline static const String kDefaultLoadDistance = "_default_load_distance";
        inline static const String kDefaultUnloadDistance = "_default_unload_distance";
        APROPERTY()
        u8 _default_policy = static_cast<u8>(EEntityStreamingPolicy::kAlwaysLoaded);
        APROPERTY()
        u32 _max_concurrent_groups = 8u;
        APROPERTY()
        u32 _max_entity_creations_per_frame = 32u;
        APROPERTY()
        u32 _max_entity_destructions_per_frame = 64u;
        APROPERTY()
        f32 _integration_budget_ms = 1.0f;
        APROPERTY()
        f32 _scan_interval_seconds = 0.2f;
        APROPERTY()
        f32 _default_load_distance = 100.0f;
        APROPERTY()
        f32 _default_unload_distance = 130.0f;
    };

    ASTRUCT()
    struct AILU_API EntityStreamingSettings
    {
        GENERATED_BODY()

        inline static const String kPolicy = "_policy";
        inline static const String kWorldBoundsMin = "_world_bounds_min";
        inline static const String kWorldBoundsMax = "_world_bounds_max";
        inline static const String kBoundsValid = "_bounds_valid";
        inline static const String kLoadDistance = "_load_distance";
        inline static const String kUnloadDistance = "_unload_distance";
        inline static const String kUseSceneDistances = "_use_scene_distances";

        void Serialize(FArchive &ar)
        {
            SerializerWrapper<u8>::Serialize(&_policy, ar, &kPolicy);
            SerializerWrapper<Vector3f>::Serialize(&_world_bounds_min, ar, &kWorldBoundsMin);
            SerializerWrapper<Vector3f>::Serialize(&_world_bounds_max, ar, &kWorldBoundsMax);
            SerializerWrapper<bool>::Serialize(&_bounds_valid, ar, &kBoundsValid);
            SerializerWrapper<f32>::Serialize(&_load_distance, ar, &kLoadDistance);
            SerializerWrapper<f32>::Serialize(&_unload_distance, ar, &kUnloadDistance);
            if (_use_scene_distances != (Policy() == EEntityStreamingPolicy::kInherit))
                SerializerWrapper<bool>::Serialize(&_use_scene_distances, ar, &kUseSceneDistances);
        }

        void Deserialize(FArchive &ar)
        {
            auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
            const bool has_fields = json_ar != nullptr && json_ar->HasField(kPolicy);
            if (json_ar != nullptr && !has_fields)
            {
                _policy = 255u;
                return;
            }
            SerializerWrapper<u8>::Deserialize(&_policy, ar, &kPolicy);
            if (json_ar == nullptr || json_ar->HasField(kWorldBoundsMin))
                SerializerWrapper<Vector3f>::Deserialize(&_world_bounds_min, ar, &kWorldBoundsMin);
            if (json_ar == nullptr || json_ar->HasField(kWorldBoundsMax))
                SerializerWrapper<Vector3f>::Deserialize(&_world_bounds_max, ar, &kWorldBoundsMax);
            if (json_ar == nullptr || json_ar->HasField(kBoundsValid))
                SerializerWrapper<bool>::Deserialize(&_bounds_valid, ar, &kBoundsValid);
            if (json_ar == nullptr || json_ar->HasField(kLoadDistance))
                SerializerWrapper<f32>::Deserialize(&_load_distance, ar, &kLoadDistance);
            if (json_ar == nullptr || json_ar->HasField(kUnloadDistance))
                SerializerWrapper<f32>::Deserialize(&_unload_distance, ar, &kUnloadDistance);
            if (json_ar == nullptr || json_ar->HasField(kUseSceneDistances))
                SerializerWrapper<bool>::Deserialize(&_use_scene_distances, ar, &kUseSceneDistances);
            else
                _use_scene_distances = _policy == static_cast<u8>(EEntityStreamingPolicy::kInherit);
        }

        APROPERTY()
        u8 _policy = static_cast<u8>(EEntityStreamingPolicy::kInherit);
        APROPERTY()
        Vector3f _world_bounds_min = Vector3f::kZero;
        APROPERTY()
        Vector3f _world_bounds_max = Vector3f::kZero;
        APROPERTY()
        bool _bounds_valid = false;
        APROPERTY()
        f32 _load_distance = 100.0f;
        APROPERTY()
        f32 _unload_distance = 130.0f;
        APROPERTY()
        bool _use_scene_distances = true;

        EEntityStreamingPolicy Policy() const { return static_cast<EEntityStreamingPolicy>(_policy); }
    };

    ASTRUCT()
    struct AILU_API SceneStreamingConfigurationGroup
    {
        GENERATED_BODY()

        inline static const String kGuid = "_guid";
        inline static const String kName = "_name";
        inline static const String kSettings = "_settings";
        inline static const String kRootGuids = "_root_guids";

        void Serialize(FArchive &ar)
        {
            SerializerWrapper<Guid>::Serialize(&_guid, ar, &kGuid);
            SerializerWrapper<String>::Serialize(&_name, ar, &kName);
            SerializerWrapper<EntityStreamingSettings>::Serialize(&_settings, ar, &kSettings);
            SerializerWrapper<Vector<Guid>>::Serialize(&_root_guids, ar, &kRootGuids);
        }

        void Deserialize(FArchive &ar)
        {
            SerializerWrapper<Guid>::Deserialize(&_guid, ar, &kGuid);
            SerializerWrapper<String>::Deserialize(&_name, ar, &kName);
            SerializerWrapper<EntityStreamingSettings>::Deserialize(&_settings, ar, &kSettings);
            SerializerWrapper<Vector<Guid>>::Deserialize(&_root_guids, ar, &kRootGuids);
        }

        APROPERTY()
        Guid _guid = Guid::EmptyGuid();
        APROPERTY()
        String _name;
        APROPERTY()
        EntityStreamingSettings _settings;
        APROPERTY()
        Vector<Guid> _root_guids;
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

        void ApplyTo(ECS::LightComponent &component) const
        {
            if (const Enum *enum_type = StaticEnum<ECS::ELightType>(); !_type.empty() && enum_type != nullptr)
            {
                const i32 index = enum_type->GetIndexByName(_type);
                if (index >= 0)
                    component._type = static_cast<ECS::ELightType>(index);
            }

            const f32 legacy_intensity = _light._light_color.w;
            component._light._light_color = _light._light_color;
            component._light._light_color.w = 1.0f;
            component._light._is_two_side = _light._is_two_side;
            if (_light_schema_version == 0u)
            {
                component._light._use_color_temperature = false;
                component._light._color_temperature_kelvin = 6500.0f;
                const Vector4f &legacy = _light._light_param;
                component._light._intensity = legacy_intensity;
                component._light._light_color.w = 1.0f;
                component._light._intensity_unit = ECS::ELightIntensityUnit::kUnitlessLegacy;
                component._light._range = legacy.x;
                component._light._source_radius = 0.05f;
                if (component._type == ECS::ELightType::kDirectional)
                    component._light._angular_radius = legacy.w;
                else if (component._type == ECS::ELightType::kPoint)
                    component._light._source_radius = legacy.y;
                else if (component._type == ECS::ELightType::kSpot)
                {
                    component._light._spot_inner_angle = legacy.y;
                    component._light._spot_outer_angle = legacy.z;
                }
                else
                {
                    component._light._area_width = legacy.y;
                    component._light._area_height = legacy.z;
                    component._light._area_shape = legacy.w == 0.0f
                        ? ECS::EAreaLightShape::kRectangle : ECS::EAreaLightShape::kDisc;
                    component._light._area_disc_radius = legacy.x;
                }
            }
            else
            {
                component._light._intensity = _light._intensity;
                component._light._use_color_temperature = _light._use_color_temperature;
                component._light._color_temperature_kelvin = std::clamp(_light._color_temperature_kelvin, 1000.0f, 40000.0f);
                component._light._range = _light._range;
                component._light._source_radius = _light._source_radius;
                component._light._angular_radius = _light._angular_radius;
                component._light._spot_inner_angle = _light._spot_inner_angle;
                component._light._spot_outer_angle = _light._spot_outer_angle;
                component._light._area_width = _light._area_width;
                component._light._area_height = _light._area_height;
                component._light._area_disc_radius = _light._area_disc_radius;

                if (const Enum *enum_type = StaticEnum<ECS::ELightIntensityUnit>(); enum_type != nullptr)
                {
                    const i32 index = enum_type->GetIndexByName(_light._intensity_unit);
                    if (index >= 0)
                        component._light._intensity_unit = static_cast<ECS::ELightIntensityUnit>(index);
                }
                if (const Enum *enum_type = StaticEnum<ECS::EAreaLightShape>(); enum_type != nullptr)
                {
                    const i32 index = enum_type->GetIndexByName(_light._area_shape);
                    if (index >= 0)
                        component._light._area_shape = static_cast<ECS::EAreaLightShape>(index);
                }
            }

            component._light._spot_inner_angle = std::min(component._light._spot_inner_angle,
                                                          component._light._spot_outer_angle);
            component._shadow._is_cast_shadow = _shadow._is_cast_shadow;
            component._shadow._constant_bias = _shadow._constant_bias;
            component._shadow._slope_bias = _shadow._slope_bias;
        }

        void ApplyLightTo(ECS::LightComponent &component) const
        {
            ECS::LightComponent migrated = component;
            ApplyTo(migrated);
            component._light = migrated._light;
        }

        void CaptureFrom(const ECS::LightComponent &component)
        {
            _light_schema_version = 1u;
            if (const Enum *enum_type = StaticEnum<ECS::ELightType>())
                _type = enum_type->GetNameByEnum(component._type);

            const auto &light = component._light;
            _light._light_color = light._light_color;
            _light._light_color.w = 1.0f;
            _light._use_color_temperature = light._use_color_temperature;
            _light._color_temperature_kelvin = light._color_temperature_kelvin;
            _light._is_two_side = light._is_two_side;
            _light._intensity = light._intensity;
            if (const Enum *enum_type = StaticEnum<ECS::ELightIntensityUnit>())
                _light._intensity_unit = enum_type->GetNameByEnum(light._intensity_unit);
            _light._range = light._range;
            _light._source_radius = light._source_radius;
            _light._angular_radius = light._angular_radius;
            _light._spot_inner_angle = light._spot_inner_angle;
            _light._spot_outer_angle = light._spot_outer_angle;
            _light._area_width = light._area_width;
            _light._area_height = light._area_height;
            _light._area_disc_radius = light._area_disc_radius;
            if (const Enum *enum_type = StaticEnum<ECS::EAreaLightShape>())
                _light._area_shape = enum_type->GetNameByEnum(light._area_shape);

            _light._light_param = Vector4f(light._range, light._source_radius, 0.0f, 0.0f);
            if (component._type == ECS::ELightType::kDirectional)
                _light._light_param = Vector4f(0.0f, 0.0f, 0.0f, light._angular_radius);
            else if (component._type == ECS::ELightType::kSpot)
                _light._light_param = Vector4f(light._range, light._spot_inner_angle, light._spot_outer_angle, 0.0f);
            else if (component._type == ECS::ELightType::kArea)
                _light._light_param = Vector4f(light._area_shape == ECS::EAreaLightShape::kDisc
                        ? light._area_disc_radius : light._range,
                    light._area_width, light._area_height,
                    light._area_shape == ECS::EAreaLightShape::kDisc ? 1.0f : 0.0f);
            _light._light_color.w = light._intensity;
            _shadow._is_cast_shadow = component._shadow._is_cast_shadow;
            _shadow._constant_bias = component._shadow._constant_bias;
            _shadow._slope_bias = component._shadow._slope_bias;
        }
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

        void Serialize(FArchive &ar)
        {
            SerializerWrapper<Guid>::Serialize(&_parent_guid, ar, &kParentGuid);
            SerializerWrapper<u32>::Serialize(&_sibling_index, ar, &kSiblingIndex);
            SerializerWrapper<String>::Serialize(&_inv_matrix_attach, ar, &kInvMatrixAttach);
            SerializerWrapper<bool>::Serialize(&_enabled, ar, &kEnabled);
        }

        void Deserialize(FArchive &ar)
        {
            auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
            const bool is_v2 = json_ar != nullptr && json_ar->HasField(kParentGuid);
            const bool has_enabled = json_ar != nullptr && json_ar->HasField(kEnabled);
            if (is_v2)
            {
                SerializerWrapper<Guid>::Deserialize(&_parent_guid, ar, &kParentGuid);
                SerializerWrapper<u32>::Deserialize(&_sibling_index, ar, &kSiblingIndex);
                SerializerWrapper<String>::Deserialize(&_inv_matrix_attach, ar, &kInvMatrixAttach);
                if (has_enabled)
                    SerializerWrapper<bool>::Deserialize(&_enabled, ar, &kEnabled);
            }
            else
            {
                SerializerWrapper<u64>::Deserialize(&_first_child, ar, &kFirstChild);
                SerializerWrapper<u64>::Deserialize(&_prev_sibling, ar, &kPrevSibling);
                SerializerWrapper<u64>::Deserialize(&_next_sibling, ar, &kNextSibling);
                SerializerWrapper<u64>::Deserialize(&_parent, ar, &kParent);
                SerializerWrapper<u32>::Deserialize(&_children_num, ar, &kChildrenNum);
                SerializerWrapper<String>::Deserialize(&_inv_matrix_attach, ar, &kInvMatrixAttach);
            }
        }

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

        void Deserialize(FArchive &ar)
        {
            auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
            if (json_ar == nullptr || json_ar->HasField(kControllerGuid))
                SerializerWrapper<String>::Deserialize(&_controller_guid, ar, &kControllerGuid);
            if (json_ar == nullptr || json_ar->HasField(kClipGuid))
                SerializerWrapper<String>::Deserialize(&_clip_guid, ar, &kClipGuid);
            if (json_ar == nullptr || json_ar->HasField(kSpeed))
                SerializerWrapper<f32>::Deserialize(&_speed, ar, &kSpeed);
            if (json_ar == nullptr || json_ar->HasField(kPlayOnAwake))
                SerializerWrapper<bool>::Deserialize(&_play_on_awake, ar, &kPlayOnAwake);
            if (json_ar == nullptr || json_ar->HasField(kRootMotionMode))
                SerializerWrapper<u8>::Deserialize(&_root_motion_mode, ar, &kRootMotionMode);

            _root_motion_mode = SerializeRootMotionMode(DeserializeRootMotionMode(_root_motion_mode));
        }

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
        inline static const String kHasVxgiComponent = "_has_vxgi_component";
        inline static const String kVxgiComponent = "_vxgi_component";
        inline static const String kLocalFogVolumeComponent = "_local_fog_volume_component";
        inline static const String kHasLocalFogVolumeComponent = "_has_local_fog_volume_component";
        inline static const String kHasPostprocessVolumeComponent = "_has_postprocess_volume_component";
        inline static const String kPostprocessVolumeComponent = "_postprocess_volume_component";
        inline static const String kDisabledComponents = "_disabled_components";
        inline static const String kStreamingSettings = "_streaming_settings";

        void Serialize(FArchive &ar)
        {
            SerializerWrapper<Guid>::Serialize(&_entity_guid, ar, &kEntityGuid);
            SerializerWrapper<SceneTagComponentDocument>::Serialize(&_tag_component, ar, &kTagComponent);
            SerializerWrapper<Vector<String>>::Serialize(&_disabled_components, ar, &kDisabledComponents);
            if (_streaming_settings.Policy() != EEntityStreamingPolicy::kInherit || _streaming_settings._bounds_valid ||
                !_streaming_settings._use_scene_distances)
                SerializerWrapper<EntityStreamingSettings>::Serialize(&_streaming_settings, ar, &kStreamingSettings);

            if (_has_transform_component)
                SerializerWrapper<SceneTransformComponentDocument>::Serialize(&_transform_component, ar, &kTransformComponent);
            if (_has_script_component)
                SerializerWrapper<SceneScriptComponentDocument>::Serialize(&_script_component, ar, &kScriptComponent);
            if (_has_static_mesh_component)
                SerializerWrapper<SceneStaticMeshComponentDocument>::Serialize(&_static_mesh_component, ar, &kStaticMeshComponent);
            if (_has_light_component)
                SerializerWrapper<SceneLightComponentDocument>::Serialize(&_light_component, ar, &kLightComponent);
            if (_has_hierarchy_component)
                SerializerWrapper<SceneHierarchyComponentDocument>::Serialize(&_hierarchy_component, ar, &kHierarchyComponent);
            if (_has_camera_component)
                SerializerWrapper<SceneCameraComponentDocument>::Serialize(&_camera_component, ar, &kCameraComponent);
            if (_has_lightprobe_component)
                SerializerWrapper<SceneLightProbeComponentDocument>::Serialize(&_lightprobe_component, ar, &kLightprobeComponent);
            if (_has_light_probe_group_component)
                SerializerWrapper<SceneLightProbeGroupComponentDocument>::Serialize(
                    &_light_probe_group_component, ar, &kLightProbeGroupComponent);
            if (_has_ddgi_volume_component)
                SerializerWrapper<SceneDDGIVolumeComponentDocument>::Serialize(
                    &_ddgi_volume_component, ar, &kDDGIVolumeComponent);
            if (_has_surfel_gi_component)
                SerializerWrapper<SceneSurfelGIComponentDocument>::Serialize(
                    &_surfel_gi_component, ar, &kSurfelGIComponent);
            if (_has_environment_component)
                SerializerWrapper<SceneEnvironmentComponentDocument>::Serialize(&_environment_component, ar, &kEnvironmentComponent);
            if (_has_character_controller_3d_component)
            {
                SerializerWrapper<SceneCharacterController3DComponentDocument>::Serialize(
                    &_character_controller_3d_component, ar, &kCharacterController3DComponent);
            }
            if (_has_rigidbody_component)
                SerializerWrapper<SceneRigidBodyComponentDocument>::Serialize(&_rigidbody_component, ar, &kRigidbodyComponent);
            if (_has_collider_component)
                SerializerWrapper<SceneColliderComponentDocument>::Serialize(&_collider_component, ar, &kColliderComponent);
            if (_has_rigidbody_2d_component)
                SerializerWrapper<SceneRigidBody2DComponentDocument>::Serialize(&_rigidbody_2d_component, ar,
                                                                                  &kRigidBody2DComponent);
            if (_has_collider_2d_component)
                SerializerWrapper<SceneCollider2DComponentDocument>::Serialize(&_collider_2d_component, ar,
                                                                                 &kCollider2DComponent);
            if (_has_skeleton_mesh_component)
                SerializerWrapper<SceneSkeletonMeshComponentDocument>::Serialize(&_skeleton_mesh_component, ar, &kSkeletonMeshComponent);
            if (_has_animator_component)
                SerializerWrapper<SceneAnimatorComponentDocument>::Serialize(&_animator_component, ar, &kAnimatorComponent);
            if (_has_vxgi_component)
                SerializerWrapper<SceneVXGIComponentDocument>::Serialize(&_vxgi_component, ar, &kVxgiComponent);
            if (_has_local_fog_volume_component)
                SerializerWrapper<ECS::LocalFogVolumeComponent>::Serialize(
                    &_local_fog_volume_component, ar, &kLocalFogVolumeComponent);
            if (_has_postprocess_volume_component)
                SerializerWrapper<ScenePostprocessVolumeComponentDocument>::Serialize(&_postprocess_volume_component, ar,
                                                                                        &kPostprocessVolumeComponent);
            if (_has_sprite_renderer_component)
                SerializerWrapper<SceneSpriteRendererComponentDocument>::Serialize(&_sprite_renderer_component, ar, &kSpriteRendererComponent);
            if (_has_vfx_component)
                SerializerWrapper<SceneVfxComponentDocument>::Serialize(&_vfx_component, ar, &kVfxComponent);
            if (_has_terrain_component)
                SerializerWrapper<SceneTerrainComponentDocument>::Serialize(&_terrain_component, ar, &kTerrainComponent);
        }

        void Deserialize(FArchive &ar)
        {
            auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
            _unknown_component_fields.clear();
            if (json_ar != nullptr && json_ar->IsCurrentNodeObject())
            {
                static const Vector<String> s_known_component_fields = {
                    "_tag_component", "_transform_component", "_script_component", "_static_mesh_component", "_light_component",
                    "_hierarchy_component", "_camera_component", "_lightprobe_component", "_light_probe_group_component",
                    "_ddgi_volume_component", "_surfel_gi_component", "_environment_component", "_character_controller_3d_component",
                    "_rigidbody_component", "_collider_component", "_rigidbody_2d_component", "_collider_2d_component",
                    "_skeleton_mesh_component", "_animator_component", "_vxgi_component", "_local_fog_volume_component",
                    "_postprocess_volume_component", "_sprite_renderer_component", "_vfx_component", "_terrain_component"};
                for (const String &key : json_ar->GetCurrentObjectKeys())
                {
                    const bool component_payload = key.size() > 10u && key.ends_with("_component") && !key.starts_with("_has_");
                    const bool component_flag = key.starts_with("_has_") && key.ends_with("_component");
                    const String component_name = component_flag ? key.substr(4u) : key;
                    if ((component_payload || component_flag) &&
                        std::find(s_known_component_fields.begin(), s_known_component_fields.end(), component_name) ==
                            s_known_component_fields.end())
                        _unknown_component_fields.emplace_back(key);
                }
            }
            const bool is_v2 = json_ar != nullptr && json_ar->HasField(kEntityGuid);
            if (is_v2)
            {
                SerializerWrapper<Guid>::Deserialize(&_entity_guid, ar, &kEntityGuid);
            }
            else
            {
                SerializerWrapper<u64>::Deserialize(&_entity_id, ar, &kEntityId);
            }
            SerializerWrapper<SceneTagComponentDocument>::Deserialize(&_tag_component, ar, &kTagComponent);
            if (json_ar != nullptr && json_ar->HasField(kDisabledComponents))
                SerializerWrapper<Vector<String>>::Deserialize(&_disabled_components, ar, &kDisabledComponents);
            if (json_ar == nullptr || json_ar->HasField(kStreamingSettings))
                SerializerWrapper<EntityStreamingSettings>::Deserialize(&_streaming_settings, ar, &kStreamingSettings);

            auto deserialize_component = [&](bool &has_component, auto &component, const String &legacy_flag_name, const String &component_name)
            {
                using ComponentType = std::remove_reference_t<decltype(component)>;
                const bool has_legacy_flag = json_ar != nullptr && json_ar->HasField(legacy_flag_name);
                if (has_legacy_flag)
                {
                    SerializerWrapper<bool>::Deserialize(&has_component, ar, &legacy_flag_name);
                    if (has_component)
                    {
                        SerializerWrapper<ComponentType>::Deserialize(&component, ar, &component_name);
                    }
                    return;
                }

                has_component = json_ar != nullptr ? json_ar->HasField(component_name) : false;
                if (has_component)
                {
                    SerializerWrapper<ComponentType>::Deserialize(&component, ar, &component_name);
                }
            };

            deserialize_component(_has_transform_component, _transform_component, kHasTransformComponent, kTransformComponent);
            deserialize_component(_has_script_component, _script_component, kHasScriptComponent, kScriptComponent);
            deserialize_component(_has_static_mesh_component, _static_mesh_component, kHasStaticMeshComponent, kStaticMeshComponent);
            deserialize_component(_has_light_component, _light_component, kHasLightComponent, kLightComponent);
            deserialize_component(_has_hierarchy_component, _hierarchy_component, kHasHierarchyComponent, kHierarchyComponent);
            deserialize_component(_has_camera_component, _camera_component, kHasCameraComponent, kCameraComponent);
            deserialize_component(_has_lightprobe_component, _lightprobe_component, kHasLightprobeComponent, kLightprobeComponent);
            deserialize_component(_has_light_probe_group_component, _light_probe_group_component,
                                  kHasLightProbeGroupComponent, kLightProbeGroupComponent);
            deserialize_component(_has_ddgi_volume_component, _ddgi_volume_component,
                                  kHasDDGIVolumeComponent, kDDGIVolumeComponent);
            deserialize_component(_has_surfel_gi_component, _surfel_gi_component,
                                  kHasSurfelGIComponent, kSurfelGIComponent);
            deserialize_component(_has_environment_component, _environment_component, kHasEnvironmentComponent, kEnvironmentComponent);
            deserialize_component(_has_character_controller_3d_component, _character_controller_3d_component,
                                  kHasCharacterController3DComponent, kCharacterController3DComponent);
            deserialize_component(_has_rigidbody_component, _rigidbody_component, kHasRigidbodyComponent, kRigidbodyComponent);
            deserialize_component(_has_collider_component, _collider_component, kHasColliderComponent, kColliderComponent);
            deserialize_component(_has_rigidbody_2d_component, _rigidbody_2d_component, kHasRigidBody2DComponent,
                                  kRigidBody2DComponent);
            deserialize_component(_has_collider_2d_component, _collider_2d_component, kHasCollider2DComponent,
                                  kCollider2DComponent);
            deserialize_component(_has_skeleton_mesh_component, _skeleton_mesh_component, kHasSkeletonMeshComponent, kSkeletonMeshComponent);
            deserialize_component(_has_animator_component, _animator_component, kHasAnimatorComponent, kAnimatorComponent);
            deserialize_component(_has_sprite_renderer_component, _sprite_renderer_component, kHasSpriteRendererComponent, kSpriteRendererComponent);
            deserialize_component(_has_vfx_component, _vfx_component, kHasVfxComponent, kVfxComponent);
            deserialize_component(_has_terrain_component, _terrain_component, kHasTerrainComponent, kTerrainComponent);
            deserialize_component(_has_vxgi_component, _vxgi_component, kHasVxgiComponent, kVxgiComponent);
            deserialize_component(_has_local_fog_volume_component, _local_fog_volume_component,
                                  kHasLocalFogVolumeComponent, kLocalFogVolumeComponent);
            deserialize_component(_has_postprocess_volume_component, _postprocess_volume_component,
                                  kHasPostprocessVolumeComponent, kPostprocessVolumeComponent);
        }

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
    };

    ACLASS()
    class AILU_API StaticDiffuseProbeDataAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Render::ProbeGridDesc _grid;
        // Flattened as 9 * probe_count Vector4f values to keep the asset format compact and generic.
        APROPERTY()
        Vector<Vector4f> _coefficients;
        APROPERTY()
        u64 _revision = 0u;
    };

    ACLASS()
    class AILU_API GraphAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        u32 _version = 1u;
        APROPERTY()
        String _schema_type;
        APROPERTY()
        Vector<GraphNodeData> _nodes;
        APROPERTY()
        Vector<GraphLinkData> _links;
        APROPERTY()
        Vector<GraphCommentData> _comments;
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
        void Serialize(FArchive &ar)
        {
            const String schema = "_schema_version", names = "_names", masks = "_masks";
            SerializerWrapper<u32>::Serialize(&_schema_version, ar, &schema);
            SerializerWrapper<Vector<String>>::Serialize(&_names, ar, &names);
            SerializerWrapper<Vector<u32>>::Serialize(&_masks, ar, &masks);
        }
        void Deserialize(FArchive &ar)
        {
            auto *structured = dynamic_cast<FStructedArchive *>(&ar);
            if (!structured || !structured->HasField("_schema_version") || !structured->HasField("_names") || !structured->HasField("_masks"))
            {
                throw std::runtime_error("Scene Physics3D collision configuration requires schema, names and masks");
            }
            const String schema = "_schema_version";
            SerializerWrapper<u32>::Deserialize(&_schema_version, ar, &schema);
            const auto read_layers = [&]<typename T>(Vector<T> &values, const String &name)
            {
                structured->BeginObject(name);
                FStructedArchive::EStructedDataType type{};
                const auto count = structured->BeginArray(type);
                if (count != 32u)
                {
                    throw std::runtime_error("Scene Physics3D collision configuration requires exactly 32 " + name);
                }
                values.resize(32u);
                for (u32 index = 0u; index < 32u; ++index)
                {
                    if (auto *json = dynamic_cast<JsonArchive *>(&ar))
                    {
                        json->BeginArrayElement(index);
                        SerializerWrapper<T>::Deserialize(&values[index], ar);
                        json->EndArrayElement();
                    }
                    else
                    {
                        const String item_name = std::to_string(index);
                        SerializerWrapper<T>::Deserialize(&values[index], ar, &item_name);
                    }
                }
                structured->EndArray();
                structured->EndObject();
            };
            read_layers(_names, "_names");
            read_layers(_masks, "_masks");
        }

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

        void Serialize(FArchive &ar)
        {
            SerializerWrapper<AssetDocumentHeader>::Serialize(&_header, ar, &kHeader);
            SerializerWrapper<u32>::Serialize(&_scene_format_version, ar, &kSceneFormatVersion);
            SerializerWrapper<Vector<SceneEntityDocument>>::Serialize(&_entities, ar, &kEntities);
            if (_streaming_enabled)
                SerializerWrapper<bool>::Serialize(&_streaming_enabled, ar, &kStreamingEnabled);
            SerializerWrapper<SceneStreamingBudget>::Serialize(&_streaming_budget, ar, &kStreamingBudget);
            if (!_streaming_groups.empty())
                SerializerWrapper<Vector<SceneStreamingConfigurationGroup>>::Serialize(&_streaming_groups, ar, &kStreamingGroups);
            SerializerWrapper<ScenePhysics3DCollisionDocument>::Serialize(&_physics3d_collision, ar, &kPhysics3DCollision);
            SerializerWrapper<String>::Serialize(&_game_ui_asset_guid, ar, &kGameUIAssetGuid);
            SerializerWrapper<Vector<SceneManagement::PrefabInstance>>::Serialize(&_prefab_instances, ar, &kPrefabInstances);
        }

        void Deserialize(FArchive &ar)
        {
            auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
            SerializerWrapper<AssetDocumentHeader>::Deserialize(&_header, ar, &kHeader);
            // 旧场景缺失该字段：保持默认 1u，自然进入 V1 迁移路径。
            // 必须用 HasField 守卫，因为 JsonArchive 对缺失的标量字段会写入未初始化值而非保留默认值。
            if (json_ar == nullptr || json_ar->HasField(kSceneFormatVersion))
                SerializerWrapper<u32>::Deserialize(&_scene_format_version, ar, &kSceneFormatVersion);
            SerializerWrapper<Vector<SceneEntityDocument>>::Deserialize(&_entities, ar, &kEntities);
            if (json_ar == nullptr || json_ar->HasField(kStreamingEnabled))
                SerializerWrapper<bool>::Deserialize(&_streaming_enabled, ar, &kStreamingEnabled);
            if (json_ar == nullptr || json_ar->HasField(kStreamingBudget))
                SerializerWrapper<SceneStreamingBudget>::Deserialize(&_streaming_budget, ar, &kStreamingBudget);
            if (json_ar == nullptr || json_ar->HasField(kStreamingGroups))
                SerializerWrapper<Vector<SceneStreamingConfigurationGroup>>::Deserialize(&_streaming_groups, ar, &kStreamingGroups);
            // Optional local schema; old scenes retain default names/all collision bits.
            if (json_ar == nullptr || json_ar->HasField(kPhysics3DCollision))
            {
                SerializerWrapper<ScenePhysics3DCollisionDocument>::Deserialize(&_physics3d_collision, ar, &kPhysics3DCollision);
            }
            if (json_ar == nullptr || json_ar->HasField(kGameUIAssetGuid))
                SerializerWrapper<String>::Deserialize(&_game_ui_asset_guid, ar, &kGameUIAssetGuid);
            if (json_ar == nullptr || json_ar->HasField(kPrefabInstances))
                SerializerWrapper<Vector<SceneManagement::PrefabInstance>>::Deserialize(&_prefab_instances, ar, &kPrefabInstances);
        }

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

#endif// !__ASSET_DOCUMENT_H__
