#include "Render/LightTransport/SurfelReferenceFill.h"

#include "Render/LightTransport/CpuTransportSceneAccess.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <ostream>
#include <sstream>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        bool IsFinite(Vec3 value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool IsNonNegative(Vec3 value)
        {
            return value.x >= 0.0f && value.y >= 0.0f && value.z >= 0.0f;
        }

        const char *ModeName(ESurfelReferenceMode mode)
        {
            switch (mode)
            {
            case ESurfelReferenceMode::kManualConstant: return "ManualConstant";
            case ESurfelReferenceMode::kAnalyticGradient: return "AnalyticGradient";
            case ESurfelReferenceMode::kCpuReference: return "CpuReference";
            default: return "Invalid";
            }
        }

        const char *ProfileName(ECpuIrradianceProfile profile)
        {
            switch (profile)
            {
            case ECpuIrradianceProfile::kLambertReference: return "LambertReference";
            case ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter: return "OpaqueGgxSingleSurfaceScatter";
            default: return "Invalid";
            }
        }

        void HashByte(u64 &hash, UInt byte)
        {
            hash ^= static_cast<u64>(byte & 0xffu);
            hash *= 1099511628211ull;
        }

        void HashUInt(u64 &hash, UInt value)
        {
            for (UInt shift = 0u; shift < 32u; shift += 8u)
                HashByte(hash, value >> shift);
        }

        void HashFloat(u64 &hash, float value)
        {
            UInt bits = 0u;
            static_assert(sizeof(bits) == sizeof(value));
            std::memcpy(&bits, &value, sizeof(value));
            HashUInt(hash, bits);
        }

        u64 HashPoints(std::span<const SurfelReferencePoint> points)
        {
            u64 hash = 14695981039346656037ull;
            HashUInt(hash, static_cast<UInt>(points.size()));
            for (const SurfelReferencePoint &point : points)
            {
                HashUInt(hash, point._stable_id);
                HashFloat(hash, point._position.x);
                HashFloat(hash, point._position.y);
                HashFloat(hash, point._position.z);
                HashFloat(hash, point._normal.x);
                HashFloat(hash, point._normal.y);
                HashFloat(hash, point._normal.z);
            }
            return hash;
        }

        bool ValidateSettings(const SurfelReferenceSettings &settings, std::span<const SurfelReferencePoint> points,
                              String &error, UInt &error_count)
        {
            if (settings._mode != ESurfelReferenceMode::kManualConstant &&
                settings._mode != ESurfelReferenceMode::kAnalyticGradient &&
                settings._mode != ESurfelReferenceMode::kCpuReference)
            {
                error = "Surfel reference mode is unsupported";
                ++error_count;
                return false;
            }
            if (settings._profile != ECpuIrradianceProfile::kLambertReference &&
                settings._profile != ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter)
            {
                error = "Surfel reference BSDF profile is unsupported";
                ++error_count;
                return false;
            }
            if (!IsFinite(settings._manual_irradiance) || !IsFinite(settings._gradient_axis) ||
                !IsFinite(settings._gradient_scale) || !IsFinite(settings._gradient_offset) ||
                !IsFinite(settings._constant_environment) || !std::isfinite(settings._max_distance) ||
                !std::isfinite(settings._ray_offset))
            {
                error = "Surfel reference settings contain a non-finite value";
                ++error_count;
                return false;
            }
            if (points.empty() || points.size() > kMaxSurfelReferencePoints)
            {
                error = "Surfel reference requires 1 to 4096 input points";
                ++error_count;
                return false;
            }
            if (settings._mode == ESurfelReferenceMode::kManualConstant &&
                (!IsFinite(settings._manual_irradiance) || !IsNonNegative(settings._manual_irradiance)))
            {
                error = "Manual irradiance must be finite and non-negative";
                ++error_count;
                return false;
            }
            if (settings._mode == ESurfelReferenceMode::kAnalyticGradient)
            {
                const float axis_length_squared = settings._gradient_axis.x * settings._gradient_axis.x +
                                                  settings._gradient_axis.y * settings._gradient_axis.y +
                                                  settings._gradient_axis.z * settings._gradient_axis.z;
                if (!IsFinite(settings._gradient_axis) || !IsFinite(settings._gradient_scale) ||
                    !IsFinite(settings._gradient_offset) || !std::isfinite(axis_length_squared) ||
                    axis_length_squared <= 1e-20f)
                {
                    error = "Analytic gradient requires finite coefficients and a nonzero axis";
                    ++error_count;
                    return false;
                }
            }
            if (settings._mode != ESurfelReferenceMode::kCpuReference)
                return true;

            if (settings._samples_per_surfel == 0u ||
                settings._max_total_samples == 0u || settings._max_total_samples > kMaxSurfelReferenceTotalSamples)
            {
                error = "CPU reference sample count exceeds the per-point or total safety budget";
                ++error_count;
                return false;
            }
            const u64 total_samples = static_cast<u64>(points.size()) * settings._samples_per_surfel;
            if (total_samples > settings._max_total_samples || total_samples > kMaxSurfelReferenceTotalSamples)
            {
                error = "CPU reference request exceeds the total sample budget";
                ++error_count;
                return false;
            }
            if (!std::isfinite(settings._max_distance) || settings._max_distance <= 0.0f ||
                !std::isfinite(settings._ray_offset) || settings._ray_offset < 0.0f)
            {
                error = "CPU reference distance and ray offset must be finite and non-negative";
                ++error_count;
                return false;
            }
            if (settings._environment_enabled && !IsNonNegative(settings._constant_environment))
            {
                error = "Explicit constant environment must be finite and non-negative";
                ++error_count;
                return false;
            }
            return true;
        }

        bool ValidatePoints(std::span<const SurfelReferencePoint> points, String &error, UInt &error_count,
                            UInt &non_finite_count)
        {
            Vector<UInt> stable_ids;
            stable_ids.reserve(points.size());
            for (const SurfelReferencePoint &point : points)
            {
                if (!IsFinite(point._position) || !IsFinite(point._normal))
                {
                    error = "Surfel point contains a non-finite position or normal";
                    ++error_count;
                    ++non_finite_count;
                    return false;
                }
                const float normal_length_squared = point._normal.x * point._normal.x +
                                                    point._normal.y * point._normal.y +
                                                    point._normal.z * point._normal.z;
                if (!std::isfinite(normal_length_squared) || normal_length_squared <= 1e-20f)
                {
                    error = "Surfel point normal must be nonzero";
                    ++error_count;
                    if (!std::isfinite(normal_length_squared))
                        ++non_finite_count;
                    return false;
                }
                if (std::find(stable_ids.begin(), stable_ids.end(), point._stable_id) != stable_ids.end())
                {
                    error = "Surfel stable IDs must be unique within a point snapshot";
                    ++error_count;
                    return false;
                }
                stable_ids.push_back(point._stable_id);
            }
            return true;
        }

        bool GradientValue(const SurfelReferencePoint &point, const SurfelReferenceSettings &settings, Vec3 &value)
        {
            const float position_axis = point._position.x * settings._gradient_axis.x +
                                        point._position.y * settings._gradient_axis.y +
                                        point._position.z * settings._gradient_axis.z;
            const Vec3 raw_value(settings._gradient_offset.x + settings._gradient_scale.x * position_axis,
                                 settings._gradient_offset.y + settings._gradient_scale.y * position_axis,
                                 settings._gradient_offset.z + settings._gradient_scale.z * position_axis);
            if (!std::isfinite(position_axis) || !IsFinite(raw_value))
                return false;
            value = Vec3(std::max(0.0f, raw_value.x), std::max(0.0f, raw_value.y), std::max(0.0f, raw_value.z));
            return true;
        }

        bool WriteVec3(std::ostream &output, Vec3 value)
        {
            output << value.x << ',' << value.y << ',' << value.z;
            return static_cast<bool>(output);
        }

        void WriteJsonVec3(std::ostream &output, Vec3 value)
        {
            output << '[' << value.x << ',' << value.y << ',' << value.z << ']';
        }
    }

    SurfelReferenceFillResult FillSurfelReference(std::span<const SurfelReferencePoint> points,
                                                   const CpuTraceScene *scene, u64 scene_revision,
                                                   u64 point_revision, const SurfelReferenceSettings &settings)
    {
        const auto start_time = Clock::now();
        SurfelReferenceFillResult result;
        result._settings = settings;
        result._scene_revision = scene_revision;
        result._point_revision = point_revision;
        result._input_point_hash = HashPoints(points);

        auto fail = [&result, start_time](String message, bool non_finite = false)
        {
            result._error = std::move(message);
            result._error_count = std::max(1u, result._error_count);
            if (non_finite)
                ++result._non_finite_count;
            result._points.clear();
            result._minimum_irradiance = Vec3(0.0f, 0.0f, 0.0f);
            result._maximum_irradiance = Vec3(0.0f, 0.0f, 0.0f);
            result._elapsed_milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start_time).count();
            return result;
        };

        if (!ValidateSettings(settings, points, result._error, result._error_count))
        {
            result._elapsed_milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start_time).count();
            return result;
        }
        if (!ValidatePoints(points, result._error, result._error_count, result._non_finite_count))
        {
            result._elapsed_milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start_time).count();
            return result;
        }
        if (settings._mode == ESurfelReferenceMode::kCpuReference &&
            (scene == nullptr || !scene->IsBuilt() || scene->SnapshotRevision() != scene_revision))
            return fail("CPU reference requires a built scene matching the requested scene revision");

        CpuTransportSceneAccess scene_access;
        String scene_error;
        if (settings._mode == ESurfelReferenceMode::kCpuReference &&
            !BuildCpuTransportSceneAccess(*scene, settings._constant_environment, settings._environment_enabled,
                                          scene_access, scene_error))
            return fail("CPU transport scene adapter rejected the snapshot: " + scene_error);

        result._points.reserve(points.size());
        const float infinity = std::numeric_limits<float>::infinity();
        result._minimum_irradiance = Vec3(infinity, infinity, infinity);
        result._maximum_irradiance = Vec3(-infinity, -infinity, -infinity);
        result._total_samples = 0u;

        for (const SurfelReferencePoint &input : points)
        {
            SurfelReferencePoint output = input;
            if (settings._mode == ESurfelReferenceMode::kManualConstant)
            {
                output._irradiance = settings._manual_irradiance;
                output._sample_count = 0u;
            }
            else if (settings._mode == ESurfelReferenceMode::kAnalyticGradient)
            {
                if (!GradientValue(input, settings, output._irradiance))
                    return fail("Analytic gradient produced a non-finite value", true);
                output._sample_count = 0u;
            }
            else
            {
                if (scene->SnapshotRevision() != scene_revision)
                    return fail("CPU scene snapshot changed while reference fill was running");
                CpuIrradianceReceiver receiver;
                receiver._position = input._position;
                receiver._geometric_normal = input._normal;
                receiver._shading_normal = input._normal;
                receiver._material_index = kNoCpuTraceMaterial;
                CpuIrradianceSettings cpu_settings;
                cpu_settings._profile = settings._profile;
                cpu_settings._seed = settings._seed;
                cpu_settings._sample_count = settings._samples_per_surfel;
                cpu_settings._max_distance = settings._max_distance;
                cpu_settings._ray_offset = settings._ray_offset;
                cpu_settings._environment_nee = settings._environment_nee;
                const CpuIrradianceResult cpu_result = IntegrateSingleBounceIndirect(
                    scene_access, receiver, input._stable_id, cpu_settings);
                if (!cpu_result._success)
                    return fail("CPU reference integration failed for stable ID " + std::to_string(input._stable_id) + ": " +
                                cpu_result._error);
                output._irradiance = cpu_result._irradiance;
                output._sample_count = cpu_result._sample_count;
                result._total_samples += cpu_result._sample_count;
            }

            if (!IsFinite(output._irradiance) || !IsNonNegative(output._irradiance))
                return fail("Surfel fill produced a non-finite or negative irradiance", !IsFinite(output._irradiance));
            result._minimum_irradiance = Vec3(std::min(result._minimum_irradiance.x, output._irradiance.x),
                                              std::min(result._minimum_irradiance.y, output._irradiance.y),
                                              std::min(result._minimum_irradiance.z, output._irradiance.z));
            result._maximum_irradiance = Vec3(std::max(result._maximum_irradiance.x, output._irradiance.x),
                                              std::max(result._maximum_irradiance.y, output._irradiance.y),
                                              std::max(result._maximum_irradiance.z, output._irradiance.z));
            result._points.push_back(output);
        }

        result._output_point_hash = HashPoints(result._points);
        if (result._output_point_hash != result._input_point_hash)
            return fail("Surfel fill changed point geometry, stable IDs, ordering, or point count");
        if (settings._mode == ESurfelReferenceMode::kCpuReference && scene->SnapshotRevision() != scene_revision)
            return fail("CPU scene snapshot revision changed before candidate publication");
        result._elapsed_milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start_time).count();
        result._success = true;
        return result;
    }

    bool WriteSurfelReferenceCsv(std::ostream &output, const SurfelReferenceFillResult &result, String &error)
    {
        if (!result._success)
        {
            error = "Cannot export a failed Surfel reference result";
            return false;
        }
        std::ostringstream document;
        document << std::setprecision(9);
        document << "# mode=" << ModeName(result._settings._mode)
                 << ",integrator=" << (result._settings._mode == ESurfelReferenceMode::kCpuReference
                                                ? "SingleBounceIndirect" : "None")
                 << ",scene_revision=" << result._scene_revision
                 << ",point_revision=" << result._point_revision << ",input_point_hash=" << result._input_point_hash
                 << ",output_point_hash=" << result._output_point_hash << ",seed=" << result._settings._seed
                 << ",profile=" << ProfileName(result._settings._profile)
                 << ",samples_per_surfel=" << result._settings._samples_per_surfel
                 << ",sample_begin=0,point_count=" << result._points.size()
                 << ",max_total_samples=" << result._settings._max_total_samples
                 << ",total_samples=" << result._total_samples << ",environment_nee=" << result._settings._environment_nee
                 << ",environment_enabled=" << result._settings._environment_enabled
                 << ",constant_environment=";
        WriteVec3(document, result._settings._constant_environment);
        document << ",manual_irradiance=";
        WriteVec3(document, result._settings._manual_irradiance);
        document << ",gradient_axis=";
        WriteVec3(document, result._settings._gradient_axis);
        document << ",gradient_scale=";
        WriteVec3(document, result._settings._gradient_scale);
        document << ",gradient_offset=";
        WriteVec3(document, result._settings._gradient_offset);
        document << ",max_distance=" << result._settings._max_distance << ",ray_offset=" << result._settings._ray_offset
                 << ",elapsed_milliseconds=" << result._elapsed_milliseconds << ",error_count=" << result._error_count
                 << ",non_finite_count=" << result._non_finite_count << '\n';
        document << "# minimum_irradiance=";
        WriteVec3(document, result._minimum_irradiance);
        document << ",maximum_irradiance=";
        WriteVec3(document, result._maximum_irradiance);
        document << '\n';
        document << "stable_id,position_x,position_y,position_z,normal_x,normal_y,normal_z,irradiance_r,irradiance_g,"
                    "irradiance_b,sample_count,mode,scene_revision,point_revision,seed\n";
        for (const SurfelReferencePoint &point : result._points)
        {
            document << point._stable_id << ',' << point._position.x << ',' << point._position.y << ',' << point._position.z
                     << ',' << point._normal.x << ',' << point._normal.y << ',' << point._normal.z << ','
                     << point._irradiance.x << ',' << point._irradiance.y << ',' << point._irradiance.z << ','
                     << point._sample_count << ',' << ModeName(result._settings._mode) << ',' << result._scene_revision << ','
                     << result._point_revision << ',' << result._settings._seed << '\n';
        }
        if (!document || !(output << document.str()))
        {
            error = "Writing Surfel reference CSV failed";
            return false;
        }
        error.clear();
        return true;
    }

    bool WriteSurfelReferenceJson(std::ostream &output, const SurfelReferenceFillResult &result, String &error)
    {
        if (!result._success)
        {
            error = "Cannot export a failed Surfel reference result";
            return false;
        }
        std::ostringstream document;
        document << std::setprecision(9);
        document << "{\"mode\":\"" << ModeName(result._settings._mode) << "\",\"integrator\":\""
                 << (result._settings._mode == ESurfelReferenceMode::kCpuReference ? "SingleBounceIndirect" : "None")
                 << "\",\"scene_revision\":\"" << result._scene_revision << "\",\"point_revision\":\""
                 << result._point_revision << "\",\"input_point_hash\":\"" << result._input_point_hash
                 << "\",\"output_point_hash\":\"" << result._output_point_hash << "\",\"total_samples\":"
                 << result._total_samples
                 << ",\"elapsed_milliseconds\":" << std::setprecision(17) << result._elapsed_milliseconds
                 << ",\"error_count\":" << result._error_count << ",\"non_finite_count\":" << result._non_finite_count
                 << ",\"minimum_irradiance\":";
        WriteJsonVec3(document, result._minimum_irradiance);
        document << ",\"maximum_irradiance\":";
        WriteJsonVec3(document, result._maximum_irradiance);
        document << ",\"settings\":{\"seed\":" << result._settings._seed << ",\"samples_per_surfel\":"
                 << result._settings._samples_per_surfel << ",\"max_total_samples\":" << result._settings._max_total_samples
                 << ",\"profile\":\"" << ProfileName(result._settings._profile) << "\",\"manual_irradiance\":";
        WriteJsonVec3(document, result._settings._manual_irradiance);
        document << ",\"gradient_axis\":";
        WriteJsonVec3(document, result._settings._gradient_axis);
        document << ",\"gradient_scale\":";
        WriteJsonVec3(document, result._settings._gradient_scale);
        document << ",\"gradient_offset\":";
        WriteJsonVec3(document, result._settings._gradient_offset);
        document << ",\"max_distance\":" << result._settings._max_distance << ",\"ray_offset\":"
                 << result._settings._ray_offset << ",\"environment_nee\":"
                 << (result._settings._environment_nee ? "true" : "false") << ",\"environment_enabled\":"
                 << (result._settings._environment_enabled ? "true" : "false") << ",\"constant_environment\":";
        WriteJsonVec3(document, result._settings._constant_environment);
        document << ",\"sample_begin\":0},\"point_count\":" << result._points.size() << ",\"points\":[";
        for (size_t index = 0u; index < result._points.size(); ++index)
        {
            if (index != 0u)
                document << ',';
            const SurfelReferencePoint &point = result._points[index];
            document << "{\"stable_id\":" << point._stable_id << ",\"position\":";
            WriteJsonVec3(document, point._position);
            document << ",\"normal\":";
            WriteJsonVec3(document, point._normal);
            document << ",\"irradiance\":";
            WriteJsonVec3(document, point._irradiance);
            document << ",\"sample_count\":" << point._sample_count << ",\"scene_revision\":\""
                     << result._scene_revision << "\",\"point_revision\":\"" << result._point_revision << "\""
                     << ",\"mode\":\"" << ModeName(result._settings._mode) << "\",\"seed\":"
                     << result._settings._seed << '}';
        }
        document << "]}";
        if (!document || !(output << document.str()))
        {
            error = "Writing Surfel reference JSON failed";
            return false;
        }
        error.clear();
        return true;
    }
}
