#pragma once

#include "Render/Shader.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "RHI/Device.h"
#include "RHI/Queue.h"
#include "RHI/Swapchain.h"
#include "RHI/DX12/D3DDeviceCaps.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include "RHI/DX12/D3DSampler.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/GraphicsServices.h"
#include "RhiBaselineValidation.h"
#include <algorithm>
#include <array>
#include <span>

namespace Ailu::Tests
{
    inline void RunDeviceValidation(Application &app, const std::filesystem::path &directory, u32 iterations)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<dx::D3DContext &>(context);
        auto *native_device = native_context.GetDevice();
        auto &device = context.Device();
        auto &queue = context.Queue();
        auto &swapchains = context.Swapchains();
        app.SetMultiThreadRendering(false);
        context.EndFrame();
        queue.WaitIdle();
        std::ofstream observations(directory / "device-integration.csv"), windows(directory / "device-windows.csv");
        observations << "case,check,result\n";
        windows << "iteration,registered,unregistered,handles,submitted,completed\n";
        u32 checks = 0, words_checked = 0, resize_count = 0, texture_boundary_cases = 0, msaa_sample_count = 0;
        const auto check = [&](bool valid, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        const auto rejects = [](auto &&operation)
        {
            try { operation(); } catch (const std::invalid_argument &) { return true; }
            return false;
        };
        const auto drain = [&]
        {
            context.EndFrame();
            queue.WaitIdle();
            context.EndFrame();
            queue.WaitIdle();
        };

        const auto &caps = device.Capabilities();
        D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
        check(SUCCEEDED(native_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))), "caps-native-options-query");
        check(caps._resource_binding_tier == static_cast<u32>(options.ResourceBindingTier), "caps-resource-binding-tier-matches-native");
        check(caps._resource_heap_tier == static_cast<u32>(options.ResourceHeapTier), "caps-resource-heap-tier-matches-native");
        check(caps._max_shader_visible_resource_descriptors == D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1 &&
              caps._max_shader_visible_sampler_descriptors == D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE, "caps-conservative-guaranteed-heap-limits");
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
        const auto rt_query = native_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5));
        check(SUCCEEDED(rt_query) || rt_query == E_INVALIDARG, "caps-native-rt-query-or-unsupported-runtime");
        const bool native_rt = SUCCEEDED(rt_query) && options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0;
        check(caps._supports_acceleration_structure == native_rt && caps._supports_ray_tracing_pipeline == native_rt,
              "caps-as-and-raytracing-pipeline-match-native");
        check(caps._supports_inline_ray_tracing == (SUCCEEDED(rt_query) && options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1),
              "caps-inline-raytracing-matches-native");
        const auto sampler_caps = dx::QueryD3D12SamplerCapabilities(native_device);
        check(caps._sampler._max_anisotropy == sampler_caps._max_anisotropy && caps._sampler._mirror_once == sampler_caps._mirror_once &&
              caps._sampler._min_max_filtering == sampler_caps._min_max_filtering &&
              caps._sampler._arbitrary_border_color == sampler_caps._arbitrary_border_color &&
              caps._sampler._mip_lod_bias_min == sampler_caps._mip_lod_bias_min && caps._sampler._mip_lod_bias_max == sampler_caps._mip_lod_bias_max,
              "caps-sampler-matches-production-native-query");
        for (const auto format : {RHI::EPixelFormat::kRGBA8Unorm, RHI::EPixelFormat::kRGBA16Float, RHI::EPixelFormat::kD32Float})
        {
            const auto aspect = format == RHI::EPixelFormat::kD32Float ? RHI::EFormatAspect::kDepth : RHI::EFormatAspect::kColor;
            RHI::FormatCapabilities format_caps{}, direct{};
            check(device.QueryFormat(format, RHI::ETextureDimension::k2D, aspect, format_caps) == RHI::EFormatStatus::kSuccess &&
                  dx::QueryFormatCapabilities(native_device, format, RHI::ETextureDimension::k2D, aspect, direct) == RHI::EFormatStatus::kSuccess,
                  "caps-format-cached-and-direct-query-succeed");
            check(format_caps._sampled == direct._sampled && format_caps._shader_load == direct._shader_load &&
                  format_caps._filterable == direct._filterable && format_caps._storage_read == direct._storage_read &&
                  format_caps._storage_write == direct._storage_write && format_caps._color_attachment == direct._color_attachment &&
                  format_caps._depth_attachment == direct._depth_attachment && format_caps._blendable == direct._blendable &&
                  format_caps._copy_src == direct._copy_src && format_caps._copy_dst == direct._copy_dst &&
                  format_caps._typed_buffer == direct._typed_buffer && format_caps._texture_1d == direct._texture_1d &&
                  format_caps._texture_2d == direct._texture_2d && format_caps._texture_3d == direct._texture_3d &&
                  format_caps._texture_cube == direct._texture_cube && format_caps._msaa_sample_counts == direct._msaa_sample_counts,
                  "caps-format-cache-preserves-independent-query-facts");
            DXGI_FORMAT native_format = DXGI_FORMAT_UNKNOWN;
            check(dx::ToDxgiFormat(format, native_format) == RHI::EFormatStatus::kSuccess, "caps-format-has-exact-native-identity");
            for (const u32 sample_count : {1u, 2u, 4u, 8u, 16u, 32u})
            {
                D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS msaa{native_format, sample_count, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
                const bool supported = SUCCEEDED(native_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &msaa, sizeof(msaa))) &&
                                       msaa.NumQualityLevels != 0;
                check(RHI::SupportsFormatSampleCount(format_caps, sample_count) == supported, "caps-msaa-count-matches-native-quality-query");
            }
        }
        RHI::DeviceCaps cleared = caps;
        check(dx::QueryD3D12DeviceCapabilities(nullptr, cleared) == E_INVALIDARG && cleared._resource_binding_tier == 0 &&
              !cleared._supports_acceleration_structure, "caps-null-device-query-clears-old-output");

        const RHI::BufferDesc buffer_desc{256, RHI::EBufferUsage::kShaderResource | RHI::EBufferUsage::kStorage |
            RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kGpuOnly};
        auto buffer = device.CreateBuffer(buffer_desc, "M13 Device exact buffer");
        check(buffer && RHI::CanonicalBufferEqual(buffer->GetResourceDesc(), buffer_desc), "device-buffer-preserves-exact-physical-desc");
        auto buffer_view_desc = RHI::DefaultBufferViewDesc(buffer_desc);
        buffer_view_desc._offset = 16;
        buffer_view_desc._size = 64;
        const auto buffer_view = device.CreateView(*buffer, buffer_view_desc);
        RHI::BufferViewDesc returned_buffer_view;
        check(buffer_view.IsValid() && buffer->IsBufferViewValid(buffer_view) && buffer->TryGetBufferViewDesc(buffer_view, returned_buffer_view) &&
              RHI::CanonicalBufferViewEqual(buffer_view_desc, returned_buffer_view), "device-buffer-view-preserves-exact-range");
        check(device.CreateView(*buffer, buffer_view_desc) == buffer_view, "device-buffer-view-cache-keeps-identity");
        auto invalid_buffer_view = buffer_view_desc;
        invalid_buffer_view._size = 4096;
        check(rejects([&] { (void)device.CreateView(*buffer, invalid_buffer_view); }), "device-rejects-buffer-view-outside-resource");
        auto invalid_buffer = buffer_desc;
        invalid_buffer._size = 0;
        check(rejects([&] { (void)device.CreateBuffer(invalid_buffer); }), "device-rejects-zero-size-buffer");
        if (!caps._supports_acceleration_structure)
            check(rejects([&] { (void)device.CreateBuffer({256, RHI::EBufferUsage::kAccelerationStructure, RHI::EMemoryUsage::kGpuOnly}); }),
                  "device-real-disabled-as-capability-rejects-buffer");

        RHI::TextureDesc texture_desc;
        texture_desc._extent = {9, 5, 1};
        texture_desc._array_layers = 2;
        texture_desc._mip_levels = 2;
        texture_desc._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kStorage | RHI::ETextureUsage::kColorAttachment;
        auto texture = device.CreateTexture(texture_desc, "M13 Device exact texture");
        check(texture && RHI::CanonicalTextureEqual(texture->GetPhysicalTextureDesc(), texture_desc), "device-texture-preserves-exact-partial-mips-and-layers");
        auto *native_texture = texture->NativeResource().As<ID3D12Resource>();
        const auto native_texture_desc = native_texture->GetDesc();
        check(native_texture_desc.Width == 9 && native_texture_desc.Height == 5 && native_texture_desc.DepthOrArraySize == 2 &&
              native_texture_desc.MipLevels == 2 && native_texture_desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM,
              "device-texture-native-allocation-is-exact");
        auto texture_view_desc = RHI::DefaultTextureViewDesc(texture_desc);
        texture_view_desc._range = {RHI::EFormatAspect::kColor, 1, 1, 1, 1};
        const auto texture_view = device.CreateView(*texture, texture_view_desc);
        RHI::TextureViewDesc returned_texture_view;
        check(texture_view.IsValid() && texture->IsTextureViewValid(texture_view) && texture->TryGetTextureViewDesc(texture_view, returned_texture_view) &&
              RHI::CanonicalTextureViewEqual(texture_view_desc, returned_texture_view), "device-texture-view-preserves-exact-subresources");
        check(device.CreateView(*texture, texture_view_desc) == texture_view, "device-texture-view-cache-keeps-identity");
        auto invalid_texture = texture_desc;
        invalid_texture._mip_levels = 0;
        check(rejects([&] { (void)device.CreateTexture(invalid_texture); }), "device-rejects-zero-mip-texture");
        auto invalid_texture_view = texture_view_desc;
        invalid_texture_view._range._base_layer = 2;
        check(rejects([&] { (void)device.CreateView(*texture, invalid_texture_view); }), "device-rejects-texture-view-outside-layers");

        // A physical-only texture keeps its immutable creation facts after native Release. The same owner can then be
        // rematerialized synchronously through the existing GraphicsContext publication/fence path.
        const auto retained_texture_desc = texture->GetPhysicalTextureDesc();
        const auto retained_resource_handle = texture->Handle();
        check(texture->GetBindlessSRVIndex() < 0 && texture->GetBindlessUAVIndex() < 0,
              "device-texture-does-not-create-legacy-default-bindless-views");
        texture->Release();
        const auto after_release_pool_key = texture->GetTexturePoolKey();
        check(texture->NativeResource()._res == nullptr && !texture->IsTextureViewValid(texture_view) &&
                  RHI::CanonicalTextureEqual(texture->GetPhysicalTextureDesc(), retained_texture_desc) &&
                  RHI::CanonicalTextureEqual(after_release_pool_key._resource, retained_texture_desc) &&
                  !after_release_pool_key._single_group_array && texture->Handle() == retained_resource_handle,
              "device-texture-release-clears-native-views-but-retains-the-canonical-owner-key-and-registry-identity");
        context.CreateResourceSync(texture.get());
        queue.WaitIdle();
        auto *recreated_native = texture->NativeResource().As<ID3D12Resource>();
        check(recreated_native != nullptr && RHI::CanonicalTextureEqual(texture->GetPhysicalTextureDesc(), retained_texture_desc) &&
                  RHI::CanonicalTextureEqual(texture->GetTexturePoolKey()._resource, retained_texture_desc) &&
                  texture->Handle() == retained_resource_handle,
              "device-texture-sync-rematerialization-preserves-owner-description-and-registry-identity");
        if (recreated_native != nullptr)
        {
            const auto recreated_desc = recreated_native->GetDesc();
            DXGI_FORMAT expected_format = DXGI_FORMAT_UNKNOWN;
            check(RHI::DX12::ToDxgiFormat(retained_texture_desc._format, expected_format) == RHI::EFormatStatus::kSuccess &&
                      recreated_desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && recreated_desc.Width == retained_texture_desc._extent._width &&
                      recreated_desc.Height == retained_texture_desc._extent._height && recreated_desc.DepthOrArraySize == retained_texture_desc._array_layers &&
                      recreated_desc.MipLevels == retained_texture_desc._mip_levels && recreated_desc.Format == expected_format,
                  "device-texture-rematerialized-native-extent-layers-mips-format-match-retained-physical-description");
        }
        check(!texture->IsTextureViewValid(texture_view) && texture->GetBindlessSRVIndex() < 0 && texture->GetBindlessUAVIndex() < 0,
              "device-texture-recreation-invalidates-old-views-without-adding-bindless-defaults");
        const auto recreated_texture_view = device.CreateView(*texture, texture_view_desc);
        RHI::TextureViewDesc recreated_view_desc;
        check(recreated_texture_view.IsValid() && texture->IsTextureViewValid(recreated_texture_view) &&
                  texture->TryGetTextureViewDesc(recreated_texture_view, recreated_view_desc) &&
                  RHI::CanonicalTextureViewEqual(texture_view_desc, recreated_view_desc),
              "device-texture-rematerialization-accepts-an-explicit-typed-view-again");

        // Exercise the new generic Device texture adapter itself, including dimensions unavailable in the legacy Texture2D wrapper.
        const auto texture_case = [&](const char *name, const RHI::TextureDesc &desc, D3D12_RESOURCE_DIMENSION expected_dimension,
                                      DXGI_FORMAT expected_format, RHI::ETextureViewDimension expected_sampled_dimension)
        {
            observations << name << ',' << checks << ",BEGIN\n" << std::flush;
            auto created = device.CreateTexture(desc, name);
            check(created && RHI::CanonicalTextureEqual(created->GetPhysicalTextureDesc(), desc), "device-boundary-exact-public-physical-desc");
            auto *resource = created->NativeResource().As<ID3D12Resource>();
            check(resource != nullptr, "device-boundary-has-real-native-resource");
            const auto allocation = resource->GetDesc();
            const u32 depth_or_layers = desc._dimension == RHI::ETextureDimension::k3D ? desc._extent._depth : desc._array_layers;
            D3D12_RESOURCE_FLAGS expected_flags = D3D12_RESOURCE_FLAG_NONE;
            if (RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kColorAttachment)) expected_flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            if (RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kDepthStencilAttachment)) expected_flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            if (RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kStorage)) expected_flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            check(allocation.Dimension == expected_dimension && allocation.Format == expected_format && allocation.Width == desc._extent._width &&
                  allocation.Height == desc._extent._height && allocation.DepthOrArraySize == depth_or_layers && allocation.MipLevels == desc._mip_levels &&
                  allocation.SampleDesc.Count == desc._sample_count && allocation.SampleDesc.Quality == 0 && allocation.Flags == expected_flags &&
                  allocation.Layout == D3D12_TEXTURE_LAYOUT_UNKNOWN, "device-boundary-exact-native-dimension-format-extent-mips-samples-flags");
            const auto create_view = [&](RHI::TextureViewDesc view)
            {
                const auto handle = device.CreateView(*created, view);
                RHI::TextureViewDesc returned;
                check(handle.IsValid() && created->IsTextureViewValid(handle) && created->TryGetTextureViewDesc(handle, returned) &&
                      RHI::CanonicalTextureViewEqual(view, returned), "device-boundary-typed-view-preserves-exact-interpretation-and-range");
                check(device.CreateView(*created, view) == handle, "device-boundary-typed-view-reuses-same-cache-entry");
            };
            if (RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled))
            {
                auto view = RHI::DefaultTextureViewDesc(desc);
                check(view._dimension == expected_sampled_dimension, "device-boundary-sampled-view-has-correct-dimension");
                view._range._base_mip = desc._mip_levels - 1;
                view._range._mip_count = 1;
                if (desc._cube_compatible && desc._array_layers > 6) view._range._base_layer = 6, view._range._layer_count = 6;
                else if (!desc._cube_compatible && desc._array_layers > 1) view._range._base_layer = desc._array_layers - 1, view._range._layer_count = 1;
                create_view(view);
                if (desc._format == RHI::EPixelFormat::kD24UnormS8Uint)
                {
                    view._range._aspect = RHI::EFormatAspect::kStencil;
                    create_view(view);
                }
            }
            for (const auto type : {RHI::EViewType::kColorAttachment, RHI::EViewType::kDepthStencil, RHI::EViewType::kStorage})
            {
                const auto required_usage = type == RHI::EViewType::kColorAttachment ? RHI::ETextureUsage::kColorAttachment :
                    type == RHI::EViewType::kDepthStencil ? RHI::ETextureUsage::kDepthStencilAttachment : RHI::ETextureUsage::kStorage;
                if (!RHI::HasAnyFlags(desc._usage, required_usage)) continue;
                auto view = RHI::DefaultTextureViewDesc(desc, type);
                view._range._base_mip = desc._mip_levels > 1 ? 1 : 0;
                if (desc._array_layers > 1) view._range._base_layer = desc._array_layers - 1, view._range._layer_count = 1;
                if (desc._dimension == RHI::ETextureDimension::k3D)
                {
                    view._first_w_slice = 1;
                    view._w_slice_count = 2;
                }
                create_view(view);
            }
            ++texture_boundary_cases;
            created.reset();
            drain();
            observations << name << ',' << checks << ",END\n" << std::flush;
        };
        RHI::TextureDesc boundary;
        boundary._dimension = RHI::ETextureDimension::k1D;
        boundary._extent = {17, 1, 1};
        boundary._mip_levels = 3;
        boundary._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kStorage;
        texture_case("device-1d-partial-mips", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE1D, DXGI_FORMAT_R8G8B8A8_UNORM,
                     RHI::ETextureViewDimension::k1D);
        boundary._array_layers = 3;
        texture_case("device-1d-array-partial-mips", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE1D, DXGI_FORMAT_R8G8B8A8_UNORM,
                     RHI::ETextureViewDimension::k1DArray);
        boundary._dimension = RHI::ETextureDimension::k3D;
        boundary._extent = {9, 7, 8};
        boundary._array_layers = 1;
        texture_case("device-3d-partial-mips-and-w-slices", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE3D, DXGI_FORMAT_R8G8B8A8_UNORM,
                     RHI::ETextureViewDimension::k3D);
        boundary._dimension = RHI::ETextureDimension::k2D;
        boundary._extent = {8, 8, 1};
        boundary._array_layers = 6;
        boundary._cube_compatible = true;
        texture_case("device-cube-srv-and-face-rtv-uav", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM,
                     RHI::ETextureViewDimension::kCube);
        boundary._array_layers = 12;
        texture_case("device-cube-array-second-cube-and-face-views", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM,
                     RHI::ETextureViewDimension::kCubeArray);
        boundary._cube_compatible = false;
        boundary._array_layers = 2;
        boundary._extent = {16, 8, 1};
        boundary._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kDepthStencilAttachment;
        boundary._format = RHI::EPixelFormat::kD32Float;
        texture_case("device-d32-depth-array-srv-and-dsv", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_TYPELESS,
                     RHI::ETextureViewDimension::k2DArray);
        boundary._format = RHI::EPixelFormat::kD24UnormS8Uint;
        texture_case("device-d24s8-array-depth-stencil-srvs-and-dsv", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R24G8_TYPELESS,
                     RHI::ETextureViewDimension::k2DArray);
        RHI::FormatCapabilities msaa_caps;
        check(device.QueryFormat(RHI::EPixelFormat::kRGBA8Unorm, RHI::ETextureDimension::k2D, RHI::EFormatAspect::kColor, msaa_caps) ==
              RHI::EFormatStatus::kSuccess, "device-msaa-boundary-queries-actual-format-support");
        for (const u32 candidate : {4u, 2u, 8u, 16u, 32u})
            if (RHI::SupportsFormatSampleCount(msaa_caps, candidate)) { msaa_sample_count = candidate; break; }
        if (msaa_sample_count != 0)
        {
            boundary = {};
            boundary._extent = {16, 8, 1};
            boundary._array_layers = 2;
            boundary._sample_count = msaa_sample_count;
            boundary._usage = RHI::ETextureUsage::kColorAttachment;
            D3D12_FEATURE_DATA_FORMAT_SUPPORT native_support{DXGI_FORMAT_R8G8B8A8_UNORM};
            check(SUCCEEDED(native_device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &native_support, sizeof(native_support))),
                  "device-msaa-boundary-queries-actual-shader-load-support");
            if ((native_support.Support1 & D3D12_FORMAT_SUPPORT1_MULTISAMPLE_LOAD) != 0) boundary._usage |= RHI::ETextureUsage::kSampled;
            else observations << "device-msaa-sampled-view,0,UNSUPPORTED\n" << std::flush;
            texture_case("device-msaa-array-exact-allocation-and-views", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM,
                         RHI::ETextureViewDimension::k2DMultisampleArray);
            boundary._array_layers = 1;
            texture_case("device-msaa-exact-allocation-and-views", boundary, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM,
                         RHI::ETextureViewDimension::k2DMultisample);
        }
        else observations << "device-msaa-allocation,0,UNSUPPORTED\n" << std::flush;
        const RHI::SamplerDesc sampler;
        const auto sampler_handle = device.CreateSampler(sampler);
        check(sampler_handle.IsValid() && device.CreateSampler(sampler) == sampler_handle && context.GetOrCreateSampler(sampler) == sampler_handle,
              "device-and-facade-share-one-immutable-sampler-owner");
        RHI::SamplerDesc invalid_sampler;
        invalid_sampler._max_anisotropy = 17;
        check(rejects([&] { (void)device.CreateSampler(invalid_sampler); }), "device-rejects-invalid-sampler");
        check(rejects([&] { (void)device.CreatePipeline(nullptr); }), "device-rejects-missing-owned-pso-request");
        check(rejects([&] { (void)device.CreatePipeline(MakeRef<dx::D3DGraphicsPsoRequest>()); }),
              "device-rejects-native-pso-request-without-owned-shader-snapshots");

        const auto source_path = directory / "device-pipeline.hlsl";
        {
            std::ofstream source(source_path);
            source << "//info begin\n//pass begin::\n//name: Device\n//vert: VS\n//pixel: PS\n//pass end::\n//info end\n"
                      "float4 VS(float3 p:POSITION):SV_POSITION{return float4(p,1);}\n"
                      "float4 PS():SV_TARGET{return float4(.25,.5,.75,1);}\n";
        }
        auto shader = Shader::Create(source_path.wstring());
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "device-pipeline-source-compiles-real-vs-and-ps");
        GraphicsPipelineStateInitializer pipeline_state;
        pipeline_state._p_vertex_shader = pipeline_state._p_pixel_shader = shader.get();
        const auto request = GraphicsPipelineStateObject::BuildRequest(pipeline_state);
        auto pipeline = device.CreatePipeline(request);
        queue.WaitIdle();
        check(pipeline && pipeline->IsReady() && pipeline->Hash() == request->_key && pipeline->Request() == request,
              "device-pipeline-creates-and-retains-exact-owned-request");
        check(context.Services().Timer() != nullptr && context.Services().Timer() == context.GetTimer(), "services-and-facade-share-gpu-timer");
        {
            std::ofstream source(source_path);
            source << "//info begin\n//pass begin::\n//name: Device\n//vert: VS\n//pixel: PS\n//pass end::\n//info end\n"
                      "float4 VS(float3 p:POSITION):SV_POSITION{return float4(p,1);}\n"
                      "float4 PS():SV_TARGET{return float4(.75,.5,.25,1);}\n";
        }
        context.Services().CompileShaderAsync(*shader);
        // The existing worker consumes pending shader updates at EndFrame. Keep the shader owner alive through that boundary.
        drain();
        const auto recompiled_request = GraphicsPipelineStateObject::BuildRequest(pipeline_state);
        check(recompiled_request && recompiled_request->_key != request->_key && pipeline->Hash() == request->_key,
              "services-async-compile-route-publishes-new-content-without-mutating-old-pso-request");
        auto recompiled_pipeline = device.CreatePipeline(recompiled_request);
        queue.WaitIdle();
        check(recompiled_pipeline && recompiled_pipeline->IsReady() && recompiled_pipeline->Hash() == recompiled_request->_key,
              "device-pipeline-creates-recompiled-service-snapshot");

        auto upload = device.CreateBuffer({256, RHI::EBufferUsage::kCopySource, RHI::EMemoryUsage::kCpuUpload}, "M13 Device upload");
        auto readback = device.CreateBuffer({256, RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kCpuReadback}, "M13 Device readback");
        auto *upload_native = upload->NativeResource().As<ID3D12Resource>();
        auto *readback_native = readback->NativeResource().As<ID3D12Resource>();
        auto *buffer_native = buffer->NativeResource().As<ID3D12Resource>();
        check(queue.Type() == RHI::EQueueType::kGraphics, "queue-reports-actual-production-direct-queue");
        auto previous = queue.SubmittedValue();
        check(queue.Submit({}) == previous && queue.SubmittedValue() == previous, "queue-empty-span-does-not-submit-or-increment-fence");
        check(rejects([&] { queue.Wait(previous + 1); }), "queue-public-wait-rejects-unsubmitted-future-fence");
        for (u32 iteration = 0; iteration < iterations; ++iteration)
        {
            const u32 seed = 0x130000u + iteration;
            FillUpload(upload_native, seed);
            auto first = RHICommandBufferPool::Get("M13 Queue upload"), second = RHICommandBufferPool::Get("M13 Queue readback");
            auto *producer = static_cast<dx::D3DCommandBuffer *>(first.get()), *consumer = static_cast<dx::D3DCommandBuffer *>(second.get());
            // Record the consumer first; only submission order determines the queue's resource state and payload order.
            buffer->RequireState(consumer, EResourceState::kCopySource);
            consumer->NativeCmdList()->CopyBufferRegion(readback_native, 0, buffer_native, 0, 256);
            buffer->RequireState(producer, EResourceState::kCopyDest);
            producer->NativeCmdList()->CopyBufferRegion(buffer_native, 0, upload_native, 0, 256);
            const std::array<RHICommandBuffer *, 2> commands{first.get(), second.get()};
            const auto submitted = queue.Submit(commands);
            check(submitted > previous && queue.SubmittedValue() == submitted && context.GetFenceValueCPU() == submitted,
                  "queue-span-submit-publishes-one-monotonic-fence-shared-with-facade");
            queue.Wait(submitted);
            check(queue.IsComplete(submitted) && queue.CompletedValue() >= submitted, "queue-public-wait-and-poll-confirm-gpu-completion");
            CheckReadback(readback_native, seed);
            words_checked += 64;
            check(queue.Submit(commands) == submitted, "queue-already-submitted-lists-do-not-submit-twice");
            RHICommandBufferPool::Release(first);
            RHICommandBufferPool::Release(second);
            previous = submitted;
        }

        const u32 original_count = swapchains.Count();
        check(original_count > 0 && original_count == context.GetSwapchainCount() && swapchains.Backbuffer(*app.GetWindowPtr()) != nullptr,
              "swapchain-service-keeps-primary-window-discovery");
        check(rejects([&] { swapchains.RegisterWindow(*app.GetWindowPtr()); }) && swapchains.Count() == original_count,
              "swapchain-rejects-duplicate-registration-without-changing-owner-count");
        DWORD baseline_handles = 0, final_handles = 0, peak_handles = 0;
        const u32 window_iterations = (std::max)(iterations, 16u) + 2;
        RHI::ViewHandle retired_view;
        for (u32 iteration = 0; iteration < window_iterations; ++iteration)
        {
            auto first_window = WindowFactory::Create("M13 first hidden swapchain", 64, 48, kWindow_Hidden);
            auto second_window = WindowFactory::Create("M13 second hidden swapchain", 80, 60, kWindow_Hidden);
            first_window->SetEventHandler([](Event &) {});
            second_window->SetEventHandler([](Event &) {});
            struct UnregisterOnFailure
            {
                RHI::RHISwapchain &_swapchains;
                Window *_first = nullptr, *_second = nullptr;
                ~UnregisterOnFailure()
                {
                    if (_second) _swapchains.UnregisterWindow(*_second);
                    if (_first) _swapchains.UnregisterWindow(*_first);
                }
            } cleanup{swapchains};
            swapchains.RegisterWindow(*first_window); cleanup._first = first_window.get();
            swapchains.RegisterWindow(*second_window); cleanup._second = second_window.get();
            check(swapchains.Count() == original_count + 2, "swapchain-two-additional-windows-register-independently");
            for (Window *window : {first_window.get(), second_window.get()})
            {
                auto backbuffer = swapchains.Backbuffer(*window);
                check(backbuffer != nullptr && !backbuffer->IsTextureViewValid(retired_view), "swapchain-new-window-rejects-retired-view-identity");
                const auto old_desc = backbuffer->GetPhysicalTextureDesc();
                const auto old_view = device.CreateView(*backbuffer, RHI::DefaultTextureViewDesc(old_desc, RHI::EViewType::kColorAttachment));
                check(backbuffer->IsTextureViewValid(old_view), "swapchain-imported-backbuffer-has-valid-attachment-view");
                if (iteration == 0)
                {
                    swapchains.RequestResize(window->GetNativeWindowPtr(), 0, 100);
                    swapchains.RequestResize(window->GetNativeWindowPtr(), 100, 0);
                    swapchains.ApplyPendingResizes();
                    check(RHI::CanonicalTextureEqual(backbuffer->GetPhysicalTextureDesc(), old_desc) && backbuffer->IsTextureViewValid(old_view),
                          "swapchain-zero-extent-resize-is-ignored-without-view-invalidation");
                    check(rejects([&] { swapchains.RequestResize(window->GetNativeWindowPtr(), 16385, 100); }) &&
                          rejects([&] { swapchains.RequestResize(window->GetNativeWindowPtr(), 100, 16385); }),
                          "swapchain-oversize-resize-rejects-either-dimension");
                }
                const u32 width = 65 + iteration % 2 * 8, height = 49 + iteration % 2 * 8;
                swapchains.RequestResize(window->GetNativeWindowPtr(), width, height);
                check(RHI::CanonicalTextureEqual(backbuffer->GetPhysicalTextureDesc(), old_desc), "swapchain-request-does-not-resize-before-safe-boundary");
                backbuffer.reset();
                swapchains.ApplyPendingResizes();
                backbuffer = swapchains.Backbuffer(*window);
                const auto resized_desc = backbuffer->GetPhysicalTextureDesc();
                check(resized_desc._extent._width == width && resized_desc._extent._height == height && !backbuffer->IsTextureViewValid(old_view),
                      "swapchain-safe-resize-updates-extent-and-invalidates-old-view");
                retired_view = device.CreateView(*backbuffer, RHI::DefaultTextureViewDesc(resized_desc, RHI::EViewType::kColorAttachment));
                check(backbuffer->IsTextureViewValid(retired_view), "swapchain-resized-backbuffer-publishes-fresh-valid-view");
                ++resize_count;
            }
            const auto presents_before = context.GetPresentCount();
            swapchains.Present();
            queue.WaitIdle();
            check(context.GetPresentCount() == presents_before + 1 && swapchains.Count() == original_count + 2,
                  "swapchain-service-presents-all-registered-windows");
            swapchains.UnregisterWindow(*second_window); cleanup._second = nullptr;
            check(swapchains.Backbuffer(*second_window) == nullptr && RenderTexture::WindowBackBuffer(second_window.get()) == nullptr,
                  "swapchain-unregister-removes-service-and-legacy-discovery");
            swapchains.UnregisterWindow(*first_window); cleanup._first = nullptr;
            check(swapchains.Count() == original_count && swapchains.Backbuffer(*first_window) == nullptr,
                  "swapchain-unregister-preserves-primary-and-removes-auxiliary-windows");
            drain();
            first_window.reset(); second_window.reset();
            DWORD handles = 0;
            check(GetProcessHandleCount(GetCurrentProcess(), &handles) != FALSE, "swapchain-process-handle-query-succeeds");
            if (iteration == 1) baseline_handles = handles;
            if (iteration >= 2) peak_handles = (std::max)(peak_handles, handles);
            final_handles = handles;
            windows << iteration << ',' << original_count + 2 << ',' << swapchains.Count() << ',' << handles << ','
                    << queue.SubmittedValue() << ',' << queue.CompletedValue() << '\n' << std::flush;
        }
        // Warm the DXGI/Win32 caches first. A leaked per-window event adds at least 32 handles in the measured interval.
        check(final_handles <= baseline_handles + 4 && peak_handles <= baseline_handles + 4,
              "swapchain-repeated-window-event-handles-remain-bounded-after-warmup");
        check(swapchains.Backbuffer(*app.GetWindowPtr()) != nullptr && swapchains.Count() == original_count,
              "swapchain-primary-window-survives-multiwindow-churn");
        texture.reset(); buffer.reset(); upload.reset(); readback.reset(); pipeline.reset(); recompiled_pipeline.reset(); shader.reset();
        drain();
        std::ofstream(directory / "device-integration.json") << "{\"checks\":" << checks << ",\"words_checked\":" << words_checked
            << ",\"window_cycles\":" << window_iterations << ",\"resizes\":" << resize_count << ",\"handle_baseline\":" << baseline_handles
            << ",\"handle_final\":" << final_handles << ",\"handle_peak\":" << peak_handles << ",\"rt_supported\":" << native_rt
            << ",\"texture_boundary_cases\":" << texture_boundary_cases << ",\"msaa_sample_count\":" << msaa_sample_count
            << ",\"async_compile_exercised\":true,\"capture_exercised\":false,\"result\":\"PASS\"}\n";
#endif
    }
}
