#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Assets/AssetRef.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Vector.hpp"
#include "Render/ShaderFeatureInterop.h"

namespace Ailu
{
    namespace Render
    {
        class Mesh;
        class Material;
    }
}

#include "generated/FoliageComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
    inline constexpr u32 kMaxFoliageLodsPerLayer = 4u;

    ASTRUCT()
    struct AILU_API FoliageLodDesc
    {
        GENERATED_BODY()

        AssetRef<Render::Mesh> _mesh;
        AssetRef<Render::Material> _material;
        APROPERTY()
        u16 _submesh_index = 0u;
        // Minimum screen-height occupancy to keep using this LOD when a lower-detail LOD exists.
        APROPERTY()
        f32 _screen_relative_transition = 0.0f;
        // Optional distance-based downgrade threshold in world units (0 = disabled).
        APROPERTY()
        f32 _max_distance = 0.0f;
        APROPERTY()
        bool _cast_shadow = true;
    };

    ASTRUCT()
    struct AILU_API FoliageLayerDesc
    {
        GENERATED_BODY()

        AssetRef<Render::Mesh> _mesh;
        AssetRef<Render::Material> _material;
        APROPERTY()
        u16 _submesh_index = 0u;
        // Optional multi-LOD chain (<= kMaxFoliageLodsPerLayer). Legacy layers leave this empty and use
        // _mesh/_material/_submesh_index as LOD0; loaders may materialize that legacy LOD0 here.
        Vector<FoliageLodDesc> _lods;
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
    struct AILU_API FoliageChunkDesc
    {
        GENERATED_BODY()

        APROPERTY()
        Math::Vector3f _bounds_min = Math::Vector3f::kZero;
        APROPERTY()
        Math::Vector3f _bounds_max = Math::Vector3f::kZero;
        APROPERTY()
        u32 _layer_index = 0u;
        APROPERTY()
        u32 _instance_offset = 0u;
        APROPERTY()
        u32 _instance_count = 0u;
        // Authoritative chunk grid cell (floor(position.x / chunk_size), floor(position.z / chunk_size)).
        APROPERTY()
        i32 _cell_x = 0;
        APROPERTY()
        i32 _cell_z = 0;
    };

    struct FoliageBakedRecipeDesc
    {
        String _recipe_id;
        u64 _config_hash = 0u;
        u64 _placement_hash = 0u;
        u32 _layer_offset = 0u;
        u32 _layer_count = 0u;
        u32 _instance_count = 0u;
    };

    struct FoliagePlacementInput
    {
        u32 _layer_index = 0u;
        Math::Vector3f _position = Math::Vector3f::kZero;
        Math::Vector3f _scale = Math::Vector3f::kOne;
        f32 _yaw_rad = 0.0f;
        f32 _tilt_rad = 0.0f;
        f32 _seed = 0.0f;
        Math::Vector4f _tint = {1.0f, 1.0f, 1.0f, 1.0f};
    };

    ASTRUCT()
    struct AILU_API FoliageComponent
    {
        GENERATED_BODY()
        DECLARE_COMPONENT(FoliageComponent, "Ailu.ECS.FoliageComponent")

        Vector<FoliageLayerDesc> _layers;
        Vector<FoliageChunkDesc> _chunks;
        Vector<Render::FoliageInstanceData> _instances;
        // Recipes baked from TerrainScatter; owned layers are [layer_offset, layer_offset + layer_count) and
        // can be removed/re-baked without touching hand-painted layers.
        Vector<FoliageBakedRecipeDesc> _baked_recipes;

        APROPERTY()
        f32 _chunk_size = 32.0f;
        APROPERTY()
        bool _visible = true;
        APROPERTY()
        bool _cast_shadow = true;
        APROPERTY()
        f32 _density_scale = 1.0f;
        // Local amplitude multiplier for the scene-global wind field.
        APROPERTY()
        f32 _wind_strength = 1.0f;

        // Monotonically bumped whenever layers/chunks/instances change so FoliageRenderer re-uploads derived buffers.
        u64 _revision = 1u;

        void MarkDirty() { ++_revision; }
    };

    AILU_API u32 PackFoliageRotationSeed(f32 yaw_rad, f32 tilt_rad, f32 seed_01);
    AILU_API u32 PackFoliageTint(const Math::Vector4f &tint);
    AILU_API u32 GetFoliageLayerLodCount(const FoliageLayerDesc &layer);
    // Resolves LOD `lod_index`; legacy layers without `_lods` expose their legacy mesh/material as LOD0.
    AILU_API FoliageLodDesc ResolveFoliageLayerLod(const FoliageLayerDesc &layer, u32 lod_index);
    // Materializes legacy LOD0 into `_lods` when empty, clamps to kMaxFoliageLodsPerLayer and syncs legacy
    // fields from LOD0. Existing LOD entries are preserved.
    AILU_API void NormalizeFoliageLayerLods(FoliageLayerDesc &layer);
    AILU_API void ComputeFoliageInstanceWorldBounds(const AABB &local_box, const Render::FoliageInstanceData &instance,
                                                    Math::Vector3f &bounds_min, Math::Vector3f &bounds_max);
    AILU_API bool BuildFoliageChunks(FoliageComponent &component, const Vector<FoliagePlacementInput> &placements,
                                    f32 chunk_size = 32.0f, String *error = nullptr);
    }
}
