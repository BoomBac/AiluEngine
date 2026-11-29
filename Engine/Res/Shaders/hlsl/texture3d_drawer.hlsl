//info begin
//pass begin::
//name: Hidden/Texture3dDrawer
//vert: VSMain
//pixel: PSMain
//Cull: Off
//ZWrite: On
//Queue: Transparent
//Blend: One,OneMinusSrc,One,OneMinusSrc
//multi_compile _ _DrawMode_Slice _DrawMode_Volume
//pass end::
//Properties
//{
//  _Color("Color",Color) = (1,1,1,1)
//  _Mipmap("Mipmap",Range(0,9)) = 0
//  _Speed("Speed",Range(0,0.5)) = 1
//  _Scale("Scale",Range(0,10)) = 1
//  _DensityScale("Density scale",Float) = 1
//  _Slice("Slice",Range(0,1)) = 0
//  _SliceAxis("SliceAxis",Range(0,2)) = 2
//  [Enum(Slice,0,Volume,1)] _DrawMode("DrawMode",Float) = 0
//}
//info end

#include "common.hlsli"

PerMaterialCBufferBegin
	float4 _Color;
    float _Mipmap;
    float _Speed;
    float _Scale;
    float _Slice;
    float _SliceAxis;
    float3 _camera_pos;
    float4 _BoxMin;
    float4 _BoxMax;
    float4 _DebugViewParams;
    float4 _DebugSourceParams;
    float _DebugDisplayEnabled;
    float _DensityScale;
PerMaterialCBufferEnd

TEXTURE3D(_MainTex)
//TEXTURE2D(_MainTex)

struct VSInput
{
    float3 position : POSITION;
    float2 uv : TEXCOORD;
};

struct PSInput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
    float3 local_pos : TEXCOORD1;
    float3 world_pos : TEXCOORD2;
};

PSInput VSMain(VSInput v)
{
    PSInput ret;
    ret.position = TransformToClipSpace(v.position);
    ret.local_pos = v.position.xyz;
    ret.world_pos = TransformObjectToWorld(v.position);
    ret.uv = v.uv;
    return ret;
}
struct Ray
{
    float3 origin;
    float3 dir;
};

struct AABB
{
    float3 min;
    float3 max;
};
#define ITERATIONS 32

bool intersect(Ray r, AABB aabb, out float t0, out float t1)
{
    t0 = 0.0;
    t1 = 1e20;
    [unroll] for (uint axis = 0u; axis < 3u; ++axis)
    {
        if (abs(r.dir[axis]) < 1e-8)
        {
            if (r.origin[axis] < aabb.min[axis] || r.origin[axis] > aabb.max[axis]) return false;
        }
        else
        {
            float a = (aabb.min[axis] - r.origin[axis]) / r.dir[axis];
            float b = (aabb.max[axis] - r.origin[axis]) / r.dir[axis];
            t0 = max(t0, min(a, b));
            t1 = min(t1, max(a, b));
        }
    }
    return t1 > t0;
}

float4 PresentVolume(float4 source)
{
    if (_DebugDisplayEnabled < 0.5) return source;
    if (_DebugSourceParams.x == 1.0) source = float4(source.rrr, source.a);
    uint mode = (uint)_DebugViewParams.x;
    if (mode == 4u) return float4(source.aaa, 1.0);
    float3 color = source.rgb;
    if (_DebugViewParams.z > 0.5 && _DebugViewParams.w < 0.5)
    {
        float3 low = color / 12.92;
        float3 high = pow((max(color, 0.0) + 0.055) / 1.055, 2.4);
        color = lerp(high, low, 1.0 - step(0.04045, color));
    }
    color *= exp2(_DebugViewParams.y);
    if (mode == 1u) color = color.rrr;
    else if (mode == 2u) color = color.ggg;
    else if (mode == 3u) color = color.bbb;
    return float4(color, source.a);
}

float4 PSMain(PSInput i, bool is_front_face : SV_IsFrontFace) : SV_Target
{
    float4 dst = float4(0, 0, 0, 0);
#if defined(_DrawMode_Slice)
    // The three plane transforms and the volume use the same physical box and coordinate orientation.
    float3 uvw = saturate((i.world_pos - _BoxMin.xyz) / (_BoxMax.xyz - _BoxMin.xyz));
    uvw[(uint)_SliceAxis] = saturate(_Slice);
    dst = SAMPLE_TEXTURE3D_LOD(_MainTex,g_PointClampSampler,uvw,_Mipmap);
    dst = PresentVolume(dst);
    // Slice color inspection is opaque; source alpha may be density or already accumulated transmittance.
    dst.a = 1.0;
#else
    // Rasterize exactly the ray exit surface. This also works when the camera is inside the cube; entry faces are never composited.
    if (is_front_face) discard;
    Ray ray;
    ray.origin = mul(_MatrixInvWorld, float4(_camera_pos,1)).xyz;
    ray.dir = normalize(i.local_pos - ray.origin);
    AABB aabb;
    aabb.min = _BoxMin.xyz;
    aabb.max = _BoxMax.xyz;

    float t0, t1;
    if (!intersect(ray, aabb, t0, t1))
        return 0;

    float dist = t1 - t0;
    float step = dist / ITERATIONS;

    float3 p = ray.origin + ray.dir * (t0 + step * 0.5);

    for (int i = 0; i < ITERATIONS; i++)
    {
        float3 uv = (p - aabb.min) / (aabb.max - aabb.min);
        float4 src = SAMPLE_TEXTURE3D_LOD(_MainTex, g_LinearClampSampler, uv, _Mipmap);
        float density = max(src.a, 0.0) * _DensityScale;
        float alpha = 1 - exp(-density * step * 2);
        src.rgb *= alpha;
        src.a = alpha;

        dst.rgb += (1 - dst.a) * src.rgb;
        dst.a   += (1 - dst.a) * src.a;
        p += ray.dir * step;
    }
    dst = PresentVolume(dst);
#endif
    // Premultiplied output matches One/OneMinusSrcAlpha. Preserve signed/HDR RGB in the floating preview target.
    float opacity = saturate(_Color.a);
    dst.rgb *= _Color.rgb * opacity;
    dst.a *= opacity;
    return dst;
}
