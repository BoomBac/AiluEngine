//info begin
//pass begin::
//name: Prefilter
//vert: FullscreenVSMain
//pixel: GlarePrefilterPS
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Off
//ZWrite: Off
//pass end::
//pass begin::
//name: Filter
//vert: FullscreenVSMain
//pixel: GlareFilterPS
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Off
//ZWrite: Off
//pass end::
//pass begin::
//name: Ghost
//vert: FullscreenVSMain
//pixel: GlareGhostPS
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Off
//ZWrite: Off
//pass end::
//pass begin::
//name: Layer
//vert: FullscreenVSMain
//pixel: GlareLayerPS
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Off
//ZWrite: Off
//pass end::
//pass begin::
//name: Compose
//vert: FullscreenVSMain
//pixel: GlareComposePS
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Off
//ZWrite: Off
//pass end::
//info end

Texture2D _SourceTex : register(t0);
Texture2D _InputA : register(t1);
Texture2D _InputB : register(t2);
Texture2D _InputC : register(t3);
Texture2D _InputD : register(t4);
Texture2D _InputE : register(t5);
#include "../common.hlsli"
#include "../fullscreen_quad.hlsli"
FullScreenPSInput FullscreenVSMain(FullScreenVSInput i);

PerMaterialCBufferBegin
    float4 _GlareParams0;
    float4 _GlareParams1;
    float4 _GlareParams2;
    float4 _GlareParams3;
    float4 _GlareParams4;
    float4 _GlareParams5;
PerMaterialCBufferEnd

float3 Highlight(float3 color)
{
    float pre = max(GetPreExposure(), 1e-6);
    float threshold = _GlareParams1.x * pre;
    float knee = max(_GlareParams1.y * pre, 1e-7);
    float y = dot(color, float3(.2126, .7152, .0722));
    float x = clamp(y - threshold + knee, 0.0, 2.0 * knee);
    float excess = max(y - threshold, x*x/(4.0*knee));
    return color * saturate(excess/max(y,1e-8));
}

// Bilinear with a true zero exterior instead of clamping edge pixels indefinitely.
float3 ZeroSample(Texture2D tex, float2 uv, float2 period)
{
    float2 edge = saturate(min(uv, 1.0-uv)/period + .5);
    return tex.SampleLevel(g_LinearClampSampler, saturate(uv), 0).rgb * edge.x * edge.y;
}
float4 GlarePrefilterPS(FullScreenPSInput input) : SV_TARGET
{
    float3 result = 0;
    [unroll] for (int y = 0; y < 4; ++y)
    {
        [unroll] for (int x = 0; x < 4; ++x)
        {
            float2 uv = input.uv + (float2(x,y)-1.5) * _GlareParams0.xy/4.0;
            result += Highlight(ZeroSample(_SourceTex, uv, _GlareParams0.zw));
        }
    }
    return float4(result/16.0,1);
}

float4 GlareFilterPS(FullScreenPSInput input) : SV_TARGET
{
    float2 dir = _GlareParams1.xy;
    float3 result = ZeroSample(_SourceTex, input.uv, _GlareParams0.xy);
    float weight_sum = 1;
    [unroll] for (int i = 1; i <= 3; ++i)
    {
        float weight = _GlareParams1.w > .5 ? exp(-.5*i*i/2.25) : pow(_GlareParams1.z, i);
        result += weight * (ZeroSample(_SourceTex,input.uv+dir*i,_GlareParams0.xy)
                          + ZeroSample(_SourceTex,input.uv-dir*i,_GlareParams0.xy));
        weight_sum += 2*weight;
    }
    return float4(result/weight_sum,1);
}
float3 GhostSample(float2 uv, float2 shift)
{
    if (_GlareParams4.z <= 0.0)
        return ZeroSample(_SourceTex, uv, _GlareParams0.xy);
    float3 left = ZeroSample(_SourceTex, uv-shift*.5, _GlareParams0.xy);
    float3 middle = ZeroSample(_SourceTex, uv, _GlareParams0.xy);
    float3 right = ZeroSample(_SourceTex, uv+shift*.5, _GlareParams0.xy);
    // Normalized 3-channel spectral approximation, not a precomputed spectral LUT.
    return float3(left.r, middle.g, right.b);
}
float4 GlareGhostPS(FullScreenPSInput input) : SV_TARGET
{
    float2 uv = input.uv;
    float2 center = uv*2.0-1.0;
    float r2 = dot(center,center);
    float vignette = lerp(1.0,saturate(r2*r2),_GlareParams3.w);
    float seam = saturate(center.x*center.x);
    float2 aberration = -center*r2*_GlareParams4.z;
    float3 result = 0;
    float dimmer = 1;
    [loop] for (int i = 0; i < (int)_GlareParams2.w; ++i)
    {
        float scale = pow(i+_GlareParams3.x,_GlareParams3.y);
        float2 regular_uv = (uv-.5)/scale+.5;
        if (_GlareParams2.x > 0.0)
            result += GhostSample(regular_uv,aberration)*(_GlareParams2.x*dimmer*vignette);
        if (_GlareParams2.y > 0.0)
            result += GhostSample(1.0-regular_uv,-aberration)*(_GlareParams2.y*dimmer*vignette);
        if (_GlareParams2.z > 0.0)
        {
            float2 xy = center*_GlareParams4.xy/scale;
            float2 polar = float2(.5-atan2(xy.x,xy.y)/6.283185307, 1.0-length(xy)*.7071067812);
            result += GhostSample(polar,-aberration)*(_GlareParams2.z*dimmer*seam);
        }
        dimmer *= _GlareParams3.z;
    }
    return float4(result,1);
}
float4 GlareLayerPS(FullScreenPSInput input) : SV_TARGET
{
    float2 uv = input.uv;
    float3 c = 0;
    if (_GlareParams2.x+_GlareParams2.y+_GlareParams2.z > 0.0)
        c += _SourceTex.SampleLevel(g_LinearClampSampler,uv,0).rgb;
    if (_GlareParams5.x > 0.0)
        c += .5*_GlareParams5.x*(_InputA.SampleLevel(g_LinearClampSampler,uv,0).rgb+_InputB.SampleLevel(g_LinearClampSampler,uv,0).rgb);
    if (_GlareParams5.y > 0.0)
        c += _GlareParams5.y*_InputD.SampleLevel(g_LinearClampSampler,uv,0).rgb;
    if (_GlareParams5.z > 0.0)
        c += _GlareParams5.z*_InputC.SampleLevel(g_LinearClampSampler,uv,0).rgb;
    return float4(c,1);
}
float4 GlareComposePS(FullScreenPSInput input) : SV_TARGET
{
    float2 uv = input.uv;
    float3 c = _SourceTex.SampleLevel(g_LinearClampSampler,uv,0).rgb + ZeroSample(_InputA,uv,_GlareParams0.xy);
    if (_GlareParams5.w > .5 && _GlareParams5.x+_GlareParams5.y > 0.0)
        c -= (_GlareParams5.x+_GlareParams5.y)*Highlight(_InputB.SampleLevel(g_LinearClampSampler,uv,0).rgb);
    return float4(max(c,0.0),1);
}
