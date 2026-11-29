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
//pass begin::
//name: blit_debug_array
//vert: FullscreenVSMain
//pixel: PSMainDebugArray
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_debug_uint
//vert: FullscreenVSMain
//pixel: PSMainDebugUint
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_debug_uint_array
//vert: FullscreenVSMain
//pixel: PSMainDebugUintArray
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_debug_sint
//vert: FullscreenVSMain
//pixel: PSMainDebugSint
//Cull: Back
//Queue: Opaque
//Fill: Solid
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_debug_sint_array
//vert: FullscreenVSMain
//pixel: PSMainDebugSintArray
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
Texture2DArray<float4> _BlitSourceTexArray;
Texture2D<uint4> _BlitSourceUintTex;
Texture2DArray<uint4> _BlitSourceUintTexArray;
Texture2D<int4> _BlitSourceSintTex;
Texture2DArray<int4> _BlitSourceSintTexArray;

PerMaterialCBufferBegin
	float4 _DebugViewParams;
	float4 _DebugDepthParams;
	float4 _DebugSourceParams;
	float4 _DebugIntegerScale;
	float4 _DebugIntegerBias;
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

float4 PresentDebugSource(float4 source)
{
	if (_DebugSourceParams.x == 1.0) source = float4(source.rrr, 1.0);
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
	if (_DebugViewParams.z > 0.5 && _DebugViewParams.w < 0.5 && _DebugSourceParams.y == 0.0)
		color = DecodeSRGB(saturate(color));
	float exposure = exp2(_DebugViewParams.y);
	color *= exposure;
	if (mode == 1u) color = color.rrr;
	else if (mode == 2u) color = color.ggg;
	else if (mode == 3u) color = color.bbb;
	else if (mode == 4u) color = source.aaa;
	return float4(color, mode >= 1u && mode <= 4u ? 1.0 : source.a);
}

uint2 DebugSourcePixel(float2 uv, uint width, uint height)
{
	return min((uint2)(max(uv, 0.0) * float2(width, height)), uint2(width - 1u, height - 1u));
}

float4 PSMainDebug(FullScreenPSInput input) : SV_TARGET
{
	// The bound SRV selects exactly one mip. Load needs no filtering support and sRGB typed views already decode RGB.
	uint source_width, source_height;
	_BlitSourceTex.GetDimensions(source_width, source_height);
	return PresentDebugSource(_BlitSourceTex.Load(int3(DebugSourcePixel(input.uv, source_width, source_height), 0)));
}

float4 PSMainDebugArray(FullScreenPSInput input) : SV_TARGET
{
	// A single-layer array/cube-face SRV retains its Texture2DArray dimension. Its selected physical layer is exposed as layer zero.
	uint source_width, source_height, source_layers;
	_BlitSourceTexArray.GetDimensions(source_width, source_height, source_layers);
	return PresentDebugSource(_BlitSourceTexArray.Load(int4(DebugSourcePixel(input.uv, source_width, source_height), 0, 0)));
}

float4 PresentDebugInteger(float4 raw)
{
	// Uint maps [0,type max] to [0,1]; sint maps the complete [type min,type max] range to [0,1]. Raw picking uses CPU integers.
	float4 mapped = saturate(raw * _DebugIntegerScale + _DebugIntegerBias);
	if (_DebugSourceParams.x < 4.0) mapped.a = 1.0;
	if (_DebugSourceParams.x < 3.0) mapped.b = 0.0;
	return PresentDebugSource(mapped);
}

float4 PSMainDebugUint(FullScreenPSInput input) : SV_TARGET
{
	uint width, height;
	_BlitSourceUintTex.GetDimensions(width, height);
	return PresentDebugInteger(float4(_BlitSourceUintTex.Load(int3(DebugSourcePixel(input.uv, width, height), 0))));
}

float4 PSMainDebugUintArray(FullScreenPSInput input) : SV_TARGET
{
	uint width, height, layers;
	_BlitSourceUintTexArray.GetDimensions(width, height, layers);
	return PresentDebugInteger(float4(_BlitSourceUintTexArray.Load(int4(DebugSourcePixel(input.uv, width, height), 0, 0))));
}

float4 PSMainDebugSint(FullScreenPSInput input) : SV_TARGET
{
	uint width, height;
	_BlitSourceSintTex.GetDimensions(width, height);
	return PresentDebugInteger(float4(_BlitSourceSintTex.Load(int3(DebugSourcePixel(input.uv, width, height), 0))));
}

float4 PSMainDebugSintArray(FullScreenPSInput input) : SV_TARGET
{
	uint width, height, layers;
	_BlitSourceSintTexArray.GetDimensions(width, height, layers);
	return PresentDebugInteger(float4(_BlitSourceSintTexArray.Load(int4(DebugSourcePixel(input.uv, width, height), 0, 0))));
}
