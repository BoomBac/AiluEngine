#ifndef AIL_SURFEL_COMMON_HLSLI
#define AIL_SURFEL_COMMON_HLSLI

struct SurfelData
{
    float3 _position;
    float _radius;
    float3 _normal;
    uint _flags;
    uint _cascade_level;
    uint _transition_tick;
    uint _object_id;
    float _retire_start_weight;
    uint2 _spawn_pixel;
    float _target_radius;
    uint _owner_generation;
    float3 _local_position;
    float3 _local_normal;
    float _owner_radius_scale;
    uint _owner_transform_revision;
};

struct SurfelHitCandidate
{
    float3 _local_position;
    uint _owner_index;
    float3 _local_normal;
    uint _owner_generation;
};

struct SurfelOwnerData
{
    float4x4 _local_to_world;
    float4x4 _world_to_local;
    uint _generation;
    uint _transform_revision;
    uint _valid;
    float _radius_scale;
    uint _entity_index;
    uint _entity_generation;
    uint _submesh;
    uint _padding;
};

bool UpdateSurfelOwner(SurfelOwnerData owner, inout SurfelData surfel)
{
    if (owner._valid == 0u || owner._generation != surfel._owner_generation || surfel._owner_radius_scale <= 0.0f)
        return false;
    if (owner._transform_revision == surfel._owner_transform_revision)
        return true;
    const float radius_ratio = owner._radius_scale / surfel._owner_radius_scale;
    surfel._position = mul(owner._local_to_world, float4(surfel._local_position, 1.0f)).xyz;
    surfel._normal = normalize(mul(surfel._local_normal, (float3x3)owner._world_to_local));
    surfel._radius *= radius_ratio;
    surfel._target_radius *= radius_ratio;
    surfel._owner_radius_scale = owner._radius_scale;
    surfel._owner_transform_revision = owner._transform_revision;
    return all(isfinite(surfel._position)) && all(isfinite(surfel._normal)) && isfinite(surfel._radius) && surfel._radius > 0.0f;
}

struct SurfelSecondLightingData
{
    float3 _sampled_irradiance;
    uint _history_count;
    float3 _irradiance;
    uint _last_update_tick;
};

struct SurfelLightingData
{
    float3 _irradiance;
    float _history_weight;
    uint _last_update_frame;
    uint _sample_count;
    uint _flags;
    uint _sequence_cursor;
    float3 _sampled_irradiance;
    uint _history_count;
    float3 _inherited_irradiance;
    uint _inheritance_depth;
    uint _last_update_tick;
    uint _last_update_sequence;
    float _relative_error;
    uint _sequence_epoch;
};

float4 SurfelComputeGridInfo(float3 camera_position, uint level, uint grid_resolution, float base_cell_size)
{
    const float cell_size = base_cell_size * exp2((float)level);
    const float3 center = floor(camera_position / cell_size) * cell_size;
    const float world_size = cell_size * (float)grid_resolution;
    return float4(center - world_size * 0.5f, cell_size);
}

float SurfelComputeRawDesiredRadius(float3 world_position, float3 camera_position, float tan_half_fov,
                                    float screen_height, float target_pixel_radius)
{
    const float view_distance = max(distance(camera_position, world_position), 0.001f);
    const float world_size_per_pixel = 2.0f * view_distance * tan_half_fov / max(screen_height, 1.0f);
    return world_size_per_pixel * target_pixel_radius;
}

uint SurfelSelectDesiredCascade(float3 world_position, float raw_radius, float3 camera_position,
                                uint cascade_count, uint grid_resolution, float base_cell_size,
                                float max_radius_scale, out bool is_in_grid)
{
    uint cascade_level = 0u;
    [loop]
    while (cascade_level + 1u < cascade_count)
    {
        const float4 grid_info = SurfelComputeGridInfo(camera_position, cascade_level, grid_resolution,
                                                        base_cell_size);
        const int3 cell = (int3)floor((world_position - grid_info.xyz) / grid_info.w);
        if (raw_radius <= grid_info.w * max_radius_scale && all(cell >= 0) && all(cell < (int)grid_resolution))
            break;
        ++cascade_level;
    }

    const float4 grid_info = SurfelComputeGridInfo(camera_position, cascade_level, grid_resolution, base_cell_size);
    const int3 cell = (int3)floor((world_position - grid_info.xyz) / grid_info.w);
    is_in_grid = all(cell >= 0) && all(cell < (int)grid_resolution);
    return cascade_level;
}

static const uint kSurfelValid = 1u;
static const uint kSurfelNeedsOverlapResolve = 1u << 1u;
static const uint kSurfelMigratedFiner = 1u << 2u;
static const uint kSurfelMigratedCoarser = 1u << 3u;
static const uint kSurfelRetiring = 1u << 4u;
static const uint kSurfelOffscreen = 1u << 5u;
static const float kSurfelTransitionSeconds = 32.0f / 60.0f;

float SurfelElapsedSeconds(uint now_tick, uint previous_tick)
{
    return (float)(now_tick - previous_tick) / 4096.0f;
}

float SurfelContributionWeight(SurfelData surfel, uint time_tick)
{
    const float age = SurfelElapsedSeconds(time_tick, surfel._transition_tick);
    const float blend = smoothstep(0.0f, kSurfelTransitionSeconds, age);
    return (surfel._flags & kSurfelRetiring) != 0u
        ? surfel._retire_start_weight * (1.0f - blend) : blend;
}

static const uint kSurfelLightingValid = 1u << 0u;
static const uint kSurfelLightingInherited = 1u << 1u;
static const uint kSurfelLightingResponsive = 1u << 2u;
static const uint kSurfelLightingUrgent = 1u << 3u;
static const uint kSurfelLightingScheduled = 1u << 4u;
// Give inherited estimates time to converge before exposing the new point's independent ray sequence.
static const uint kSurfelMatureSampleCount = 256u;
static const uint kSurfelMaxInheritanceDepth = 4u;

float SurfelLightingMaturity(uint sample_count)
{
    return smoothstep(0.0f, (float)kSurfelMatureSampleCount, (float)sample_count);
}
static const uint kSurfelStateHighWatermark = 0u;
static const uint kSurfelStateActiveListCount = 5u;

#endif // AIL_SURFEL_COMMON_HLSLI
