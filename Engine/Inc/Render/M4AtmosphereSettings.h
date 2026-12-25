#pragma once
#include "Scene/Components/EnvironmentComponents.h"
#include <algorithm>
#include <cmath>

namespace Ailu::Render
{
    struct AtmosphereMediumSettings
    {
        Math::Vector4f _mie, _density, _ozone;
        Math::Vector4f _planet{0,0,0,6360000.0f}; // xyz surface anchor in metres, w radius
        Math::Vector4f _planet_extra{60000.0f,0.4f,0,0}; // shell height, ground albedo, analytic boundary enabled
        bool operator==(const AtmosphereMediumSettings &) const = default;
    };
    inline AtmosphereMediumSettings ResolveAtmosphereMedium(const ECS::EnvironmentCloudSettings &settings, bool procedural)
    {
        const auto safe=[](float v,float lo,float hi,float fallback){return std::isfinite(v)?std::clamp(v,lo,hi):fallback;};
        if(!procedural)return {{3.996f,.444f,0,0},{1,8,1.2f,.8f},{1,25,15,.4f}};
        const float scale=safe(settings._m4_mie_scattering_scale,0,12,1);
        const float ssa=safe(settings._m4_mie_ssa,.01f,.99f,0.9f);
        const float scatter=3.996f*scale;
        return {{scatter,scatter*(1-ssa)/ssa,0,0},
                {safe(settings._atmosphere_rayleigh_scale,0.0f,4.0f,1.0f),safe(settings._atmosphere_rayleigh_height_km,0.1f,20.0f,8.0f),safe(settings._atmosphere_mie_height_km,0.05f,10.0f,1.2f),safe(settings._atmosphere_mie_g,-0.95f,0.95f,0.8f)},
                {safe(settings._atmosphere_ozone_scale,0.0f,4.0f,1.0f),safe(settings._atmosphere_ozone_center_km,0.0f,80.0f,25.0f),safe(settings._atmosphere_ozone_half_width_km,0.1f,50.0f,15.0f),safe(settings._atmosphere_ground_albedo,0.0f,1.0f,0.4f)},
                {safe(settings._planet_anchor_x_m,-1e8f,1e8f,0),safe(settings._planet_anchor_y_m,-1e8f,1e8f,0),safe(settings._planet_anchor_z_m,-1e8f,1e8f,0),safe(settings._planet_radius_km,10,100000,6360)*1000},
                {safe(settings._planet_atmosphere_height_km,.1f,2000,60)*1000,safe(settings._atmosphere_ground_albedo,0,1,.4f),settings._planet_ground_boundary?1.0f:0.0f,0}};
    }
    inline void CopyAtmosphereMediumFields(ECS::EnvironmentCloudSettings &to,const ECS::EnvironmentCloudSettings &from)
    {
        to._m4_mie_scattering_scale=from._m4_mie_scattering_scale;
        to._m4_mie_ssa=from._m4_mie_ssa;
        to._atmosphere_rayleigh_scale=from._atmosphere_rayleigh_scale;
        to._atmosphere_rayleigh_height_km=from._atmosphere_rayleigh_height_km;
        to._atmosphere_mie_height_km=from._atmosphere_mie_height_km;
        to._atmosphere_mie_g=from._atmosphere_mie_g;
        to._atmosphere_ozone_scale=from._atmosphere_ozone_scale;
        to._atmosphere_ozone_center_km=from._atmosphere_ozone_center_km;
        to._atmosphere_ozone_half_width_km=from._atmosphere_ozone_half_width_km;
        to._atmosphere_ground_albedo=from._atmosphere_ground_albedo;
        to._planet_radius_km=from._planet_radius_km;
        to._planet_atmosphere_height_km=from._planet_atmosphere_height_km;
        to._planet_anchor_x_m=from._planet_anchor_x_m;
        to._planet_anchor_y_m=from._planet_anchor_y_m;
        to._planet_anchor_z_m=from._planet_anchor_z_m;
        to._planet_ground_boundary=from._planet_ground_boundary;
    }
}
