#include "RHI/Types/DeviceCaps.h"
#include "RHI/Device.h"
#include "RHI/Queue.h"
#include "RHI/Swapchain.h"
#if defined(_WINDOWS_) || defined(__d3d12_h__) || defined(__dxgiformat_h__)
#error Public RHI headers must not include Windows or DX12 SDK headers
#endif
#include "RHI/Types/Buffer.h"
#include <iostream>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI device capability headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    unsigned s_checks = 0, s_failures = 0;
    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition) { ++s_failures; std::cerr << "FAIL " << name << '\n'; }
    }
}

int main()
{
    DeviceCaps caps;
    constexpr EDeviceFeature kFeatures[]{EDeviceFeature::kAccelerationStructure, EDeviceFeature::kRayTracingPipeline, EDeviceFeature::kInlineRayTracing};
    for (const auto feature : kFeatures)
    {
        Check(!SupportsDeviceFeature(caps, feature), "Default capabilities do not advertise optional features");
        Check(ValidateDeviceFeatureRequest(caps, feature) != nullptr, "Disabled feature request has an unsupported diagnostic");
    }
    Check(!SupportsDeviceFeature(caps, static_cast<EDeviceFeature>(255)), "Unknown device feature is unsupported");
    Check(ValidateDeviceFeatureRequest(caps, static_cast<EDeviceFeature>(255)) != nullptr, "Unknown feature request is rejected");
    Check(caps._resource_binding_tier == 0 && caps._resource_heap_tier == 0, "Default tiers are unqueried");
    Check(caps._max_shader_visible_resource_descriptors == 0 && caps._max_shader_visible_sampler_descriptors == 0, "No invented descriptor capacity");
    Check(ValidateSamplerDesc({}, caps._sampler) != nullptr, "Unqueried sampler capabilities cannot create a sampler");

    caps._supports_ray_tracing_pipeline = true;
    caps._supports_inline_ray_tracing = true;
    Check(!SupportsDeviceFeature(caps, EDeviceFeature::kRayTracingPipeline), "Pipeline RT requires acceleration structure capability");
    Check(!SupportsDeviceFeature(caps, EDeviceFeature::kInlineRayTracing), "Inline RT requires acceleration structure capability");
    caps._supports_acceleration_structure = true;
    for (const auto feature : kFeatures) Check(ValidateDeviceFeatureRequest(caps, feature) == nullptr, "Supported feature request succeeds");
    caps._supports_ray_tracing_pipeline = false;
    Check(ValidateDeviceFeatureRequest(caps, EDeviceFeature::kRayTracingPipeline) != nullptr, "Disabling pipeline RT rejects that request");
    Check(SupportsDeviceFeature(caps, EDeviceFeature::kInlineRayTracing), "Disabling pipeline RT preserves independently supported inline RT");

    BufferDesc as_buffer{256, EBufferUsage::kAccelerationStructure, EMemoryUsage::kGpuOnly};
    BufferLimits buffer_limits;
    buffer_limits._supports_acceleration_structure = SupportsDeviceFeature(caps, EDeviceFeature::kAccelerationStructure);
    Check(ValidateBufferDesc(as_buffer, buffer_limits) == nullptr, "Device AS capability allows a valid AS buffer");
    caps._supports_acceleration_structure = false;
    buffer_limits._supports_acceleration_structure = SupportsDeviceFeature(caps, EDeviceFeature::kAccelerationStructure);
    Check(ValidateBufferDesc(as_buffer, buffer_limits) != nullptr, "Disabled AS capability rejects actual buffer validation");
    Check(ValidateBufferDesc({256, EBufferUsage::kStorage, EMemoryUsage::kGpuOnly}, buffer_limits) == nullptr,
          "Disabled AS capability preserves ordinary storage buffers");

    caps._sampler = {};
    SamplerDesc sampler;
    sampler._reduction_mode = ESamplerReduction::kMinimum;
    Check(ValidateSamplerDesc(sampler, caps._sampler) != nullptr, "Disabled min/max filtering rejects a reduction sampler");
    caps._sampler._min_max_filtering = true;
    Check(ValidateSamplerDesc(sampler, caps._sampler) == nullptr, "Supported min/max filtering allows a reduction sampler");
    caps._sampler._min_max_filtering = false;
    sampler._reduction_mode = ESamplerReduction::kStandard;
    sampler._address_u = EAddressMode::kMirrorOnce;
    caps._sampler._mirror_once = false;
    Check(ValidateSamplerDesc(sampler, caps._sampler) != nullptr, "Disabled MirrorOnce rejects actual sampler validation");
    sampler._address_u = EAddressMode::kRepeat;
    Check(ValidateSamplerDesc(sampler, caps._sampler) == nullptr, "Disabled optional sampler features preserve ordinary filtering");

    FormatCapabilities format_caps;
    for (const auto sample_count : {0u, 1u, 2u, 4u, 8u, 16u, 32u, 64u})
        Check(!SupportsFormatSampleCount(format_caps, sample_count), "Unqueried format advertises no sample counts");
    format_caps._msaa_sample_counts = 1 | 4 | 8;
    Check(SupportsFormatSampleCount(format_caps, 1), "One sample is queried independently");
    Check(SupportsFormatSampleCount(format_caps, 4), "Supported four-sample format");
    Check(SupportsFormatSampleCount(format_caps, 8), "Supported eight-sample format");
    for (const auto sample_count : {0u, 2u, 3u, 5u, 7u, 16u, 32u, 64u, 0xffffffffu})
        Check(!SupportsFormatSampleCount(format_caps, sample_count), "Missing/invalid sample count is never inferred from mask overlap");
    format_caps._msaa_sample_counts = 0xffffffffu;
    Check(!SupportsFormatSampleCount(format_caps, 3), "Non-power-of-two sample count fails even with every mask bit set");

    std::cout << "RhiDeviceCapsSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
