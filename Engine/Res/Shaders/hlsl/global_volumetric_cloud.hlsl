//info begin
//pass begin::
//name: CloudCompute
//vert: FullscreenVSMain
//pixel: ComputePSMain
//Cull: Back
//ZWrite: Off
//Stencil: {Ref:0,Comp:Equal,Pass:Keep}
//pass end::
//pass begin::
//name: CloudBlit
//vert: FullscreenVSMain
//pixel: BlitPSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Queue: Transparent
//Blend: One,Src
//pass end::
//pass begin::
//name: CloudBlitForegroundFog
//vert: FullscreenVSMain
//pixel: BlitForegroundFogPSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Queue: Transparent
//Blend: One,Src
//pass end::
//pass begin::
//name: CloudBlitAerial
//vert: FullscreenVSMain
//pixel: BlitAerialPSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Queue: Transparent
//Blend: One,Src
//pass end::
//pass begin::
//name: CloudBlitAerialFog
//vert: FullscreenVSMain
//pixel: BlitAerialFogPSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Queue: Transparent
//Blend: One,Src
//pass end::
//pass begin::
//name: M4UnifiedCompose
//vert: FullscreenVSMain
//pixel: M4UnifiedComposePS
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Blend: One,Zero
//Queue: Transparent
//pass end::
//pass begin::
//name: M4UnifiedPublish
//vert: FullscreenVSMain
//pixel: M4UnifiedPublishPS
//Cull: Back
//ZTest: Always
//ZWrite: Off
//Blend: One,Zero
//Queue: Transparent
//pass end::
//info end

#include "common.hlsli"
#include "geometry.hlsli"
#include "fullscreen_quad.hlsli"
#include "volumetric_fog_common.hlsli"

PerMaterialCBufferBegin
    float4 _Params;
    float3 _Absorption;
    float _padding0;
    float3 _Scattering;
    float _padding1;
    float _Exposure;
    float _StepSize;
    float _DensityMultply;
    float _Threshold;
    uint _CloudStartHeight;
    float _M4UnifiedHasFog;
    float _M4UnifiedReady;
    float _M4CloudReady;
    float4 _M4SkyColor;
    float4 _M4GroundColor;
PerMaterialCBufferEnd

TEXTURE3D(_MainTex)
TEXTURE2D(_NoiseTex)
TEXTURECUBE(RadianceTex)

#define _Speed _Params.z
#define _CloudZone _Params.xy

#define _G -0.3f
#define USE_DENSITY 1
#define MAX_STEP_COUNT 32
#define MAX_STEPS_LIGHTS 16
#define DENSITY_THRESHOLD 0.0001
#define GOLDEN_RATIO 1.61803398875
#define PYHCICS_CLOUD 0
#define SUN_LIGHT_POWER 200
#define MAX_CLOUD_DIST 200000
#define INV_CLOUD_THINKNESS 5e-05

FullScreenPSInput FullscreenVSMain(FullScreenVSInput i);

struct AABB
{
    float3 min;
    float3 max;
};

bool Intersect(Ray r, AABB aabb, out float t0, out float t1)
{
    float3 invR = 1.0 / r.d;
    float3 tbot = invR * (aabb.min - r.o);
    float3 ttop = invR * (aabb.max - r.o);
    float3 tmin = min(ttop, tbot);
    float3 tmax = max(ttop, tbot);
    float2 t = max(tmin.xx, tmin.yz);
    t0 = max(t.x, t.y);
    t = min(tmax.xx, tmax.yz);
    t1 = min(t.x, t.y);

    return t0 <= t1;
}
float Remap(float x, float a, float b, float c, float d)
{
    return (((x - a) / (b - a)) * (d - c)) + c;
}

float3 ToCloudSpace(float3 world_pos)
{
    static const int kGridSize = 1000;
    //snap to grid
    float3 center = ((int3)_CameraPos.xyz / kGridSize) * kGridSize + kGridSize / 2;
    center.y = 0;
    float3 pos = (world_pos - center) / (_CloudZone.y * 0.5);
    return (pos * 0.5 + 0.5);
}
float EvalDensity(float3 pos,float atten=1.0f)
{
    pos.x += _Speed * _Time.x * 20000;
    float3 uvw = ToCloudSpace(pos);
    float4 noise = SAMPLE_TEXTURE3D_LOD(_MainTex,g_LinearWrapSampler,uvw,1);
    float wfbm = noise.y * 0.625 + noise.z * 0.25 + noise.w * 0.125;
    float cloud = Remap(noise.x, wfbm-1.0, 1.0,0.0,1.0);
    cloud = Remap(cloud,0.85,1.0,0.0,1.0);
    cloud = smoothstep(_Threshold,1.0,cloud);
    atten *= _DensityMultply;
    return cloud * atten;
}
float3 BeerLambert(float3 sigma_a,float d)
{
    return exp(-sigma_a * d);
}
float Phase(float g,float vl)
{
    float g2 = g * g;
    float denom = 1 + g2 - 2 * g * vl;
    return 1 / (4 * PI) * (1 - g2) / pow(denom, 1.5);
    // float denom = 1 + g * g - 2 * g * vl;
    // return 1 / (4 * PI) * (1 - g * g) / (denom * sqrt(vl));
}

float3 EvalNormal(float3 p)
{
    float2 e = float2(.1, 0);
  float3 n = EvalDensity(p) - float3(
    EvalDensity(p-e.xyy),
    EvalDensity(p-e.yxy),
    EvalDensity(p-e.yyx));

  return normalize(n);
}

// https://twitter.com/FewesW/status/1364629939568451587/photo/1
float3 MultipleOctaves(float extinction, float mu, float stepL,float3 sigma_t)
{
    float3 luminance = float3(0,0,0);
    const float octaves = 4.0;
    
    // Attenuation
    float a = 1.0;
    // Contribution
    float b = 1.0;
    // Phase attenuation
    float c = 1.0;
    
    float phase;
    for(float i = 0.0; i < octaves; i++)
    {
        // Two-lobed HG
        phase = lerp(Phase(-0.1 * c, mu), Phase(0.3 * c, mu), 0.7);
        luminance += b * phase * BeerLambert(extinction * sigma_t * a,stepL);// exp(-stepL * extinction * sigma_t * a);
        // Lower is brighter
        a *= 0.2;
        // Higher is brighter
        b *= 0.5;
        c *= 0.5;
    }
    return luminance;
}

float3 LightMarch(float3 p,float cos_theta,float3 light_dir,float dist,float3 sigma_t)
{
    float3 in_scattering = float3(0,0,0);
    float light_step_size = dist / MAX_STEPS_LIGHTS;
    float light_step_div = 1.0f / (float)MAX_STEPS_LIGHTS;
    float density = 0.0f;
    float total_dis = 0.0f;
    [loop]
    for (uint light_step = 0; light_step < MAX_STEPS_LIGHTS; light_step++)
    {
        float3 sample_light_pos = p + light_dir * (light_step + 0.5f) * light_step_size;
        float cur_density = EvalDensity(sample_light_pos);
        if (cur_density > DENSITY_THRESHOLD)
            density += cur_density * light_step_div;
    }
    float3 transmittance = MultipleOctaves(density, cos_theta, light_step_size * MAX_STEPS_LIGHTS * INV_CLOUD_THINKNESS, sigma_t);
    // Return product of Beer'is law and powder effect depending on the 
    // view direction angle with the light direction.
	return lerp(transmittance * 2.0 * (1.0 - (BeerLambert(density * 2.0 * sigma_t,light_step_size * INV_CLOUD_THINKNESS).x)), 
               transmittance, 
               0.5 + 0.5 * cos_theta);
}
float4 ComputePSMain(FullScreenPSInput input) : SV_Target
{
    float3 cam_dir = CloudAirRay(input.uv);
    Ray ray;
    ray.o = _CameraPos.xyz;
    ray.d = cam_dir;
    float3 p;
    Sphere is;
    is.c = _CameraPos.xyz;
    is.r = _CloudZone.x;
    Sphere os;
    os.c = _CameraPos.xyz;
    os.r = _CloudZone.y;
    if (RaySphereIntersection(ray,is,p) && dot(p-is.c, float3(0,1,0)) > 0)
    {
        float pot = dot(normalize(p-is.c), float3(0,1,0));
        float dist = distance(p,ray.o);
        if (dist > MAX_CLOUD_DIST)
            return float4(0,0,0,1);
        float4 dst = float4(0, 0, 0, 0);
        float step_size = (_CloudZone.y - _CloudZone.x) / MAX_STEP_COUNT;
        float step_div = 1.0f / (float)MAX_STEP_COUNT;
        float3 total_transmittance = float3(1,1,1);
        float3 accumulated_color = float3(0, 0, 0);
        //t same as e
        float3 sigma_t = max(_Absorption + _Scattering, 1e-6);
        float3 light_dir = _MainlightWorldPosition.xyz;
        float3 light_color = _DirectionalLights[0]._LightColor * SUN_LIGHT_POWER;
        float noise = SAMPLE_TEXTURE2D(_NoiseTex,g_LinearWrapSampler,input.uv).r;
        uint uFrame = uint(_Time.w);
        float offset = frac(noise + float(uFrame % 32) / GOLDEN_RATIO);
        float cos_theta = dot(cam_dir, light_dir) * 0.5 + 0.5;
        float phase = lerp(Phase(_G, cos_theta),Phase(-_G, cos_theta),0.7);
        float ambient_intensity = 0.25;
        ray.o = p + ray.d * offset * step_size;
        float3 virtual_center = _CameraPos.xyz;
        virtual_center.y += _CloudZone.x * 2;
        [loop]
        for (uint step = 0; step < MAX_STEP_COUNT; step++)
        {
            float3 sample_pos = ray.o + ray.d * (step + 0.5f) * step_size;
            float density = EvalDensity(sample_pos,smoothstep(0.0,1.0,saturate(pot)));
            float3 sample_sigma_t = density * sigma_t;
            float3 sample_sigma_s = density * _Scattering;
            if (density > DENSITY_THRESHOLD)
            {
                float3 ambient = SAMPLE_TEXTURECUBE_LOD(RadianceTex,g_LinearWrapSampler,normalize(sample_pos - virtual_center),0).rgb;
                //In-Scattering
                float3 in_scattering = float3(0,0,0);
                Ray light_ray;
                light_ray.o = sample_pos;
                light_ray.d = light_dir;
                float t2,t3;
                float3 p2;
                if (RaySphereIntersection(light_ray,os,p2))
                {
                    float dist = length(p2 - light_ray.o);
                    in_scattering = LightMarch(sample_pos,cos_theta,-light_dir,dist,sigma_t);
                    float3 luminance = ambient_intensity * ambient + light_color * phase * in_scattering;
                    luminance *= sample_sigma_s;
                    float3 cur_transmittance = BeerLambert(sample_sigma_t, step_size * INV_CLOUD_THINKNESS);
                    // Better energy conserving integration
                    // "From Physically based sky, atmosphere and cloud rendering in Frostbite" 5.6
                    // by Sebastian Hillaire.
                    accumulated_color += total_transmittance * (luminance - luminance * cur_transmittance) / sample_sigma_t;
                    total_transmittance *= cur_transmittance;
                    if (length(total_transmittance) < 0.001)
                    {
                        total_transmittance = float3(0, 0, 0);
                        break;
                    }
                }
            }
        }
        float alpha = saturate(length(total_transmittance));
        return float4(accumulated_color * _Exposure, alpha);
    }
    return float4(0,0,0,1);
}

TEXTURE2D(_CloudTex);
Texture2D<float> _CloudOpacityRayDistance;
bool CloudNeedsUpsampling(uint2 size)
{
    return any(size != uint2(_ScreenParams.zw));
}
float4 LoadCloudBlitInput(float2 uv)
{
    uint2 size;
    _CloudTex.GetDimensions(size.x, size.y);
    if (CloudNeedsUpsampling(size))
        return SAMPLE_TEXTURE2D_LOD(_CloudTex,g_LinearClampSampler,uv,0);
    return SAMPLE_TEXTURE2D_LOD(_CloudTex,g_PointClampSampler,uv,0);
}

// Ray distance zero means empty; do not interpolate this sentinel into valid
// cloud distances. Weight range by coverage over the same bilinear footprint.
float LoadCloudBlitDistance(float2 uv)
{
    uint2 size;
    _CloudOpacityRayDistance.GetDimensions(size.x, size.y);
    if (!CloudNeedsUpsampling(size))
        return _CloudOpacityRayDistance.SampleLevel(g_PointClampSampler,uv,0);
    float2 texel = uv * size - 0.5;
    int2 base = int2(floor(texel));
    float2 f = frac(texel);
    float weight = 0, distance = 0;
    [unroll] for (int y=0; y<2; ++y)
    {
        [unroll] for (int x=0; x<2; ++x)
        {
            int2 p = clamp(base + int2(x,y), int2(0,0), int2(size)-1);
            float d = _CloudOpacityRayDistance.Load(int3(p,0));
            float opacity = saturate(1-_CloudTex.Load(int3(p,0)).a);
            if (d > 0 && isfinite(d))
            {
                float w = (x ? f.x : 1-f.x) * (y ? f.y : 1-f.y) * opacity;
                weight += w;
                distance += w*d;
            }
        }
    }
    return weight > 0 ? distance/weight : 0;
}

float4 BlitPSMain(FullScreenPSInput input) : SV_Target
{
    float4 cloud = LoadCloudBlitInput(input.uv);
    cloud.rgb *= GetPreExposure();
    return cloud;
}

float4 BlitForegroundFogPSMain(FullScreenPSInput input) : SV_Target
{
    float4 cloud = LoadCloudBlitInput(input.uv);
    // Neutral for uncovered pixels; sample the current view's fog only for actual cloud coverage.
    if (cloud.a < 1.0f && _volumetric_fog_enabled > 0.5f)
    {
        const float distance_m = LoadCloudBlitDistance(input.uv);
        if (distance_m > 0.0 && isfinite(distance_m))
        {
            const float3 ray = CloudAirRay(input.uv);
            // Froxel slices are view-space Z, not Euclidean ray distance.
            const float view_depth = distance_m * mul(_MatrixV, float4(ray, 0.0f)).z;
            cloud.rgb = ApplyVolumetricFogPremultiplied(cloud.rgb, 1.0f - cloud.a, input.uv, view_depth);
        }
    }
    // Match the fog composite and ordinary cloud blit: one pre-exposure multiply, alpha unchanged.
    cloud.rgb *= GetPreExposure();
    return cloud;
}

#include "cloud_aerial_prefix.hlsli"
Texture3D<float4> _CloudAerialL;
Texture3D<float4> _CloudAerialT;
float4 ComposeCloudAerial(FullScreenPSInput input, bool fog)
{
    float4 cloud=LoadCloudBlitInput(input.uv);
    float distance_m=cloud.a<1 ? LoadCloudBlitDistance(input.uv) : 0;
    if (cloud.a<1 && distance_m>0 && isfinite(distance_m))
    {
        float view_z=distance_m*mul(_MatrixV,float4(CloudAirRay(input.uv),0)).z;
        float begin_z=CloudAirStartZ(fog);
        float opacity=1-cloud.a;
        if(view_z>begin_z && _ProjectionParams.z>begin_z)
        {
            uint w,h,n;
            _CloudAerialT.GetDimensions(w,h,n);
            float index=CloudAirSliceU(view_z,begin_z)*(n-1);
            uint lo=min((uint)index,n-2);
            float a=CloudAirSliceZ((float)lo/(n-1),begin_z);
            float b=CloudAirSliceZ((float)(lo+1)/(n-1),begin_z);
            float3 uvw=float3(input.uv,(lo+saturate((view_z-a)/max(b-a,1e-6))+0.5)/n);
            cloud.rgb=cloud.rgb*_CloudAerialT.SampleLevel(g_LinearClampSampler,uvw,0).rgb+
                      opacity*_CloudAerialL.SampleLevel(g_LinearClampSampler,uvw,0).rgb;
        }
        if(fog) cloud.rgb=ApplyVolumetricFogPremultiplied(cloud.rgb,opacity,input.uv,view_z);
    }
    cloud.rgb*=GetPreExposure();
    return cloud;
}
float4 BlitAerialPSMain(FullScreenPSInput input) : SV_Target {return ComposeCloudAerial(input,false);}
float4 BlitAerialFogPSMain(FullScreenPSInput input) : SV_Target {return ComposeCloudAerial(input,true);}

#include "atmosphere_common.hlsli"
#include "atmosphere_solar_disk.hlsli"
#include "m4_unified_air.hlsli"

Texture2D<float4> _M4SurfaceBackground;
Texture2D<float> _M4SurfaceDepth;

Texture2D<float4> _M4SkyDeltaL;
Texture2D<float4> _M4SkyDeltaT;

// Endpoint differences use the same cloud/fog integral as the finite-distance
// prefix. Reject neighbours on the other side of a planetary silhouette.
void QueryAtmosphereSkyDelta(float2 uv,AtmosphereRayDomain domain,float3 observer,out float3 L,out float3 T)
{
    L=0;T=0;
    if(domain.end_m<=domain.start_m)return;
    uint w,h;_M4SkyDeltaL.GetDimensions(w,h);
    float2 size=float2(w,h),p=uv*size-.5;
    int2 cell=(int2)floor(p);float2 f=frac(p);
    float weights=0.;
    [unroll]for(int y=0;y<2;y++)[unroll]for(int x=0;x<2;x++)
    {
        int2 c=clamp(cell+int2(x,y),int2(0,0),int2(w,h)-1);
        float2 q=(float2(c)+.5)/size;
        AtmosphereRayDomain d=AtmosphereDomain(observer,CloudAirRay(q));
        if(d.ground!=domain.ground||d.end_m<=d.start_m)continue;
        float wgt=(x?f.x:1-f.x)*(y?f.y:1-f.y);
        L+=wgt*_M4SkyDeltaL.Load(int3(c,0)).rgb;
        T+=wgt*_M4SkyDeltaT.Load(int3(c,0)).rgb;
        weights+=wgt;
    }
    if(weights>1e-5){L/=weights;T/=weights;}
}

float4 M4UnifiedComposePS(FullScreenPSInput input):SV_TARGET
{
    float3 bg=_M4SurfaceBackground.SampleLevel(g_PointClampSampler,input.uv,0).rgb;
    if(_M4UnifiedReady<.5)return float4(bg,1);
    float pe=max(GetPreExposure(),1e-6);
    float deviceDepth=_M4SurfaceDepth.SampleLevel(g_PointClampSampler,input.uv,0);
    bool sky=DeviceDepthToLogic(deviceDepth)>=1;
    float3 ray=CloudAirRay(input.uv);
    float cosine=max(mul(_MatrixV,float4(ray,0)).z,.001);
    float3 observer=AtmosphereObserver(_CameraPos.xyz);
    AtmosphereRayDomain domain=AtmosphereDomain(observer,ray);
    float end=sky?domain.end_m:LinearEyeDepth(deviceDepth,_ProjectionParams.y,_ProjectionParams.z)/cosine;
    float3 le=0,te=1;
    if(!sky)QueryAtmosphereRadial(input.uv,end,le,te);
    // Same sun definition and sky presentation; opaque input is still un-fogged HDR.
    float3 tint=sky?AtmosphereSkyTint(float3(0,dot(ray,AtmosphereLocalUp(observer)),0),_M4SkyColor.rgb,_M4GroundColor.rgb):1.xxx;
    le*=tint;
    float3 boundary=sky?0.xxx:max(bg/pe,0);
    float3 sun;
    if(sky&&AtmosphereMainSun(sun))
    {
        if(!domain.ground)boundary=AtmosphereSolarBoundary(ray,sun,g_EnvironmentIntensity)*tint;
        else if(AtmosphereAnalyticSurface())
        {
            float3 ground=AtmospherePlanetPositionMM(observer)+ray*(domain.end_m*1e-6);
            boundary=AtmosphereGroundBoundaryFull(ground,sun)*max(_MainlightColor,0)*max(g_EnvironmentIntensity,0)*tint;
        }
    }
    float3 terminal=le+te*boundary;
    if(sky)
    {
        float3 deltaL,deltaT;
        QueryAtmosphereSkyDelta(input.uv,domain,observer,deltaL,deltaT);
        terminal=max(bg/pe+deltaL*tint+deltaT*boundary,0.);
    }
    if(_M4CloudReady<.5)return float4(max(terminal,0)*pe,1);
    float4 cloud=LoadCloudBlitInput(input.uv);
    float Tc=saturate(cloud.a);
    if(Tc>.99999)return float4(max(terminal,0)*pe,1);
    float dc=LoadCloudBlitDistance(input.uv);
    if(dc<=0||dc>=end||!isfinite(dc))return float4(max(terminal,0)*pe,1);
    float3 lf,tf;QueryAtmosphereRadial(input.uv,dc,lf,tf);lf*=tint;
    return float4(max((1.-Tc)*lf+tf*cloud.rgb+Tc*terminal,0)*pe,1);
}

Texture2D<float4> _M4UnifiedResult;
float4 M4UnifiedPublishPS(FullScreenPSInput i):SV_TARGET {return float4(_M4UnifiedResult.SampleLevel(g_PointClampSampler,i.uv,0).rgb,1);}
