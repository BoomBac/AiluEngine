#pragma once

#include "Render/LightTransport/CpuTextureSnapshot.h"
#include "../../../Res/Shaders/hlsl/light_transport/environment_sampling.hlsli"

#include <array>
#include <span>

namespace Ailu::Render::LightTransport
{
    struct CpuEnvironmentSnapshot
    {
        // D3D cube face order: +X, -X, +Y, -Y, +Z, -Z. Owned linear RGB/alpha, mip zero only.
        std::array<CpuTextureMip, 6> _faces;
        Vector<float> _cdf;
        uint _distribution_resolution = 0u;
        float _rotation = 0.0f;
        float _intensity = 1.0f;
        float _total_weight = 0.0f;
        bool _solid_angle_fallback = false;
    };

    struct CpuEnvironmentSample
    {
        float3 _direction = float3(0.0f, 1.0f, 0.0f);
        float3 _radiance = float3::kZero;
        float _pdf = 0.0f;
        bool _valid = false;
    };

    inline bool ValidateCpuEnvironmentSnapshot(const CpuEnvironmentSnapshot &environment)
    {
        const uint resolution = environment._distribution_resolution;
        if (resolution == 0u || resolution > 1024u || environment._cdf.size() != size_t(6u) * resolution * resolution ||
            !std::isfinite(environment._rotation) || !std::isfinite(environment._intensity) || environment._intensity < 0.0f ||
            !std::isfinite(environment._total_weight) || environment._total_weight <= 0.0f)
            return false;
        const uint face_resolution = environment._faces.front()._width;
        if (face_resolution == 0u || face_resolution > 16384u)
            return false;
        for (const auto &face : environment._faces)
        {
            if (face._width != face_resolution || face._height != face_resolution || face._texels.size() != size_t(face_resolution) * face_resolution)
                return false;
            for (const auto &texel : face._texels)
                if (!std::isfinite(texel.x) || !std::isfinite(texel.y) || !std::isfinite(texel.z) || !std::isfinite(texel.w))
                    return false;
        }
        float previous = 0.0f;
        for (float cdf : environment._cdf)
        {
            if (!std::isfinite(cdf) || cdf < previous || cdf > 1.0f)
                return false;
            previous = cdf;
        }
        return environment._cdf.back() == 1.0f;
    }

    inline CpuTextureTexel LoadCpuCubeFaceTexel(const CpuEnvironmentSnapshot &environment, uint face, int x, int y)
    {
        const int resolution = int(environment._faces[face]._width);
        return environment._faces[face]._texels[size_t(std::clamp(y, 0, resolution - 1)) * resolution + std::clamp(x, 0, resolution - 1)];
    }

    inline CpuTextureTexel LoadCpuCubeSeamTexel(const CpuEnvironmentSnapshot &environment, uint face, int x, int y)
    {
        const int resolution = int(environment._faces[face]._width);
        if (x >= 0 && x < resolution && y >= 0 && y < resolution)
            return LoadCpuCubeFaceTexel(environment, face, x, y);
        // Reconstruct signed texel-center coordinates directly; the outside taps belong to neighboring cube faces.
        const float2 outside_uv((float(x) + 0.5f) / float(resolution) * 2.0f - 1.0f,
                              (float(y) + 0.5f) / float(resolution) * 2.0f - 1.0f);
        if ((x < 0 || x >= resolution) && (y < 0 || y >= resolution))
        {
            // A corner tap is the equal-weight average of the three faces meeting at that corner.
            const float2 corner_uv(x < 0 ? -1.0f : 1.0f, y < 0 ? -1.0f : 1.0f);
            const float3 corner = CubeFaceDirection(face, corner_uv);
            const uint corner_faces[] = {corner.x >= 0.0f ? 0u : 1u, corner.y >= 0.0f ? 2u : 3u, corner.z >= 0.0f ? 4u : 5u};
            CpuTextureTexel sum = CpuTextureTexel::kZero;
            for (uint corner_face : corner_faces)
            {
                // Move the major axis infinitesimally inward to select this face without changing the corner texel.
                float3 face_direction = corner;
                if (corner_face < 2u) face_direction.x *= 1.000001f;
                else if (corner_face < 4u) face_direction.y *= 1.000001f;
                else face_direction.z *= 1.000001f;
                uint selected_face;
                float2 uv;
                DirectionToCubeFace(face_direction, selected_face, uv);
                const int texel_x = int(std::floor((uv.x * 0.5f + 0.5f) * float(resolution)));
                const int texel_y = int(std::floor((uv.y * 0.5f + 0.5f) * float(resolution)));
                sum += LoadCpuCubeFaceTexel(environment, selected_face, texel_x, texel_y);
            }
            return sum * (1.0f / 3.0f);
        }
        uint adjacent_face;
        float2 adjacent_uv;
        DirectionToCubeFace(CubeFaceDirection(face, outside_uv), adjacent_face, adjacent_uv);
        const int adjacent_x = int(std::floor((adjacent_uv.x * 0.5f + 0.5f) * float(resolution)));
        const int adjacent_y = int(std::floor((adjacent_uv.y * 0.5f + 0.5f) * float(resolution)));
        return LoadCpuCubeFaceTexel(environment, adjacent_face, adjacent_x, adjacent_y);
    }

    inline float3 SampleCpuEnvironmentCube(const CpuEnvironmentSnapshot &environment, float3 local_direction)
    {
        uint face;
        float2 uv;
        DirectionToCubeFace(local_direction, face, uv);
        const float resolution = float(environment._faces[face]._width);
        const float x = (uv.x * 0.5f + 0.5f) * resolution - 0.5f;
        const float y = (uv.y * 0.5f + 0.5f) * resolution - 0.5f;
        const int x0 = int(std::floor(x));
        const int y0 = int(std::floor(y));
        const float fx = x - std::floor(x);
        const float fy = y - std::floor(y);
        const auto top = LoadCpuCubeSeamTexel(environment, face, x0, y0) * (1.0f - fx) +
                         LoadCpuCubeSeamTexel(environment, face, x0 + 1, y0) * fx;
        const auto bottom = LoadCpuCubeSeamTexel(environment, face, x0, y0 + 1) * (1.0f - fx) +
                            LoadCpuCubeSeamTexel(environment, face, x0 + 1, y0 + 1) * fx;
        return (top * (1.0f - fy) + bottom * fy).xyz;
    }

    inline bool BuildCpuEnvironmentSnapshot(std::span<const CpuTextureMip> faces, uint distribution_resolution, float rotation,
                                             float intensity, CpuEnvironmentSnapshot &snapshot, String &error)
    {
        if (faces.size() != 6u || faces.front()._width == 0u || faces.front()._width > 16384u ||
            !std::isfinite(rotation) || !std::isfinite(intensity) || intensity < 0.0f ||
            distribution_resolution == 0u || distribution_resolution > 1024u)
        {
            error = "CPU environment requires six square linear faces, finite rotation/nonnegative intensity and CDF resolution 1..1024";
            return false;
        }
        const uint resolution = faces.front()._width;
        for (const auto &face : faces)
        {
            if (face._width != resolution || face._height != resolution || face._texels.size() != size_t(resolution) * resolution)
            {
                error = "CPU environment faces must have matching square mip-zero extents";
                return false;
            }
            for (const auto &texel : face._texels)
                if (!std::isfinite(texel.x) || !std::isfinite(texel.y) || !std::isfinite(texel.z) || !std::isfinite(texel.w))
                {
                    error = "CPU environment faces contain non-finite texels";
                    return false;
                }
        }
        CpuEnvironmentSnapshot candidate;
        std::copy(faces.begin(), faces.end(), candidate._faces.begin());
        candidate._distribution_resolution = distribution_resolution;
        candidate._rotation = rotation;
        candidate._intensity = intensity;
        const uint count = 6u * distribution_resolution * distribution_resolution;
        candidate._cdf.resize(count);
        Vector<float> weights(count);
        Vector<float> solid_angles(count);
        float total_weight = 0.0f;
        for (uint index = 0u; index < count; ++index)
        {
            const uint face = index / (distribution_resolution * distribution_resolution);
            const uint pixel_x = index % distribution_resolution;
            const uint pixel_y = (index / distribution_resolution) % distribution_resolution;
            const float2 uv = EnvironmentFaceUv(pixel_x, pixel_y, distribution_resolution, float2(0.5f, 0.5f));
            const float3 radiance = DecodeDistributionRadiance(SampleCpuEnvironmentCube(candidate, CubeFaceDirection(face, uv)));
            solid_angles[index] = CubeTexelSolidAngle(pixel_x, pixel_y, distribution_resolution);
            weights[index] = EnvironmentLuminance(radiance) * solid_angles[index];
            total_weight += weights[index];
        }
        if (!std::isfinite(total_weight))
        {
            error = "CPU environment distribution weight is not finite";
            return false;
        }
        candidate._solid_angle_fallback = EnvironmentUsesSolidAngleFallback(total_weight);
        if (candidate._solid_angle_fallback)
            total_weight = 4.0f * kTransportPi;
        candidate._total_weight = total_weight;
        float cumulative = 0.0f;
        for (uint index = 0u; index < count; ++index)
        {
            cumulative += candidate._solid_angle_fallback ? solid_angles[index] : weights[index];
            candidate._cdf[index] = EnvironmentCdfValue(cumulative, total_weight);
        }
        candidate._cdf.back() = 1.0f;
        if (!ValidateCpuEnvironmentSnapshot(candidate))
        {
            error = "CPU environment distribution contains a non-finite or decreasing CDF";
            return false;
        }
        snapshot = std::move(candidate);
        error.clear();
        return true;
    }

    inline float3 EvaluateCpuEnvironment(const CpuEnvironmentSnapshot &environment, float3 direction)
    {
        return SampleCpuEnvironmentCube(environment, RotateEnvironmentDirection(LT_Normalize(direction), environment._rotation)) *
               environment._intensity;
    }

    inline float PdfCpuEnvironment(const CpuEnvironmentSnapshot &environment, float3 world_direction)
    {
        uint face;
        float2 uv;
        DirectionToCubeFace(RotateEnvironmentDirection(LT_Normalize(world_direction), environment._rotation), face, uv);
        const uint resolution = environment._distribution_resolution;
        const uint pixel_x = std::min(uint((uv.x * 0.5f + 0.5f) * float(resolution)), resolution - 1u);
        const uint pixel_y = std::min(uint((uv.y * 0.5f + 0.5f) * float(resolution)), resolution - 1u);
        const uint index = face * resolution * resolution + pixel_y * resolution + pixel_x;
        const float previous_cdf = index > 0u ? environment._cdf[index - 1u] : 0.0f;
        return EnvironmentCellPdf(LT_Max(environment._cdf[index] - previous_cdf, 0.0f), resolution, uv);
    }

    inline CpuEnvironmentSample SampleCpuEnvironment(const CpuEnvironmentSnapshot &environment, float selection_u, float2 jitter)
    {
        CpuEnvironmentSample sample;
        if (environment._cdf.empty() || !std::isfinite(selection_u) || !std::isfinite(jitter.x) || !std::isfinite(jitter.y) ||
            selection_u < 0.0f || selection_u > 1.0f || jitter.x < 0.0f || jitter.x > 1.0f || jitter.y < 0.0f || jitter.y > 1.0f)
            return sample;
        auto search = BeginEnvironmentCdfSearch(uint(environment._cdf.size()));
        while (search._lower < search._upper)
        {
            const uint middle = EnvironmentCdfSearchMiddle(search);
            AdvanceEnvironmentCdfSearch(search, middle, environment._cdf[middle], selection_u);
        }
        const uint resolution = environment._distribution_resolution;
        const uint index = search._lower;
        const float2 uv = EnvironmentFaceUv(index % resolution, (index / resolution) % resolution, resolution, jitter);
        sample._direction = InverseRotateEnvironmentDirection(CubeFaceDirection(index / (resolution * resolution), uv), environment._rotation);
        sample._pdf = EnvironmentCellPdf(LT_Max(search._upper_cdf - search._lower_cdf, 0.0f), resolution, uv);
        sample._radiance = EvaluateCpuEnvironment(environment, sample._direction);
        sample._valid = sample._pdf > 0.0f && std::isfinite(sample._pdf) && std::isfinite(sample._radiance.x) &&
                        std::isfinite(sample._radiance.y) && std::isfinite(sample._radiance.z);
        return sample;
    }
}
