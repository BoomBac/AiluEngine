//info begin
//pass begin::
//name: blit_debug_volume_float
//vert: FullscreenVSMain
//pixel: PSMainDebugVolumeFloat
//Cull: Back
//Queue: Opaque
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_debug_volume_uint
//vert: FullscreenVSMain
//pixel: PSMainDebugVolumeUint
//Cull: Back
//Queue: Opaque
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: blit_debug_volume_sint
//vert: FullscreenVSMain
//pixel: PSMainDebugVolumeSint
//Cull: Back
//Queue: Opaque
//ZTest: Always
//ZWrite: Off
//pass end::
//info end
#include "common.hlsli"
#include "fullscreen_quad.hlsli"

Texture3D<float4> _DebugVolumeFloat;
Texture3D<uint4> _DebugVolumeUint;
Texture3D<int4> _DebugVolumeSint;

PerMaterialCBufferBegin
    float4 _DebugViewParams;
    float4 _DebugDepthParams;
    float4 _DebugSourceParams;
    float4 _DebugIntegerScale;
    float4 _DebugIntegerBias;
    float4 _DebugVolumeParams;
PerMaterialCBufferEnd

FullScreenPSInput FullscreenVSMain(FullScreenVSInput v);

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

float4 PresentDebugInteger(float4 raw)
{
	// Uint maps [0,type max] to [0,1]; sint maps the complete [type min,type max] range to [0,1]. Raw picking uses CPU integers.
	float4 mapped = saturate(raw * _DebugIntegerScale + _DebugIntegerBias);
	if (_DebugSourceParams.x < 4.0) mapped.a = 1.0;
	if (_DebugSourceParams.x < 3.0) mapped.b = 0.0;
	return PresentDebugSource(mapped);
}

uint3 DebugVolumePixel(float2 uv, uint3 extent)
{
    uint axis = (uint)_DebugVolumeParams.x;
    uint2 plane = axis == 0u ? extent.yz : axis == 1u ? extent.xz : extent.xy;
    uint2 pixel = DebugSourcePixel(uv, plane.x, plane.y);
    uint coordinate = min((uint)_DebugVolumeParams.y, extent[axis] - 1u);
    return axis == 0u ? uint3(coordinate, pixel.x, pixel.y) : axis == 1u ? uint3(pixel.x, coordinate, pixel.y) : uint3(pixel, coordinate);
}

float4 PSMainDebugVolumeFloat(FullScreenPSInput input) : SV_TARGET
{
    uint width, height, depth;
    _DebugVolumeFloat.GetDimensions(width, height, depth);
    float4 result = PresentDebugSource(_DebugVolumeFloat.Load(int4(DebugVolumePixel(input.uv, uint3(width, height, depth)), 0)));
    result.a = 1.0; // Raw alpha was consumed by Alpha mode before making the presentation opaque.
    return result;
}

float4 PSMainDebugVolumeUint(FullScreenPSInput input) : SV_TARGET
{
    uint width, height, depth;
    _DebugVolumeUint.GetDimensions(width, height, depth);
    float4 result = PresentDebugInteger(float4(_DebugVolumeUint.Load(int4(DebugVolumePixel(input.uv, uint3(width, height, depth)), 0))));
    result.a = 1.0;
    return result;
}

float4 PSMainDebugVolumeSint(FullScreenPSInput input) : SV_TARGET
{
    uint width, height, depth;
    _DebugVolumeSint.GetDimensions(width, height, depth);
    float4 result = PresentDebugInteger(float4(_DebugVolumeSint.Load(int4(DebugVolumePixel(input.uv, uint3(width, height, depth)), 0))));
    result.a = 1.0;
    return result;
}
