#include "Render/LightTransport/CpuEnvironmentSnapshot.h"
#include "Render/LightTransport/LightSelection.h"
#include "Render/LightTransport/PathIntegrator.h"
#include "LightTransportLightingCases.hlsli"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render::LightTransport;
    constexpr double kPi = 3.14159265358979323846;
    uint s_checks = 0u;
    double s_environment_nee_mean = 0.0;
    double s_environment_nee_standard_error = 0.0;
    double s_environment_no_nee_mean = 0.0;
    double s_m3_environment_nee_mean = 0.0;
    double s_m3_environment_nee_standard_error = 0.0;
    double s_finite_sun_nee_on_mean = 0.0;
    double s_finite_sun_nee_on_standard_error = 0.0;
    double s_finite_sun_nee_off_mean = 0.0;
    double s_finite_sun_nee_off_standard_error = 0.0;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(double value, double expected, double absolute = 2e-5, double relative = 2e-4)
    {
        return std::isfinite(value) && std::isfinite(expected) && std::abs(value - expected) <= absolute + relative * std::abs(expected);
    }

    void CheckVector(float3 value, float3 expected, const char *message)
    {
        Require(Near(value.x, expected.x) && Near(value.y, expected.y) && Near(value.z, expected.z), message);
    }

    double Length(float3 value)
    {
        return std::sqrt(double(value.x) * value.x + double(value.y) * value.y + double(value.z) * value.z);
    }

    double SolidAngleOracle(uint x, uint y, uint resolution)
    {
        const double x0 = double(x) / resolution * 2.0 - 1.0, y0 = double(y) / resolution * 2.0 - 1.0;
        const double x1 = double(x + 1u) / resolution * 2.0 - 1.0, y1 = double(y + 1u) / resolution * 2.0 - 1.0;
        const auto area = [](double u, double v) { return std::atan2(u * v, std::sqrt(u * u + v * v + 1.0)); };
        return area(x1, y1) - area(x0, y1) - area(x1, y0) + area(x0, y0);
    }

    std::array<CpuTextureMip, 6> MakeFaces(float3 radiance, bool vary_by_face = false)
    {
        std::array<CpuTextureMip, 6> faces;
        for (uint face = 0u; face < 6u; ++face)
        {
            faces[face]._width = faces[face]._height = 4u;
            const float3 value = vary_by_face ? float3(float(face + 1u), 0.25f, 0.5f) : radiance;
            faces[face]._texels.assign(16u, CpuTextureTexel(value.x, value.y, value.z, 1.0f));
        }
        return faces;
    }

    void TestEnvironmentMath()
    {
        const std::array<float3, 6> axes{{{1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                                       {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}}};
        for (uint face = 0u; face < 6u; ++face)
        {
            CheckVector(CubeFaceDirection(face, float2::kZero), axes[face], "cube face axis convention differs");
            uint restored_face = 99u;
            float2 uv;
            DirectionToCubeFace(axes[face], restored_face, uv);
            Require(restored_face == face && Near(uv.x, 0.0) && Near(uv.y, 0.0), "cube axis inverse mapping differs");
        }
        const float2 test_uv(0.3f, -0.6f);
        const double jacobian = std::pow(1.0 + double(test_uv.x) * test_uv.x + double(test_uv.y) * test_uv.y, -1.5);
        Require(Near(EnvironmentTexelJacobian(test_uv), jacobian), "cube Jacobian differs from independent double formula");
        Require(Near(EnvironmentCellPdf(0.1f, 4u, test_uv), 0.1 / (0.25 * jacobian)), "environment UV-cell density differs from oracle");
        for (uint resolution : {1u, 2u, 4u, 16u})
        {
            double sum = 0.0;
            for (uint y = 0u; y < resolution; ++y)
                for (uint x = 0u; x < resolution; ++x)
                {
                    const float angle = CubeTexelSolidAngle(x, y, resolution);
                    Require(angle > 0.0f && Near(angle, SolidAngleOracle(x, y, resolution), 1e-6, 1e-4), "cube solid angle differs from double area oracle");
                    sum += angle * 6.0;
                }
            Require(Near(sum, 4.0 * kPi, 2e-5, 0.0), "cube solid angles do not integrate to 4pi");
        }
        CheckVector(RotateEnvironmentDirection({1.0f, 0.0f, 0.0f}, float(kPi * 0.5)), {0.0f, 0.0f, 1.0f}, "positive environment rotation sign differs");
        CheckVector(InverseRotateEnvironmentDirection({0.0f, 0.0f, 1.0f}, float(kPi * 0.5)), {1.0f, 0.0f, 0.0f},
                    "inverse environment rotation sign differs");
        const std::array<float, 3> cdf{0.1f, 0.4f, 1.0f};
        for (float target : {0.0f, 0.05f, 0.1f, 0.11f, 0.4f, 0.41f, 0.99f, 1.0f})
        {
            auto search = BeginEnvironmentCdfSearch(3u);
            while (search._lower < search._upper)
            {
                const uint middle = EnvironmentCdfSearchMiddle(search);
                AdvanceEnvironmentCdfSearch(search, middle, cdf[middle], target);
            }
            const uint expected = uint(std::lower_bound(cdf.begin(), cdf.end(), target) - cdf.begin());
            Require(search._lower == expected && Near(search._upper_cdf, cdf[expected]) &&
                        Near(search._lower_cdf, expected == 0u ? 0.0f : cdf[expected - 1u]), "CDF binary search differs from independent lower_bound");
        }
    }

    void TestEnvironmentSnapshot()
    {
        auto faces = MakeFaces(float3::kZero, true);
        CpuEnvironmentSnapshot environment;
        String error;
        Require(BuildCpuEnvironmentSnapshot(faces, 4u, 0.0f, 2.5f, environment, error), error.c_str());
        Require(environment._cdf.size() == 96u && environment._cdf.back() == 1.0f && !environment._solid_angle_fallback,
                "environment distribution extent/final CDF/fallback metadata differs");
        double expected_total = 0.0;
        std::array<double, 6> face_weights{};
        for (uint face = 0u; face < 6u; ++face)
        {
            face_weights[face] = (double(face + 1u) * 0.2126 + 0.25 * 0.7152 + 0.5 * 0.0722) * 2.0 * kPi / 3.0;
            expected_total += face_weights[face];
            CheckVector(EvaluateCpuEnvironment(environment, CubeFaceDirection(face, float2::kZero)), float3(float(face + 1u), 0.25f, 0.5f) * 2.5f,
                        "cube axis radiance/intensity differs from constant-face oracle");
        }
        CheckVector(EvaluateCpuEnvironment(environment, {1.0f, 1.0f, 0.0f}), {5.0f, 0.625f, 1.25f},
                    "cube exact edge must average the two constant neighboring faces");
        CheckVector(EvaluateCpuEnvironment(environment, {1.0f, 1.0f, 1.0f}), {7.5f, 0.625f, 1.25f},
                    "cube exact corner must average the three constant neighboring faces");
        Require(Near(environment._total_weight, expected_total, 2e-5, 2e-5), "CDF total weight differs from independent luminance/solid-angle sum");
        float previous = 0.0f;
        for (float value : environment._cdf)
        {
            Require(value >= previous && value <= 1.0f, "environment CDF is decreasing or exceeds one");
            previous = value;
        }
        for (uint index = 0u; index < environment._cdf.size(); index += 7u)
        {
            const float lower = index == 0u ? 0.0f : environment._cdf[index - 1u];
            const float selection = (lower + environment._cdf[index]) * 0.5f;
            const auto sample = SampleCpuEnvironment(environment, selection, {0.31f, 0.67f});
            Require(sample._valid && Near(Length(sample._direction), 1.0) && Near(sample._pdf, PdfCpuEnvironment(environment, sample._direction)),
                    "environment sample/evaluation PDF mismatch");
            CheckVector(sample._radiance, EvaluateCpuEnvironment(environment, sample._direction), "environment sampled/evaluated radiance mismatch");
        }
        std::array<uint, 6> frequencies{};
        constexpr uint kFrequencyCount = 6000u;
        for (uint index = 0u; index < kFrequencyCount; ++index)
        {
            const auto sample = SampleCpuEnvironment(environment, (float(index) + 0.5f) / kFrequencyCount, {0.5f, 0.5f});
            uint face;
            float2 uv;
            DirectionToCubeFace(sample._direction, face, uv);
            ++frequencies[face];
        }
        for (uint face = 0u; face < 6u; ++face)
            Require(Near(double(frequencies[face]) / kFrequencyCount, face_weights[face] / expected_total, 3.0 / kFrequencyCount, 0.0),
                    "environment CDF face selection frequencies differ from independent weights");
        CpuEnvironmentSnapshot rotated;
        Require(BuildCpuEnvironmentSnapshot(faces, 4u, float(kPi * 0.5), 2.5f, rotated, error), error.c_str());
        CheckVector(EvaluateCpuEnvironment(rotated, {1.0f, 0.0f, 0.0f}), {12.5f, 0.625f, 1.25f}, "environment rotation selected the wrong source face");
        faces[0]._texels[0] = CpuTextureTexel::kZero;
        CheckVector(EvaluateCpuEnvironment(environment, {1.0f, 0.0f, 0.0f}), {2.5f, 0.625f, 1.25f}, "environment snapshot retained mutable source faces");
        const auto black_faces = MakeFaces(float3::kZero);
        CpuEnvironmentSnapshot black;
        Require(BuildCpuEnvironmentSnapshot(black_faces, 4u, 0.0f, 1.0f, black, error), error.c_str());
        Require(black._solid_angle_fallback && Near(black._total_weight, 4.0 * kPi) && black._cdf.back() == 1.0f,
                "black environment did not use the normalized solid-angle fallback");
        const auto black_sample = SampleCpuEnvironment(black, 0.5f, {0.31f, 0.67f});
        Require(black_sample._valid && black_sample._pdf > 0.0f && Length(black_sample._radiance) == 0.0,
                "black fallback produced invalid PDF or nonzero radiance");
        Require(!SampleCpuEnvironment(black, -0.1f, {0.5f, 0.5f})._valid, "invalid CDF selection sample was accepted");
        auto invalid_faces = black_faces;
        invalid_faces[2]._width = 3u;
        Require(!BuildCpuEnvironmentSnapshot(invalid_faces, 4u, 0.0f, 1.0f, black, error) && black._solid_angle_fallback,
                "invalid environment extraction must fail transactionally");

        std::array<CpuTextureMip, 6> production_faces;
        for (uint face = 0u; face < production_faces.size(); ++face)
        {
            production_faces[face]._width = production_faces[face]._height = 64u;
            production_faces[face]._texels.assign(64u * 64u, CpuTextureTexel(float(face + 1u), 0.25f, 0.5f, 1.0f));
        }
        CpuEnvironmentSnapshot production_environment;
        Require(BuildCpuEnvironmentSnapshot(production_faces, 64u, 0.0f, 1.0f, production_environment, error), error.c_str());
        double production_solid_angle_sum = 0.0;
        for (uint face = 0u; face < 6u; ++face)
            for (uint y = 0u; y < 64u; ++y)
                for (uint x = 0u; x < 64u; ++x)
                    production_solid_angle_sum += CubeTexelSolidAngle(x, y, 64u);
        Require(Near(production_solid_angle_sum, 4.0 * kPi, 2e-5, 0.0),
                "production-resolution cube solid angles do not integrate to 4pi");
        Require(production_environment._cdf.size() == 6u * 64u * 64u && production_environment._cdf.back() == 1.0f,
                "production-resolution environment CDF extent or terminal value differs");
        previous = 0.0f;
        for (float value : production_environment._cdf)
        {
            Require(std::isfinite(value) && value >= previous && value <= 1.0f,
                    "production-resolution environment CDF is non-finite or decreasing");
            previous = value;
        }
        std::array<CpuTextureMip, 6> production_black_faces;
        for (auto &face : production_black_faces)
        {
            face._width = face._height = 64u;
            face._texels.assign(64u * 64u, CpuTextureTexel::kZero);
        }
        CpuEnvironmentSnapshot production_black;
        Require(BuildCpuEnvironmentSnapshot(production_black_faces, 64u, 0.0f, 1.0f, production_black, error), error.c_str());
        Require(production_black._solid_angle_fallback && Near(production_black._total_weight, 4.0 * kPi) &&
                    production_black._cdf.size() == 6u * 64u * 64u && production_black._cdf.back() == 1.0f,
                "production-resolution black environment did not use normalized solid-angle fallback");
        previous = 0.0f;
        for (float value : production_black._cdf)
        {
            Require(std::isfinite(value) && value >= previous && value <= 1.0f,
                    "production-resolution black fallback CDF is non-finite or decreasing");
            previous = value;
        }
    }

    void TestSharedLightMath()
    {
        const float3 receiver = float3::kZero;
        const float2 u(0.37f, 0.61f);
        auto light = LightingProbe::MakeProbeLight(kLtLightPoint);
        auto sample = LtSamplePointLight(light, receiver, u);
        const double point_solid_angle = 2.0 * kPi * (1.0 - std::sqrt(1.0 - 0.25 / 4.0));
        Require(sample._pdf > 0.0f && Near(sample._pdf, 1.0 / point_solid_angle) && Near(Length(sample._position - light._position), 0.5),
                "finite point light sample differs from independent sphere solid-angle oracle");
        Require(Near(sample._pdf, LtPdfPointLight(light, receiver, sample._wi)), "point sample/eval PDF mismatch");
        float hit_t = 0.0f;
        Require(LtHitPointLight(light, receiver, sample._wi, hit_t) && Near(hit_t, sample._t), "point sample ray does not hit the sampled sphere distance");
        const auto inside_sample = LtSamplePointLight(light, light._position, u);
        Require(Near(inside_sample._pdf, 1.0 / (4.0 * kPi)) && Near(inside_sample._t, 0.5), "inside-sphere fallback differs from uniform sphere oracle");
        light._type = kLtLightSpot;
        light._light_u = {10.0f, -9.0f, 0.0f};
        const auto spot = LtSampleSpotLight(light, receiver, u);
        CheckVector(spot._radiance, sample._radiance, "spot center-axis attenuation must be one");
        const auto outside_spot = LtSampleSpotLight(light, {10.0f, 0.0f, 0.0f}, u);
        Require(Length(outside_spot._radiance) == 0.0, "spot cone exterior has nonzero radiance");
        light = LightingProbe::MakeProbeLight(kLtLightDirectional);
        const auto sun = LtSampleDirectionalLight(light, u);
        const double one_minus_cos = 2.0 * std::pow(std::sin(double(light._radius_or_sun_angle) * kPi / 360.0), 2.0);
        Require(Near(sun._wi.z, 1.0 - u.x * one_minus_cos) && Near(sun._pdf, 1.0 / (2.0 * kPi * one_minus_cos)),
                "directional cone sample/PDF differs from angular-degree oracle");
        Require(Near(sun._pdf, LtPdfDirectionalLight(light, sun._wi)), "directional sample/eval PDF mismatch");
        light = LightingProbe::MakeProbeLight(kLtLightRectangle);
        const auto rectangle = LtSampleRectangleLight(light, receiver, {0.5f, 0.5f}, false);
        CheckVector(rectangle._position, {0.0f, 0.0f, 2.0f}, "rectangle center sample position differs");
        Require(Near(rectangle._pdf_area, 0.25) && Near(rectangle._pdf, 1.0) && Near(rectangle._t, 2.0),
                "rectangle area/solid-angle PDF differs from independent centered oracle");
        CheckVector(rectangle._radiance, light._color, "explicit rectangle sample must preserve the existing no-range variant");
        Require(LtHitRectangleLight(light, receiver, rectangle._wi, hit_t) && Near(hit_t, 2.0), "rectangle center ray missed the area light");
        Require(!LtHitRectangleLight(light, {0.0f, 0.0f, 3.0f}, {0.0f, 0.0f, -1.0f}, hit_t), "single-sided rectangle accepted a back-side hit");
        light._is_double_sided = true;
        Require(LtHitRectangleLight(light, {0.0f, 0.0f, 3.0f}, {0.0f, 0.0f, -1.0f}, hit_t), "double-sided rectangle rejected the back side");
        light = LightingProbe::MakeProbeLight(kLtLightTriangle);
        const auto triangle = LightingProbe::MakeProbeTriangle();
        const auto triangle_sample = LtSampleTriangleLight(light, triangle, receiver, {0.25f, 0.5f});
        CheckVector(triangle_sample._position, {-0.25f, -0.5f, 2.0f}, "triangle square-root barycentric sample differs from oracle");
        const double distance = std::sqrt(4.3125);
        Require(Near(triangle_sample._pdf_area, 0.5) && Near(triangle_sample._pdf, distance * distance * distance / 4.0),
                "triangle area/solid-angle PDF differs from independent oracle");
        float2 bary;
        Require(LtHitTriangleLight(light, triangle, receiver, triangle_sample._wi, hit_t, bary) && Near(hit_t, distance) &&
                    Near(bary.x, 0.25) && Near(bary.y, 0.25), "triangle ray hit did not recover sampled barycentrics");
        Require(Near(LtPdfTriangleLight(light, triangle, receiver, triangle_sample._wi), triangle_sample._pdf), "triangle sample/eval PDF mismatch");
    }

    void TestAliasTables()
    {
        const std::array<float, 3> weights{1.0f, 3.0f, 6.0f};
        Vector<CpuLightSamplingData> table;
        BuildLightAliasTable<CpuLightSamplingData>(weights, table);
        Require(table.size() == 3u, "alias table extent differs from source lights");
        double pmf_sum = 0.0;
        for (uint index = 0u; index < 3u; ++index)
        {
            Require(Near(table[index]._pmf, weights[index] / 10.0) && table[index]._alias_probability >= 0.0f &&
                        table[index]._alias_probability <= 1.0f && table[index]._alias_index < 3u, "alias table entry violates probability/target oracle");
            pmf_sum += table[index]._pmf;
        }
        Require(Near(pmf_sum, 1.0), "alias selection PMF is not normalized");
        std::array<uint, 3> counts{};
        constexpr uint kCount = 30000u;
        for (uint index = 0u; index < kCount; ++index)
        {
            const float random_value = (float(index) + 0.5f) / kCount;
            const uint bucket = LtAliasBucketIndex(random_value, 3u);
            ++counts[LtAliasLightIndex(random_value, 3u, table[bucket]._alias_probability, table[bucket]._alias_index)];
        }
        for (uint index = 0u; index < 3u; ++index)
            Require(Near(double(counts[index]) / kCount, weights[index] / 10.0, 2.0 / kCount, 0.0),
                    "alias selection frequencies differ from independent weights");
        const std::array<float, 3> black_weights{0.0f, 0.0f, 0.0f};
        BuildLightAliasTable<CpuLightSamplingData>(black_weights, table);
        for (uint index = 0u; index < 3u; ++index)
            Require(Near(table[index]._pmf, 1.0 / 3.0) && table[index]._alias_index == index && table[index]._alias_probability == 1.0f,
                    "zero-power lights must use the uniform alias fallback");
    }

    CpuTraceScene MakeScene(std::span<const CpuTraceTriangle> triangles, std::span<const CpuTraceMaterial> materials,
                            std::span<const CpuTraceLight> lights, u64 revision = 1000u)
    {
        CpuTraceScene scene;
        String error;
        if (!scene.Build({triangles, materials, lights, revision}, error))
            throw std::runtime_error(error);
        return scene;
    }

    CpuTransportSceneAccess MakeAccess(const CpuTraceScene &scene, CpuTransportLightProfile profile,
                                       const CpuEnvironmentSnapshot *environment = nullptr)
    {
        CpuTransportSceneAccess access;
        CpuTransportSceneOptions options;
        options._light_profile = profile;
        options._environment_snapshot = environment;
        String error;
        if (!BuildCpuTransportSceneAccess(scene, float3::kZero, environment != nullptr, access, error, options))
            throw std::runtime_error(error);
        return access;
    }

    void TestCpuLightAccess()
    {
        const float2 shape_u(0.37f, 0.61f);
        for (uint type = 0u; type < 5u; ++type)
        {
            const auto source = LightingProbe::MakeProbeLight(type);
            CpuTraceLight light;
            light._type = CpuTraceLightType(type);
            light._position = source._position;
            light._direction = source._direction;
            light._radiance = source._color;
            light._radius_or_sun_angle = source._radius_or_sun_angle;
            light._range = source._range;
            light._shape_u = source._light_u;
            light._shape_v = source._light_v;
            // A wide cone keeps both the receiver and sampled sphere point inside the historical GPU spot-PDF test.
            light._spot_angle_scale = 2.0f;
            light._spot_angle_offset = -1.0f;
            const std::array<CpuTraceLight, 1> lights{light};
            std::array<CpuTraceMaterial, 1> materials{};
            Vector<CpuTraceTriangle> triangles;
            if (type == kLtLightTriangle)
            {
                const auto geometry = LightingProbe::MakeProbeTriangle();
                CpuTraceTriangle triangle;
                triangle._positions[0] = geometry._v0; triangle._positions[1] = geometry._v1; triangle._positions[2] = geometry._v2;
                triangle._uvs[0] = geometry._uv0; triangle._uvs[1] = geometry._uv1; triangle._uvs[2] = geometry._uv2;
                triangle._material_index = 0u;
                for (auto &normal : triangle._normals) normal = {0.0f, 0.0f, -1.0f};
                triangles.push_back(triangle);
            }
            const auto scene = MakeScene(triangles, materials, lights, 1010u + type);
            const auto access = MakeAccess(scene, CpuTransportLightProfile::kGpuUniform);
            const auto sample = SampleLight(access, float3::kZero, 0.3f, shape_u);
            Require(sample._valid && !sample._is_delta && Near(sample._selection_pmf, 1.0) && sample._pdf > 0.0f,
                    "GPU-compatible CPU light adapter did not accept a finite source profile");
            Require(Near(Length(sample._wi), 1.0), "CPU sampled light direction is not normalized");
            const auto independent = SampleLightByIndex(access, 0u, float3::kZero, shape_u, true);
            Require(independent._valid && Near(independent._selection_pmf, 1.0) && Near(independent._pdf, sample._pdf),
                    "independent indexed light sample changed the one-light PDF");
            if (type != kLtLightDirectional)
            {
                CpuTraceRay ray;
                ray._origin = float3::kZero;
                ray._direction = sample._wi;
                ray._t_max = 100.0f;
                const auto hit = TraceClosest(access, ray);
                Require(hit._type != CpuTransportHitType::kMiss && Near(hit._t, sample._distance),
                        "CPU finite emitter sample ray did not recover the sampled hit");
                Require(Near(PdfLightForHit(access, float3::kZero, hit), sample._pdf), "CPU finite emitter sample/hit PDF mismatch");
            }
        }
        Vector<CpuTraceLight> power_lights(3u);
        for (uint index = 0u; index < 3u; ++index)
        {
            const float power = index == 0u ? 1.0f : index == 1u ? 3.0f : 6.0f;
            power_lights[index]._type = CpuTraceLightType::kPoint;
            power_lights[index]._radiance = float3(power, power, power);
            power_lights[index]._position = {0.0f, 0.0f, 2.0f};
            power_lights[index]._radius_or_sun_angle = 0.5f;
        }
        const auto scene = MakeScene({}, {}, power_lights, 1050u);
        const auto power_access = MakeAccess(scene, CpuTransportLightProfile::kGpuPower);
        const auto uniform_access = MakeAccess(scene, CpuTransportLightProfile::kGpuUniform);
        double sum = 0.0;
        for (uint index = 0u; index < 3u; ++index)
        {
            const double expected = index == 0u ? 0.1 : index == 1u ? 0.3 : 0.6;
            Require(Near(LightSelectionPmf(power_access, index), expected), "CPU power light PMF differs from independent equal-shape luminance ratio");
            Require(Near(LightSelectionPmf(uniform_access, index), 1.0 / 3.0), "CPU GPU-uniform selection PMF differs");
            sum += LightSelectionPmf(power_access, index);
        }
        Require(Near(sum, 1.0), "CPU power PMFs do not sum to one");
        std::array<uint, 3> frequencies{};
        constexpr uint kFrequencyCount = 6000u;
        for (uint index = 0u; index < kFrequencyCount; ++index)
        {
            const auto sample = SampleLight(power_access, float3::kZero, (float(index) + 0.5f) / kFrequencyCount, shape_u);
            Require(sample._valid && sample._light_index < 3u && Near(sample._selection_pmf, LightSelectionPmf(power_access, sample._light_index)),
                    "CPU power alias sample returned a wrong selection PMF");
            ++frequencies[sample._light_index];
        }
        for (uint index = 0u; index < 3u; ++index)
            Require(Near(double(frequencies[index]) / kFrequencyCount, LightSelectionPmf(power_access, index), 2.0 / kFrequencyCount, 0.0),
                    "CPU power alias sample frequencies differ from source weights");
    }

    void TestEnvironmentNeeEnergy()
    {
        CpuEnvironmentSnapshot environment;
        String error;
        const auto faces = MakeFaces({0.7f, 0.5f, 0.3f});
        Require(BuildCpuEnvironmentSnapshot(faces, 8u, 0.37f, 1.0f, environment, error), error.c_str());
        CpuTraceTriangle triangle;
        triangle._positions[0] = {-100.0f, -100.0f, 0.0f};
        triangle._positions[1] = {100.0f, -100.0f, 0.0f};
        triangle._positions[2] = {0.0f, 100.0f, 0.0f};
        triangle._material_index = 0u;
        for (auto &normal : triangle._normals) normal = {0.0f, 0.0f, 1.0f};
        CpuTraceMaterial material;
        material._albedo = {0.5f, 0.6f, 0.7f};
        const std::array<CpuTraceTriangle, 1> triangles{triangle};
        const std::array<CpuTraceMaterial, 1> materials{material};
        const auto scene = MakeScene(triangles, materials, {}, 1100u);
        const auto access = MakeAccess(scene, CpuTransportLightProfile::kGpuUniform, &environment);
        CpuTraceRay ray;
        ray._origin = {0.0f, 0.0f, 1.0f};
        ray._direction = {0.0f, 0.0f, -1.0f};
        CpuPathIntegratorSettings settings;
        settings._profile = ECpuIrradianceProfile::kLambertReference;
        settings._sample_count = 4096u;
        settings._max_scatter_depth = 1u;
        std::array<double, 8> nee_means{};
        std::array<double, 8> m3_means{};
        CpuIrradianceReceiver receiver;
        receiver._position = {0.0f, 0.0f, 1.0f};
        receiver._geometric_normal = receiver._shading_normal = {0.0f, 0.0f, -1.0f};
        CpuIrradianceSettings m3_settings;
        m3_settings._profile = ECpuIrradianceProfile::kLambertReference;
        m3_settings._sample_count = settings._sample_count;
        for (uint seed = 0u; seed < nee_means.size(); ++seed)
        {
            settings._seed = seed * 101u + 7u;
            settings._environment_nee = false;
            const auto no_nee = IntegratePathRadiance(access, ray, 57u, settings);
            Require(no_nee._success, no_nee._error.c_str());
            CheckVector(no_nee._radiance, {0.35f, 0.3f, 0.21f}, "Lambert BSDF-only environment integral differs from analytic albedo*radiance");
            s_environment_no_nee_mean += no_nee._radiance.x / nee_means.size();
            settings._environment_nee = true;
            const auto nee = IntegratePathRadiance(access, ray, 57u, settings);
            Require(nee._success, nee._error.c_str());
            nee_means[seed] = nee._radiance.x;
            Require(Near(nee._radiance.y / 0.3f, nee._radiance.x / 0.35f, 1e-4, 1e-4) &&
                        Near(nee._radiance.z / 0.21f, nee._radiance.x / 0.35f, 1e-4, 1e-4), "environment NEE changed the analytic channel proportions");
            m3_settings._seed = settings._seed;
            m3_settings._environment_nee = false;
            const auto m3_no_nee = IntegrateSingleBounceIndirect(access, receiver, 57u, m3_settings);
            Require(m3_no_nee._success && Near(m3_no_nee._irradiance.x, 0.35 * kPi, 0.002, 0.0),
                    "M3 BSDF-only CDF environment integral differs from analytic irradiance beyond finite-plane allowance");
            m3_settings._environment_nee = true;
            const auto m3_nee = IntegrateSingleBounceIndirect(access, receiver, 57u, m3_settings);
            Require(m3_nee._success, m3_nee._error.c_str());
            m3_means[seed] = m3_nee._irradiance.x;
        }
        s_environment_nee_mean = std::accumulate(nee_means.begin(), nee_means.end(), 0.0) / nee_means.size();
        double variance = 0.0;
        for (double value : nee_means) variance += (value - s_environment_nee_mean) * (value - s_environment_nee_mean);
        s_environment_nee_standard_error = std::sqrt(variance / (nee_means.size() * (nee_means.size() - 1u)));
        Require(std::abs(s_environment_nee_mean - 0.35) <= 5.0 * s_environment_nee_standard_error + 0.002,
                "environment CDF NEE on/off estimates disagree beyond preregistered five-standard-error-plus-0.002 gate");
        s_m3_environment_nee_mean = std::accumulate(m3_means.begin(), m3_means.end(), 0.0) / m3_means.size();
        variance = 0.0;
        for (double value : m3_means) variance += (value - s_m3_environment_nee_mean) * (value - s_m3_environment_nee_mean);
        s_m3_environment_nee_standard_error = std::sqrt(variance / (m3_means.size() * (m3_means.size() - 1u)));
        Require(std::abs(s_m3_environment_nee_mean - 0.35 * kPi) <= 5.0 * s_m3_environment_nee_standard_error + 0.005,
                "M3 CDF NEE on/off estimates disagree beyond preregistered five-standard-error-plus-0.005 gate");
    }

    void TestFiniteSunNeeEnergy()
    {
        CpuTraceTriangle triangle;
        triangle._positions[0] = {-100.0f, -100.0f, 0.0f};
        triangle._positions[1] = {100.0f, -100.0f, 0.0f};
        triangle._positions[2] = {0.0f, 100.0f, 0.0f};
        triangle._material_index = 0u;
        for (auto &normal : triangle._normals)
            normal = {0.0f, 0.0f, 1.0f};
        CpuTraceMaterial material;
        material._albedo = {0.6f, 0.4f, 0.2f};
        CpuTraceLight sun;
        sun._type = CpuTraceLightType::kDirectional;
        sun._direction = {0.0f, 0.0f, 1.0f};
        sun._radiance = {2.0f, 1.0f, 0.5f};
        sun._radius_or_sun_angle = 12.0f;
        const std::array<CpuTraceTriangle, 1> triangles{triangle};
        const std::array<CpuTraceMaterial, 1> materials{material};
        const std::array<CpuTraceLight, 1> lights{sun};
        const auto scene = MakeScene(triangles, materials, lights, 1200u);
        const auto access = MakeAccess(scene, CpuTransportLightProfile::kGpuUniform);
        CpuTraceRay ray;
        ray._origin = {0.0f, 0.0f, 1.0f};
        ray._direction = {0.0f, 0.0f, -1.0f};
        CpuPathIntegratorSettings settings;
        settings._profile = ECpuIrradianceProfile::kLambertReference;
        settings._sample_count = 4096u;
        settings._max_scatter_depth = 1u;
        std::array<double, 8> nee_off{};
        std::array<double, 8> nee_on{};
        for (uint seed = 0u; seed < nee_off.size(); ++seed)
        {
            settings._seed = seed * 211u + 19u;
            settings._environment_nee = false;
            const auto off = IntegratePathRadiance(access, ray, 83u, settings);
            Require(off._success, off._error.c_str());
            nee_off[seed] = off._radiance.x;
            settings._environment_nee = true;
            const auto on = IntegratePathRadiance(access, ray, 83u, settings);
            Require(on._success, on._error.c_str());
            nee_on[seed] = on._radiance.x;
            Require(Near(on._radiance.y / 0.4f, on._radiance.x / 1.2f, 2e-5, 2e-4) &&
                        Near(on._radiance.z / 0.1f, on._radiance.x / 1.2f, 2e-5, 2e-4),
                    "finite sun MIS changed the analytic Lambert channel proportions");
        }
        const auto mean_and_error = [](const std::array<double, 8> &values, double &mean, double &standard_error)
        {
            mean = std::accumulate(values.begin(), values.end(), 0.0) / values.size();
            double variance_sum = 0.0;
            for (double value : values)
                variance_sum += (value - mean) * (value - mean);
            standard_error = std::sqrt(variance_sum / (values.size() * (values.size() - 1u)));
        };
        mean_and_error(nee_off, s_finite_sun_nee_off_mean, s_finite_sun_nee_off_standard_error);
        mean_and_error(nee_on, s_finite_sun_nee_on_mean, s_finite_sun_nee_on_standard_error);
        const double angular_radius = double(sun._radius_or_sun_angle) * kPi / 180.0;
        // Production sun color is divided by its cone solid angle; the Lambert integral is color * albedo * (1 + cos(radius)) / (2*pi).
        const double expected = double(material._albedo.x) * sun._radiance.x * (1.0 + std::cos(angular_radius)) / (2.0 * kPi);
        constexpr double kStatisticalAbsoluteSlack = 5e-4;
        Require(std::abs(s_finite_sun_nee_off_mean - expected) <= 5.0 * s_finite_sun_nee_off_standard_error + kStatisticalAbsoluteSlack,
                "finite sun three-technique MIS without environment NEE differs from analytic Lambert energy");
        Require(std::abs(s_finite_sun_nee_on_mean - expected) <= 5.0 * s_finite_sun_nee_on_standard_error + kStatisticalAbsoluteSlack,
                "finite sun three-technique MIS with environment NEE differs from analytic Lambert energy");
        Require(std::abs(s_finite_sun_nee_on_mean - s_finite_sun_nee_off_mean) <=
                    5.0 * std::sqrt(s_finite_sun_nee_on_standard_error * s_finite_sun_nee_on_standard_error +
                                    s_finite_sun_nee_off_standard_error * s_finite_sun_nee_off_standard_error) +
                        kStatisticalAbsoluteSlack,
                "finite sun three-technique MIS changed energy when environment NEE was toggled");
    }
}

int main(int argc, char **argv)
{
    try
    {
        const std::filesystem::path root = std::filesystem::absolute(argc > 1 ? argv[1] : "F:/AiluEngine/TestArtifacts/LightTransport_M6/lighting-cpu");
        Require(root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/"), "CPU lighting artifacts must be in F:/AiluEngine/TestArtifacts/");
        std::filesystem::create_directories(root);
        TestEnvironmentMath();
        TestEnvironmentSnapshot();
        TestSharedLightMath();
        TestAliasTables();
        TestCpuLightAccess();
        TestEnvironmentNeeEnergy();
        TestFiniteSunNeeEnergy();
        std::ofstream report(root / "lighting-cpu.json");
        report << std::setprecision(10) << "{\n  \"passed\":true,\n  \"checks\":" << s_checks
               << ",\n  \"environment_nee_mean\":" << s_environment_nee_mean << ",\n  \"environment_nee_standard_error\":" << s_environment_nee_standard_error
               << ",\n  \"environment_no_nee_mean\":" << s_environment_no_nee_mean
               << ",\n  \"m3_environment_nee_mean\":" << s_m3_environment_nee_mean
               << ",\n  \"m3_environment_nee_standard_error\":" << s_m3_environment_nee_standard_error
               << ",\n  \"finite_sun_environment_nee_off_mean\":" << s_finite_sun_nee_off_mean
               << ",\n  \"finite_sun_environment_nee_off_standard_error\":" << s_finite_sun_nee_off_standard_error
               << ",\n  \"finite_sun_environment_nee_on_mean\":" << s_finite_sun_nee_on_mean
               << ",\n  \"finite_sun_environment_nee_on_standard_error\":" << s_finite_sun_nee_on_standard_error
               << ",\n  \"finite_sun_analytic_reference\":" << (0.6 * 2.0 * (1.0 + std::cos(12.0 * kPi / 180.0)) / (2.0 * kPi))
               << ",\n  \"environment_analytic_reference\":0.35,\n"
               << "  \"scope\":\"CPU numerical and statistical light/environment fixtures; no GPU image claim\"\n}\n";
        if (!report.good()) throw std::runtime_error("could not write CPU lighting report");
        std::cout << "LightTransportLightingSmoke PASS checks=" << s_checks << " nee=" << s_environment_nee_mean
                  << " standard_error=" << s_environment_nee_standard_error << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportLightingSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
