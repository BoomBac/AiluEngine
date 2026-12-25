#include "cs_common.hlsli"
#include "../geometry.hlsli"
#include "../atmosphere_common.hlsli"
#pragma kernel CloudMain
#pragma multi_compile CloudMain _ _CLOUD_HIGH_ORDER_TRANSPORT
#pragma kernel CloudHODensityBake
#pragma multi_compile CloudMain _QUALITY_LOW _QUALITY_HIGH _QUALITY_ECONOMY
#pragma multi_compile CloudMain _ _TILE_RENDER
#pragma multi_compile CloudMain _ _UNIFIED_CLOUD_SUN_SCATTERING
#pragma multi_compile CloudMain _ _LOW_SUN_CLOUD_SELF_SHADOW
#pragma kernel CloudAngularProbe
#pragma multi_compile CloudAngularProbe _ _CLOUD_DIFFUSE_SH
#pragma multi_compile CloudAngularProbe _QUALITY_LOW _QUALITY_HIGH _QUALITY_ECONOMY
#pragma multi_compile CloudAngularProbe _ _UNIFIED_CLOUD_SUN_SCATTERING
#pragma multi_compile CloudAngularProbe _ _LOW_SUN_CLOUD_SELF_SHADOW
#pragma kernel CloudReprojection
#pragma kernel CloudTileScatter
#pragma kernel CloudTileWarmupFill
#pragma kernel CloudTileReprojectV2
#pragma kernel CloudSolarAtlasBake
#pragma kernel CloudAerialPrefix
#pragma kernel M4GroundIndirectBake
#pragma kernel M4UnifiedAirPrefix
#pragma kernel M4TransportDensityBake
#pragma kernel M4TransportSolarBake
#pragma kernel M4TransportGroundSourceBake
#pragma kernel M4TransportGroundCloudBake
#pragma kernel M4TransportIncidentBake
#pragma kernel M4TransportWeightsBake
#pragma kernel M4TransportConvolve
#pragma kernel M4ApproxDensityBake
#pragma kernel M4ApproxSolarSweep
#pragma kernel M4ApproxCoarseBake
#pragma kernel M4ApproxClearBake
#pragma kernel M4ApproxAmbientBake
#pragma kernel M4ApproxIncidentBake
#pragma kernel M4ApproxConvolve

#define THREAD_NUM 8

CBUFFER_START(CloudInfo)
    float4 _CloudTex_TexelSize;
    float3 _BaseWorldPos;
    float _height;
    float4 _Params;
    float3 _Absorption;
    float _Exposure;
    float3 _Scattering;
    float _DensityMultply;
    float _Threshold;
    float _thickness;
    uint2 _pixel_offset;
    float2 _JitterPrev;
    float2 _JitterCur;
    // Atlas-only constants appended to preserve the existing packed offsets.
    float4 _CloudSolarFootprint;    // minimum world XZ, extent XZ (metres)
    float4 _CloudSolarBakeOptions;  // receiver Y, coefficient-to-metres, steps, optional target step length (metres)
    float4 _CloudRegionBounds0, _CloudRegionBounds1, _CloudRegionBounds2, _CloudRegionBounds3;
    float4 _CloudRegionShape0, _CloudRegionShape1, _CloudRegionShape2, _CloudRegionShape3;
    float4 _CloudRegionDensity;
    float _CloudRegionCount;
    float _CloudUndersideFill;
    float4 _CloudWindAdvection; // world-space cloud displacement shared with local volumes
    float4 _CloudCoverageWorld; // minimum XZ, inverse extent XZ
    float _CloudCoverageAdvected; // 1: moving base coverage + fixed paint coefficients
    float _CloudStructureMask;       // one bit per authored region with a structure volume
    float _CloudStructureSliceCount; // number of 64-voxel Z slabs in the volume
    float4 _HeroCloudOptions;  // strength, minimum world-space voxel scale (metres)
    float4 _HeroCloudRow0, _HeroCloudRow1, _HeroCloudRow2;
    float _CloudGroundAlbedo;
    // Transport constants are part of the same compute parameter block to avoid duplicate b0.
    float _CloudAerialHasFog;
float _M4TransportMode;
float4 _M4AtmosphereMie;
float4 _AtmosphereDensity;
float4 _AtmosphereOzone;
float4 _M4SolarU, _M4SolarV, _M4SolarBounds; // x: solar enabled; y: receiver shell base; z: ground field enabled
#if defined(_CLOUD_DIFFUSE_SH)
    float4 _CloudProbeAnchor; // xyz fixed world receiver, w = cube face
    float4 _CloudProbeControls; // x: include cloud, y: sample direct air shadow
    float4 _CloudProbeSkyTint,_CloudProbeGroundTint;
#endif
    // High-order transport snapshot/query are independent of view history.
    float4 _HOSnapshotLo, _HOSnapshotExtent, _HOSnapshotSlice;
    float4 _HOFieldLo, _HOFieldExtent, _HOFieldShift;
    float4 _TilePhaseParams; // phase xy, current stamp z
    float4 _V2CameraStamp0,_V2CameraStamp1,_V2CameraStamp2,_V2CameraStamp3;
    float4 _V2RightFx0,_V2RightFx1,_V2RightFx2,_V2RightFx3;
    float4 _V2UpFy0,_V2UpFy1,_V2UpFy2,_V2UpFy3;
    float4 _V2ForwardOx0,_V2ForwardOx1,_V2ForwardOx2,_V2ForwardOx3;
    float4 _V2Misc0,_V2Misc1,_V2Misc2,_V2Misc3;
CBUFFER_END

TEXTURE3D(_ShapeNoise)
TEXTURE3D(_DetailNoise)
TEXTURE3D(_CloudStructure)
TEXTURE3D(_HeroCloudDensity)
TEXTURE2D(_NoiseTex)
TEXTURE2D(_CameraDepthTexture)
TEXTURE2D(_WeatherMap)
TEXTURE2D(_CloudCoveragePaint)

RWTEXTURE2D(_CloudTex,float4)
RWTexture2D<float> _CloudOpacityRayDistance; // opacity-weighted ray metres; 0 = neutral/empty
RWTexture2D<float4> _CloudSolarBakeOutput;

#define TYPE_OFFSET _Params.w
#define _CloudZone float2(_height,_height + _thickness)


#if defined(_QUALITY_HIGH)
    #define MAX_STEP_COUNT 128
    #define MAX_STEPS_LIGHTS 8
#else
    #define MAX_STEP_COUNT 32
    #define MAX_STEPS_LIGHTS 8
#endif

#define BLOCK_WIDTH 4
#define CLOUD_BASE_FREQ .00003
#define CLOUD_DETAIL_FREQ .0019
#define GOLDEN_RATIO 1.61803398875

// Utility function that maps a value from one range to another.
 //GPU Pro7 2.4
float Remap( float original_value, float original_min,float original_max, float new_min, float new_max)
{
    return new_min + (((original_value - original_min) /
        ( original_max - original_min)) * (new_max - new_min));
}

float Phase(float g,float vl)
{
    float g2 = g * g;
    float denom = 1 + g2 - 2 * g * vl;
    return 1 / (4 * PI) * (1 - g2) / pow(denom, 1.5);
    // float denom = 1 + g * g - 2 * g * vl;
    // return 1 / (4 * PI) * (1 - g * g) / (denom * sqrt(vl));
}

#if defined(_CLOUD_HIGH_ORDER_TRANSPORT)
Texture3D<float4> _HOFieldA, _HOFieldB, _HOFieldC, _HOFieldD;
#endif
#include "cloud_fog_trial.hlsli"

RWTexture3D<float> _HOSnapshotOut;
[numthreads(4,4,4)]
void CloudHODensityBake(uint3 tid : SV_DispatchThreadID)
{
    uint3 dim;
    _HOSnapshotOut.GetDimensions(dim.x,dim.y,dim.z);
    if(tid.x>=dim.x || tid.y>=dim.y || tid.z>=(uint)_HOSnapshotSlice.y) return;
    tid.z+=(uint)_HOSnapshotSlice.x;
    if(tid.z>=dim.z) return;
    float3 p=_HOSnapshotLo.xyz+(float3(tid)+.5)*_HOSnapshotExtent.xyz/dim;
    // Actual authored medium, no view LOD or Hero (unsupported for this version).
    float sigma=EvalTrialDensity(p, TrialCloudHeight(p), 0.0, false)*TrialCloudExtinction().x;
    _HOSnapshotOut[tid]=isfinite(sigma)?max(sigma,0):0;
}


[shader("compute")]
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudSolarAtlasBake(CSInput input)
{
    uint2 size;
    _CloudSolarBakeOutput.GetDimensions(size.x, size.y);
    uint2 pixel_index = input.DispatchThreadID.xy;
    if (any(pixel_index >= size))
        return;

    const float4 invalid = float4(1, 0, 0, 0);
    float3 toward_sun;
    if ((_Params.x < 0.5 && _CloudRegionCount < 0.5 && _HeroCloudOptions.x <= 0.0) || !TrialCloudSun(toward_sun) || toward_sun.y <= 0.05 ||
        !all(isfinite(_CloudSolarFootprint)) || any(_CloudSolarFootprint.zw <= 0.0) ||
        !all(isfinite(_CloudSolarBakeOptions.xyz)) ||
        abs(_CloudSolarBakeOptions.y - kTrialCloudCoefficientToPerMeter) > 1e-6)
    {
        _CloudSolarBakeOutput[pixel_index] = invalid;
        return;
    }

    const float2 uv = (float2(pixel_index) + 0.5) / float2(size);
    const float2 xz = _CloudSolarFootprint.xy + uv * _CloudSolarFootprint.zw;
    const float3 receiver = float3(xz.x, _CloudSolarBakeOptions.x, xz.y);
    // A receiver on or inside the cloud would only cover a partial solar
    // column; the fog path uses this atlas solely below cloud base.
    if (!TrialCloudSettingsValid() || CloudSphereTerm(receiver, _height) >= 0.0)
    {
        _CloudSolarBakeOutput[pixel_index] = invalid;
        return;
    }

    const uint steps = (uint)clamp(_CloudSolarBakeOptions.z, 1.0, 128.0);
    const float density_length = IntegrateTrialCloudSolarDensity(receiver, toward_sun, steps, false, _CloudSolarBakeOptions.w);
    const float3 transmittance = exp(-TrialCloudExtinction() * density_length);
    // Bake the same horizon fade for ground and fog, including the debug optical depth.
    const float sun_fade = smoothstep(0.05, 0.18, toward_sun.y);
    const float shadow = lerp(1.0, saturate(dot(transmittance, kTrialCloudLuminance)), sun_fade);
    _CloudSolarBakeOutput[pixel_index] = float4(shadow, -log(max(shadow, 1e-20)), 0, 1);
}

[shader("compute")]
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudMain(CSInput input)
{
    uint2 pixel_index = input.DispatchThreadID.xy;
    uint w,h; _CloudTex.GetDimensions(w,h);
    if (pixel_index.x >= w || pixel_index.y >= h) return;
#if defined(_TILE_RENDER)
    uint2 actual_pixel=min(pixel_index*2u+uint2(_TilePhaseParams.xy),uint2(_CloudTex_TexelSize.zw)-1u);
    float2 uv=(actual_pixel+0.5.xx)*_CloudTex_TexelSize.xy;
#else
    float2 uv=(pixel_index+0.5.xx)*_CloudTex_TexelSize.xy;
#endif
    // An unconfigured view has no cloud medium. All supported density sources share one integrator.
    float ray_distance_m = 0.0;
    float4 cloud = float4(0, 0, 0, 1);
    if (_Params.x >= 0.5 || _CloudRegionCount >= 0.5 || _HeroCloudOptions.x > 0.0)
        cloud = RenderTrialCloud(uv, ray_distance_m);
    _CloudTex[pixel_index] = cloud;
    _CloudOpacityRayDistance[pixel_index] = ray_distance_m;
}


Texture2D<float4> _TilePhaseColor;
Texture2D<float> _TilePhaseDistance;
RWTexture2D<uint> _TileOutputStamp;
Texture2D<float4> _V2Color0,_V2Color1,_V2Color2,_V2Color3;
Texture2D<float> _V2Distance0,_V2Distance1,_V2Distance2,_V2Distance3;
// A dispatch covering exactly phase target dimensions writes one parity of the persistent base.
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudTileScatter(CSInput input)
{
    uint2 q=input.DispatchThreadID.xy;uint w,h;_TilePhaseColor.GetDimensions(w,h);
    if(any(q>=uint2(w,h)))return;
    uint2 p=q*2u+uint2(_TilePhaseParams.xy);if(any(p>=uint2(_CloudTex_TexelSize.zw)))return;
    _CloudTex[p]=_TilePhaseColor.Load(int3(q,0));
    _CloudOpacityRayDistance[p]=_TilePhaseDistance.Load(int3(q,0));
    _TileOutputStamp[p]=uint(_TilePhaseParams.z);
}
// No stale phase may survive a scene/light/camera change. Fill a base block from the freshly sampled phase.
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudTileWarmupFill(CSInput input)
{
    uint2 p=input.DispatchThreadID.xy;if(any(p>=uint2(_CloudTex_TexelSize.zw)))return;
    uint2 q=p/2u;uint w,h;_TilePhaseColor.GetDimensions(w,h);q=min(q,uint2(w,h)-1u);
    _CloudTex[p]=_TilePhaseColor.Load(int3(q,0));
    _CloudOpacityRayDistance[p]=_TilePhaseDistance.Load(int3(q,0));
    _TileOutputStamp[p]=all((p&1u)==uint2(_TilePhaseParams.xy))?uint(_TilePhaseParams.z):0u;
}



float4 V2GetCameraStamp(uint i){if(i==0)return _V2CameraStamp0;if(i==1)return _V2CameraStamp1;if(i==2)return _V2CameraStamp2;return _V2CameraStamp3;}
float4 V2GetRightFx(uint i){if(i==0)return _V2RightFx0;if(i==1)return _V2RightFx1;if(i==2)return _V2RightFx2;return _V2RightFx3;}
float4 V2GetUpFy(uint i){if(i==0)return _V2UpFy0;if(i==1)return _V2UpFy1;if(i==2)return _V2UpFy2;return _V2UpFy3;}
float4 V2GetForwardOx(uint i){if(i==0)return _V2ForwardOx0;if(i==1)return _V2ForwardOx1;if(i==2)return _V2ForwardOx2;return _V2ForwardOx3;}
float4 V2GetMisc(uint i){if(i==0)return _V2Misc0;if(i==1)return _V2Misc1;if(i==2)return _V2Misc2;return _V2Misc3;}
float4 V2LoadColor(uint phase,int2 q){
    if(phase==0)return _V2Color0.Load(int3(q,0));
    if(phase==1)return _V2Color1.Load(int3(q,0));
    if(phase==2)return _V2Color2.Load(int3(q,0));
    return _V2Color3.Load(int3(q,0));
}
float V2LoadDistance(uint phase,int2 q){
    if(phase==0)return _V2Distance0.Load(int3(q,0));
    if(phase==1)return _V2Distance1.Load(int3(q,0));
    if(phase==2)return _V2Distance2.Load(int3(q,0));
    return _V2Distance3.Load(int3(q,0));
}
// Current missing-pixel world estimate from the current parity at its actual texel centres.
// Opacity-aware bilinear representative ray distance; original phase samples are immutable.
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudTileReprojectV2(CSInput input)
{
    uint2 p=input.DispatchThreadID.xy;uint2 size=uint2(_CloudTex_TexelSize.zw);
    if(any(p>=size))return;
    uint2 phase=uint2(_TilePhaseParams.xy);uint stamp=uint(_TilePhaseParams.z);uint pw,ph;_TilePhaseColor.GetDimensions(pw,ph);
    if(all((p&1u)==phase))
    {
        uint2 q=p/2u;_CloudTex[p]=_TilePhaseColor.Load(int3(q,0));_CloudOpacityRayDistance[p]=_TilePhaseDistance.Load(int3(q,0));_TileOutputStamp[p]=stamp;return;
    }
    float2 uv=(p+.5)*_CloudTex_TexelSize.xy;
    float3 ray=normalize(CloudAirRayVector(uv));
    float3 camera=_CameraPos.xyz;
    float deviceDepth=_CameraDepthTexture.SampleLevel(g_PointClampSampler,uv,0).r;
#if defined(_REVERSED_Z)
    bool surface=deviceDepth>0;
#else
    bool surface=deviceDepth<1;
#endif
    float surfaceD=surface?LinearEyeDepth(deviceDepth,_ProjectionParams.y,_ProjectionParams.z)/max(mul(_MatrixV,float4(ray,0)).z,1e-5):1e20;
    float2 sampleIndex=(float2(p)-float2(phase))*.5;
    int2 q0=int2(floor(sampleIndex));float2 fracQ=frac(sampleIndex);
    float4 spatial=0;float sd=0,sdw=0,minD=1e20,maxD=0,minO=1,maxO=0;
    float nearestD=0,nearestDist2=1e20;
    [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x)
    {
        int2 q=clamp(q0+int2(x,y),int2(0,0),int2(pw,ph)-1);
        float w=(x?fracQ.x:1-fracQ.x)*(y?fracQ.y:1-fracQ.y);
        float4 c=_TilePhaseColor.Load(int3(q,0));float d=_TilePhaseDistance.Load(int3(q,0));
        if(!all(isfinite(c))||!isfinite(d)||d<=0||d>=surfaceD){c=float4(0,0,0,1);d=0;}
        float o=saturate(1-c.a);
        spatial+=w*c;minO=min(minO,o);maxO=max(maxO,o);
        if(d>0&&o>0)
        {
            sd+=w*o*d;sdw+=w*o;minD=min(minD,d);maxD=max(maxD,d);
            float d2=dot(float2(q)-sampleIndex,float2(q)-sampleIndex);
            if(d2<nearestDist2){nearestDist2=d2;nearestD=d;}
        }
    }
    float spatialD=sdw>0?sd/sdw:0;
    float estimateD=spatialD;
    // Fallback is paired premultiplied radiance/T plus opacity-weighted representative depth.
    _CloudTex[p]=spatial;_CloudOpacityRayDistance[p]=spatialD;_TileOutputStamp[p]=0x80000001u;
    if(!(estimateD>0)||estimateD>=surfaceD||maxO<1e-5||!all(isfinite(ray)))return;
    uint rejectStage=2u;

    float3 rdx=normalize(CloudAirRayVector(uv+float2(_CloudTex_TexelSize.x,0)));
    float3 rdy=normalize(CloudAirRayVector(uv+float2(0,_CloudTex_TexelSize.y)));
    float footprint=max(1.0,estimateD*max(length(rdx-ray),length(rdy-ray)));
    float depthTolerance=max(2*footprint,min(maxD-minD,estimateD*.10));
    float4 colorSum=0;float weight=0,distanceSum=0,opacityWeight=0;uint oldest=stamp;
    [loop]for(uint sourcePhase=0;sourcePhase<4u;++sourcePhase)
    {
        uint2 parity=uint2(sourcePhase&1u,sourcePhase>>1u);
        if(all(parity==phase))continue;
        uint old=uint(V2GetCameraStamp(sourcePhase).w);if(old==0||old>stamp||stamp-old>3u)continue;
        rejectStage=max(rejectStage,3u);
        float3 preCam=V2GetCameraStamp(sourcePhase).xyz;
        float4 rightFx=V2GetRightFx(sourcePhase),upFy=V2GetUpFy(sourcePhase),fwdOx=V2GetForwardOx(sourcePhase),misc=V2GetMisc(sourcePhase);
        float3 windDelta=float3(misc.y,0,misc.z);
        float3 rel=camera+ray*estimateD-windDelta-preCam;
        float z=dot(rel,fwdOx.xyz);if(!(z>0))continue;
        float2 ndc=float2(dot(rel,rightFx.xyz)*rightFx.w/z+fwdOx.w,dot(rel,upFy.xyz)*upFy.w/z+misc.x);
        float2 preUV=ndc*float2(.5,-.5)+.5;
        if(any(preUV<0)||any(preUV>=1))continue;
        rejectStage=max(rejectStage,4u);
        float2 idx=(preUV*size-.5-float2(parity))*.5;
        int2 lo=int2(floor(idx));
        // Compare actual previous phase world points by current projected residual,
        // not merely previous-UV proximity. No resampling of the reconstructed base.
        [unroll]for(int y=0;y<2;++y)[unroll]for(int x=0;x<2;++x)
        {
            int2 q=lo+int2(x,y);if(any(q<0)||any(q>=int2(pw,ph)))continue;
            uint2 oldPixel=uint2(q)*2u+parity;if(any(oldPixel>=size))continue;
            float4 c=V2LoadColor(sourcePhase,q);float d=V2LoadDistance(sourcePhase,q);float o=saturate(1-c.a);
            if(!all(isfinite(c))||!isfinite(d)||d<=0||o<=0)continue;
            rejectStage=max(rejectStage,5u);
            float margin=max(1.0/255.0,(maxO-minO)*.5);
            if(o<minO-margin||o>maxO+margin)continue;
            rejectStage=max(rejectStage,6u);
            float2 oldUV=(float2(oldPixel)+.5)/size;
            float2 oldNdc=oldUV*float2(2,-2)+float2(-1,1);
            float3 oldRay=normalize(fwdOx.xyz+rightFx.xyz*((oldNdc.x-fwdOx.w)/rightFx.w)+upFy.xyz*((oldNdc.y-misc.x)/upFy.w));
            float3 currentWorld=preCam+oldRay*d+windDelta;float3 fromCamera=currentWorld-camera;
            float newD=dot(fromCamera,ray);if(!(newD>0)||newD>=surfaceD||abs(newD-estimateD)>depthTolerance)continue;
            rejectStage=max(rejectStage,7u);
            float4 curClip=mul(_MatrixVP,float4(currentWorld,1));
            if(!(curClip.w>0)||!all(isfinite(curClip)))continue;
            float2 curUV=curClip.xy/curClip.w*float2(.5,-.5)+.5;
            float2 residual=abs((curUV-uv)*size);
            // One base pixel tent support, consistent with bilinear spatial reconstruction.
            if(any(residual>=1.0))continue;
            float w=(1-residual.x)*(1-residual.y);
            colorSum+=w*c;weight+=w;distanceSum+=w*o*newD;opacityWeight+=w*o;oldest=min(oldest,old);
        }
    }
    if(weight<=1e-5||opacityWeight<=1e-5){_TileOutputStamp[p]=0x80000000u|rejectStage;return;}
    _CloudTex[p]=colorSum/weight;_CloudOpacityRayDistance[p]=distanceSum/opacityWeight;_TileOutputStamp[p]=oldest;
}

TEXTURE2D(_CloudHistoryTex)
TEXTURE2D(_MotionVectorTexture)
[shader("compute")]
[numthreads(THREAD_NUM,THREAD_NUM,1)]
void CloudReprojection(CSInput input)
{
    uint2 pixel_index = input.DispatchThreadID.xy;
    if (pixel_index.x >= _CloudTex_TexelSize.z || pixel_index.y >= _CloudTex_TexelSize.w)
        return;
    if (pixel_index.x % BLOCK_WIDTH == _pixel_offset.x && pixel_index.y % BLOCK_WIDTH == _pixel_offset.y)
        return;
    float2 uv = (pixel_index + 0.5.xx) * _CloudTex_TexelSize.xy;
    float2 mv = _MotionVectorTexture[pixel_index].xy;
    float2 prev_uv = uv - mv + (_JitterPrev - _JitterCur);
    if (any(prev_uv != saturate(prev_uv)))
    {
        _CloudTex[input.DispatchThreadID.xy] = float4(0,0,0,1);
        return;
    }
    _CloudTex[input.DispatchThreadID.xy] = SAMPLE_TEXTURE2D_LOD(_CloudHistoryTex,g_LinearClampSampler,prev_uv,0);
}

#include "cloud_aerial_prefix_kernel.hlsli"
#include "../light_transport/environment_sampling.hlsli"

#if defined(_CLOUD_DIFFUSE_SH)
#include "../cloud_air_layer_radiance.hlsli"
#include "../atmosphere_solar_disk.hlsli"
#include "cloud_ibl_probe_air.hlsli"

// No SceneView depth, frustum, time-varying screen jitter, tone map or pre-exposure.
RWTexture2DArray<float4> _CloudProbeComposed;
[numthreads(8,8,1)]
void CloudAngularProbe(uint3 p : SV_DispatchThreadID)
{
    uint w,h,f; _CloudProbeComposed.GetDimensions(w,h,f);
    if(p.x>=w || p.y>=h || p.z>=min(f,6u)) return;
    float2 uv=(float2(p.xy)+0.5)/float2(w,h)*2.-1.;
    uint face=(uint)_CloudProbeAnchor.w;
    float3 ray=CubeFaceDirection(face,uv);
    float3 origin=_CloudProbeAnchor.xyz;
    AtmosphereRayDomain domain=AtmosphereDomain(AtmosphereObserver(origin),ray);
    // Angular quadrature ablation only: keep stage-1 32-face density mip/ray footprint.
    const float delta=1.0/32.0;
    float footprint=max(length(CubeFaceDirection(face,uv+float2(delta,0))-CubeFaceDirection(face,uv-float2(delta,0))),
                        length(CubeFaceDirection(face,uv+float2(0,delta))-CubeFaceDirection(face,uv-float2(0,delta))));
    float d=0;float3 Tc=1,Lc=0;
    if (_CloudProbeControls.x>0 && domain.end_m>0 && (_Params.x>=.5 || _CloudRegionCount>=.5 || _HeroCloudOptions.x>0))
        Lc=IntegrateTrialCloudRay(0,true,origin,ray,domain.end_m,footprint,d,Tc).rgb;
    float3 lf,tf,le,te;
    CloudProbeAirPrefixes(origin,ray,domain,d,lf,tf,le,te);
    float3 tint=AtmosphereSkyTint(ray,_CloudProbeSkyTint.rgb,_CloudProbeGroundTint.rgb);
    // Sky-only environment: no explicit solar boundary, surface or synthetic lower hemisphere radiance.
    // Atmospheric multiple scattering including the existing LUT ground term remains intact.
    _CloudProbeComposed[p]=float4(CloudAirLayerRadiance(lf*tint,tf,le*tint,te,Lc,Tc,0.0.xxx),1);
}
#else
[numthreads(8,8,1)]
void CloudAngularProbe(uint3 p : SV_DispatchThreadID) { } // unselected variant never published
#endif
