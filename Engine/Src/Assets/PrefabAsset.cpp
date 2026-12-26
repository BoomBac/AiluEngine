#include "Assets/PrefabAsset.h"

namespace Ailu
{
    CpuPayloadUsage PrefabAssetDocument::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Owned prefab entity documents, nested component arrays and external strings; "
                                             "excludes referenced runtime assets and allocator overhead");
        usage.AddString(_header._guid);
        usage.AddString(_header._asset_type);
        usage.AddString(_header._asset_name);
        usage.AddVector(_header._dependencies);
        usage.AddVector(_entities);
        const auto add_strings = [&usage](const auto &values)
        {
            usage.AddVector(values);
            for (const auto &value : values) usage.AddString(value);
        };
        for (const auto &entry : _entities)
        {
            usage.AddString(entry._name);
            const auto &entity = entry._entity;
            usage.AddString(entity._tag_component._name);
            usage.AddString(entity._tag_component._tag);
            usage.AddString(entity._tag_component._source_scene_guid);
            usage.AddString(entity._tag_component._source_object_guid);
            add_strings(entity._disabled_components);
            usage.AddVector(entity._script_component._properties);
            for (const auto &property : entity._script_component._properties)
            {
                usage.AddString(property._name);
                usage.AddString(property._string_value);
                usage.AddString(property._asset_type);
            }
            usage.AddString(entity._static_mesh_component._mesh_guid);
            add_strings(entity._static_mesh_component._material_guids);
            usage.AddString(entity._light_component._type);
            usage.AddString(entity._light_component._light._intensity_unit);
            usage.AddString(entity._light_component._light._area_shape);
            usage.AddString(entity._light_component._light._ies_profile_guid);
            usage.AddString(entity._hierarchy_component._inv_matrix_attach);
            usage.AddString(entity._camera_component._type);
            usage.AddString(entity._light_probe_group_component._baked_data_guid);
            usage.AddString(entity._environment_component._texture_guid);
            usage.AddString(entity._environment_component._default_weather_preset_guid);
            usage.AddString(entity._environment_component._background_texture_guid);
            usage.AddString(entity._environment_component._cloud_coverage_texture_guid);
            usage.AddString(entity._environment_component._cloud_structure_atlas_guid);
            usage.AddString(entity._environment_component._aerosol_weather_texture_guid);
            usage.AddString(entity._environment_component._cloud_coverage_paint);
            usage.AddString(entity._environment_component._cloud_structure_curves);
            usage.AddString(entity._rigidbody_component._motion);
            usage.AddString(entity._collider_component._type);
            usage.AddVector(entity._collider_2d_component._shapes);
            usage.AddVector(entity._collider_2d_component._collision_profile._responses);
            usage.AddString(entity._skeleton_mesh_component._mesh_guid);
            usage.AddString(entity._skeleton_mesh_component._anim_clip_guid);
            add_strings(entity._skeleton_mesh_component._material_guids);
            usage.AddString(entity._animator_component._controller_guid);
            usage.AddString(entity._animator_component._clip_guid);
            usage.AddString(entity._sprite_renderer_component._sprite_guid);
            usage.AddString(entity._sprite_renderer_component._material_guid);
            usage.AddString(entity._terrain_component._asset_guid);
            for (const auto &layer : entity._foliage_component._layers)
            {
                usage.AddString(layer._mesh_guid);
                usage.AddString(layer._material_guid);
                for (const auto &lod : layer._lods)
                {
                    usage.AddString(lod._mesh_guid);
                    usage.AddString(lod._material_guid);
                }
            }
        }
        return usage;
    }
}
