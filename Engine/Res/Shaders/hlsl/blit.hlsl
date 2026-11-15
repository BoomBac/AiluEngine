//info begin
//pass begin::
//name: blit
//vert: FullscreenVSMain
//pixel: PSMainCopy
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_point
//vert: FullscreenVSMain
//pixel: PSMainCopyPoint
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_debug
//vert: FullscreenVSMain
//pixel: PSMainDebug
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//info end
#include "common.hlsli"
#include "fullscreen_quad.hlsli"

TEXTURE2D(_BlitSourceTex)

PerMaterialCBufferBegin
	float4 _DebugViewParams;
	float4 _DebugDepthParams;
PerMaterialCBufferEnd

FullScreenPSInput FullscreenVSMain(FullScreenVSInput v);

float4 PSMainCopy(FullScreenPSInput input) : SV_TARGET
{
	return SAMPLE_TEXTURE2D_LOD(_BlitSourceTex, g_LinearClampSampler, input.uv, 0);
}

float4 PSMainCopyPoint(FullScreenPSInput input) : SV_TARGET
{
	return SAMPLE_TEXTURE2D_LOD(_BlitSourceTex, g_PointClampSampler, input.uv, 0);
}

float3 DecodeSRGB(float3 color)
{
	float3 low = color / 12.92;
	float3 high = pow((max(color, 0.0) + 0.055) / 1.055, 2.4);
	float3 low_mask = 1.0 - step(0.04045, color);
	return lerp(high, low, low_mask);
}

float4 PSMainDebug(FullScreenPSInput input) : SV_TARGET
{
	float4 source = SAMPLE_TEXTURE2D_LOD(_BlitSourceTex, g_LinearClampSampler, input.uv, 0);
	uint mode = (uint)_DebugViewParams.x;
	if (mode == 5u)
		return float4(source.rrr, 1.0);
	if (mode == 6u)
	{
		float depth = source.r;
		float linear_depth = _DebugDepthParams.z > 0.5
			? LinearEyeDepth(depth, _DebugDepthParams.x, _DebugDepthParams.y)
			: lerp(_DebugDepthParams.x, _DebugDepthParams.y, DeviceDepthToLogic(depth));
		float normalized_depth = saturate(linear_depth / _DebugDepthParams.y);
		return float4(normalized_depth, normalized_depth, normalized_depth, 1.0);
	}

	float3 color = source.rgb;
	if (_DebugViewParams.z > 0.5 && _DebugViewParams.w < 0.5)
		color = DecodeSRGB(saturate(color));
	float exposure = exp2(_DebugViewParams.y);
	color *= exposure;
	if (mode == 1u) color = color.rrr;
	else if (mode == 2u) color = color.ggg;
	else if (mode == 3u) color = color.bbb;
	else if (mode == 4u) color = source.aaa;
	return float4(color, mode >= 1u && mode <= 4u ? 1.0 : source.a);
}
