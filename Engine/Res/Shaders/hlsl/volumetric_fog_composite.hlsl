//info begin
//pass begin::
//name: VolumetricFogComposite
//vert: FullscreenVSMain
//pixel: FogCompositePSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Blend: One,Src
//Queue: Transparent
//pass end::
//info end

#include "common.hlsli"
#include "fullscreen_quad.hlsli"
#include "height_fog_common.hlsli"

TEXTURE2D(_CameraDepthTexture)
TEXTURE3D(_VolumetricFogAccum)

PerMaterialCBufferBegin
    float _fog_far;
PerMaterialCBufferEnd

float4 FogCompositePSMain(FullScreenPSInput input) : SV_TARGET
{
    float depth = _CameraDepthTexture.Load(int3(uint2(input.position.xy), 0)).r;
    float near_plane = _ProjectionParams.y;
    float far_plane = _ProjectionParams.z;
    // Finite geometry, sky and cloud/transparent queries share projected-depth limits.
    float view_depth=DeviceDepthToLogic(depth)<1.0f
        ? LinearEyeDepth(depth,near_plane,far_plane)
        : (HybridHeightFogEnabled()?_HeightFogParams.z:_fog_far);
    float4 scattering_transmittance=SampleNearFogPrefix(_VolumetricFogAccum,input.uv,view_depth,near_plane,_fog_far);
    scattering_transmittance=AppendAnalyticHeightFog(scattering_transmittance,input.uv,view_depth);
    return float4(scattering_transmittance.rgb * GetPreExposure(), saturate(scattering_transmittance.a));
}
