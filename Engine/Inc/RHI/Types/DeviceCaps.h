#pragma once

#include "RHI/Types/Format.h"
#include "RHI/Types/Sampler.h"
#include <cstdint>

namespace Ailu::RHI
{
    enum class EDeviceFeature : std::uint8_t
    {
        kAccelerationStructure,
        kRayTracingPipeline,
        kInlineRayTracing
    };

    // Immutable device facts, populated once after device creation. A default value advertises no optional features.
    // Format/MSAA support stays in FormatCapabilities: it depends on the format, dimension and aspect.
    struct DeviceCaps
    {
        SamplerCapabilities _sampler{0, false, false, false, 0.0f, 0.0f};
        // Zero means unavailable/unqueried. Binding tiers 1..3 and resource heap tiers 1..2 follow their documented guarantees.
        std::uint32_t _resource_binding_tier = 0;
        std::uint32_t _resource_heap_tier = 0;
        // Conservative supported heap sizes, not free slots in the engine allocator or the adapter's physical maximum.
        std::uint32_t _max_shader_visible_resource_descriptors = 0;
        std::uint32_t _max_shader_visible_sampler_descriptors = 0;
        bool _supports_acceleration_structure = false;
        bool _supports_ray_tracing_pipeline = false;
        bool _supports_inline_ray_tracing = false;
        // Highest queried HLSL Shader Model; (0,0) means unknown, not an implicit baseline.
        std::uint8_t _shader_model_major = 0;
        std::uint8_t _shader_model_minor = 0;
    };

    inline bool SupportsDeviceFeature(const DeviceCaps &caps, EDeviceFeature feature) noexcept
    {
        switch (feature)
        {
            case EDeviceFeature::kAccelerationStructure: return caps._supports_acceleration_structure;
            case EDeviceFeature::kRayTracingPipeline: return caps._supports_acceleration_structure && caps._supports_ray_tracing_pipeline;
            case EDeviceFeature::kInlineRayTracing: return caps._supports_acceleration_structure && caps._supports_inline_ray_tracing;
        }
        return false;
    }

    // Creation/dispatch boundaries can use the same explicit unsupported diagnostic as CPU capability-negative tests.
    inline const char *ValidateDeviceFeatureRequest(const DeviceCaps &caps, EDeviceFeature feature) noexcept
    {
        if (SupportsDeviceFeature(caps, feature)) return nullptr;
        switch (feature)
        {
            case EDeviceFeature::kAccelerationStructure: return "Acceleration structures are unsupported by the device";
            case EDeviceFeature::kRayTracingPipeline: return "Ray tracing pipelines are unsupported by the device";
            case EDeviceFeature::kInlineRayTracing: return "Inline ray tracing is unsupported by the device";
        }
        return "Invalid device feature";
    }

    inline bool SupportsFormatSampleCount(const FormatCapabilities &caps, std::uint32_t sample_count) noexcept
    {
        return sample_count != 0 && sample_count <= 32 && (sample_count & (sample_count - 1)) == 0 &&
               (caps._msaa_sample_counts & sample_count) != 0;
    }
}
