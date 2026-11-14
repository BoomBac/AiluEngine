//info begin
//pass begin::
//name: SkyAtmosphere
//vert: VSMain
//pixel: PSMain
//Cull: Front
//Queue: Opaque
//Stencil: {Ref:0,Comp:Equal,Pass:Keep}
//pass end::
//pass begin::
//name: SkyAtmosphereCubemap
//vert: VSMain
//pixel: PSMain
//Cull: Front
//Queue: Opaque
//ZTest: Always
//ZWrite: Off
//pass end::
//Properties
//{
//	color("Color",Color) = (1,1,1,1)
//  _EnvironmentIntensity("Intensity",Range(0,8)) = 1
//  _EnvironmentRotation("Rotation",Range(-6.283,6.283)) = 0
//  _SkyColor("Sky Color",Color) = (0.18,0.32,0.58,1)
//  _GroundColor("Ground Color",Color) = (0.08,0.06,0.04,1)
//}
//info end

#include "common.hlsli"
#include "constants.hlsli"
#include "atmosphere_common.hlsli"


struct VSInput
{
	float3 position : POSITION;
	float3 normal : NORMAL;
};

struct PSInput
{
	float4 position : SV_POSITION;
	float3 wnormal : NORMAL;
};

float3 jodieReinhardTonemap(float3 c)
{
    // From: https://www.shadertoy.com/view/tdSXzD
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    float3 tc = c / (c + 1.0);
    return lerp(c / (l + 1.0), tc, tc);
}

// float3 sunWithBloom(float3 rayDir, float3 sunDir) 
// {
//     const float sunSolidAngle = 0.53*PI/180.0;
//     const float minSunCosTheta = cos(sunSolidAngle);

//     float cosTheta = dot(rayDir, sunDir);
//     if (cosTheta >= minSunCosTheta) return 1.0.xxx;
    
//     float offset = minSunCosTheta - cosTheta;
//     float gaussianBloom = exp(-offset*50000.0)*0.5;
//     float invBloom = 1.0/(0.02 + offset*300.0)*0.01;
//     return (gaussianBloom+invBloom).xxx * (smoothstep(0,20,_MainlightColor)+0.2.xxx)*4;
// }


const static int numScatteringSteps = 16;
float3 raymarchScattering(float3 pos,float3 rayDir,float3 sunDir,float tMax,float numSteps) 
{
    float cosTheta = dot(rayDir, sunDir);
    
    float miePhaseValue = getMiePhase(cosTheta);
    float rayleighPhaseValue = getRayleighPhase(-cosTheta);
    
    float3 lum = 0.0.xxx;
    float3 transmittance = 1.0.xxx;
    float t = 0.0;
    for (float i = 0.0; i < numSteps; i += 1.0) 
    {
        float newT = ((i + 0.3)/numSteps)*tMax;
        float dt = newT - t;
        t = newT;
        
        float3 newPos = pos + t*rayDir;
        
        float3 rayleighScattering, extinction;
        float mieScattering;
        getScatteringValues(newPos, rayleighScattering, mieScattering, extinction);
        
        float3 sampleTransmittance = exp(-dt*extinction);

        float3 sunTransmittance = getValFromTLUT(tLUTRes, newPos, sunDir);
        float3 psiMS = getValFromMultiScattLUT(msLUTRes, newPos, sunDir);
        
        float3 rayleighInScattering = rayleighScattering*(rayleighPhaseValue*sunTransmittance + psiMS);
        float3 mieInScattering = mieScattering*(miePhaseValue*sunTransmittance + psiMS);
        float3 inScattering = (rayleighInScattering + mieInScattering);

        // Integrated scattering within path segment.
        float3 scatteringIntegral = (inScattering - inScattering * sampleTransmittance) / extinction;

        lum += scatteringIntegral*transmittance;
        
        transmittance *= sampleTransmittance;
    }
    return lum;
}

PSInput VSMain(VSInput v)
{
	PSInput result;
	result.position = TransformToClipSpace(v.position);
	result.position.z = result.position.w;
    result.position.z = kZFar;
	//result.wnormal = normalize(mul(_MatrixWorld, float4(v.normal, 0.0f)).xyz);
	result.wnormal = v.position;
	return result;
}
PerMaterialCBufferBegin
	float4 _CameraDir;
	float _EnvironmentIntensity;
	float _EnvironmentRotation;
	float4 _SkyColor;
	float4 _GroundColor;
PerMaterialCBufferEnd


#define GROUND_COLOR float3(1,1,1)
#define SKY_COLOR float3(0.05,0.14,0.42)

float EvaluateSunDiskCoverage(float3 view_dir, float3 sun_dir, float angular_radius_rad)
{
    float cos_theta = clamp(dot(normalize(view_dir), normalize(sun_dir)), -1.0, 1.0);
    float cos_radius = cos(angular_radius_rad);
    float edge_width = max(fwidth(cos_theta), 1e-6);
    return smoothstep(cos_radius - 0.5 * edge_width, cos_radius + 0.5 * edge_width, cos_theta);
}

float3 EvaluateSunDisk(float3 view_dir, float3 sun_dir, float3 camera_position_mm, float angular_radius_rad, float3 sun_radiance)
{
    float coverage = EvaluateSunDiskCoverage(view_dir, sun_dir, angular_radius_rad);
    if (coverage <= 0.0) 
        return 0.0.xxx;
    if (rayIntersectSphere(camera_position_mm, view_dir, groundRadiusMM) > 0.0) 
        return 0.0.xxx;

    float3 transmittance = getValFromTLUT(tLUTRes, camera_position_mm, sun_dir);
    return coverage * sun_radiance * transmittance;
}

float EvaluateArtisticAureole(float3 view_dir, float3 sun_dir)
{
    float cos_theta = clamp(dot(normalize(view_dir), normalize(sun_dir)), -1.0, 1.0);
    float theta = acos(cos_theta);

    float inner_halo = exp(-pow(theta / radians(0.2), 2.0));
    float outer_halo = exp(-theta / radians(2.5));

    return 0.5 * inner_halo + 0.08 * outer_halo;
}

float4 PSMain(PSInput input) : SV_TARGET
{
    //return lerp(GROUND_COLOR,SKY_COLOR,lerp(0.9,1.0,input.wnormal.y)).xyzz * 2.0;
    float3 sunDir = -_MainlightWorldPosition;
    bool has_sun = dot(_MainlightColor, _MainlightColor) > 0.0 && dot(sunDir, sunDir) > 0.0;
    sunDir = has_sun ? normalize(sunDir) : float3(0.0, 1.0, 0.0);
    
    float3 rayDir =  normalize(input.wnormal);//normalize(camDir + camRight*xy.x*camWidthScale + camUp*xy.y*camHeightScale);
    float rotation_sin = sin(_EnvironmentRotation);
    float rotation_cos = cos(_EnvironmentRotation);
    rayDir = float3(rotation_cos * rayDir.x - rotation_sin * rayDir.z, rayDir.y,
                    rotation_sin * rayDir.x + rotation_cos * rayDir.z);
    
    float3 lum = getValFromSkyLUT(rayDir, sunDir);
    //return lum.rgbb;

    if (has_sun)
    {
        float sun_angular_radius_rad = radians(max(_DirectionalLights[0]._LightParam0, 0.0));
        lum += EvaluateSunDisk(rayDir, sunDir, viewPos, sun_angular_radius_rad, _MainlightColor.rgb * PI);
        lum += EvaluateArtisticAureole(rayDir, sunDir) * _MainlightColor.rgb;
    }
    
    // Tonemapping and gamma. Super ad-hoc, probably a better way to do this.
    //lum *= 8.0;
    // 固定用 PI（引擎里方向光的 `_LightColor` 就是 `color * PI` 这一套单位）而不是 `_MainlightColor`：
    // 乘主光颜色会让"没有方向光"的场景天空全黑（连带 IBL/SH 环境项为 0），而且主光带色时整个天空都会被染色。
    // 太阳本身的贡献在 `sunWithBloom()` 里已经单独乘过光色，这里只管大气散射本体。
    lum *= PI * _EnvironmentIntensity;
    float3 sky_tint = lerp(saturate(_GroundColor.rgb), saturate(_SkyColor.rgb), saturate(rayDir.y * 0.5 + 0.5));
    lum *= lerp(1.0.xxx, sky_tint, 0.15);
    //lum = pow(lum, 1.3.xxx);
    //lum /= (smoothstep(0.0, 0.2, clamp(sunDir.y, 0.0, 1.0))*2.0 + 0.15);
    //lum = jodieReinhardTonemap(lum);
    
    return float4(lum * GetPreExposure(),1.0);
}
