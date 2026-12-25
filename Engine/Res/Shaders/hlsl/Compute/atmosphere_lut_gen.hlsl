#include "cs_common.hlsli"

// Dedicated geometry also works for startup dispatch without a scene CB.
#define AILU_ATMOSPHERE_LUT_GENERATOR
#define AILU_ATMOSPHERE_PLANET _AtmosphereLutPlanet
#define AILU_ATMOSPHERE_PLANET_EXTRA _AtmosphereLutPlanetExtra

#pragma enable_d3d11_debug_symbols
// Each #kernel tells which function to compile; you can have many kernels
#pragma kernel TransmittanceGen
#pragma kernel MultiScattGen
#pragma kernel MSOrderFirst
#pragma kernel MSOrderNext
#pragma kernel MSFinalize
#pragma kernel MSFastFirst
#pragma kernel MSFastDirectional
#pragma kernel MSFastToScalar
#pragma kernel MSFastScalar
#pragma kernel SkyLightGen
//#pragma kernel SkyLighting

cbuffer AtmosphereCB : register(b0)
{
    float4 _MainLightPosition;
    float4 _AtmosphereMie; // x = scattering, y = absorption, per megametre
    float4 _AtmosphereDensity; // Rayleigh scale, Rayleigh H km, Mie H km, g
    float4 _AtmosphereOzone; // scale, centre km, half width km, ground albedo
    float4 _AtmosphereLutPlanet;
    float4 _AtmosphereLutPlanetExtra;
    float4 _AtmosphereSkyObserver; // world observer for this individual sky LUT
    float4 _AtmosphereMSWork; // high quality row offset; other kernels ignore this
}
#include "../atmosphere_common.hlsli"
#include "atmosphere_spectral_solar.hlsli"
RWTexture2D<float4> _TransmittanceLUT;

#define sunTransmittanceSteps 40.0f

float3 getSunTransmittance(float3 pos,float3 sunDir,float distanceMM,out float3 columns)
{
    // The inverse LUT coordinates only generate rays that escape the planet.
    // Preserve the original transport optical-depth accumulation; collect the
    // shared molecular/aerosol/ozone column integrals for spectral solar color.
    float3 opticalDepth=0;
    columns=0;
    for (float i=0.;i<sunTransmittanceSteps;i+=1.)
    {
        float t,dt;
        AtmosphereQuadratureSegment(i,sunTransmittanceSteps,distanceMM,t,dt);
        float3 rayleighScattering,extinction;
        float mieScattering;
        const float3 q=pos+t*sunDir;
        getScatteringValuesWithMedium(q,_AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,rayleighScattering,mieScattering,extinction);
        opticalDepth+=dt*extinction;
        const float altitudeKM=max((length(q)-groundRadiusMM)*1000.0,0.0);
        columns+=dt*float3(
            _AtmosphereDensity.x*exp(-altitudeKM/max(_AtmosphereDensity.y,.01)),
            exp(-altitudeKM/max(_AtmosphereDensity.z,.01)),
            _AtmosphereOzone.x*max(0.,1.-abs(altitudeKM-_AtmosphereOzone.y)/max(_AtmosphereOzone.z,.01)));
    }
    return exp(-opticalDepth);
}


//256*64
[numthreads(16,16,1)]
void TransmittanceGen (CSInput input)
{
    if(any(input.DispatchThreadID.xy>=uint2(tLUTRes)))return;
    float2 uv=(float2(input.DispatchThreadID.xy)+.5)/tLUTRes;
    float height,sunCosTheta,distanceMM;
    AtmosphereTransmittanceFromUV(uv,height,sunCosTheta,distanceMM);
    float3 pos=float3(0.,height,0.);
    float3 sunDir=float3(0.,sunCosTheta,-sqrt(max(0.,1.-sunCosTheta*sunCosTheta)));
    float3 columns;
    _TransmittanceLUT[input.DispatchThreadID.xy]=float4(getSunTransmittance(pos,sunDir,distanceMM,columns),1.);
    uint width,heightTex;_TransmittanceLUT.GetDimensions(width,heightTex);
    if(IsPackedAtmosphereTransmittanceLUT(uint2(width,heightTex)))
        _TransmittanceLUT[input.DispatchThreadID.xy+uint2((uint)tLUTRes.x,0)]=
            float4(AtmosphereSpectralSolarTransmission(columns,_AtmosphereMie.x+_AtmosphereMie.y),1.);
}


//----------------------------------------------------------TransmittanceLUT Gen end-----------------------------------------------------------------
const static float mulScattSteps = 20.0f;
//#define sqrtSamples 8
const static int sqrtSamples = 8;

float3 getSphericalDir(float theta, float phi) 
{
     float cosPhi = cos(phi);
     float sinPhi = sin(phi);
     float cosTheta = cos(theta);
     float sinTheta = sin(theta);
     return float3(sinPhi*sinTheta, cosPhi, sinPhi*cosTheta);
}

// Calculates Equation (5) and (7) from the paper.
void getMulScattValues(float3 pos, float3 sunDir, out float3 lumTotal, out float3 fms, out float3 groundTotal)
{
    lumTotal = 0.0.xxx;
    groundTotal = 0.0.xxx;
    fms = 0.0.xxx;
    
    float invSamples = 1.0/float(sqrtSamples*sqrtSamples);
    for (int i = 0; i < sqrtSamples; i++) {
        for (int j = 0; j < sqrtSamples; j++) 
        {
            // This integral is symmetric about theta = 0 (or theta = PI), so we
            // only need to integrate from zero to PI, not zero to 2*PI.
            float theta = PI * (float(i) + 0.5) / float(sqrtSamples);
            float phi = safeacos(1.0 - 2.0*(float(j) + 0.5) / float(sqrtSamples));
            float3 rayDir = getSphericalDir(theta, phi);
            
            AtmosphereRayDomain domain=AtmosphereDomain(AtmosphereObserver(AtmosphereAnchor()+(pos-float3(0,groundRadiusMM,0))*1e6),rayDir);
            float tMax=domain.end_m*1e-6;
            float groundDist=domain.ground?tMax:-1;
            
            float cosTheta = dot(rayDir, sunDir);
    
            float miePhaseValue = getMiePhaseWithG(cosTheta,_AtmosphereDensity.w);
            float rayleighPhaseValue = getRayleighPhase(-cosTheta);
            
            float3 lum = 0.0.xxx, lumFactor = 0.0.xxx, transmittance = 1.0.xxx;
            for (float stepI = 0.0; stepI < mulScattSteps; stepI += 1.0) {
                float t,dt;
                AtmosphereQuadratureSegment(stepI,mulScattSteps,tMax,t,dt);
                float3 newPos = pos + t*rayDir;

                float3 rayleighScattering, extinction;
                float mieScattering;
                getScatteringValuesWithMedium(newPos, _AtmosphereMie.xy, _AtmosphereDensity, _AtmosphereOzone, rayleighScattering, mieScattering, extinction);

                float3 sampleTransmittance = exp(-dt*extinction);
                
                // Integrate within each segment.
                float3 scatteringNoPhase = rayleighScattering + mieScattering;
                float3 scatteringF = scatteringNoPhase*AtmosphereSegmentIntegral(extinction,dt);
                lumFactor += transmittance*scatteringF;
                
                // This is slightly different from the paper, but I think the paper has a mistake?
                // In equation (6), I think S(x,w_s) should be S(x-tv,w_s).
                float3 sunTransmittance = getValFromTLUT(tLUTRes, newPos, sunDir);

                float3 rayleighInScattering = rayleighScattering*rayleighPhaseValue;
                float mieInScattering = mieScattering*miePhaseValue;
                float3 inScattering = (rayleighInScattering + mieInScattering)*sunTransmittance;

                // Integrated scattering within path segment.
                float3 scatteringIntegral = inScattering*AtmosphereSegmentIntegral(extinction,dt);

                lum += scatteringIntegral*transmittance;
                transmittance *= sampleTransmittance;
            }
            
            if (domain.ground) {
                float3 hitPos = pos + groundDist*rayDir;
                const float3 normal = normalize(hitPos);
                const float nDotL = saturate(dot(normal,sunDir));
                if (nDotL > 0.0) {
                    hitPos = normal*groundRadiusMM;
                    // LUT is per unit directional irradiance; Lambertian outgoing radiance is rho E cos(theta) / pi.
                    const float3 groundL = transmittance*_AtmosphereOzone.w*
                        getValFromTLUT(tLUTRes,hitPos,sunDir)*(nDotL/PI);
                    lum += groundL;
                    groundTotal += groundL*invSamples;
                }
            }
            
            fms += lumFactor*invSamples;
            lumTotal += lum*invSamples;
        }
    }
}

RWTexture2D<float4> _MultScatterLUT;
//32*32
[numthreads(16,16,1)]
void MultiScattGen (CSInput input)
{
    if(any(input.DispatchThreadID.xy>=uint2(msLUTRes)))return;
    float2 uv = (float2)input.DispatchThreadID.xy + 0.5.xx;
    uv /= (msLUTRes);
    float sunCosTheta = 2.0*uv.x - 1.0;
    float sunTheta = safeacos(sunCosTheta);
    float height = lerp(groundRadiusMM, atmosphereRadiusMM, uv.y);
    
    float3 pos = float3(0.0, height, 0.0); 
    float3 sunDir = normalize(float3(0.0, sunCosTheta, -sin(sunTheta)));
    float3 lum, f_ms, groundLum;
    getMulScattValues(pos, sunDir, lum, f_ms, groundLum);
    // Equation 10 from the paper.
    float3 psi = saturate(lum / max(1.0-f_ms,1e-4)); 
    _MultScatterLUT[input.DispatchThreadID.xy] = float4(psi,1.0);
    // Apply exactly the same multiple-scattering closure and saturation to
    // each RGB component; ground is a nonnegative subset of the total.
    uint w,h;_MultScatterLUT.GetDimensions(w,h);
    if(w>=2u*(uint)msLUTRes.x)
    {
        const float3 groundPsi=psi*saturate(groundLum/max(lum,1e-6));
        _MultScatterLUT[input.DispatchThreadID.xy+uint2((uint)msLUTRes.x,0)]=float4(groundPsi,1);
    }
}
#include "atmosphere_ms_iterate.hlsli"
#include "atmosphere_ms_fast.hlsli"
//----------------------------------------------------------MultScatterLUT Gen end-----------------------------------------------------------------

// Buffer C calculates the actual sky-view! It's a lat-long map (or maybe altitude-azimuth is the better term),
// but the latitude/altitude is non-linear to get more resolution near the horizon.
#define numScatteringSteps 32
float3 raymarchScattering(float3 pos, 
                              float3 rayDir, 
                              float3 sunDir,
                              float tMax,
                              float numSteps,float split,out float3 viewT) {
    float cosTheta = dot(rayDir, sunDir);
    
	float miePhaseValue = getMiePhaseWithG(cosTheta,_AtmosphereDensity.w);
	float rayleighPhaseValue = getRayleighPhase(-cosTheta);
    
    float3 lum = 0.0.xxx;
    float3 transmittance = 1.0.xxx;
    for (float i = 0.0; i < numSteps; i += 1.0) 
    {
        float t,dt;
        if(split>0. && split<tMax)
        {
            float halfN=numSteps*.5;
            bool after=i>=halfN;
            AtmosphereQuadratureSegment(after?i-halfN:i,halfN,after?tMax-split:split,t,dt);
            t+=after?split:0.;
        }
        else AtmosphereQuadratureSegment(i,numSteps,tMax,t,dt);
        float3 newPos = pos + t*rayDir;  
        float3 rayleighScattering, extinction;
        float mieScattering;
        getScatteringValuesWithMedium(newPos, _AtmosphereMie.xy, _AtmosphereDensity, _AtmosphereOzone, rayleighScattering, mieScattering, extinction);
        float3 sampleTransmittance = exp(-dt*extinction);

        float3 sunTransmittance = getValFromTLUT(tLUTRes, newPos, sunDir);
        float3 psiMS = AtmosphereMultiScatterRay(newPos,sunDir,rayDir,rayleighScattering,mieScattering,_AtmosphereDensity.w,false);
        
        float3 inScattering = AtmosphereScatteringSource(rayleighScattering,mieScattering,rayleighPhaseValue,miePhaseValue,sunTransmittance,1.,psiMS);

        // Integrated scattering within path segment.
        float3 scatteringIntegral = inScattering*AtmosphereSegmentIntegral(extinction,dt);

        //lum += saturate(scatteringIntegral*transmittance);
        lum += scatteringIntegral*transmittance;
        
        transmittance *= sampleTransmittance;
    }
    viewT=transmittance;
    return lum;
}


float3 getSunDir(float time)
{
    //float altitude = getSunAltitude(time);
    //return normalize(float3(0.0, sin(altitude), -cos(altitude)));
    //return normalize(_SunDir.xyz);
    return -_MainLightPosition.xyz;
}

RWTexture2D<float4> _SkyLightLUT;
[numthreads(16,16,1)]
void SkyLightGen (CSInput input)
{
    if(any(input.DispatchThreadID.xy>=uint2(skyLUTRes)))return;
    float2 uv = (float2)input.DispatchThreadID.xy + 0.5.xx;
    uv /= skyLUTRes;

    float azimuthAngle = (uv.x - 0.5)*2.0*PI;
    float3 rawSunDir=getSunDir(0);
    rawSunDir=dot(rawSunDir,rawSunDir)>1e-12?normalize(rawSunDir):float3(0,1,0);
    float3 observer=AtmosphereObserver(_AtmosphereSkyObserver.xyz);
    float3 up=AtmosphereLocalUp(observer);
    float altitudeAngle=AtmosphereSkyElevationFromV(uv.y,observer);

    float cosAltitude = cos(altitudeAngle);
    float3 rayDir = float3(cosAltitude*sin(azimuthAngle), sin(altitudeAngle), -cosAltitude*cos(azimuthAngle));
    float sunAltitude = asin(clamp(dot(rawSunDir,up),-1.,1.));
    float3 sunDir = float3(0.0, sin(sunAltitude), -cos(sunAltitude));

    // Cylindrical symmetry about local up: generate in canonical north (+Y) coordinates.
    float3 canonical=AtmosphereAnchor()+float3(0,max(AtmosphereHeight(observer),0.),0);
    AtmosphereRayDomain domain=AtmosphereDomain(canonical,rayDir);
    float3 entry=AtmospherePlanetPositionMM(canonical)+rayDir*(domain.start_m*1e-6);
    float span=max(domain.end_m-domain.start_m,0.)*1e-6;
    // Resolve density near a tangent for orbital limb rays, not just the two shell endpoints.
    float split=clamp(-dot(entry,rayDir),0.,span);
    float3 viewT;
    float3 lum = raymarchScattering(entry, rayDir, sunDir, span, (float)numScatteringSteps, split,viewT);
    // w is set only for the actual view, keeping the IBL/cloud ambient reference unchanged.
    if(domain.ground&&AtmosphereAnalyticSurface()&&_AtmosphereSkyObserver.w>.5)
        lum+=viewT*AtmosphereGroundBoundaryFull(entry+rayDir*span,sunDir);
    _SkyLightLUT[input.DispatchThreadID.xy] = float4(lum,1.0f);
}