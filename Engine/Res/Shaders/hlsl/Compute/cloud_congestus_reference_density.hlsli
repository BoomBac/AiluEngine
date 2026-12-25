#ifndef AILU_CONGESTUS_REFERENCE_DENSITY_HLSLI
#define AILU_CONGESTUS_REFERENCE_DENSITY_HLSLI
// Frozen Cloud C lookdev density, used only by the opt-in reference fixture.
// The camera march, self-shadow and solar atlas all sample this same medium.
static const float CLOUD_SHAPE_FREQ = 0.000165;

float EvalOrdinaryDensity(float3 pos, float height_frac, float shape_mip, float detail_mip, bool is_detail, float3 weather)
{
    if (height_frac <= 0.0 || height_frac >= 1.0 || _Threshold >= 1.0)
        return 0.0;
    weather.b = min(weather.b, 0.68); // Tall class is handled by the meter-space updraft below.
    float cover = lerp(0.22, 0.84, smoothstep(0.20, 0.86, weather.r));
    float local_top = lerp(0.70, 1.0, smoothstep(0.12, 0.85, weather.g));
    // B now controls a coherent development class, independent of R coverage/G vigor.
    // A smooth partition gives humilis, mediocris and rare congestus accents.
    float cloud_type = saturate(weather.b + TYPE_OFFSET);
    float shallow = 1.0 - smoothstep(0.24, 0.48, cloud_type);
    float tower = smoothstep(0.70, 0.90, cloud_type);
    float vertical_scale = lerp(1.0, 0.360000, shallow);
    vertical_scale = lerp(vertical_scale, 1.750000, tower);
    // Compress around the existing condensation shelf; world XZ phases are retained.
    float type_height = 0.23 + (height_frac - 0.23) / vertical_scale;
    float h = type_height / local_top;
    float original_h = height_frac / local_top;
    // Broad cumulus bodies and their small companions have distinct vertical envelopes.
    // The shared soft base avoids cutting every noise cell into the same flat pancake.
    float profile = smoothstep(0.015, 0.22, h) * (1.0 - smoothstep(0.52, 1.0, h));
    profile *= 1.0 - smoothstep(0.90, 0.995, height_frac);
    if (profile <= 0.0)
        return 0.0;
    float small_profile = smoothstep(0.015, 0.14, h) * (1.0 - smoothstep(0.25, 0.66, h));

    float3 q = pos + float3(-1310.0, 410.0, 3700.0);
    q.x += original_h * 360.0;

    float3 shape_pos = q * float3(1.0, 1.10, 1.0) * CLOUD_SHAPE_FREQ;
    // Two world-space populations, rather than stretching one noise uniformly.
    // The half-frequency sample receives its own footprint-correct mip.
    // Mature broad-body noise is stretched vertically below a coherent condensation shelf.
    // Keep q.xz and fine-detail noise in their original world coordinates.
    float mature_weather = smoothstep(0.39,0.68,weather.r);
    float coherent_weight = mature_weather * 0.75 * (1.0-smoothstep(0.25, 0.435, lerp(height_frac,type_height,tower*0.80)));
    float3 broad_pos = shape_pos;
    // Shallow clouds shorten their envelope without squashing fine detail.
    // The growing class expands broad and companion fields vertically.
    broad_pos.y += (type_height - height_frac) * 2300.0 * tower * 0.80 * 1.10 * CLOUD_SHAPE_FREQ;
    broad_pos.y += (0.36-lerp(height_frac,type_height,tower*0.80))*2300.0*coherent_weight*1.10*CLOUD_SHAPE_FREQ;
    float4 broad = SAMPLE_TEXTURE3D_LOD(_ShapeNoise, g_LinearWrapSampler, broad_pos * 0.39 + float3(0.17, 0.0, 0.11), max(shape_mip - 1.35845, 0.0));
    float3 companion_pos = shape_pos;
    companion_pos.y += (type_height - height_frac) * 2300.0 * tower * 0.80 * 1.10 * CLOUD_SHAPE_FREQ;
    float4 small = SAMPLE_TEXTURE3D_LOD(_ShapeNoise, g_LinearWrapSampler, companion_pos, shape_mip);
    float broad_body = Remap(broad.x, dot(broad.yzw, float3(0.625, 0.25, 0.125)) - 1.0, 1.0, 0.0, 1.0);
    float small_body = Remap(small.x, dot(small.yzw, float3(0.625, 0.25, 0.125)) - 1.0, 1.0, 0.0, 1.0);
    float broad_margin = broad_body - (lerp(1.01, 0.808, cover) + 0.10 * (1.0 - profile));
    // Sparse companion clouds; retain openings instead of filling every broad-cloud gap.
    // Merge companions into the shoulders of mature bodies while keeping sparse fragments in clear patches.
    float assembly = smoothstep(0.32, 0.75, weather.r);
    float companion_field = smoothstep(-0.19, -0.055, broad_margin) * (1.0 - smoothstep(-0.015, 0.09, broad_margin));
    float small_margin = small_body - (lerp(1.025, 0.94, cover) + 0.10 * (1.0 - small_profile));
    small_margin += 0.035 * assembly * companion_field;
    // Small-scale modulation adds billows to broad bodies without replacing their silhouettes.
    // Existing small tap is also the mid-scale growth field. Limit the stronger
    // lobes to the upper broad body; otherwise the field produces floating crumbs.
    float crown = smoothstep(0.32, 0.73, h);
    float parent_support = smoothstep(-0.08, 0.04, broad_margin);
    float tower_cells = 0.72 * (small_body - 0.82) + 0.28 * (small.y - 0.75);
    broad_margin += (small_body - 0.80) * 0.10;
    broad_margin += crown * parent_support * tower_cells * lerp(0.62, 0.82, tower);
    // Evaluate the coarse and detailed variants at the same light sample.
    // Share weather and both shape fetches; the rim costs just the detail fetch.
    // Reuse the existing Worley B/A octaves as intermediate world-space billows.
    // A is ~379/189/95m; B adds some larger shoulders. Do not alter the weather,
    // vertical envelope, world coordinates or optical coefficients to expose them.
    float secondary_puff = dot(small.zw,float2(0.25,0.75)) - 0.72;
    float broad_detail_band = 1.0 - smoothstep(0.03,0.22,abs(broad_margin));
    float small_detail_band = 1.0 - smoothstep(0.025,0.18,abs(small_margin));
    broad_margin += secondary_puff * 0.12500 * broad_detail_band;
    small_margin += secondary_puff * 0.07500 * small_detail_band;
    float mature_floor = lerp(1.0, smoothstep(0.205,0.25,height_frac), mature_weather * 0.85);
    float broad_coarse = smoothstep(0.0, 0.19, broad_margin) * profile * mature_floor;
    float small_coarse = smoothstep(0.0, 0.15, small_margin) * small_profile;
    float coarse_density = saturate((max(broad_coarse, small_coarse) - _Threshold) / max(1.0 - _Threshold, 1.0e-5)) * max(_DensityMultply, 0.0);
    bool broad_can_erode = broad_margin > 0.0 && broad_margin < 0.19;
    bool small_can_erode = small_margin > 0.0 && small_margin < 0.15;
    if (!is_detail || (!broad_can_erode && !small_can_erode))
        return coarse_density;
    if (is_detail)
    {
        // The detail voxel footprint / shape voxel footprint is 1.3818 (LOD+0.466).
        // This also filters light-march taps, which supply detail_mip=0.
        float3 d = SAMPLE_TEXTURE3D_LOD(_DetailNoise, g_LinearWrapSampler, q * (CLOUD_DETAIL_FREQ * 0.48), max(detail_mip,shape_mip+0.466)).rgb;
        float fine_mix = lerp(dot(d,float3(.625,.25,.125)),d.b,0.42000);
        float erosion = saturate(1.0-fine_mix);
        broad_margin -= erosion * 0.13 * (1.0 - smoothstep(0.035, 0.19, broad_margin));
        small_margin -= erosion * 0.10 * (1.0 - smoothstep(0.025, 0.15, small_margin));
    }
    // World-altitude floor with a soft transition; do not gate the detached fragment branch.

    float broad_density = smoothstep(0.0, 0.19, broad_margin) * profile * mature_floor;
    float small_density = smoothstep(0.0, 0.15, small_margin) * small_profile;
    float density = max(broad_density, small_density);
    density *= 1.0 + 0.10000 * (small.z-0.72);
    return saturate((density - _Threshold) / max(1.0 - _Threshold, 1.0e-5)) * max(_DensityMultply, 0.0);
}
// Positive-inside ellipsoid distance approximation, in meters. Smooth union preserves
// a connected updraft while allowing different lateral lobes and a rounded crown.
float CloudLobe(float3 p, float3 center, float3 radius)
{
    float3 q = (p-center) / radius;
    return (1.0-length(q)) * min(radius.x,min(radius.y,radius.z));
}
float CloudLobeUnion(float a, float b, float blend_m)
{
    float h = max(blend_m-abs(a-b),0.0)/blend_m;
    return max(a,b)+0.25*blend_m*h*h;
}
float EvalCongestusDensity(float3 pos, float height_m, float3 weather,
                           float shape_mip, float detail_mip, bool is_detail)
{
    const float base_m = 500.0; // The same physical condensation shelf as the old preset.
    float height_above_base = height_m-base_m;
    if(height_above_base<=0.0) return 0.0;
    float local_height_m = lerp(3500.0,5800.0,smoothstep(0.15,0.85,weather.g));
    float h = height_above_base/local_height_m;
    if(h>=1.0) return 0.0;
    const float cell_m = 14000.0;
    float2 cell = floor((pos.xz-float2(1200.0,10000.0))/cell_m+0.5);
    float2 center = float2(1200.0,10000.0)+cell*cell_m;
    float2 updraft = float2(240.0*sin(h*2.6),180.0*h*h);
    float3 q = float3(pos.x-center.x-updraft.x,height_above_base,pos.z-center.y-updraft.y);
    float R = local_height_m*0.27;
    // Each level has independent width/side buds. This is not a Y-scaled sphere.
    float f=CloudLobe(q,float3(-.28*R,.11*local_height_m,.20*R),float3(1.55*R,.19*local_height_m,1.15*R));
    f=CloudLobeUnion(f,CloudLobe(q,float3(.05*R,.38*local_height_m,.10*R),float3(.91*R,.36*local_height_m,.90*R)),180.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(.24*R,.62*local_height_m,.03*R),float3(.78*R,.25*local_height_m,.80*R)),180.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(-.18*R,.82*local_height_m,.03*R),float3(.44*R,.14*local_height_m,.49*R)),140.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(-.75*R,.45*local_height_m,.08*R),float3(.66*R,.25*local_height_m,.70*R)),150.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(.85*R,.55*local_height_m,.20*R),float3(.60*R,.24*local_height_m,.70*R)),150.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(.05*R,.61*local_height_m,-.70*R),float3(.58*R,.18*local_height_m,.60*R)),120.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(.70*R,.88*local_height_m,-.05*R),float3(.42*R,.12*local_height_m,.44*R)),100.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(-.75*R,.65*local_height_m,-.14*R),float3(.40*R,.10*local_height_m,.40*R)),100.0);
    f=CloudLobeUnion(f,CloudLobe(q,float3(-.45*R,.76*local_height_m,-.65*R),float3(.42*R,.13*local_height_m,.45*R)),110.0);
    if(f < -1100.0) return 0.0;
    // Both shape octaves and erosion remain isotropic in physical world space.
    const float3 noise_pos=pos+float3(-1310,410,3700);
    float4 broad=SAMPLE_TEXTURE3D_LOD(_ShapeNoise,g_LinearWrapSampler,noise_pos*CLOUD_SHAPE_FREQ*.52+float3(.17,0,.11),max(shape_mip-.9434,0.0));
    float4 small=SAMPLE_TEXTURE3D_LOD(_ShapeNoise,g_LinearWrapSampler,noise_pos*CLOUD_SHAPE_FREQ*1.45,max(shape_mip+.536,0.0));
    float broad_body=Remap(broad.x,dot(broad.yzw,float3(.625,.25,.125))-1.0,1.0,0.0,1.0);
    float small_body=Remap(small.x,dot(small.yzw,float3(.625,.25,.125))-1.0,1.0,0.0,1.0);
    f += (broad_body-.79)*2700.0+(small_body-.79)*950.0;
    // The 1.45-scaled existing tap has ~261/130/65m Worley cells. Restrict
    // its displacement to the surface band, preserving the dense macro core.
    float secondary_puff = small.w-0.72;
    float surface_band = 1.0-smoothstep(160.0,600.0,abs(f));
    f += secondary_puff * 450.0000 * surface_band;
    float coarse=smoothstep(-60.0,160.0,f);
    // Continuous fade replaces v1's coarse<1 gate, which skipped erosion
    // abruptly at f=160m. This can evaluate the same detail tap in more samples.
    if(is_detail && f>-100.0 && f<320.0)
    {
        float3 d=SAMPLE_TEXTURE3D_LOD(_DetailNoise,g_LinearWrapSampler,noise_pos*(CLOUD_DETAIL_FREQ*.48),max(detail_mip,shape_mip+0.466)).rgb;
        float fine_mix=lerp(dot(d,float3(.625,.25,.125)),d.b,0.50000);
        f -= (1.0-fine_mix)*120.0*(1.0-smoothstep(100.0,320.0,f));
    }
    float density=smoothstep(-60.0,160.0,f);
    density *= lerp(.55,1.0,smoothstep(.55,.95,broad_body));
    density *= 1.0 + 0.10000 * (small.z-0.72);
    density *= smoothstep(0.0,110.0,height_above_base)*(1.0-smoothstep(.95,1.0,h));
    density *= smoothstep(.20,.60,weather.r);
    return saturate((density-_Threshold)/max(1.0-_Threshold,1e-5))*max(_DensityMultply,0.0);
}
float EvalCongestusReferenceDensity(float3 pos, float height_frac, float shape_mip, float detail_mip, bool is_detail)
{
    if(height_frac<=0.0||height_frac>=1.0||_thickness<=0.0||_Threshold>=1.0)return 0.0;
    float height_m=height_frac*_thickness;
    float2 weather_uv=1.0-abs(frac((pos.xz+float2(4800,-3900))*(0.5*CLOUD_BASE_FREQ))*2.0-1.0);
    float3 weather=SAMPLE_TEXTURE2D_LOD(_WeatherMap,g_LinearClampSampler,weather_uv,shape_mip).rgb;
    float development=smoothstep(.70,.90,saturate(weather.b+TYPE_OFFSET));
    float ordinary=0.0;
    if(height_m<2300.0 && development<.999)
        ordinary=EvalOrdinaryDensity(pos,height_m/2300.0,shape_mip,detail_mip,is_detail,weather)*(1.0-development);
    float tower=0.0;
    if(development>0.001)
        tower=EvalCongestusDensity(pos,height_m,weather,shape_mip,detail_mip,is_detail)*development;
    return max(ordinary,tower);
}
#endif
