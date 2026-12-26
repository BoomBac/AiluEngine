//info begin
//pass begin::
//name: vfx_gpu_alpha
//vert: VfxGpuParticleVS
//pixel: VfxGpuParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_additive
//vert: VfxGpuParticleVS
//pixel: VfxGpuParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_premul
//vert: VfxGpuParticleVS
//pixel: VfxGpuParticlePS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_extended_additive
//vert: VfxGpuExtendedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_extended_premul
//vert: VfxGpuExtendedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_extended_alpha
//vert: VfxGpuExtendedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_sorted_alpha
//vert: VfxGpuSortedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_sorted_additive
//vert: VfxGpuSortedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_sorted_premul
//vert: VfxGpuSortedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_alpha
//vert: VfxGpuMeshVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_additive
//vert: VfxGpuMeshVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_premul
//vert: VfxGpuMeshVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_sorted_alpha
//vert: VfxGpuMeshSortedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_sorted_additive
//vert: VfxGpuMeshSortedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_sorted_premul
//vert: VfxGpuMeshSortedVS
//pixel: VfxGpuExtendedPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_medium_premul
//vert: VfxGpuExtendedVS
//pixel: VfxGpuMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_medium_sorted_premul
//vert: VfxGpuSortedVS
//pixel: VfxGpuMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_medium_premul
//vert: VfxGpuMeshVS
//pixel: VfxGpuMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_mesh_medium_sorted_premul
//vert: VfxGpuMeshSortedVS
//pixel: VfxGpuMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_premul
//vert: VfxGpuWorldCellVS
//pixel: VfxGpuParticlePS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_medium_premul
//vert: VfxGpuWorldCellVS
//pixel: VfxGpuWorldCellMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_atlas_premul
//vert: VfxGpuSnowAtlasVS
//pixel: VfxGpuSnowAtlasPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_atlas_medium_premul
//vert: VfxGpuSnowAtlasVS
//pixel: VfxGpuSnowAtlasMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_tumble_atlas_premul
//vert: VfxGpuSnowTumbleAtlasVS
//pixel: VfxGpuSnowAtlasPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_tumble_atlas_medium_premul
//vert: VfxGpuSnowTumbleAtlasVS
//pixel: VfxGpuSnowAtlasMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_lit_atlas_premul
//vert: VfxGpuSnowLitAtlasVS
//pixel: VfxGpuSnowAtlasPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_lit_atlas_medium_premul
//vert: VfxGpuSnowLitAtlasVS
//pixel: VfxGpuSnowLitAtlasMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_compose_atlas_medium_premul
//vert: VfxGpuSnowAtlasVS
//pixel: VfxGpuSnowLitAtlasMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_lit_tumble_atlas_premul
//vert: VfxGpuSnowTumbleLitAtlasVS
//pixel: VfxGpuSnowAtlasPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_lit_tumble_atlas_medium_premul
//vert: VfxGpuSnowTumbleLitAtlasVS
//pixel: VfxGpuSnowLitAtlasMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_gpu_world_cell_snow_compose_tumble_atlas_medium_premul
//vert: VfxGpuSnowTumbleAtlasVS
//pixel: VfxGpuSnowLitAtlasMediumPS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//Properties
//{
//  _MainTex("MainTex",Texture2D) = white
//}
//info end

#include "common.hlsli"
#include "Compute/vfx_gpu_interop.hlsli"
#include "Compute/snow_world_cell_orientation.hlsli"
#include "volumetric_fog_common.hlsli"

PerMaterialCBufferBegin
    float _VfxSoftDistance;
    uint _VfxBlendMode;
    float _VfxWorldCellRadius;
    float _VfxGpuPadding;
    uint _VfxRendererType;
    uint _VfxColumns;
    uint _VfxRows;
    uint _VfxDrawLocal;
    uint _VfxCurveCount;
    uint _VfxGradientCount;
    float2 _VfxGpuExtendedPadding;
    float4 _VfxDrawSizeScale; // xy local lossy scale, z size parameter * baked constant curve
    float4 _VfxDrawColorScale; // color modifier * baked constant gradient; RGB includes renderer intensity
    float4x4 _VfxDrawTransform;
    float4 _VfxMeshScale;
    float4 _VfxMeshRotation;
    uint _VfxMeshAlignment;
    float3 _VfxMeshPadding;
PerMaterialCBufferEnd

StructuredBuffer<GpuParticleState> g_vfx_state : register(t10);
StructuredBuffer<uint> g_vfx_visible_indices : register(t11);
StructuredBuffer<float2> g_vfx_size_curve : register(t12);
StructuredBuffer<VfxGpuGradientKey> g_vfx_color_gradient : register(t13);
StructuredBuffer<VfxGpuSortRecord> g_vfx_sorted : register(t14);
TEXTURE2D(_MainTex)
TEXTURE2D(_VfxSceneDepth)

struct VfxGpuVSOutput
{
    float4 _position : SV_POSITION;
    float2 _uv : TEXCOORD0;
    float4 _color : COLOR0;
    float _view_depth : TEXCOORD1;
};

VfxGpuVSOutput VfxGpuParticleVS(uint vertex_index : SV_VertexID, uint instance_index : SV_InstanceID)
{
    // Index buffer: 0,1,2, 0,2,3; exactly same winding as CPU billboards.
    static const float2 kQuadVertices[4] =
    {
        float2(-0.5f, -0.5f), float2(-0.5f, 0.5f), float2(0.5f, 0.5f), float2(0.5f, -0.5f)
    };
    VfxGpuVSOutput output = (VfxGpuVSOutput)0;
    const GpuParticleState particle = g_vfx_state[g_vfx_visible_indices[instance_index]];
    const float2 corner = kQuadVertices[vertex_index];
    const float3 camera_right = normalize(_MatrixV[0].xyz);
    const float3 camera_up = normalize(_MatrixV[1].xyz);
    const float sine = sin(particle._rotation);
    const float cosine = cos(particle._rotation);
    const float2 sized_corner = corner * max(particle._base_size, 0.0f);
    const float2 rotated_corner = float2(sized_corner.x * cosine - sized_corner.y * sine,
                                        sized_corner.x * sine + sized_corner.y * cosine);
    const float3 world_position = particle._position + camera_right * rotated_corner.x + camera_up * rotated_corner.y;
    output._position = mul(_MatrixVP, float4(world_position, 1.0f));
    output._view_depth = mul(_MatrixV, float4(world_position, 1.0f)).z;
    output._uv = float2(corner.x + 0.5f, 0.5f - corner.y);
    output._color = particle._base_color;
    return output;
}

float VfxGpuSoftFade(VfxGpuVSOutput input)
{
    if (_VfxSoftDistance <= 1.0e-5f)
        return 1.0f;
    const float device_depth = _VfxSceneDepth.Load(int3(uint2(input._position.xy), 0)).r;
    const float near_plane = max(_ProjectionParams.y, 1.0e-5f);
    const float far_plane = max(_ProjectionParams.z, near_plane + 1.0e-4f);
    const float scene_depth = (_MatrixP[3][3] > 0.5f)
        ? lerp(near_plane, far_plane, DeviceDepthToLogic(device_depth))
        : LinearEyeDepth(device_depth, near_plane, far_plane);
    return saturate((scene_depth - input._view_depth) / _VfxSoftDistance);
}

float4 VfxGpuParticlePS(VfxGpuVSOutput input) : SV_TARGET
{
    const float4 texel = SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, input._uv, 0.0f);
    const float alpha = saturate(texel.a * input._color.a * VfxGpuSoftFade(input));
    float3 rgb = texel.rgb * input._color.rgb * GetPreExposure();
    if (_VfxBlendMode == 2u)
        rgb *= alpha;
    return float4(rgb, alpha);
}

// Exact piecewise-linear interpolation over authored sorted keys. Counts of zero
// mean a constant value was folded into the draw modifier on the CPU.
float VfxGpuSizeCurve(float t)
{
    if (_VfxCurveCount == 0u)
        return 1.0f;
    uint lo = 0u, hi = _VfxCurveCount - 1u;
    if (t <= g_vfx_size_curve[lo].x)
        return g_vfx_size_curve[lo].y;
    if (t >= g_vfx_size_curve[hi].x)
        return g_vfx_size_curve[hi].y;
    while (hi - lo > 1u)
    {
        const uint mid = lo + (hi - lo) / 2u;
        if (g_vfx_size_curve[mid].x < t)
            lo = mid;
        else
            hi = mid;
    }
    const float2 a = g_vfx_size_curve[lo];
    const float2 b = g_vfx_size_curve[hi];
    return lerp(a.y, b.y, (t - a.x) / (b.x - a.x));
}

float4 VfxGpuColorGradient(float t)
{
    if (_VfxGradientCount == 0u)
        return 1.0f;
    uint lo = 0u, hi = _VfxGradientCount - 1u;
    if (t <= g_vfx_color_gradient[lo]._time_padding.x)
        return g_vfx_color_gradient[lo]._color;
    if (t >= g_vfx_color_gradient[hi]._time_padding.x)
        return g_vfx_color_gradient[hi]._color;
    while (hi - lo > 1u)
    {
        const uint mid = lo + (hi - lo) / 2u;
        if (g_vfx_color_gradient[mid]._time_padding.x < t)
            lo = mid;
        else
            hi = mid;
    }
    const VfxGpuGradientKey a = g_vfx_color_gradient[lo];
    const VfxGpuGradientKey b = g_vfx_color_gradient[hi];
    return lerp(a._color, b._color, (t - a._time_padding.x) / (b._time_padding.x - a._time_padding.x));
}

struct VfxGpuExtendedVSOutput
{
    float4 _position : SV_POSITION;
    float2 _uv : TEXCOORD0;
    float4 _color : COLOR0;
    float _view_depth : TEXCOORD1;
    nointerpolation float _normalized_age : TEXCOORD2;
};

VfxGpuExtendedVSOutput VfxGpuExtendedVertex(uint vertex_index,GpuParticleState particle)
{
    static const float2 kQuadVertices[4] =
    {
        float2(-0.5f, -0.5f), float2(-0.5f, 0.5f), float2(0.5f, 0.5f), float2(0.5f, -0.5f)
    };
    const float age = saturate(particle._age / max(particle._lifetime, 1.0e-20f));
    float3 center = particle._position;
    float3 velocity = particle._velocity;
    float2 size = max(particle._base_size, 0.0f) * (_VfxDrawSizeScale.z * VfxGpuSizeCurve(age));
    if (_VfxDrawLocal != 0u)
    {
        center = mul(_VfxDrawTransform, float4(center, 1.0f)).xyz;
        velocity = mul((float3x3)_VfxDrawTransform, velocity);
        size *= _VfxDrawSizeScale.xy;
    }
    const float2 corner = kQuadVertices[vertex_index];
    const float3 camera_right = normalize(_MatrixV[0].xyz);
    const float3 camera_up = normalize(_MatrixV[1].xyz);
    const float3 camera_forward = normalize(_MatrixV[2].xyz);
    float3 axis_x = camera_right, axis_y = camera_up;
    if (_VfxRendererType == 1u)
    {
        // Same projection, safe normalization and cap as the CPU particle shader.
        const float3 projected_velocity = velocity - camera_forward * dot(velocity, camera_forward);
        const float component_scale = max(max(abs(projected_velocity.x), abs(projected_velocity.y)), abs(projected_velocity.z));
        const float3 scaled_velocity = projected_velocity / max(component_scale, 1.0e-20f);
        const float scaled_length = length(scaled_velocity);
        const float projected_speed = scaled_length * component_scale;
        if (projected_speed > 1.0e-5f)
        {
            axis_y = scaled_velocity / max(scaled_length, 1.0e-20f);
            axis_x = normalize(cross(axis_y, camera_forward));
            size.y += min(projected_speed, 100.0f); // kVfxStretchSeconds=1, kVfxMaxStretchExtension=100
        }
    }
    const float sine = sin(particle._rotation);
    const float cosine = cos(particle._rotation);
    const float2 sized_corner = corner * size;
    const float2 rotated_corner = float2(sized_corner.x * cosine - sized_corner.y * sine,
                                        sized_corner.x * sine + sized_corner.y * cosine);
    const float3 world_position = center + axis_x * rotated_corner.x + axis_y * rotated_corner.y;
    VfxGpuExtendedVSOutput output = (VfxGpuExtendedVSOutput)0;
    output._position = mul(_MatrixVP, float4(world_position, 1.0f));
    output._view_depth = mul(_MatrixV, float4(world_position, 1.0f)).z;
    output._uv = float2(corner.x + 0.5f, 0.5f - corner.y);
    output._color = particle._base_color * VfxGpuColorGradient(age) * _VfxDrawColorScale;
    output._color.a = saturate(output._color.a);
    output._normalized_age = age;
    return output;
}

VfxGpuExtendedVSOutput VfxGpuExtendedVS(uint vertex_index : SV_VertexID,uint instance_index : SV_InstanceID)
{
    return VfxGpuExtendedVertex(vertex_index,g_vfx_state[g_vfx_visible_indices[instance_index]]);
}

VfxGpuExtendedVSOutput VfxGpuSortedVS(uint vertex_index : SV_VertexID,uint instance_index : SV_InstanceID)
{
    return VfxGpuExtendedVertex(vertex_index,g_vfx_state[g_vfx_sorted[instance_index]._slot]);
}

struct VfxGpuMeshInput
{
    float3 _position : POSITION;
    float2 _uv : TEXCOORD0;
};

VfxGpuExtendedVSOutput VfxGpuMeshVertex(VfxGpuMeshInput input,GpuParticleState particle)
{
    const float age=saturate(particle._age/max(particle._lifetime,1.0e-20f));
    float3 center=particle._position;
    float3 velocity=particle._velocity;
    float2 size=max(particle._base_size,0.0f)*(_VfxDrawSizeScale.z*VfxGpuSizeCurve(age));
    if (_VfxDrawLocal!=0u)
    {
        center=mul(_VfxDrawTransform,float4(center,1.0f)).xyz;
        velocity=mul((float3x3)_VfxDrawTransform,velocity);
        size*=_VfxDrawSizeScale.xy;
    }
    // Same x/y/x size mapping, particle spin and authored Euler sequence as CPU mesh output.
    float3 position=input._position*max(_VfxMeshScale.xyz,0.0f)*max(size.xyx,0.0f);
    const float spin_sine=sin(particle._rotation),spin_cosine=cos(particle._rotation);
    position.xy=float2(position.x*spin_cosine-position.y*spin_sine,position.x*spin_sine+position.y*spin_cosine);
    const float3 sine=sin(_VfxMeshRotation.xyz),cosine=cos(_VfxMeshRotation.xyz);
    position.yz=float2(position.y*cosine.x-position.z*sine.x,position.y*sine.x+position.z*cosine.x);
    position.xz=float2(position.x*cosine.y+position.z*sine.y,-position.x*sine.y+position.z*cosine.y);
    position.xy=float2(position.x*cosine.z-position.y*sine.z,position.x*sine.z+position.y*cosine.z);
    if (_VfxMeshAlignment==1u)
    {
        const float component_scale=max(max(abs(velocity.x),abs(velocity.y)),abs(velocity.z));
        const float3 scaled_velocity=velocity/max(component_scale,1.0e-20f);
        const float scaled_length=length(scaled_velocity);
        if (component_scale*scaled_length>1.0e-5f)
        {
            const float3 axis_y=scaled_velocity/max(scaled_length,1.0e-20f);
            const float3 reference=abs(axis_y.z)<0.99f?float3(0,0,1):float3(1,0,0);
            const float3 axis_x=normalize(cross(axis_y,reference));
            const float3 axis_z=cross(axis_x,axis_y);
            position=axis_x*position.x+axis_y*position.y+axis_z*position.z;
        }
    }
    const float3 world_position=center+position;
    VfxGpuExtendedVSOutput output=(VfxGpuExtendedVSOutput)0;
    output._position=mul(_MatrixVP,float4(world_position,1.0f));
    output._view_depth=mul(_MatrixV,float4(world_position,1.0f)).z;
    output._uv=input._uv;
    output._color=particle._base_color*VfxGpuColorGradient(age)*_VfxDrawColorScale;
    output._color.a=saturate(output._color.a);
    output._normalized_age=age;
    return output;
}

VfxGpuExtendedVSOutput VfxGpuMeshVS(VfxGpuMeshInput input,uint instance_index : SV_InstanceID)
{
    return VfxGpuMeshVertex(input,g_vfx_state[g_vfx_visible_indices[instance_index]]);
}

VfxGpuExtendedVSOutput VfxGpuMeshSortedVS(VfxGpuMeshInput input,uint instance_index : SV_InstanceID)
{
    return VfxGpuMeshVertex(input,g_vfx_state[g_vfx_sorted[instance_index]._slot]);
}

// The stateless world-cell producer writes this same particle ABI in anchor-relative
// coordinates. It needs no emitter-pool machinery, curve resources or lifetime VM.
VfxGpuVSOutput VfxGpuWorldCellVS(uint vertex_index : SV_VertexID,uint instance_index : SV_InstanceID)
{
    static const float2 corners[4]={float2(-0.5f,-0.5f),float2(-0.5f,0.5f),float2(0.5f,0.5f),float2(0.5f,-0.5f)};
    const GpuParticleState p=g_vfx_state[g_vfx_visible_indices[instance_index]];
    const float2 corner=corners[vertex_index];
    const float2 sized_corner=corner*max(p._base_size,0.0f);
    const float sine=sin(p._rotation),cosine=cos(p._rotation);
    const float2 rotated_corner=float2(sized_corner.x*cosine-sized_corner.y*sine,sized_corner.x*sine+sized_corner.y*cosine);
    const float3 center=mul(_VfxDrawTransform,float4(p._position,1.0f)).xyz;
    const float3 world_position=center+normalize(_MatrixV[0].xyz)*rotated_corner.x+normalize(_MatrixV[1].xyz)*rotated_corner.y;
    VfxGpuVSOutput output=(VfxGpuVSOutput)0;
    output._position=mul(_MatrixVP,float4(world_position,1.0f));
    output._view_depth=mul(_MatrixV,float4(world_position,1.0f)).z;
    output._uv=float2(corner.x+0.5f,0.5f-corner.y);
    output._color=p._base_color;
    if (_VfxWorldCellRadius>0.0)
    {
        const float d=length(center-_CameraPos.xyz);
        output._color.a*=smoothstep(0.1,0.45,d)*(1.0-smoothstep(0.75*_VfxWorldCellRadius,_VfxWorldCellRadius,d));
        if (output._color.a < 0.001)
            output._position=float4(2.0,2.0,2.0,1.0);
    }
    return output;
}

// Basis columns (right, up, normal); robust matrix->unit quaternion.
float4 SnowBasisQuaternion(float3 right,float3 up,float3 normal)
{
    float3x3 m=transpose(float3x3(right,up,normal));
    float trace=m[0][0]+m[1][1]+m[2][2];
    float4 q;
    if(trace>0.f)
    {
        float s=2.f*sqrt(max(trace+1.f,1e-8f));
        q=float4((m[2][1]-m[1][2])/s,(m[0][2]-m[2][0])/s,(m[1][0]-m[0][1])/s,.25f*s);
    }
    else if(m[0][0]>m[1][1] && m[0][0]>m[2][2])
    {
        float s=2.f*sqrt(max(1.f+m[0][0]-m[1][1]-m[2][2],1e-8f));
        q=float4(.25f*s,(m[0][1]+m[1][0])/s,(m[0][2]+m[2][0])/s,(m[2][1]-m[1][2])/s);
    }
    else if(m[1][1]>m[2][2])
    {
        float s=2.f*sqrt(max(1.f+m[1][1]-m[0][0]-m[2][2],1e-8f));
        q=float4((m[0][1]+m[1][0])/s,.25f*s,(m[1][2]+m[2][1])/s,(m[0][2]-m[2][0])/s);
    }
    else
    {
        float s=2.f*sqrt(max(1.f+m[2][2]-m[0][0]-m[1][1],1e-8f));
        q=float4((m[0][2]+m[2][0])/s,(m[1][2]+m[2][1])/s,.25f*s,(m[1][0]-m[0][1])/s);
    }
    return normalize(q);
}

VfxGpuVSOutput VfxGpuSnowTumblingWorldCellVS(uint vertex_index,uint instance_index)
{
    // Far path exactly matches the original billboard. Size-only LOD has
    // no coupling to the instantaneous projected edge-on thickness.
    const GpuParticleState p=g_vfx_state[g_vfx_visible_indices[instance_index]];
    const float3 center=mul(_VfxDrawTransform,float4(p._position,1.f)).xyz;
    const float4 centerClip=mul(_MatrixVP_NoJitter,float4(center,1.f));
    const float footprint=max(max(p._base_size.x,p._base_size.y),0.f)*.5f*
        max(abs(_MatrixP[0][0])*_ScreenParams.z,abs(_MatrixP[1][1])*_ScreenParams.w)/max(abs(centerClip.w),1e-4f);
    const float weight=smoothstep(2.f,8.f,footprint);
    if(weight<=0.f)
        return VfxGpuWorldCellVS(vertex_index,instance_index);

    static const float2 corners[4]={float2(-.5f,-.5f),float2(-.5f,.5f),float2(.5f,.5f),float2(.5f,-.5f)};
    const float2 corner=corners[vertex_index], sized=corner*max(p._base_size,0.f);
    const float4 worldQ=DecodeSnowOrientation(p);
    const float3 worldOffset=SnowRotate(worldQ,float3(sized,0.f));
    float3 offset=worldOffset;
    if(weight<1.f)
    {
        const float3 right=normalize(_MatrixV[0].xyz),up=normalize(_MatrixV[1].xyz);
        float s,c;sincos(p._rotation,s,c);
        const float2 spin=float2(sized.x*c-sized.y*s,sized.x*s+sized.y*c);
        const float3 billboardOffset=right*spin.x+up*spin.y;
        const float3 billboardR=right*c+up*s;
        const float3 billboardU=up*c-right*s;
        const float4 billboardQ=SnowBasisQuaternion(billboardR,billboardU,normalize(cross(billboardR,billboardU)));
        const float qdot=dot(worldQ,billboardQ);
        const float4 alignedQ=qdot<0.f?-worldQ:worldQ;
        const float4 blendedQ=normalize(lerp(billboardQ,alignedQ,weight));
        const float3 rotationOffset=SnowRotate(blendedQ,float3(sized,0.f));
        // Nlerp preserves quad edge lengths in the normal case. At relative
        // 180 degrees the hemisphere sign changes; smoothly shut off that
        // branch and use the continuous geometric morph (C1 at qdot=0).
        // No alpha/size gain. Fully near/far endpoints remain exact.
        const float3 continuousOffset=lerp(billboardOffset,worldOffset,weight);
        const float validHemisphere=smoothstep(0.f,.1f,abs(qdot));
        offset=lerp(continuousOffset,rotationOffset,validHemisphere);
    }
    const float3 world_position=center+offset;
    VfxGpuVSOutput output=(VfxGpuVSOutput)0;
    output._position=mul(_MatrixVP,float4(world_position,1.f));
    output._view_depth=mul(_MatrixV,float4(world_position,1.f)).z;
    output._uv=float2(corner.x+.5f,.5f-corner.y);
    output._color=p._base_color;
    if(_VfxWorldCellRadius>0.f)
    {
        const float distance_m=length(center-_CameraPos.xyz);
        output._color.a*=smoothstep(.1f,.45f,distance_m)*(1.f-smoothstep(.75f*_VfxWorldCellRadius,_VfxWorldCellRadius,distance_m));
        if(output._color.a<.001f)output._position=float4(2.f,2.f,2.f,1.f);
    }
    return output;
}

float2 VfxGpuExtendedUv(float2 uv, float normalized_age)
{
    if (_VfxRendererType != 2u)
        return uv;
    const uint columns = max(_VfxColumns, 1u);
    const uint rows = max(_VfxRows, 1u);
    const uint frame_count = columns * rows;
    const uint frame = min((uint)floor(saturate(normalized_age) * frame_count), frame_count - 1u);
    const uint2 cell = uint2(frame % columns, frame / columns);
    uint texture_width, texture_height;
    _MainTex.GetDimensions(texture_width, texture_height);
    const float2 texture_size = max(float2(texture_width, texture_height), 1.0f);
    const float2 cell_size = max(texture_size / float2(columns, rows), 1.0f);
    const float2 pixel_in_cell = clamp(uv * cell_size, 0.5f, max(cell_size - 0.5f, 0.5f));
    return (float2(cell) * cell_size + pixel_in_cell) / texture_size;
}

float4 VfxGpuExtendedPS(VfxGpuExtendedVSOutput input) : SV_TARGET
{
    const float2 uv = VfxGpuExtendedUv(input._uv, input._normalized_age);
    const float4 texel = SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, uv, 0.0f);
    VfxGpuVSOutput fade_input = (VfxGpuVSOutput)0;
    fade_input._position = input._position;
    fade_input._view_depth = input._view_depth;
    const float alpha = saturate(texel.a * input._color.a * VfxGpuSoftFade(fade_input));
    float3 rgb = texel.rgb * input._color.rgb * GetPreExposure();
    if (_VfxBlendMode == 2u)
        rgb *= alpha;
    return float4(rgb, alpha);
}

// Only premultiplied material passes may explicitly opt in to shared medium.
// No medium lookup is executed by the ordinary, sorted, mesh, or world-cell passes.
float4 VfxGpuMediumPS(VfxGpuExtendedVSOutput input) : SV_TARGET
{
    const float2 uv=VfxGpuExtendedUv(input._uv,input._normalized_age);
    const float4 texel=SAMPLE_TEXTURE2D_LOD(_MainTex,g_LinearClampSampler,uv,0.0f);
    VfxGpuVSOutput fade_input=(VfxGpuVSOutput)0;
    fade_input._position=input._position;
    fade_input._view_depth=input._view_depth;
    const float alpha=saturate(texel.a*input._color.a*VfxGpuSoftFade(fade_input));
    const float3 premul=texel.rgb*input._color.rgb*GetPreExposure()*alpha;
    const float3 rgb=ApplyVolumetricFogPremultiplied(premul,alpha,input._position.xy*_ScreenParams.xy,input._view_depth);
    return float4(rgb,alpha);
}

float4 VfxGpuWorldCellMediumPS(VfxGpuVSOutput input) : SV_TARGET
{
    const float4 texel=SAMPLE_TEXTURE2D_LOD(_MainTex,g_LinearClampSampler,input._uv,0.0f);
    const float alpha=saturate(texel.a*input._color.a*VfxGpuSoftFade(input));
    const float3 premul=texel.rgb*input._color.rgb*GetPreExposure()*alpha;
    const float3 rgb=ApplyVolumetricFogPremultiplied(premul,alpha,input._position.xy*_ScreenParams.xy,input._view_depth);
    return float4(rgb,alpha);
}

// Snow-only stable style selection; identity is the world-cell slot's hash.
struct VfxGpuSnowAtlasOutput
{
    float4 _position : SV_POSITION;
    float2 _uv : TEXCOORD0;
    float4 _color : COLOR0;
    float _view_depth : TEXCOORD1;
    nointerpolation uint _frame : TEXCOORD2;
};
uint SnowAtlasStyle(uint seed)
{
    uint h=seed^0xA511E9B3u;
    h^=h>>16; h*=0x7feb352du;
    h^=h>>15; h*=0x846ca68bu;
    h^=h>>16;
    return h&15u;
}
VfxGpuSnowAtlasOutput SnowAtlasVertex(VfxGpuVSOutput base,uint instance_index)
{
    VfxGpuSnowAtlasOutput o;
    o._position=base._position; o._uv=base._uv;
    o._color=base._color; o._view_depth=base._view_depth;
    o._frame=SnowAtlasStyle(g_vfx_state[g_vfx_visible_indices[instance_index]]._seed);
    return o;
}
VfxGpuSnowAtlasOutput VfxGpuSnowAtlasVS(uint vertex_index:SV_VertexID,uint instance_index:SV_InstanceID)
{
    return SnowAtlasVertex(VfxGpuWorldCellVS(vertex_index,instance_index),instance_index);
}
VfxGpuSnowAtlasOutput VfxGpuSnowTumbleAtlasVS(uint vertex_index : SV_VertexID,uint instance_index : SV_InstanceID)
{
    return SnowAtlasVertex(VfxGpuSnowTumblingWorldCellVS(vertex_index,instance_index),instance_index);
}
float2 SnowAtlasUV(float2 uv,uint frame,uint level)
{
    const float inset=0.5/float(256u>>level);
    return (float2(frame&3u,frame>>2)+clamp(uv,inset,1.0-inset))*0.25;
}
float4 SnowAtlasSample(float2 uv,uint frame)
{
    // Footprint in one 256-square style; two integer-level samples avoid
    // coarser-level cross-tile filtering, including the final 1x1 per style.
    const float rho=max(length(ddx(uv)*256.0),length(ddy(uv)*256.0));
    const float lod=clamp(log2(max(rho,1.0e-6)),0.0,8.0);
    const uint lo=(uint)floor(lod),hi=min(lo+1u,8u);
    return lerp(_MainTex.SampleLevel(g_LinearClampSampler,SnowAtlasUV(uv,frame,lo),float(lo)),
                _MainTex.SampleLevel(g_LinearClampSampler,SnowAtlasUV(uv,frame,hi),float(hi)),frac(lod));
}
float SnowAtlasAlpha(VfxGpuSnowAtlasOutput input,float a)
{
    VfxGpuVSOutput fade=(VfxGpuVSOutput)0;
    fade._position=input._position; fade._view_depth=input._view_depth;
    return saturate(a*input._color.a*VfxGpuSoftFade(fade));
}
float4 VfxGpuSnowAtlasPS(VfxGpuSnowAtlasOutput input):SV_TARGET
{
    const float4 t=SnowAtlasSample(input._uv,input._frame);
    const float a=SnowAtlasAlpha(input,t.a);
    return float4(t.rgb*input._color.rgb*GetPreExposure()*a,a);
}
float4 VfxGpuSnowAtlasMediumPS(VfxGpuSnowAtlasOutput input):SV_TARGET
{
    const float4 t=SnowAtlasSample(input._uv,input._frame);
    const float a=SnowAtlasAlpha(input,t.a);
    const float3 premul=t.rgb*input._color.rgb*GetPreExposure()*a;
    return float4(ApplyVolumetricFogPremultiplied(premul,a,input._position.xy*_ScreenParams.xy,input._view_depth),a);
}

// Independent snow-only incident scattering. Phase is an energy-normalized
// approximation, not a fit to absolute measured snow crystal optics.
#include "punctual_lighting.hlsli"
#include "spherical_harmonics.hlsli"
Texture2DArray<float> _SnowDirectionalShadow : register(t4, space13);
Texture2DArray<float> _SnowSpotShadow : register(t5, space13);
TextureCubeArray<float> _SnowPointShadow : register(t6, space13);
StructuredBuffer<float4> _SnowEnvironmentSH : register(t7, space13);

#define _VfxSnowLightingFlags ((uint)_VfxGpuPadding) // reserved scalar used only by lit snow entry points
static const float kSnowAlbedo = .85f;
float SnowHG(float mu, float anisotropy)
{
    const float d=max(1.f+anisotropy*anisotropy-2.f*anisotropy*clamp(mu,-1.f,1.f),1e-5f);
    return (1.f-anisotropy*anisotropy)/(4.f*PI*d*sqrt(d));
}
float SnowIncidentPhase(float mu)
{
    return .85f*SnowHG(mu,.7f)+.15f*SnowHG(mu,-.35f);
}
float SnowShadowDepth(float depth,float bias)
{
#if defined(_REVERSED_Z)
    return min(depth+max(bias,0.f),1.f);
#else
    return max(depth-max(bias,0.f),0.f);
#endif
}
float SnowShadowVisibility(float comparison)
{
#if defined(_REVERSED_Z)
    return 1.f-comparison;
#else
    return comparison;
#endif
}
float SnowDirectionalVisibility(ShaderDirectionalAndPointLightData light,float3 center)
{
    if(light._shadowmap_index<0) return 1.f;
    if((_VfxSnowLightingFlags&1u)==0u) return 0.f;
    const int count=(int)_DirectionalShadowParams.x;
    [loop] for(int i=0;i<count;i++)
    {
        float3 delta=center-_DirectionalShadowSplit[i].xyz;
        if(dot(delta,delta)>_DirectionalShadowSplit[i].w) continue;
        const float4 clip=mul(_DirectionalShadowMatrix[i],float4(center,1.f));
        if(clip.w<=0.f || any(abs(clip.xy)>clip.w) || clip.z<0.f || clip.z>clip.w)continue;
        const float3 ndc=clip.xyz/clip.w;
        const float2 uv=ndc.xy*float2(.5f,-.5f)+.5f;
        // Shadow bias refers to actual depth, not a fabricated quad normal.
        return SnowShadowVisibility(_SnowDirectionalShadow.SampleCmpLevelZero(g_ShadowSampler,
            float3(uv,i),SnowShadowDepth(ndc.z,light._constant_bias)));
    }
    // This bounded local effect omits contributions outside the known CSM coverage.
    return 0.f;
}
float SnowPointVisibility(ShaderDirectionalAndPointLightData light,float3 travel,float distance_m)
{
    if(light._shadowmap_index<0) return 1.f;
    if((_VfxSnowLightingFlags&4u)==0u || distance_m>light._ShadowDistance || light._ShadowDistance<=.01f)return 0.f;
    float depth=saturate((distance_m-.01f)/(light._ShadowDistance-.01f));
#if defined(_REVERSED_Z)
    depth=1.f-depth;
#endif
    return SnowShadowVisibility(_SnowPointShadow.SampleCmpLevelZero(g_ShadowSampler,
        float4(travel,(float)light._shadowmap_index),SnowShadowDepth(depth,light._constant_bias)));
}
float SnowSpotVisibility(ShaderSpotlLightData light,float3 center)
{
    if(light._shadowmap_index<0) return 1.f;
    if((_VfxSnowLightingFlags&2u)==0u) return 0.f;
    float4 clip=mul(light._shadow_matrix,float4(center,1.f));
    if(clip.w<=1e-5f || any(abs(clip.xy)>clip.w) || clip.z<0.f || clip.z>clip.w) return 0.f;
    float3 ndc=clip.xyz/clip.w;
    float2 uv=ndc.xy*float2(.5f,-.5f)+.5f;
    return SnowShadowVisibility(_SnowSpotShadow.SampleCmpLevelZero(g_ShadowSampler,
        float3(uv,(float)light._shadowmap_index),SnowShadowDepth(ndc.z,light._constant_bias)));
}
float SnowLocalLightTransmission(float3 origin,float3 travel,float distance_m)
{
    if(!HybridHeightFogEnabled())return 1.f;
    float tau=HeightFogSegmentTau(origin,travel,0.f,distance_m);
    return exp(-min(max(tau,0.f),80.f));
}
float SnowSunTransmission(float3 center,float3 toward_sun)
{
    // AtmosphereLUT covers the atmosphere proper (not authored height fog).
    float transmission=1.f;
    if(HybridHeightFogEnabled() && !HeightFogUsesPlanetAltitude())
    {
        // Bound planar upper half-space integral; horizontal/downward rays of
        // an infinite planar medium cannot be given infinite unattenuated light.
        float tau=0.f;
        float sigma0=HeightFogSigmaLayerAtHeight(center.y,_HeightFogLayer0);
        float sigma1=HeightFogSigmaLayerAtHeight(center.y,_HeightFogLayer1);
        if(_HeightFogLayer0.x>0.f && sigma0>0.f)
            tau+=toward_sun.y>1e-5f && _HeightFogLayer0.z>0.f ? sigma0/(toward_sun.y*_HeightFogLayer0.z) : 80.f;
        if(_HeightFogLayer1.x>0.f && sigma1>0.f)
            tau+=toward_sun.y>1e-5f && _HeightFogLayer1.z>0.f ? sigma1/(toward_sun.y*_HeightFogLayer1.z) : 80.f;
        transmission=exp(-min(max(tau,0.f),80.f));
    }
    // Planet-altitude authored medium to sun is not solved by this local snowfall model.
    return transmission;
}
float3 SnowEnvironmentRadiance(float3 view_dir)
{
    if((_VfxSnowLightingFlags&8u)==0u || (_RenderFeatureFlags&kRenderFeatureEnvironmentIbl)==0u) return 0.f.xxx;
    // Environment texture directions point toward incident light (opposite travel).
    // The SH input was already convolved by diffuse cosine; undo each nonzero
    // band and convolve with normalized double HG via its Legendre moments.
    float s,c;sincos(g_EnvironmentRotation,s,c);
    float3 direction=-float3(c*view_dir.x-s*view_dir.z,view_dir.y,s*view_dir.x+c*view_dir.z);
    float basis[9];EvaluateSHBasis9(direction,basis);
    float3 r=_SnowEnvironmentSH[0].rgb*(basis[0]/PI);
    const float moment1=.85f*.7f+.15f*(-.35f);
    const float moment2=.85f*.7f*.7f+.15f*.35f*.35f;
    [unroll]for(uint i=1u;i<4u;i++)
        r+=_SnowEnvironmentSH[i].rgb*(basis[i]*moment1/(2.f*PI/3.f));
    [unroll]for(uint i=4u;i<9u;i++)
        r+=_SnowEnvironmentSH[i].rgb*(basis[i]*moment2/(PI/4.f));
    // SH truncation can ring below zero. No invented local visibility here;
    // this is the actual scene-global environment term with IBL on/off honored.
    return max(r,0.f.xxx)*max(g_EnvironmentIntensity,0.f);
}
float3 SnowIncidentRadiance(float3 center)
{
    float3 view_dir=_CameraPos.xyz-center;
    view_dir*=rsqrt(max(dot(view_dir,view_dir),1e-8f));
    float3 L=0.f.xxx;
    const uint nDir=min((uint)_ActiveLightCount.x,(uint)kMaxDirectionalLight);
    [loop]for(uint i=0u;i<nDir;i++)
    {
        const ShaderDirectionalAndPointLightData light=_DirectionalLights[i];
        if(!any(light._LightColor>0.f)) continue;
        float3 travel=light._LightPosOrDir;
        float len2=dot(travel,travel);if(len2<=1e-8f)continue;
        travel*=rsqrt(len2);
        float shadow=SnowDirectionalVisibility(light,center);if(shadow<=0.f)continue;
        float3 incident=max(light._LightColor,0.f.xxx);
        // Only the designated atmospheric sun receives spectral transmission.
        if(i+1u==nDir && (_VfxSnowLightingFlags&16u)!=0u)
            incident*=AtmosphereIncidentSunTransmission(center,-travel);
        L+=incident*shadow*SnowSunTransmission(center,-travel)*SnowIncidentPhase(dot(travel,view_dir));
    }
    [loop]for(uint i=0u;i<min((uint)_ActiveLightCount.y,(uint)kMaxPointLight);i++)
    {
        const ShaderDirectionalAndPointLightData light=_PointLights[i];
        const float3 delta=center-light._LightPosOrDir;
        const float d2=dot(delta,delta);
        if(d2<=1e-8f || (_PointIES[i]._texture_plus_one==0u && !any(light._LightColor>0.f)) || (light._LightParam0>0.f && d2>=light._LightParam0*light._LightParam0))continue;
        const float d=sqrt(d2);const float3 travel=delta/d;
        const float shadow=SnowPointVisibility(light,travel,d);if(shadow<=0.f)continue;
        L+=max(GetPointAngularRadiance(i,travel,light._LightColor),0.f.xxx)*GetDistanceAtt(d,light._LightParam0,light._LightParam1)*shadow*
            SnowLocalLightTransmission(light._LightPosOrDir,travel,d)*SnowIncidentPhase(dot(travel,view_dir));
    }
    [loop]for(uint i=0u;i<min((uint)_ActiveLightCount.z,(uint)kMaxSpotLight);i++)
    {
        const ShaderSpotlLightData light=_SpotLights[i];
        const float3 delta=center-light._LightPos;
        const float d2=dot(delta,delta);
        if(d2<=1e-8f || (_SpotIES[i]._texture_plus_one==0u && !any(light._LightColor>0.f)) || (light._Rdius>0.f && d2>=light._Rdius*light._Rdius))continue;
        const float d=sqrt(d2);const float3 travel=delta/d;
        const float3 angular_radiance=GetSpotAngularRadiance(i,travel,light);
        if(!any(angular_radiance>0.f.xxx))continue;
        const float shadow=SnowSpotVisibility(light,center);if(shadow<=0.f)continue;
        L+=max(angular_radiance,0.f.xxx)*GetDistanceAtt(d,light._Rdius)*shadow*
            SnowLocalLightTransmission(light._LightPos,travel,d)*SnowIncidentPhase(dot(travel,view_dir));
    }
    L+=SnowEnvironmentRadiance(view_dir);
    return all(isfinite(L))?max(L,0.f.xxx)*kSnowAlbedo:0.f.xxx;
}
VfxGpuSnowAtlasOutput SnowLitAtlasVertex(VfxGpuVSOutput base,uint instance_index)
{
    VfxGpuSnowAtlasOutput output=SnowAtlasVertex(base,instance_index);
    if(output._color.a<.001f) return output;
    const GpuParticleState p=g_vfx_state[g_vfx_visible_indices[instance_index]];
    const float3 center=mul(_VfxDrawTransform,float4(p._position,1.f)).xyz;
    // Center-based shading preserves authored geometry, stable atlas/opacity and
    // both billboards and true 3D quads without reorienting the flakes.
    const float4 clip=mul(_MatrixVP_NoJitter,float4(center,1.f));
    if(clip.w<=1e-5f || any(abs(clip.xy)>clip.w*1.1f))output._color.rgb=0.f.xxx;
    else output._color.rgb=SnowIncidentRadiance(center);
    return output;
}
VfxGpuSnowAtlasOutput VfxGpuSnowLitAtlasVS(uint vertex_index:SV_VertexID,uint instance_index:SV_InstanceID)
{
    return SnowLitAtlasVertex(VfxGpuWorldCellVS(vertex_index,instance_index),instance_index);
}
VfxGpuSnowAtlasOutput VfxGpuSnowTumbleLitAtlasVS(uint vertex_index:SV_VertexID,uint instance_index:SV_InstanceID)
{
    return SnowLitAtlasVertex(VfxGpuSnowTumblingWorldCellVS(vertex_index,instance_index),instance_index);
}
float4 VfxGpuSnowLitAtlasMediumPS(VfxGpuSnowAtlasOutput input):SV_TARGET
{
    const float4 texel=SnowAtlasSample(input._uv,input._frame);
    const float opacity=SnowAtlasAlpha(input,texel.a);
    float3 L,T;QueryViewMedium(input._position.xy*_ScreenParams.xy,input._view_depth,L,T);
    // QueryViewMedium returns unexposed L; both terms receive camera exposure,
    // matching the existing fog composite target contract.
    return float4((texel.rgb*input._color.rgb*T+L)*opacity*GetPreExposure(),opacity);
}
