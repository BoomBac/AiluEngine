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
//pixel: PSCubemap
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
#include "cloud_aerial_prefix.hlsli"
#include "atmosphere_solar_disk.hlsli"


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

float4 RenderAtmosphereSky(float3 ray,float3 observer,bool camera_view)
{
    float3 sun;bool has_sun=AtmosphereMainSun(sun);
    float3 lum=getValFromSkyLUT(ray,sun,observer)*max(_MainlightColor,0)*max(_EnvironmentIntensity,0);
    AtmosphereRayDomain domain=AtmosphereDomain(observer,ray);
    if(domain.end_m<=domain.start_m)lum=0.;
    if(has_sun&&!domain.ground)
        lum+=AtmosphereSolarBoundary(ray,sun,_EnvironmentIntensity)*getValFromTLUT(tLUTRes,AtmospherePlanetPositionMM(observer),sun);
    lum*=AtmosphereSkyTint(float3(0,dot(ray,AtmosphereLocalUp(observer)),0),_SkyColor.rgb,_GroundColor.rgb);
    return float4(max(lum,0)*GetPreExposure(),1);
}
float4 PSMain(PSInput input):SV_TARGET
{
    return RenderAtmosphereSky(CloudAirRay(input.position.xy*_ScreenParams.xy),AtmosphereObserver(_CameraPos.xyz),true);
}
float4 PSCubemap(PSInput input):SV_TARGET
{
    return RenderAtmosphereSky(normalize(input.wnormal),AtmosphereReferenceObserver(),false);
}
