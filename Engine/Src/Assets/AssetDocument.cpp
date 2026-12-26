#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/AnimationDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Objects/JsonArchive.h"
#include "Objects/SerializeSpecializations.h"
#include "Objects/Type.h"
#include "Scene/Components/LightComponents.h"

#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Render/Mesh.h"

#include <Ext/rapidjson/inc/filereadstream.h>
#include <Ext/rapidjson/inc/reader.h>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace Ailu
{
    void SceneLightComponentDocument::ApplyTo(ECS::LightComponent &component) const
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

        component._light._ies_profile_guid = Guid(_light._ies_profile_guid);
        component._light._ies_profile.SetGuid(component._light._ies_profile_guid);
        component._light._ies_absolute = _light._ies_absolute;
        component._light._ies_multiplier = std::isfinite(_light._ies_multiplier) ? std::max(_light._ies_multiplier, 0.f) : 1.f;
        component._light._spot_inner_angle = std::min(component._light._spot_inner_angle,
                                                      component._light._spot_outer_angle);
        component._shadow._is_cast_shadow = _shadow._is_cast_shadow;
        component._shadow._constant_bias = _shadow._constant_bias;
        component._shadow._slope_bias = _shadow._slope_bias;
    }

    void SceneLightComponentDocument::ApplyLightTo(ECS::LightComponent &component) const
    {
        ECS::LightComponent migrated = component;
        ApplyTo(migrated);
        component._light = migrated._light;
    }

    void SceneLightComponentDocument::CaptureFrom(const ECS::LightComponent &component)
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
        _light._ies_profile_guid = light._ies_profile_guid.IsEmpty() ? String{} : light._ies_profile_guid.ToString();
        _light._ies_absolute = light._ies_absolute;
        _light._ies_multiplier = light._ies_multiplier;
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

    void AnimationEventDocument::Deserialize(FArchive &ar)
    {
        const String kTime = "_time";
        const String kEventId = "_event_id";
        const String kKind = "_kind";
        SerializerWrapper<f32>::Deserialize(&_time, ar, &kTime);
        SerializerWrapper<u32>::Deserialize(&_event_id, ar, &kEventId);
        auto *structured = dynamic_cast<FStructedArchive *>(&ar);
        if (structured != nullptr && structured->IsLoading() && !structured->HasField(kKind))
            return;
        if (auto *json = dynamic_cast<JsonArchive *>(&ar))
        {
            json->BeginObject(kKind);
            const bool object = json->IsCurrentNodeObject();
            const bool empty_object = object && json->GetCurrentObjectKeys().empty();
            json->EndObject();
            if (empty_object)
            {
                // Old unreflected enums saved {} and loaded the default. Their original event kind is unrecoverable.
                _kind = EAnimationEventKind::kCosmetic;
                LOG_WARNING("Legacy animation event {} has an empty kind object; retaining Cosmetic because the original kind is unavailable", _event_id);
                return;
            }
            if (object)
                throw std::runtime_error("AnimationEventDocument._kind only accepts canonical names or the legacy empty object");
        }
        String kind;
        SerializerWrapper<String>::Deserialize(&kind, ar, &kKind);
        if (kind == "kCosmetic")
            _kind = EAnimationEventKind::kCosmetic;
        else if (kind == "kGameplay")
            _kind = EAnimationEventKind::kGameplay;
        else
            throw std::runtime_error("AnimationEventDocument._kind is not a recognized event kind");
    }

    namespace
    {
        bool ParseDependencyType(StringView name, EAssetDependencyType &type)
        {
            if (name == "kRuntime" || name == "kHard" || name == "kSoft" || name == "kEditorOnly")
                type = EAssetDependencyType::kRuntime;
            else if (name == "kBuild")
                type = EAssetDependencyType::kBuild;
            else if (name == "kBuildAndRuntime")
                type = EAssetDependencyType::kBuildAndRuntime;
            else
                return false;
            return true;
        }

        class AssetDocumentHeaderHandler final : public rapidjson::BaseReaderHandler<rapidjson::UTF8<>, AssetDocumentHeaderHandler>
        {
        public:
            explicit AssetDocumentHeaderHandler(AssetDocumentHeader &header) : _header(header) {}

            bool StartObject()
            {
                ++_object_depth;
                if (_object_depth == 2u && _key == "_header")
                    _in_header = true;
                else if (_in_dependencies && _array_depth == 1u && _object_depth == 3u)
                {
                    _in_dependency = true;
                    _dependency = {};
                }
                return true;
            }

            bool EndObject(rapidjson::SizeType = 0u)
            {
                if (_in_dependency && _object_depth == 3u)
                {
                    if (!_dependency._guid.IsEmpty())
                        _header._dependencies.emplace_back(std::move(_dependency));
                    _in_dependency = false;
                }
                if (_in_header && _object_depth == 2u)
                {
                    _finished = true;
                    return false;
                }
                --_object_depth;
                return true;
            }

            bool StartArray()
            {
                ++_array_depth;
                if (_in_header && !_in_dependency && _key == "_dependencies")
                    _in_dependencies = true;
                return true;
            }

            bool EndArray(rapidjson::SizeType = 0u)
            {
                if (_in_dependencies && _array_depth == 1u)
                    _in_dependencies = false;
                --_array_depth;
                return true;
            }

            bool Key(const char *key, rapidjson::SizeType length, bool)
            {
                _key.assign(key, length);
                return true;
            }

            bool String(const char *value, rapidjson::SizeType length, bool)
            {
                const Ailu::String text(value, length);
                if (_in_dependency)
                {
                    if (_key == "_guid")
                        _dependency._guid = Guid(text);
                    else if (_key == "_type")
                        ParseDependencyType(text, _dependency._type);
                }
                else if (_in_header)
                {
                    if (_key == "_guid")
                        _header._guid = text;
                    else if (_key == "_asset_type")
                        _header._asset_type = text;
                    else if (_key == "_asset_name")
                        _header._asset_name = text;
                }
                return true;
            }

            bool Uint(unsigned value) { return SetFormatVersion(value); }
            bool Uint64(uint64_t value) { return SetFormatVersion(static_cast<unsigned>(value)); }
            bool Int(int value) { return SetFormatVersion(static_cast<unsigned>(value)); }
            bool Int64(int64_t value) { return SetFormatVersion(static_cast<unsigned>(value)); }
            bool Double(double) { return true; }
            bool Bool(bool) { return true; }
            bool Null() { return true; }

            bool Finished() const { return _finished; }

        private:
            bool SetFormatVersion(unsigned value)
            {
                if (_in_header && !_in_dependency && _key == "_format_version")
                    _header._format_version = value;
                return true;
            }

            AssetDocumentHeader &_header;
            AssetDependency _dependency;
            Ailu::String _key;
            u32 _object_depth = 0u;
            u32 _array_depth = 0u;
            bool _in_header = false;
            bool _in_dependencies = false;
            bool _in_dependency = false;
            bool _finished = false;
        };
    }

    void AssetDependency::Deserialize(FArchive &archive)
    {
        const String guid_key = "_guid", type_key = "_type";
        SerializerWrapper<Guid>::Deserialize(&_guid, archive, &guid_key);
        auto *structured = dynamic_cast<FStructedArchive *>(&archive);
        if (structured != nullptr && !structured->HasField(type_key)) return;
        String name;
        SerializerWrapper<String>::Deserialize(&name, archive, &type_key);
        if (!ParseDependencyType(name, _type)) LOG_ERROR("Unknown asset dependency type: {}", name);
    }

    void SceneCameraComponentDocument::ApplyTo(ECS::CCamera &component) const
    {
        auto &camera = component._camera;
        if (!_type.empty())
            camera.Type(Render::CameraTypeFromString(_type));
        camera.Aspect(_aspect);
        camera.Far(_far_clip);
        camera.Near(_near_clip);
        camera.VerticalFov(_fov_h);
        camera.PhysicalSettings(_physical_camera_settings);
        camera.Size(_size);
        camera.SetLocalViewAxes(_local_forward, _local_up);
        camera.ProjectionOffset(_projection_offset);
        camera.ReverseProjectionX(_reverse_projection_x);
        camera.LockAspect(_lock_aspect);
        camera.RenderScale(_render_scale);
        camera.UpsamplingFilter(static_cast<Render::EUpsamplingFilter>(_upsampling_filter));
        camera.SetAutoTextureMipBiasEnabled(_auto_texture_mip_bias);
        camera.MarkDirty();
        camera.RecalculateMatrix(true);
    }

    void ScenePostprocessVolumeComponentDocument::ApplyTo(ECS::PostprocessVolumeComponent &component) const
    {
        component._is_global = _is_global;
        component._priority = _priority;
        component._blend_weight = _blend_weight;
        component._blend_distance = _blend_distance;
        component._settings = _settings;
    }

    void SceneSkeletonMeshComponentDocument::ApplyTo(ECS::CSkeletonMesh &component, AssetSystem *resources) const
    {
        component._mesh_guid = _mesh_guid.empty() ? Guid::EmptyGuid() : Guid(_mesh_guid);
        component._p_mesh.reset();
        if (resources && !component._mesh_guid.IsEmpty())
        {
            resources->LoadSnapshot<Render::SkeletonMesh>(component._mesh_guid);
            component._p_mesh = resources->GetHandle<Render::SkeletonMesh>(component._mesh_guid).ResolveMutableSnapshot();
        }
        component._transformed_aabbs.resize(component._p_mesh ? component._p_mesh->SubmeshCount() + 1u : 0u);
        component._material_guids.clear();
        component._material_guids.reserve(_material_guids.size());
        component._p_mats.clear();
        component._p_mats.reserve(_material_guids.size());
        for (size_t slot = 0; slot < _material_guids.size(); ++slot)
        {
            const String &value = _material_guids[slot];
            const Guid guid = value.empty() ? Guid::EmptyGuid() : Guid(value);
            component._material_guids.emplace_back(guid);
            Ref<Render::Material> material;
            if (resources && !guid.IsEmpty())
            {
                resources->LoadSnapshot<Render::Material>(guid);
                material = resources->GetHandle<Render::Material>(guid).ResolveMutableSnapshot();
            }
            if (!material && resources && component._p_mesh && slot <= std::numeric_limits<u16>::max())
            {
                const auto &imported = component._p_mesh->GetCacheMaterials();
                const auto source = std::find_if(imported.begin(), imported.end(), [slot](const auto &entry) { return entry._slot == slot; });
                if (source != imported.end())
                {
                    const Guid child_guid(std::format("{}:EmbeddedMaterial:{}", component._mesh_guid.ToString(), Render::GetImportedMaterialLocalId(*source)));
                    material = resources->GetHandle<Render::Material>(child_guid).ResolveMutableSnapshot();
                }
            }
            if (!material && resources)
                LOG_WARNING("Load material slot {} failed for mesh {}", slot, component._p_mesh ? component._p_mesh->Name() : String("null"));
            component._p_mats.emplace_back(std::move(material));
        }
    }

    bool LoadAssetDocumentHeader(const WString &sys_path, AssetDocumentHeader &header)
    {
        FILE *file = nullptr;
        if (_wfopen_s(&file, sys_path.c_str(), L"rb") != 0 || file == nullptr)
        {
            LOG_ERROR(L"Load asset document header failed: cannot open file {}", sys_path);
            return false;
        }

        char *buffer = AL_ALLOC_TAG(EMemoryTag::kTemporary, char, 65536);
        rapidjson::FileReadStream stream(file, buffer, 65536);
        AssetDocumentHeader parsed_header;
        AssetDocumentHeaderHandler handler(parsed_header);
        rapidjson::Reader reader;
        reader.Parse(stream, handler);
        fclose(file);
        AL_FREE(buffer);

        if (!handler.Finished() || parsed_header._guid.empty() || parsed_header._asset_type.empty())
            return false;
        if (parsed_header._format_version != kSerializedAssetDocumentVersion)
        {
            LOG_ERROR(L"Unsupported asset document version {} in {}", parsed_header._format_version, sys_path);
            return false;
        }
        header = std::move(parsed_header);
        return true;
    }
}

namespace Ailu
{
    void SceneHierarchyComponentDocument::Serialize(FArchive &ar)
    {
        SerializerWrapper<Guid>::Serialize(&_parent_guid, ar, &kParentGuid);
        SerializerWrapper<u32>::Serialize(&_sibling_index, ar, &kSiblingIndex);
        SerializerWrapper<String>::Serialize(&_inv_matrix_attach, ar, &kInvMatrixAttach);
        SerializerWrapper<bool>::Serialize(&_enabled, ar, &kEnabled);
    }

    void SceneHierarchyComponentDocument::Deserialize(FArchive &ar)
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

    void SceneAnimatorComponentDocument::Deserialize(FArchive &ar)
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

    void SceneEntityDocument::Serialize(FArchive &ar)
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
        if (_has_wind_global_component)
            SerializerWrapper<ECS::WindGlobalComponent>::Serialize(&_wind_global_component, ar, &kWindGlobalComponent);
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
        if (_has_local_volumetric_cloud_component)
            SerializerWrapper<ECS::LocalVolumetricCloudComponent>::Serialize(
                &_local_volumetric_cloud_component, ar, &kLocalVolumetricCloudComponent);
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
        if (_has_water_surface_component)
            SerializerWrapper<ECS::WaterSurfaceComponent>::Serialize(&_water_surface_component, ar, &kWaterSurfaceComponent);
        if (_has_foliage_component)
            SerializerWrapper<SceneFoliageComponentDocument>::Serialize(&_foliage_component, ar, &kFoliageComponent);
    }

    void SceneEntityDocument::Deserialize(FArchive &ar)
    {
        auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
        _unknown_component_fields.clear();
        if (json_ar != nullptr && json_ar->IsCurrentNodeObject())
        {
            static const Vector<String> s_known_component_fields = {
                "_tag_component", "_transform_component", "_script_component", "_static_mesh_component", "_light_component",
                "_hierarchy_component", "_camera_component", "_lightprobe_component", "_light_probe_group_component",
                "_ddgi_volume_component", "_surfel_gi_component", "_environment_component", "_wind_global_component",
                "_character_controller_3d_component", "_rigidbody_component", "_collider_component",
                "_rigidbody_2d_component", "_collider_2d_component", "_skeleton_mesh_component", "_animator_component",
                "_local_volumetric_cloud_component",
                "_vxgi_component", "_local_fog_volume_component", "_postprocess_volume_component",
                "_sprite_renderer_component", "_vfx_component", "_terrain_component", "_water_surface_component", "_foliage_component"};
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
        deserialize_component(_has_wind_global_component, _wind_global_component,
                              kHasWindGlobalComponent, kWindGlobalComponent);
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
        deserialize_component(_has_water_surface_component, _water_surface_component, kHasWaterSurfaceComponent, kWaterSurfaceComponent);
        deserialize_component(_has_foliage_component, _foliage_component, kHasFoliageComponent, kFoliageComponent);
        deserialize_component(_has_vxgi_component, _vxgi_component, kHasVxgiComponent, kVxgiComponent);
        deserialize_component(_has_local_volumetric_cloud_component, _local_volumetric_cloud_component,
                              kHasLocalVolumetricCloudComponent, kLocalVolumetricCloudComponent);
        deserialize_component(_has_local_fog_volume_component, _local_fog_volume_component,
                              kHasLocalFogVolumeComponent, kLocalFogVolumeComponent);
        deserialize_component(_has_postprocess_volume_component, _postprocess_volume_component,
                              kHasPostprocessVolumeComponent, kPostprocessVolumeComponent);
    }

    void ScenePhysics3DCollisionDocument::Serialize(FArchive &ar)
    {
        const String schema = "_schema_version", names = "_names", masks = "_masks";
        SerializerWrapper<u32>::Serialize(&_schema_version, ar, &schema);
        SerializerWrapper<Vector<String>>::Serialize(&_names, ar, &names);
        SerializerWrapper<Vector<u32>>::Serialize(&_masks, ar, &masks);
    }

    void ScenePhysics3DCollisionDocument::Deserialize(FArchive &ar)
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

    void SceneAssetDocument::Serialize(FArchive &ar)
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

    void SceneAssetDocument::Deserialize(FArchive &ar)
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
}// namespace Ailu
