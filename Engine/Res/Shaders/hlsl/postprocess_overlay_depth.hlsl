//info begin
//pass begin::
//name: overlay_depth
//vert: FullscreenVSMain
//pixel: PSMainCopyDepth
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: On
//pass end::
//info end
#include "common.hlsli"
#include "fullscreen_quad.hlsli"

TEXTURE2D(_BlitSourceTex)

float PSMainCopyDepth(FullScreenPSInput input) : SV_Depth
{
    // Overlay geometry uses the stable projection; sample the matching ray in the jittered scene depth.
    float2 source_uv = input.uv + float2(_uv_jitter_x, _uv_jitter_y);
    return SAMPLE_TEXTURE2D_LOD(_BlitSourceTex, g_PointClampSampler, source_uv, 0).r;
}
