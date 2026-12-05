//info begin
//pass begin::
//name: TerrainGBuffer
//vert: TerrainVS
//pixel: TerrainGBufferPS
//Cull: Back
//Queue: Opaque
//ZWrite: On
//Stencil: {Ref:1,Comp:Always,Pass:Replace}
//pass end::
//pass begin::
//name: TerrainShadowCaster
//vert: TerrainShadowVS
//pixel: TerrainShadowPS
//Cull: Back
//Queue: Opaque
//ZWrite: On
//pass end::
//pass begin::
//name: TerrainMotionVector
//vert: TerrainVS
//pixel: TerrainMotionPS
//Cull: Back
//ZTest: LEqual
//ZWrite: Off
//pass end::
//pass begin::
//name: TerrainPicking
//vert: TerrainPickVS
//pixel: TerrainPickPS
//Cull: Back
//ZWrite: On
//pass end::
//pass begin::
//name: TerrainSelectionFront
//vert: TerrainPickVS
//pixel: TerrainSelectionFrontPS
//Cull: Back
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: TerrainSelectionOccluded
//vert: TerrainPickVS
//pixel: TerrainSelectionOccludedPS
//Cull: Back
//ZTest: Greater
//ZWrite: Off
//ColorMask: GBA
//pass end::
//pass begin::
//name: TerrainWireframe
//vert: TerrainVS
//pixel: TerrainWireframePS
//Cull: Back
//Fill: Wireframe
//ZTest: LEqual
//ZWrite: Off
//pass end::
//info end

#include "common.hlsli"
#include "pixel_packing.hlsli"
#include "spherical_harmonics.hlsli"

Texture2D<float> _TerrainHeight : register(t0);
Texture2D<float4> _TerrainWeights : register(t1);
Texture2D _TerrainAlbedo0 : register(t2);
Texture2D _TerrainNormal0 : register(t3);
Texture2D _TerrainMask0 : register(t4);
Texture2D _TerrainAlbedo1 : register(t5);
Texture2D _TerrainNormal1 : register(t6);
Texture2D _TerrainMask1 : register(t7);
Texture2D _TerrainAlbedo2 : register(t8);
Texture2D _TerrainNormal2 : register(t9);
Texture2D _TerrainMask2 : register(t10);
Texture2D _TerrainAlbedo3 : register(t11);
Texture2D _TerrainNormal3 : register(t12);
Texture2D _TerrainMask3 : register(t13);
StructuredBuffer<uint4> _TerrainPatches : register(t14);
StructuredBuffer<float4> g_environment_sh : register(t18);

PerMaterialCBufferBegin
    float4x4 _TerrainViewProjection;
    float4x4 _TerrainNoJitterVP;
    float4x4 _TerrainPreviousVP;
    float4 _TerrainTranslation;
    float4 _TerrainPreviousTranslation;
    float4 _TerrainSize; // X/Z meters, sample spacing X/Z.
    float4 _TerrainResolution;
    float4 _TerrainShadowCamera;
    float4 _TerrainLayer0;
    float4 _TerrainLayer1;
    float4 _TerrainLayer2;
    float4 _TerrainLayer3;
    uint _TerrainEntity;
    uint _TerrainLayerCount;
    uint _TerrainPointShadow;
    uint _TerrainShadowPancake;
    uint _TerrainMotionValid;
    float _TerrainShadowNear;
    uint _TerrainHasAlbedo0;
    uint _TerrainHasNormal0;
    uint _TerrainHasMask0;
    uint _TerrainHasAlbedo1;
    uint _TerrainHasNormal1;
    uint _TerrainHasMask1;
    uint _TerrainHasAlbedo2;
    uint _TerrainHasNormal2;
    uint _TerrainHasMask2;
    uint _TerrainHasAlbedo3;
    uint _TerrainHasNormal3;
    uint _TerrainHasMask3;
PerMaterialCBufferEnd

struct TerrainVertex
{
    float4 position : SV_POSITION;
    float3 local_position : TEXCOORD0;
    float3 world_position : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float4 current_clip : TEXCOORD3;
    float4 previous_clip : TEXCOORD4;
    nointerpolation uint patch_lod : TEXCOORD5;
};

float HeightAt(int2 sample_coordinate)
{
    const int2 last = int2(_TerrainResolution.xy) - 1;
    return _TerrainHeight.Load(int3(clamp(sample_coordinate, int2(0, 0), last), 0));
}

float3 TerrainPosition(uint vertex_id, uint instance_id)
{
    // One fixed logical grid is shared by every patch/view/pass. Each cell uses the canonical h00--h11 diagonal.
    static const uint2 corners[6] = {uint2(0, 0), uint2(0, 1), uint2(1, 1), uint2(0, 0), uint2(1, 1), uint2(1, 0)};
    const uint cell_index = vertex_id / 6;
    const uint2 grid = uint2(cell_index % 16, cell_index / 16) + corners[vertex_id % 6];
    const uint4 patch = _TerrainPatches[instance_id];
    const uint stride = 1u << patch.z;
    const int2 coordinate = int2(patch.xy + grid * stride);
    float height = HeightAt(coordinate);
    // A fine edge meeting a coarser neighbor samples that exact coarse edge's line; corners remain unchanged.
    if ((grid.y & 1u) != 0u && ((grid.x == 0u && (patch.w & 1u) != 0u) || (grid.x == 16u && (patch.w & 2u) != 0u)))
        height = 0.5f * (HeightAt(coordinate + int2(0, stride)) + HeightAt(coordinate - int2(0, stride)));
    if ((grid.x & 1u) != 0u && ((grid.y == 0u && (patch.w & 4u) != 0u) || (grid.y == 16u && (patch.w & 8u) != 0u)))
        height = 0.5f * (HeightAt(coordinate + int2(stride, 0)) + HeightAt(coordinate - int2(stride, 0)));
    return float3(coordinate.x * _TerrainSize.z, height, coordinate.y * _TerrainSize.w);
}

float3 TerrainSmoothNormal(float2 local_xz)
{
    const int2 coordinate = int2(round(local_xz / _TerrainSize.zw));
    const int2 last = int2(_TerrainResolution.xy) - 1;
    const int2 low = max(coordinate - 1, 0);
    const int2 high = min(coordinate + 1, last);
    const float dx = (HeightAt(int2(high.x, coordinate.y)) - HeightAt(int2(low.x, coordinate.y))) / ((high.x - low.x) * _TerrainSize.z);
    const float dz = (HeightAt(int2(coordinate.x, high.y)) - HeightAt(int2(coordinate.x, low.y))) / ((high.y - low.y) * _TerrainSize.w);
    return normalize(float3(-dx, 1.0f, -dz));
}

TerrainVertex TerrainVS(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID)
{
    TerrainVertex output;
    output.local_position = TerrainPosition(vertex_id, instance_id);
    output.world_position = output.local_position + _TerrainTranslation.xyz;
    output.position = mul(_TerrainViewProjection, float4(output.world_position, 1.0f));
    output.normal = TerrainSmoothNormal(output.local_position.xz);
    output.current_clip = mul(_TerrainNoJitterVP, float4(output.world_position, 1.0f));
    output.previous_clip = mul(_TerrainPreviousVP, float4(output.local_position + _TerrainPreviousTranslation.xyz, 1.0f));
    output.patch_lod = _TerrainPatches[instance_id].z;
    return output;
}

TerrainVertex TerrainPickVS(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID)
{
    TerrainVertex output = TerrainVS(vertex_id, instance_id);
    output.position = output.current_clip; // Existing Editor pick attachments use stable, non-jittered geometry.
    return output;
}

TerrainVertex TerrainShadowVS(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID)
{
    TerrainVertex output = TerrainVS(vertex_id, instance_id);
    if (_TerrainShadowPancake != 0u)
    {
#if defined(_REVERSED_Z)
        output.position.z = min(output.position.z, output.position.w);
#else
        output.position.z = max(output.position.z, 0.0f);
#endif
    }
    return output;
}

void TerrainLayer(Texture2D albedo_texture, Texture2D normal_texture, Texture2D mask_texture, float4 parameters,
                  uint has_albedo, uint has_normal, uint has_mask, float2 local_xz, float3 normal_ws,
                  out float3 albedo, out float3 shading_normal, out float roughness, out float metallic, out float ao)
{
    const float2 uv = local_xz / parameters.x;
    albedo = has_albedo != 0u ? albedo_texture.Sample(g_LinearWrapSampler, uv).rgb : float3(0.35f, 0.42f, 0.26f);
    const float3 mask = has_mask != 0u ? mask_texture.Sample(g_LinearWrapSampler, uv).rgb : float3(0.0f, 1.0f, 1.0f);
    roughness = saturate(parameters.y * mask.g);
    metallic = saturate(mask.r);
    ao = saturate(mask.b);
    shading_normal = normal_ws;
    if (has_normal != 0u)
    {
        float3 tangent_normal = normal_texture.Sample(g_LinearWrapSampler, uv).xyz * 2.0f - 1.0f;
        tangent_normal.xy *= parameters.z;
        const float normal_length = dot(tangent_normal, tangent_normal);
        tangent_normal = normal_length > 1e-12f ? tangent_normal * rsqrt(normal_length) : float3(0, 0, 1);
        const float3 tangent = normalize(float3(normal_ws.y, -normal_ws.x, 0.0f));
        const float3 bitangent = normalize(cross(tangent, normal_ws));
        shading_normal = normalize(tangent * tangent_normal.x + bitangent * tangent_normal.y + normal_ws * tangent_normal.z);
    }
}

struct TerrainGBufferOutput
{
    float2 normal : SV_Target0;
    float4 albedo_roughness : SV_Target1;
    float4 emission_metallic : SV_Target2;
    float4 irradiance_specular : SV_Target3;
    uint surface_primitive : SV_Target4;
};

TerrainGBufferOutput TerrainGBufferPS(TerrainVertex input)
{
    float4 weights = _TerrainWeights.Sample(g_LinearClampSampler, input.local_position.xz / _TerrainSize.xy);
    weights /= max(dot(weights, 1.0f.xxxx), 1e-8f);
    float3 albedo[4], normals[4];
    float roughness[4], metallic[4], ao[4];
    const float3 normal_ws = normalize(input.normal);
    TerrainLayer(_TerrainAlbedo0, _TerrainNormal0, _TerrainMask0, _TerrainLayer0, _TerrainHasAlbedo0, _TerrainHasNormal0, _TerrainHasMask0,
                 input.local_position.xz, normal_ws, albedo[0], normals[0], roughness[0], metallic[0], ao[0]);
    TerrainLayer(_TerrainAlbedo1, _TerrainNormal1, _TerrainMask1, _TerrainLayer1, _TerrainHasAlbedo1, _TerrainHasNormal1, _TerrainHasMask1,
                 input.local_position.xz, normal_ws, albedo[1], normals[1], roughness[1], metallic[1], ao[1]);
    TerrainLayer(_TerrainAlbedo2, _TerrainNormal2, _TerrainMask2, _TerrainLayer2, _TerrainHasAlbedo2, _TerrainHasNormal2, _TerrainHasMask2,
                 input.local_position.xz, normal_ws, albedo[2], normals[2], roughness[2], metallic[2], ao[2]);
    TerrainLayer(_TerrainAlbedo3, _TerrainNormal3, _TerrainMask3, _TerrainLayer3, _TerrainHasAlbedo3, _TerrainHasNormal3, _TerrainHasMask3,
                 input.local_position.xz, normal_ws, albedo[3], normals[3], roughness[3], metallic[3], ao[3]);
    float3 blended_albedo = 0.0f, blended_normal = 0.0f;
    float blended_roughness = 0.0f, blended_metallic = 0.0f, blended_ao = 0.0f;
    [unroll]
    for (uint layer = 0u; layer < 4u; ++layer)
    {
        blended_albedo += weights[layer] * albedo[layer];
        blended_normal += weights[layer] * normals[layer];
        blended_roughness += weights[layer] * roughness[layer];
        blended_metallic += weights[layer] * metallic[layer];
        blended_ao += weights[layer] * ao[layer];
    }
    const float normal_length = dot(blended_normal, blended_normal);
    blended_normal = normal_length > 1e-12f ? blended_normal * rsqrt(normal_length) : normal_ws;
    const float rotation_sine = sin(g_EnvironmentRotation), rotation_cosine = cos(g_EnvironmentRotation);
    const float3 environment_normal = float3(rotation_cosine * blended_normal.x - rotation_sine * blended_normal.z, blended_normal.y,
                                             rotation_sine * blended_normal.x + rotation_cosine * blended_normal.z);
    TerrainGBufferOutput output;
    output.normal = PackNormal(blended_normal);
    output.albedo_roughness = float4(blended_albedo, blended_roughness);
    output.emission_metallic = float4(0.0f, 0.0f, 0.0f, blended_metallic);
    output.irradiance_specular = float4(EvaluateSH9(g_environment_sh, environment_normal) * blended_ao, 0.04f);
    // Terrain is not a Mesh PrimitiveData row; zero explicitly reports unsupported GI/ray geometry identity.
    output.surface_primitive = 0u;
    return output;
}

float TerrainShadowPS(TerrainVertex input) : SV_Depth
{
    if (_TerrainPointShadow != 0u)
    {
        float depth = saturate((distance(input.world_position, _TerrainShadowCamera.xyz) - _TerrainShadowNear) /
                              max(_TerrainShadowCamera.w - _TerrainShadowNear, 1e-5f));
#if defined(_REVERSED_Z)
        depth = 1.0f - depth;
#endif
        return depth;
    }
    return input.position.z;
}

float4 TerrainMotionPS(TerrainVertex input) : SV_Target
{
    if (_TerrainMotionValid == 0u)
        return 0.0f.xxxx; // Topology/revision changes explicitly invalidate this view's temporal history on the CPU.
    const float3 current = input.current_clip.xyz / input.current_clip.w;
    const float3 previous = input.previous_clip.xyz / input.previous_clip.w;
    const float2 velocity = (current.xy - previous.xy) * float2(0.5f, -0.5f);
    const float depth_delta = Linear01Depth(current.z, _ProjectionParams.y, _ProjectionParams.z) -
                              Linear01Depth(previous.z, _ProjectionParams.y, _ProjectionParams.z);
    return float4(velocity, depth_delta, 1.0f);
}

uint TerrainPickPS(TerrainVertex input) : SV_Target
{
    return (_TerrainEntity & 0xffffffu) << 8u;
}

float4 TerrainSelectionFrontPS(TerrainVertex input) : SV_Target
{
    return float4(0.5f, 1.0f, 1.0f, 1.0f);
}

float4 TerrainSelectionOccludedPS(TerrainVertex input) : SV_Target
{
    return float4(0.0f, 0.0f, 1.0f, 1.0f);
}

float4 TerrainWireframePS(TerrainVertex input) : SV_Target
{
    static const float3 colors[8] = {float3(1, 0.2, 0.1), float3(0.2, 1, 0.1), float3(0.1, 0.5, 1), float3(1, 1, 0.1),
                                    float3(1, 0.1, 1), float3(0.1, 1, 1), float3(1, 0.5, 0.1), float3(0.8, 0.8, 1)};
    return float4(colors[min(input.patch_lod, 7u)], 1.0f);
}
