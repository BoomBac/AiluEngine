//info begin
//pass begin::
//name: vfx_alpha
//vert: VfxParticleVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_additive
//vert: VfxParticleVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_premul
//vert: VfxParticleVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_mesh_alpha
//vert: VfxMeshVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_mesh_additive
//vert: VfxMeshVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_mesh_premul
//vert: VfxMeshVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_trail_alpha
//vert: VfxTrailVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,OneMinusSrc,One,OneMinusSrc
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_trail_additive
//vert: VfxTrailVS
//pixel: VfxParticlePS
//Cull: Off
//Queue: Transparent
//Blend: Src,One,One,One
//ZWrite: Off
//ZTest: LEqual
//pass end::
//pass begin::
//name: vfx_trail_premul
//vert: VfxTrailVS
//pixel: VfxParticlePS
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

PerMaterialCBufferBegin
    uint _VfxBaseInstance;
    uint _VfxRendererType;
    uint _VfxColumns;
    uint _VfxRows;
    float _VfxSoftDistance;
    uint _VfxBlendMode;
    float2 _VfxPadding;
    float4 _VfxMeshScale;
    float4 _VfxMeshRotation;
    uint _VfxMeshAlignment;
    float3 _VfxMeshPadding;
PerMaterialCBufferEnd

struct VfxInstanceData
{
    float4 _position_rotation;
    float4 _velocity_age;
    float4 _size_stretch;
    float4 _color;
};

StructuredBuffer<VfxInstanceData> g_vfx_instances : register(t10);
TEXTURE2D(_MainTex)
TEXTURE2D(_VfxSceneDepth)

struct VfxParticleVSOutput
{
    float4 _position : SV_POSITION;
    float2 _uv : TEXCOORD0;
    float4 _color : COLOR0;
    float _view_depth : TEXCOORD1;
    nointerpolation float _normalized_age : TEXCOORD2;
    nointerpolation float3 _world_velocity : TEXCOORD3;
};

VfxParticleVSOutput VfxParticleVS(uint vertex_index : SV_VertexID, uint instance_index : SV_InstanceID)
{
    static const float2 kQuadVertices[6] =
    {
        float2(-0.5f, -0.5f), float2(-0.5f, 0.5f), float2(0.5f, 0.5f),
        float2(-0.5f, -0.5f), float2(0.5f, 0.5f), float2(0.5f, -0.5f)
    };

    VfxParticleVSOutput output = (VfxParticleVSOutput)0;
    const VfxInstanceData particle = g_vfx_instances[instance_index + _VfxBaseInstance];
    const float3 center = particle._position_rotation.xyz;
    const float3 velocity = particle._velocity_age.xyz;
    const float2 corner = kQuadVertices[vertex_index];

    // MatrixV transforms world-space column vectors. Its first two rows are the view's world-space right/up basis.
    const float3 camera_right = normalize(_MatrixV[0].xyz);
    const float3 camera_up = normalize(_MatrixV[1].xyz);
    const float3 camera_forward = normalize(_MatrixV[2].xyz);
    float3 axis_x = camera_right;
    float3 axis_y = camera_up;
    float longitudinal_size = max(particle._size_stretch.y, 0.0f);

    if (_VfxRendererType == 1u)
    {
        const float3 projected_velocity = velocity - camera_forward * dot(velocity, camera_forward);
        const float component_scale = max(max(abs(projected_velocity.x), abs(projected_velocity.y)), abs(projected_velocity.z));
        const float3 scaled_velocity = projected_velocity / max(component_scale, 1.0e-20f);
        const float scaled_length = length(scaled_velocity);
        const float projected_speed = scaled_length * component_scale;
        if (projected_speed > 1.0e-5f)
        {
            axis_y = scaled_velocity / max(scaled_length, 1.0e-20f);
            axis_x = normalize(cross(axis_y, camera_forward));
            longitudinal_size += min(projected_speed * max(particle._size_stretch.z, 0.0f),
                                     max(particle._size_stretch.w, 0.0f));
        }
    }

    const float rotation = particle._position_rotation.w;
    const float sine = sin(rotation);
    const float cosine = cos(rotation);
    const float2 sized_corner = corner * float2(max(particle._size_stretch.x, 0.0f), longitudinal_size);
    const float2 rotated_corner = float2(sized_corner.x * cosine - sized_corner.y * sine,
                                         sized_corner.x * sine + sized_corner.y * cosine);
    const float3 world_position = center + axis_x * rotated_corner.x + axis_y * rotated_corner.y;

    output._position = mul(_MatrixVP, float4(world_position, 1.0f));
    output._view_depth = mul(_MatrixV, float4(world_position, 1.0f)).z;
    output._uv = float2(corner.x + 0.5f, 0.5f - corner.y);
    output._color = particle._color;
    output._normalized_age = saturate(particle._velocity_age.w);
    output._world_velocity = velocity;
    return output;
}

struct VfxMeshVSInput
{
    float3 _position : POSITION;
    float2 _uv : TEXCOORD0;
};

VfxParticleVSOutput VfxMeshVS(VfxMeshVSInput input, uint instance_index : SV_InstanceID)
{
    VfxParticleVSOutput output = (VfxParticleVSOutput)0;
    const VfxInstanceData particle = g_vfx_instances[instance_index + _VfxBaseInstance];
    float3 position = input._position * max(_VfxMeshScale.xyz, 0.0f) * max(particle._size_stretch.xyx, 0.0f);
    const float spin_sine = sin(particle._position_rotation.w);
    const float spin_cosine = cos(particle._position_rotation.w);
    position.xy = float2(position.x * spin_cosine - position.y * spin_sine, position.x * spin_sine + position.y * spin_cosine);
    const float3 sine = sin(_VfxMeshRotation.xyz);
    const float3 cosine = cos(_VfxMeshRotation.xyz);
    position.yz = float2(position.y * cosine.x - position.z * sine.x, position.y * sine.x + position.z * cosine.x);
    position.xz = float2(position.x * cosine.y + position.z * sine.y, -position.x * sine.y + position.z * cosine.y);
    position.xy = float2(position.x * cosine.z - position.y * sine.z, position.x * sine.z + position.y * cosine.z);
    if (_VfxMeshAlignment == 1u)
    {
        const float3 velocity = particle._velocity_age.xyz;
        const float component_scale = max(max(abs(velocity.x), abs(velocity.y)), abs(velocity.z));
        const float3 scaled_velocity = velocity / max(component_scale, 1.0e-20f);
        const float scaled_length = length(scaled_velocity);
        if (component_scale * scaled_length > 1.0e-5f)
        {
            const float3 axis_y = scaled_velocity / max(scaled_length, 1.0e-20f);
            const float3 reference = abs(axis_y.z) < 0.99f ? float3(0,0,1) : float3(1,0,0);
            const float3 axis_x = normalize(cross(axis_y, reference));
            const float3 axis_z = cross(axis_x, axis_y);
            position = axis_x * position.x + axis_y * position.y + axis_z * position.z;
        }
    }
    const float3 world_position = particle._position_rotation.xyz + position;
    output._position = mul(_MatrixVP, float4(world_position, 1.0f));
    output._view_depth = mul(_MatrixV, float4(world_position, 1.0f)).z;
    output._uv = input._uv;
    output._color = particle._color;
    output._normalized_age = saturate(particle._velocity_age.w);
    output._world_velocity = particle._velocity_age.xyz;
    return output;
}

struct VfxTrailVSInput
{
    float3 _position : POSITION;
    float2 _uv : TEXCOORD0;
    float4 _color : COLOR0;
    float _normalized_age : TEXCOORD1;
};

VfxParticleVSOutput VfxTrailVS(VfxTrailVSInput input)
{
    VfxParticleVSOutput output = (VfxParticleVSOutput)0;
    output._position = mul(_MatrixVP, float4(input._position, 1.0f));
    output._view_depth = mul(_MatrixV, float4(input._position, 1.0f)).z;
    output._uv = input._uv;
    output._color = input._color;
    output._normalized_age = input._normalized_age;
    return output;
}

float2 GetParticleUv(float2 uv, float normalized_age)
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

float GetSoftParticleFade(VfxParticleVSOutput input)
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

float4 VfxParticlePS(VfxParticleVSOutput input) : SV_TARGET
{
    const float2 uv = GetParticleUv(input._uv, input._normalized_age);
    const float4 texel = _VfxRendererType == 4u ? SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearWrapSampler, uv, 0.0f) :
                                                SAMPLE_TEXTURE2D_LOD(_MainTex, g_LinearClampSampler, uv, 0.0f);
    const float alpha = saturate(texel.a * input._color.a * GetSoftParticleFade(input));
    float3 rgb = texel.rgb * input._color.rgb * GetPreExposure();
    if (_VfxBlendMode == 2u)
        rgb *= alpha;
    return float4(rgb, alpha);
}
