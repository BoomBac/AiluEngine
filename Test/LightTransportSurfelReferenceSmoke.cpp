#include "Render/LightTransport/SurfelReferenceFill.h"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using namespace Ailu::Render::LightTransport;

    struct CheckState
    {
        uint _checks = 0u;
        uint _failures = 0u;
    };

    void Check(CheckState &state, bool condition, const std::string &message)
    {
        ++state._checks;
        if (condition)
            return;
        ++state._failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    bool IsFinite(float3 value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    bool Near(float lhs, float rhs, float tolerance = 1e-6f)
    {
        return std::isfinite(lhs) && std::abs(lhs - rhs) <= tolerance;
    }

    SurfelReferencePoint MakePoint(uint stable_id, float3 position, float3 normal = float3(0.0f, 0.0f, 1.0f))
    {
        SurfelReferencePoint point;
        point._stable_id = stable_id;
        point._position = position;
        point._normal = normal;
        point._irradiance = float3(9.0f, 8.0f, 7.0f);
        point._sample_count = 123u;
        return point;
    }

    bool SameGeometryAndIds(std::span<const SurfelReferencePoint> input, const Ailu::Vector<SurfelReferencePoint> &output)
    {
        if (input.size() != output.size())
            return false;
        for (size_t index = 0u; index < input.size(); ++index)
        {
            if (input[index]._stable_id != output[index]._stable_id || input[index]._position != output[index]._position ||
                input[index]._normal != output[index]._normal)
                return false;
        }
        return true;
    }

    void TestManualAndGradient(CheckState &checks)
    {
        std::vector<SurfelReferencePoint> points{
            MakePoint(101u, float3(0.0f, 0.0f, 0.0f)), MakePoint(203u, float3(2.0f, 1.0f, -1.0f)),
            MakePoint(307u, float3(4.0f, -2.0f, 3.0f))};
        const auto original = points;
        SurfelReferenceSettings settings;
        settings._mode = ESurfelReferenceMode::kManualConstant;
        settings._manual_irradiance = float3(1.25f, 2.5f, 4.0f);
        const auto manual = FillSurfelReference(points, nullptr, 71u, 19u, settings);
        Check(checks, manual._success && manual._points.size() == points.size(), "manual constant mode fills the complete point set");
        Check(checks, SameGeometryAndIds(points, manual._points) && manual._input_point_hash == manual._output_point_hash,
              "manual fill preserves point order, position, normal, stable ID, and point hash");
        bool manual_values = manual._success;
        for (const auto &point : manual._points)
            manual_values = manual_values && point._irradiance == settings._manual_irradiance && point._sample_count == 0u;
        Check(checks, manual_values && manual._scene_revision == 71u && manual._point_revision == 19u && manual._total_samples == 0u,
              "manual values are exact, carry revisions, and do not claim traced samples");
        Check(checks, points[0]._irradiance == original[0]._irradiance && points[0]._sample_count == original[0]._sample_count,
              "fill computes a candidate without mutating caller-owned old data");
        std::ostringstream manual_csv;
        std::ostringstream manual_json;
        Ailu::String manual_error;
        const bool manual_export_ok = WriteSurfelReferenceCsv(manual_csv, manual, manual_error) &&
                                      WriteSurfelReferenceJson(manual_json, manual, manual_error);
        Check(checks, manual_export_ok && manual_csv.str().find("manual_irradiance=1.25,2.5,4") != std::string::npos &&
                          manual_json.str().find("\"manual_irradiance\":[1.25,2.5,4]") != std::string::npos,
              "ManualConstant CSV and JSON export preserve exact authored linear RGB values");

        settings = {};
        settings._mode = ESurfelReferenceMode::kAnalyticGradient;
        settings._gradient_axis = float3(1.0f, 0.0f, 0.0f);
        settings._gradient_scale = float3(0.5f, 0.25f, 0.125f);
        settings._gradient_offset = float3(2.0f, 1.0f, 0.5f);
        const auto gradient = FillSurfelReference(points, nullptr, 72u, 20u, settings);
        Check(checks, gradient._success && SameGeometryAndIds(points, gradient._points), "analytic gradient fills the same fixed point set");
        bool exact_gradient = gradient._success;
        for (size_t index = 0u; index < points.size() && exact_gradient; ++index)
        {
            const float x = points[index]._position.x;
            const float3 expected = settings._gradient_offset + settings._gradient_scale * x;
            exact_gradient = gradient._points[index]._irradiance == expected && gradient._points[index]._sample_count == 0u;
        }
        Check(checks, exact_gradient, "analytic gradient exports the exact axis/scale/offset values with sample_count zero");

        auto overflow_point = MakePoint(409u, float3(2.0f, 0.0f, 0.0f));
        const std::array<SurfelReferencePoint, 1> overflow_points{overflow_point};
        auto overflow_settings = settings;
        overflow_settings._gradient_scale = float3(std::numeric_limits<float>::max(), 0.0f, 0.0f);
        const auto overflow = FillSurfelReference(overflow_points, nullptr, 73u, 21u, overflow_settings);
        Check(checks, !overflow._success && overflow._points.empty() && overflow._non_finite_count > 0u,
              "finite gradient coefficients whose raw multiply overflows are rejected without clamping the infinity");

        std::ostringstream csv;
        std::ostringstream json;
        Ailu::String error;
        const bool csv_ok = WriteSurfelReferenceCsv(csv, gradient, error);
        const bool json_ok = WriteSurfelReferenceJson(json, gradient, error);
        Check(checks, csv_ok && csv.str().find("stable_id") != std::string::npos &&
                          csv.str().find("gradient_scale=0.5,0.25,0.125") != std::string::npos &&
                          csv.str().find("gradient_axis=1,0,0") != std::string::npos,
              "CSV export includes point values and the analytic settings needed to reproduce them");
        Check(checks, json_ok && json.str().find("AnalyticGradient") != std::string::npos &&
                          json.str().find("\"point_revision\":\"20\"") != std::string::npos &&
                          json.str().find("\"gradient_axis\":[1,0,0]") != std::string::npos &&
                          json.str().find("\"gradient_scale\":[0.5,0.25,0.125]") != std::string::npos,
              "JSON export includes mode, revisions, and gradient parameters");
    }

    CpuTraceScene BuildColorBleedScene()
    {
        constexpr float kExtent = 10000.0f;
        const float3 p0(1.0f, -kExtent, -kExtent);
        const float3 p1(1.0f, kExtent, -kExtent);
        const float3 p2(1.0f, kExtent, kExtent);
        const float3 p3(1.0f, -kExtent, kExtent);
        std::vector<CpuTraceTriangle> triangles(2u);
        const std::array<std::array<float3, 3>, 2> positions{{{{p0, p2, p1}}, {{p0, p3, p2}}}};
        for (uint triangle_index = 0u; triangle_index < 2u; ++triangle_index)
        {
            auto &triangle = triangles[triangle_index];
            for (uint corner = 0u; corner < 3u; ++corner)
            {
                triangle._positions[corner] = positions[triangle_index][corner];
                triangle._normals[corner] = float3(-1.0f, 0.0f, 0.0f);
            }
            triangle._primitive_index = 1u;
            triangle._triangle_index = triangle_index;
            triangle._material_index = 0u;
        }
        CpuTraceMaterial material;
        material._albedo = float3(0.8f, 0.2f, 0.1f);
        material._roughness = 0.6f;
        CpuTraceLight light;
        light._id = 7u;
        light._type = CpuTraceLightType::kRectangle;
        light._position = float3(-1.0f, 0.0f, 0.0f);
        light._shape_u = float3(0.0f, 0.0f, 4.0f);
        light._shape_v = float3(0.0f, 4.0f, 0.0f);
        light._radiance = float3(1.0f, 1.0f, 1.0f);
        Ailu::String error;
        CpuTraceScene scene;
        if (!scene.Build({triangles, std::span<const CpuTraceMaterial>(&material, 1u),
                          std::span<const CpuTraceLight>(&light, 1u), 0x53555246454cull}, error))
            throw std::runtime_error("color bleed scene build failed: " + error);
        return scene;
    }

    void TestCpuReferenceAndEightSeeds(CheckState &checks)
    {
        const CpuTraceScene scene = BuildColorBleedScene();
        const std::vector<SurfelReferencePoint> points{MakePoint(811u, float3(0.0f, 0.0f, 0.0f), float3(1.0f, 0.0f, 0.0f))};
        SurfelReferenceSettings settings;
        settings._mode = ESurfelReferenceMode::kCpuReference;
        settings._profile = ECpuIrradianceProfile::kLambertReference;
        settings._samples_per_surfel = 4096u;
        settings._seed = 37u;
        const auto filled = FillSurfelReference(points, &scene, scene.SnapshotRevision(), 0x19u, settings);
        CpuTransportSceneAccess access;
        Ailu::String error;
        const bool access_ok = BuildCpuTransportSceneAccess(scene, settings._constant_environment, false, access, error);
        CpuIrradianceReceiver receiver;
        receiver._position = points[0]._position;
        receiver._geometric_normal = points[0]._normal;
        receiver._shading_normal = points[0]._normal;
        receiver._material_index = kNoCpuTraceMaterial;
        CpuIrradianceSettings m3_settings;
        m3_settings._profile = settings._profile;
        m3_settings._seed = settings._seed;
        m3_settings._sample_count = settings._samples_per_surfel;
        m3_settings._max_distance = settings._max_distance;
        m3_settings._ray_offset = settings._ray_offset;
        m3_settings._environment_nee = settings._environment_nee;
        const auto m3 = IntegrateSingleBounceIndirect(access, receiver, points[0]._stable_id, m3_settings);
        Check(checks, filled._success && access_ok && m3._success && filled._points.size() == 1u,
              "CPU reference fill and equivalent M3 single-point call succeed");
        Check(checks, filled._success && m3._success && filled._points[0]._irradiance.x == m3._irradiance.x &&
                          filled._points[0]._irradiance.y == m3._irradiance.y && filled._points[0]._irradiance.z == m3._irradiance.z &&
                          filled._points[0]._sample_count == settings._samples_per_surfel &&
                          filled._total_samples == settings._samples_per_surfel,
              "CPU fill exactly matches M3 for the same point stable ID, seed, profile, and sample range");
        const auto repeated = FillSurfelReference(points, &scene, scene.SnapshotRevision(), 0x19u, settings);
        Check(checks, repeated._success && filled._output_point_hash == repeated._output_point_hash &&
                          filled._points[0]._irradiance == repeated._points[0]._irradiance,
              "same immutable snapshot and seed reproduce identical CPU reference values and point hash");
        const auto stale = FillSurfelReference(points, &scene, scene.SnapshotRevision() + 1u, 0x19u, settings);
        Check(checks, !stale._success && stale._points.empty() && !stale._error.empty(),
              "CPU reference rejects a stale scene revision without returning candidate data");

        constexpr std::array<uint, 8> kSeeds{11u, 23u, 37u, 53u, 71u, 97u, 131u, 173u};
        bool positive_color_bleed = true;
        for (uint seed : kSeeds)
        {
            settings._seed = seed;
            settings._samples_per_surfel = 512u;
            const auto sample = FillSurfelReference(points, &scene, scene.SnapshotRevision(), 0x19u, settings);
            if (!sample._success || sample._points.size() != 1u || !IsFinite(sample._points[0]._irradiance))
            {
                positive_color_bleed = false;
                continue;
            }
            const float3 value = sample._points[0]._irradiance;
            positive_color_bleed = positive_color_bleed && value.x > 0.0f && value.y > 0.0f && value.z > 0.0f &&
                                   Near(value.x, value.y * 4.0f, 1e-4f) && Near(value.x, value.z * 8.0f, 1e-4f) &&
                                   sample._non_finite_count == 0u && sample._error_count == 0u;
        }
        Check(checks, positive_color_bleed, "8 fixed seeds produce finite positive red color bleed and finite-light irradiance");

        settings._seed = 83u;
        settings._samples_per_surfel = 16384u;
        settings._max_total_samples = kMaxSurfelReferenceTotalSamples;
        const auto high_spp = FillSurfelReference(points, &scene, scene.SnapshotRevision(), 0x19u, settings);
        Check(checks, high_spp._success && high_spp._total_samples == 16384u && high_spp._points[0]._sample_count == 16384u,
              "single-point CPU reference permits 16384 samples within the 16M aggregate budget");
    }

    void TestCapacityAndAtomicFailures(CheckState &checks)
    {
        std::vector<SurfelReferencePoint> points;
        points.reserve(kMaxSurfelReferencePoints + 1u);
        for (uint index = 0u; index < kMaxSurfelReferencePoints + 1u; ++index)
            points.push_back(MakePoint(index + 1u, float3(static_cast<float>(index), 0.0f, 0.0f)));
        SurfelReferenceSettings settings;
        settings._mode = ESurfelReferenceMode::kManualConstant;
        const auto at_capacity = FillSurfelReference(std::span<const SurfelReferencePoint>(points.data(), kMaxSurfelReferencePoints),
                                                      nullptr, 1u, 2u, settings);
        Check(checks, at_capacity._success && at_capacity._points.size() == kMaxSurfelReferencePoints,
              "4096 reference points are accepted at the exact capacity boundary");
        const auto over_capacity = FillSurfelReference(points, nullptr, 1u, 2u, settings);
        Check(checks, !over_capacity._success && over_capacity._points.empty() && !over_capacity._error.empty(),
              "4097 reference points are rejected atomically without truncation");

        const std::vector<SurfelReferencePoint> small_points{points[0], points[1]};
        auto fail_atomic = [&](const SurfelReferenceSettings &invalid_settings, const std::string &name)
        {
            const auto failed = FillSurfelReference(small_points, nullptr, 1u, 2u, invalid_settings);
            Check(checks, !failed._success && failed._points.empty() && !failed._error.empty(), name);
        };
        auto invalid = settings;
        invalid._manual_irradiance.x = std::numeric_limits<float>::quiet_NaN();
        fail_atomic(invalid, "non-finite manual value fails without publishing partial output");
        invalid = settings;
        invalid._gradient_axis.y = std::numeric_limits<float>::quiet_NaN();
        fail_atomic(invalid, "non-finite unused gradient settings are rejected before ManualConstant export");
        invalid = settings;
        invalid._mode = static_cast<ESurfelReferenceMode>(77u);
        fail_atomic(invalid, "unsupported reference mode fails atomically");
        invalid = settings;
        invalid._manual_irradiance = float3(-1.0f, 0.0f, 1.0f);
        fail_atomic(invalid, "negative manual irradiance is rejected");
        invalid = settings;
        invalid._mode = ESurfelReferenceMode::kCpuReference;
        invalid._samples_per_surfel = static_cast<uint>(kMaxSurfelReferenceTotalSamples + 1u);
        invalid._max_total_samples = kMaxSurfelReferenceTotalSamples + 1u;
        fail_atomic(invalid, "sample count above the hard total-work ceiling fails before tracing");
        invalid = settings;
        invalid._mode = ESurfelReferenceMode::kCpuReference;
        invalid._samples_per_surfel = 4096u;
        invalid._max_total_samples = 1u;
        fail_atomic(invalid, "total sample budget is enforced before publishing points");

        auto duplicate_ids = small_points;
        duplicate_ids[1]._stable_id = duplicate_ids[0]._stable_id;
        const auto duplicate = FillSurfelReference(duplicate_ids, nullptr, 1u, 2u, settings);
        Check(checks, !duplicate._success && duplicate._points.empty(), "duplicate stable IDs are rejected atomically");
        auto invalid_point = small_points;
        invalid_point[1]._normal.y = std::numeric_limits<float>::infinity();
        const auto bad_point = FillSurfelReference(invalid_point, nullptr, 1u, 2u, settings);
        Check(checks, !bad_point._success && bad_point._points.empty(), "non-finite point geometry is rejected atomically");
    }
}

int main()
{
    CheckState checks;
    try
    {
        TestManualAndGradient(checks);
        TestCpuReferenceAndEightSeeds(checks);
        TestCapacityAndAtomicFailures(checks);
    }
    catch (const std::exception &error)
    {
        ++checks._failures;
        std::cerr << "LightTransportSurfelReferenceSmoke exception: " << error.what() << '\n';
    }
    std::cout << "LightTransportSurfelReferenceSmoke checks=" << checks._checks << " failures=" << checks._failures << '\n';
    return checks._failures == 0u ? 0 : 1;
}
