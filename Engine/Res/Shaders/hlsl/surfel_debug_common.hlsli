#ifndef AIL_SURFEL_DEBUG_COMMON_HLSLI
#define AIL_SURFEL_DEBUG_COMMON_HLSLI

static const uint kSurfelDebugValidFlag = 1u;

struct SurfelDebugData
{
    float3 _position;
    float _radius;
    float3 _normal;
    uint _cascade_level;
    float3 _irradiance;
    uint _sample_count;
    uint _last_update_frame;
    uint _flags;
    uint _padding0;
    uint _padding1;
};

#endif // AIL_SURFEL_DEBUG_COMMON_HLSLI
