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
//Properties
//{
//  _MainTex("MainTex",Texture2D) = white
//}
//info end

#include "common.hlsli"
#include "Compute/vfx_gpu_interop.hlsli"
#include "volumetric_fog_common.hlsli"

PerMaterialCBufferBegin
    float _VfxSoftDistance;
    uint _VfxBlendMode;
    float2 _VfxGpuPadding;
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
