#ifndef __SHADER_FEATURE_INTEROP__
#define __SHADER_FEATURE_INTEROP__

#include "ShaderInterop.h"

#define AL_UNIFIED_LIGHT_TYPE_DIRECTIONAL 0u
#define AL_UNIFIED_LIGHT_TYPE_POINT 1u
#define AL_UNIFIED_LIGHT_TYPE_SPOT 2u
#define AL_UNIFIED_LIGHT_TYPE_RECT_AREA 3u
#define AL_UNIFIED_LIGHT_TYPE_TRIANGLE_AREA 4u
#define AL_UNIFIED_LIGHT_FLAG_TWO_SIDED 0x1u

#ifdef __cplusplus
namespace Ailu::Render
{
#endif
    struct PrimitiveGIData
    {
        float4 _sh[9];
    };

    struct StaticDiffuseProbeGroupData
    {
        float3 _position;
        uint _probe_offset;
        float3 _size;
        uint _probe_count_x;
        float3 _origin;
        uint _probe_count_y;
        float3 _spacing;
        uint _probe_count_z;
    };

    struct StaticDiffuseProbeSHData
    {
        float4 _sh[9];
    };

    struct UnifiedLightData
    {
        uint _type;
        uint _flags;
        int _shadow_index;
        int _emissive_map;

        float3 _radiance;
        float _range;

        float3 _position;
        float _source_radius;

        float3 _direction;
        float _spot_angle_scale;

        float3 _shape_u;
        float _spot_angle_offset;

        float3 _shape_v;
        uint _tri_index;

        float4 _shadow_params;
    };

    struct UnifiedLightBufferConfig
    {
        uint _light_count;
        uint _finite_light_count;
        uint _triangle_light_count;
        uint _sampling_table_count;
    };

    struct UnifiedLightSamplingData
    {
        float _pmf;
        float _alias_probability;
        uint _alias_index;
        uint _padding;
    };

    struct Surfel
    {
        float3 _position;
        float _spacing;
        float3 _normal;
        uint _surface_id;
        float3 _irradiance;
        uint _sample_count;
    };

    struct FoliageInstanceData
    {
        float3 _position;
        uint _packed_rot_seed; // [0..15]: yaw UNorm16 [0, 2pi), [16..23]: tilt UNorm8 [-0.5, 0.5] rad, [24..31]: seed UNorm8
        float3 _scale;
        uint _packed_tint;     // RGBA8: RGB tint multiplier, A = blend/random weight
    };

    // Per-(layer, LOD) GPU draw bucket. Cull items select a LOD and use the matching bucket's visible slice.
    struct FoliageGpuBucketDesc
    {
        uint _args_index;
        uint _visible_offset;
        uint _lod_index;
        uint _index_count;
        int _base_vertex_location;
        uint _start_index_location;
        float _screen_transition;
        float _max_distance;
    };

    // One CPU-coarse-culled chunk candidate. Compute derives per-instance bounds from _position/_scale only.
    struct FoliageCullItem
    {
        uint _instance_offset;
        uint _instance_count;
        uint _first_bucket;
        uint _lod_count;
        float _cull_distance;
        float _fade_range;
        uint _flags;
        uint _padding0;
        float4 _local_bounds_center_radius; // xyz: local bounds center, w: conservative local sphere radius
    };

    struct FoliageCullStats
    {
        uint _input_instances;
        uint _frustum_culled;
        uint _distance_culled;
        uint _hzb_culled;
        uint _visible_instances;
        uint _bucket_count;
        uint _item_count;
        uint _reserved;
    };

#ifdef __cplusplus
    static_assert(sizeof(PrimitiveGIData) == 144u);
    static_assert(offsetof(PrimitiveGIData, _sh) == 0u);
    static_assert(sizeof(StaticDiffuseProbeGroupData) == 64u);
    static_assert(offsetof(StaticDiffuseProbeGroupData, _probe_offset) == 12u);
    static_assert(offsetof(StaticDiffuseProbeGroupData, _size) == 16u);
    static_assert(offsetof(StaticDiffuseProbeGroupData, _probe_count_x) == 28u);
    static_assert(offsetof(StaticDiffuseProbeGroupData, _origin) == 32u);
    static_assert(offsetof(StaticDiffuseProbeGroupData, _probe_count_y) == 44u);
    static_assert(offsetof(StaticDiffuseProbeGroupData, _spacing) == 48u);
    static_assert(offsetof(StaticDiffuseProbeGroupData, _probe_count_z) == 60u);
    static_assert(sizeof(StaticDiffuseProbeSHData) == 144u);
    static_assert(offsetof(StaticDiffuseProbeSHData, _sh) == 0u);
    static_assert(sizeof(UnifiedLightData) == 112u);
    static_assert(offsetof(UnifiedLightData, _radiance) == 16u);
    static_assert(offsetof(UnifiedLightData, _position) == 32u);
    static_assert(offsetof(UnifiedLightData, _direction) == 48u);
    static_assert(offsetof(UnifiedLightData, _shape_u) == 64u);
    static_assert(offsetof(UnifiedLightData, _shape_v) == 80u);
    static_assert(offsetof(UnifiedLightData, _shadow_params) == 96u);
    static_assert(sizeof(UnifiedLightBufferConfig) == 16u);
    static_assert(offsetof(UnifiedLightBufferConfig, _sampling_table_count) == 12u);
    static_assert(sizeof(UnifiedLightSamplingData) == 16u);
    static_assert(sizeof(Surfel) == 48u);
    static_assert(offsetof(Surfel, _spacing) == 12u);
    static_assert(offsetof(Surfel, _normal) == 16u);
    static_assert(offsetof(Surfel, _surface_id) == 28u);
    static_assert(offsetof(Surfel, _irradiance) == 32u);
    static_assert(offsetof(Surfel, _sample_count) == 44u);
    static_assert(sizeof(FoliageInstanceData) == 32u);
    static_assert(offsetof(FoliageInstanceData, _position) == 0u);
    static_assert(offsetof(FoliageInstanceData, _packed_rot_seed) == 12u);
    static_assert(offsetof(FoliageInstanceData, _scale) == 16u);
    static_assert(offsetof(FoliageInstanceData, _packed_tint) == 28u);
    static_assert(sizeof(FoliageGpuBucketDesc) == 32u);
    static_assert(offsetof(FoliageGpuBucketDesc, _visible_offset) == 4u);
    static_assert(offsetof(FoliageGpuBucketDesc, _base_vertex_location) == 16u);
    static_assert(offsetof(FoliageGpuBucketDesc, _screen_transition) == 24u);
    static_assert(sizeof(FoliageCullItem) == 48u);
    static_assert(offsetof(FoliageCullItem, _first_bucket) == 8u);
    static_assert(offsetof(FoliageCullItem, _local_bounds_center_radius) == 32u);
    static_assert(sizeof(FoliageCullStats) == 32u);
    static_assert(offsetof(FoliageCullStats, _visible_instances) == 16u);
    static_assert(offsetof(FoliageCullStats, _bucket_count) == 20u);
}
#endif

#endif // __SHADER_FEATURE_INTEROP__
