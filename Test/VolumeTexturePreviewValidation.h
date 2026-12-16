#pragma once

#include "Framework/Common/Log.h"
#include <fstream>
#include <limits>
#include <cstring>
#include "Render/Shader.h"
#include "FrameResourceValidation.h"
#include "GraphicsAnalyzerFormatValidation.h"
#include "Render/Features/MiscPasses.h"
#include <iomanip>

namespace Ailu::Tests
{
    namespace VolumeTexturePreviewDetail
    {
        using namespace Render;
        constexpr u32 kViewExtent = 65u;
        constexpr u32 kVolumeExtent = 8u;
        constexpr std::array<f64, 3> kColor{0.25, 0.5, 0.75};
        constexpr f64 kBackground = 0.2;

        // Independent perspective ray/slab oracle. The production pass specifies 60 degrees, aspect 1 and an identity cube transform.
        inline std::array<f64, 3> RayDirection(u32 x, u32 y, const Vector3f &camera)
        {
            const f64 tangent = std::tan(std::acos(-1.0) / 6.0);
            const f64 px = (2.0 * (x + 0.5) / kViewExtent - 1.0) * tangent;
            const f64 py = (1.0 - 2.0 * (y + 0.5) / kViewExtent) * tangent;
            const auto cross = [](const std::array<f64, 3> &a, const std::array<f64, 3> &b)
            { return std::array<f64, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; };
            const auto normalize = [](std::array<f64, 3> value)
            {
                const f64 norm = std::sqrt(value[0] * value[0] + value[1] * value[1] + value[2] * value[2]);
                for (auto &component : value) component /= norm;
                return value;
            };
            const std::array<f64, 3> origin{camera.x, camera.y, camera.z};
            const auto forward = normalize({-origin[0], -origin[1], -origin[2]});
            const std::array<f64, 3> reference_up = std::abs(forward[1]) > 0.999 ? std::array<f64, 3>{0.0, 0.0, 1.0} :
                std::array<f64, 3>{0.0, 1.0, 0.0};
            const auto right = normalize(cross(reference_up, forward));
            const auto up = cross(forward, right);
            return normalize({forward[0] + px * right[0] + py * up[0], forward[1] + px * right[1] + py * up[1],
                forward[2] + px * right[2] + py * up[2]});
        }

        inline f64 RayLength(u32 x, u32 y, const Vector3f &camera, const AABB &bounds)
        {
            const std::array<f64, 3> origin{camera.x, camera.y, camera.z};
            const auto direction = RayDirection(x, y, camera);
            f64 enter = 0.0, exit = std::numeric_limits<f64>::infinity();
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                if (direction[axis] == 0.0)
                {
                    if (origin[axis] < bounds._min.data[axis] || origin[axis] > bounds._max.data[axis]) return 0.0;
                    continue;
                }
                const f64 a = (bounds._min.data[axis] - origin[axis]) / direction[axis];
                const f64 b = (bounds._max.data[axis] - origin[axis]) / direction[axis];
                enter = std::max(enter, std::min(a, b));
                exit = std::min(exit, std::max(a, b));
            }
            return std::max(0.0, exit - enter);
        }

        inline std::array<f64, 3> PlaneExpected(u32 x, u32 y, const Vector3f &camera, const AABB &bounds, u32 axis)
        {
            const auto direction = RayDirection(x, y, camera);
            const f64 coordinate = bounds._min.data[axis] + 0.25 * (bounds._max.data[axis] - bounds._min.data[axis]);
            const f64 distance = (coordinate - camera.data[axis]) / direction[axis];
            std::array<f64, 3> result{};
            for (u32 channel = 0u; channel < 3u; ++channel)
            {
                const f64 world = camera.data[channel] + distance * direction[channel];
                const f64 normalized = channel == axis ? 0.25 :
                    (world - bounds._min.data[channel]) / (bounds._max.data[channel] - bounds._min.data[channel]);
                const auto texel = std::clamp(static_cast<i32>(std::floor(normalized * kVolumeExtent)), 0, static_cast<i32>(kVolumeExtent) - 1);
                result[channel] = (texel + 0.5) / kVolumeExtent;
            }
            return result;
        }

        inline std::array<f64, 3> SourceColor(u32 variant, u32 mip = 0u)
        {
            if (variant == 1u) return {2.0, -2.0, 8.0};
            if (variant == 2u) return mip == 1u ? std::array<f64, 3>{0.0, 1.0, 0.0} : std::array<f64, 3>{1.0, 0.0, 0.0};
            return kColor;
        }

        inline Ref<Texture3D> MakeUniform(f32 density, u32 variant)
        {
            TextureDesc desc;
            desc._width = desc._height = desc._depth = kVolumeExtent;
            desc._dimension = ETextureDimension::kTex3D;
            desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
            desc._is_linear = true;
            desc._is_readable = true;
            desc._mip_num = variant == 2u ? 4u : 1u;
            auto texture = Texture3D::Create(desc);
            for (u32 mip = 0u; mip < (variant == 2u ? 4u : 1u); ++mip)
            {
                const u32 extent = std::max(1u, kVolumeExtent >> mip);
                Vector<f32> values(extent * extent * extent * 4u);
                const auto color = SourceColor(variant, mip);
                for (u32 pixel = 0u; pixel < extent * extent * extent; ++pixel)
                {
                    f32 ramp = 0.0f;
                    if (variant >= 3u && variant <= 5u)
                    {
                        const u32 coordinate = variant == 3u ? pixel % extent : variant == 4u ? pixel / extent % extent : pixel / (extent * extent);
                        ramp = (coordinate + 0.5f) / extent;
                    }
                    for (u32 channel = 0u; channel < 3u; ++channel)
                    {
                        const u32 coordinate = channel == 0u ? pixel % extent : channel == 1u ? pixel / extent % extent : pixel / (extent * extent);
                        values[pixel * 4u + channel] = variant >= 6u && variant <= 8u ? (coordinate + 0.5f) / extent :
                            variant >= 3u && variant <= 5u ? ramp : static_cast<f32>(color[channel]);
                    }
                    values[pixel * 4u + 3u] = density;
                }
                texture->SetPixelData(reinterpret_cast<u8 *>(values.data()), static_cast<u16>(mip));
            }
            texture->ApplySync();
            return texture;
        }

        inline std::array<f32, 4> Pixel(const ImageCaptureCpuImage &image, u32 x, u32 y, bool floating)
        {
            RequirePool(image._sub_resources.size() == 1u, "Old volume output readback has an unexpected subresource count");
            const auto &sub = image._sub_resources.front();
            RequirePool(sub._width == kViewExtent && sub._height == kViewExtent && sub._depth == 1u,
                "Old volume output dimensions differ from the independent ray oracle");
            std::array<f32, 4> pixel{};
            const auto *row = sub._data + static_cast<u64>(y) * sub._row_pitch;
            if (floating)
            {
                RequirePool(image._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT, "Injected float target did not produce RGBA32F");
                std::memcpy(pixel.data(), row + x * sizeof(f32) * 4u, sizeof(f32) * 4u);
            }
            else
            {
                RequirePool(image._format == EALGFormat::kALGFormatR8G8B8A8_UNORM, "Production default target did not produce linear RGBA8");
                for (u32 channel = 0u; channel < 4u; ++channel) pixel[channel] = row[x * 4u + channel] / 255.0f;
            }
            return pixel;
        }
    }

    inline void RunVolumeTexturePreviewValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_ENABLE_FRAME_DEBUGGER
        using namespace VolumeTexturePreviewDetail;
        auto &context = GraphicsContext::Get();
        struct Restore
        {
            bool _jobs, _asynchronous;
            ~Restore()
            {
                Application::Get().SetMultiThreadRendering(false);
                g_engine_config.enable_graphics_job = _jobs;
                g_engine_config._enable_async_pso_compilation = _asynchronous;
            }
        } restore{g_engine_config.enable_graphics_job, g_engine_config._enable_async_pso_compilation};
        Application::Get().SetMultiThreadRendering(false);
        g_engine_config.enable_graphics_job = false;
        g_engine_config._enable_async_pso_compilation = false;
        CapturedTextureNativeDetail::EndFrame(false);
        const auto cube = Mesh::s_cube.lock(), plane = Mesh::s_plane.lock();
        RequirePool(cube && plane && cube->GetVertexBuffer() && cube->GetIndexBuffer(), "Production volume meshes are unavailable");
        for (const auto &mesh : {cube, plane})
        {
            if (!mesh->GetVertexBuffer()->IsReady()) context.CreateResourceSync(mesh->GetVertexBuffer().get());
            if (!mesh->GetIndexBuffer()->IsReady()) context.CreateResourceSync(mesh->GetIndexBuffer().get());
        }
        CapturedTextureNativeDetail::EndFrame(false);
        const auto metadata_bounds = cube->GetBoundBox();
        const auto vertices = cube->GetVertices();
        RequirePool(!vertices.empty(), "Production volume cube has no CPU vertices for its geometry oracle");
        AABB bounds(vertices.front(), vertices.front());
        for (const auto &vertex : vertices)
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                bounds._min.data[axis] = std::min(bounds._min.data[axis], vertex.data[axis]);
                bounds._max.data[axis] = std::max(bounds._max.data[axis], vertex.data[axis]);
            }
        std::ofstream observations(directory / "volume-preview-pixels.csv"), cases(directory / "volume-preview-cases.csv");
        observations << "case,x,y,channel,actual_geometry_ray_length,declared_box_ray_length,density,analytic_alpha,correct_premul_over,"
            "declared_box_correct_over,legacy_double_alpha_diagnostic,actual,tolerance,accepted\n";
        cases << "case,mode,target,camera_z,camera_x,camera_y,density,default_r,default_g,default_b,default_a,default_mip,shader_ready,accepted,error\n";
        observations << std::setprecision(12); cases << std::setprecision(12);
        std::ofstream mesh_info(directory / "volume-preview-cube-bounds.json");
        mesh_info << std::format("{{\"min\":[{},{},{}],\"max\":[{},{},{}],\"bounds_source\":\"component_minmax_of_GetVertices\","
            "\"metadata_min\":[{},{},{}],\"metadata_max\":[{},{},{}],\"vertices\":{},\"indices\":{},"
            "\"legacy_shader_box\":[-1,1],\"shader_box_from_geometry\":true}}\n",
            bounds._min.x, bounds._min.y, bounds._min.z, bounds._max.x, bounds._max.y, bounds._max.z,
            metadata_bounds._min.x, metadata_bounds._min.y, metadata_bounds._min.z,
            metadata_bounds._max.x, metadata_bounds._max.y, metadata_bounds._max.z,
            cube->GetVertexCount(), cube->GetIndicesCount());
        const bool bounds_match = bounds._min.x == -1.0f && bounds._min.y == -1.0f && bounds._min.z == -1.0f &&
            bounds._max.x == 1.0f && bounds._max.y == 1.0f && bounds._max.z == 1.0f;
        struct Case
        {
            const char *_name;
            bool _floating;
            f32 _density, _camera_z;
            bool _slice;
            f32 _camera_x = 0.0f, _camera_y = 0.0f;
            u32 _variant = 0u, _mip = 0u;
            bool _unorm = false, _transmittance = false;
            f32 _tint_alpha = 1.0f;
        };
        const Vector<Case> entries{
            {"default-empty-negz", false, 0.0f, -4.0f, false}, {"default-empty-posz", false, 0.0f, 4.0f, false},
            {"default-density-negz", false, 0.1f, -4.0f, false}, {"default-density-posz", false, 0.1f, 4.0f, false},
            {"float-density-negz", true, 0.1f, -4.0f, false}, {"float-density-posz", true, 0.1f, 4.0f, false},
            {"default-slice-baseline", false, 0.1f, -4.0f, true},
            {"density-negx", false, 0.1f, 0.0f, false, -4.0f}, {"density-posx", false, 0.1f, 0.0f, false, 4.0f},
            {"density-negy", false, 0.1f, 0.0f, false, 0.0f, -4.0f}, {"density-posy", false, 0.1f, 0.0f, false, 0.0f, 4.0f},
            {"density-camera-inside", false, 0.1f, 0.25f, false},
            {"fixture-rgba8-density-negz", false, 0.1f, -4.0f, false, 0.0f, 0.0f, 0u, 0u, true},
            {"mip1-volume-green", false, 0.1f, -4.0f, false, 0.0f, 0.0f, 2u, 1u},
            {"mip1-slice-green", false, 0.1f, -4.0f, true, 0.0f, 0.0f, 2u, 1u},
            {"hdr-signed-volume", false, 0.1f, -4.0f, false, 0.0f, 0.0f, 1u},
            {"high-density-full-integral", false, 2.0f, -4.0f, false},
            {"zero-tint-alpha", false, 0.1f, -4.0f, false, 0.0f, 0.0f, 0u, 0u, false, false, 0.0f},
            {"transmittance-volume-rejected", false, 1.0f, -4.0f, false, 0.0f, 0.0f, 0u, 0u, false, true},
            {"transmittance-raw-slices", false, 1.0f, -4.0f, true, 0.0f, 0.0f, 0u, 0u, false, true},
            {"slice-x-coordinate-ramp", false, 0.1f, 0.0f, true, -4.0f, 0.0f, 3u},
            {"slice-y-coordinate-ramp", false, 0.1f, 0.0f, true, 0.0f, -4.0f, 4u},
            {"slice-z-coordinate-ramp", false, 0.1f, -4.0f, true, 0.0f, 0.0f, 5u},
            {"density-max-orbit-distance", false, 0.1f, -100.0f, false},
            // Slightly off-axis views keep every in-plane sample away from a point-sampler texel boundary.
            // Axis-aligned center rays land at UV=.5: tiny legal raster interpolation rounding can choose either adjacent texel.
            {"slice-x-rgb-world-position", false, 0.1f, 0.0625f, true, -4.0f, 0.125f, 6u},
            {"slice-y-rgb-world-position", false, 0.1f, 0.125f, true, 0.0625f, -4.0f, 7u},
            {"slice-z-rgb-world-position", false, 0.1f, -4.0f, true, 0.125f, 0.0625f, 8u},
            {"missing-source-rejected", false, 0.1f, -4.0f, false, 0.0f, 0.0f, 9u}
        };
        u32 passed = 0u, failed = 0u, setup_failed = 0u, checked_channels = 0u, alpha_channels = 0u;
        for (const auto &entry : entries)
        {
            bool accepted = true;
            String error;
            Vector4f default_color{};
            f32 default_mip = -1.0f;
            bool ready = false;
            bool floating = false;
            LOG_INFO("[VolumePreviewAudit] begin {}", entry._name);
            try
            {
                Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
                const auto source = MakeUniform(entry._density, entry._variant);
                context.WaitForGpu();
                RequirePool(source->IsReady(), "Known volume upload did not retire before recording the audited draw");
                auto pass = MakeRef<VolumeTexturePreviewPass>();
                RequirePool(pass->_slice_mat && pass->_slice_mat->GetShader() &&
                    pass->_slice_mat->GetShader()->Compile(EShaderCompilePolicy::kForceCompile), "Production volume shader failed to compile");
                default_color = pass->_slice_mat->GetVector("_Color");
                default_mip = pass->_slice_mat->GetFloat("_Mipmap");
                pass->_source_texture = entry._variant == 9u ? Ref<Texture>{} : source;
                pass->_view_size = Vector2Int(kViewExtent, kViewExtent);
                pass->_camera_pos = Vector3f(entry._camera_x, entry._camera_y, entry._camera_z);
                if (entry._mip) pass->_slice_mat->SetFloat("_Mipmap", static_cast<f32>(entry._mip));
                if (entry._tint_alpha != 1.0f) pass->_slice_mat->SetVector("_Color", Vector4f(1.0f, 1.0f, 1.0f, entry._tint_alpha));
                if (entry._transmittance) pass->_alpha_interpretation = EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance;
                if (entry._variant >= 3u && entry._variant <= 8u)
                {
                    pass->_slice_x = pass->_slice_y = pass->_slice_z = 0.0f;
                    const u32 axis = (entry._variant - 3u) % 3u;
                    if (axis == 0u) pass->_slice_x = 0.25f;
                    if (axis == 1u) pass->_slice_y = 0.25f;
                    if (axis == 2u) pass->_slice_z = 0.25f;
                }
                if (!entry._slice)
                {
                    // Direct field assignment does not invoke the reflected UI property callback. Select the actual production volume variant explicitly.
                    pass->_is_slice_mode = false;
                    pass->_slice_mat->DisableKeyword("_DrawMode_Slice");
                    pass->_slice_mat->EnableKeyword("_DrawMode_Volume");
                }
                ready = pass->_slice_mat->IsReadyForDraw(0u);
                RequirePool(ready, "Production volume shader variant is not ready for a real draw");
                if (entry._floating || entry._unorm)
                {
                    TextureDesc color(kViewExtent, kViewExtent, entry._unorm ? ERenderTargetFormat::kDefault : ERenderTargetFormat::kRGBAFloat);
                    color._is_linear = true;
                    pass->_color_buffer = RenderTexture::Create(color, "Old volume audit float target");
                    pass->_depth_buffer = RenderTexture::Create(TextureDesc(kViewExtent, kViewExtent, ERenderTargetFormat::kDepth),
                        "Old volume audit depth target");
                }
                RDG::RenderGraph graph;
                RenderPassContext data;
                pass->OnRecordRenderGraph(graph, data);
                if (entry._transmittance && !entry._slice)
                    RequirePool(pass->Status().find("already integrated") != String::npos,
                        "Accumulated transmittance volume did not report its capability reason");
                if (entry._variant == 9u)
                    RequirePool(pass->Status().find("sampled/filterable") != String::npos, "Missing source did not report its capability reason");
                RequirePool(graph.Execute(context, data), "Old production volume graph did not execute");
                graph.EndFrame();
                CapturedTextureNativeDetail::EndFrame(false);
                const auto image = GraphicsAnalyzerFormatDetail::ReadPreview(*pass->_color_buffer);
                floating = image->_format == EALGFormat::kALGFormatR32G32B32A32_FLOAT;
                RequirePool(floating != entry._unorm, "Default volume target must be RGBA32F; only the explicit fixture UNorm target may quantize");
                const auto &sub = image->_sub_resources.front();
                std::ofstream raw(directory / (String(entry._name) + (floating ? ".rgba32f" : ".rgba8")), std::ios::binary);
                const u32 row_bytes = kViewExtent * 4u * (floating ? sizeof(f32) : 1u);
                for (u32 y = 0u; y < kViewExtent; ++y)
                    raw.write(reinterpret_cast<const char *>(sub._data + static_cast<u64>(y) * sub._row_pitch), row_bytes);
                RequirePool(raw.good(), "Old volume audit could not save its raw pixel evidence");
                const f64 tolerance = (floating ? 0.0 : 1.0 / 255.0) + 1e-5;
                const auto color = SourceColor(entry._variant, entry._mip);
                const bool rgb_plane = entry._variant >= 6u && entry._variant <= 8u;
                const auto points = rgb_plane ? std::array<std::array<u32, 2>, 3>{{{32u, 32u}, {27u, 32u}, {32u, 27u}}} :
                    std::array<std::array<u32, 2>, 3>{{{32u, 32u}, {31u, 32u}, {32u, 31u}}};
                for (const auto &point : points)
                {
                    const auto actual = Pixel(*image, point[0], point[1], floating);
                    const f64 length = RayLength(point[0], point[1], pass->_camera_pos, bounds);
                    const f64 declared_length = RayLength(point[0], point[1], pass->_camera_pos, AABB(Vector3f(-1.0f), Vector3f(1.0f)));
                    const f64 alpha = 1.0 - std::exp(-2.0 * static_cast<f64>(entry._density) * length);
                    const f64 declared_alpha = 1.0 - std::exp(-2.0 * static_cast<f64>(entry._density) * declared_length);
                    const auto plane_color = rgb_plane ? PlaneExpected(point[0], point[1], pass->_camera_pos, bounds, entry._variant - 6u) : color;
                    for (u32 channel = 0u; channel < 3u; ++channel)
                    {
                        const f64 source_color = rgb_plane ? plane_color[channel] : entry._variant >= 3u && entry._variant <= 5u ? 0.3125 : color[channel];
                        const f64 expected = (entry._transmittance && !entry._slice) || entry._variant == 9u ? kBackground : entry._slice ? source_color :
                            source_color * alpha * entry._tint_alpha + kBackground * (1.0 - alpha * entry._tint_alpha);
                        const f64 declared_correct = kColor[channel] * declared_alpha + kBackground * (1.0 - declared_alpha);
                        const f64 diagnostic = kColor[channel] * declared_alpha * declared_alpha + kBackground * (1.0 - declared_alpha);
                        const bool pixel_ok = std::isfinite(actual[channel]) && std::abs(actual[channel] - expected) <= tolerance;
                        accepted &= pixel_ok;
                        ++checked_channels;
                        observations << entry._name << ',' << point[0] << ',' << point[1] << ',' << channel << ',' << length << ',' << declared_length << ','
                            << entry._density << ',' << alpha << ',' << expected << ',' << declared_correct << ',' << diagnostic << ',' << actual[channel]
                            << ',' << tolerance << ',' << pixel_ok << '\n';
                    }
                    // The preview is composited over an opaque background. Its alpha must remain one before UI composition.
                    const bool alpha_ok = std::isfinite(actual[3]) && std::abs(actual[3] - 1.0f) <= tolerance;
                    accepted &= alpha_ok;
                    ++alpha_channels;
                    observations << entry._name << ',' << point[0] << ',' << point[1] << ",3," << length << ',' << declared_length << ','
                        << entry._density << ',' << alpha << ",1,1,1," << actual[3] << ',' << tolerance << ',' << alpha_ok << '\n';
                }
                accepted &= default_color.x == 1.0f && default_color.y == 1.0f && default_color.z == 1.0f && default_color.w == 1.0f && default_mip == 0.0f;
            }
            catch (const std::exception &exception)
            {
                accepted = false;
                ++setup_failed;
                error = exception.what();
                std::replace(error.begin(), error.end(), ',', ';');
                std::replace(error.begin(), error.end(), '\n', ' ');
            }
            cases << entry._name << ',' << (entry._slice ? "default-slice" : "volume") << ',' << (floating ? "RGBA32Float" : "fixture-RGBA8")
                << ',' << entry._camera_z << ',' << entry._camera_x << ',' << entry._camera_y << ',' << entry._density << ','
                << default_color.x << ',' << default_color.y << ',' << default_color.z << ','
                << default_color.w << ',' << default_mip << ',' << ready << ',' << accepted << ',' << error << '\n' << std::flush;
            observations.flush();
            if (accepted) ++passed; else ++failed;
            LOG_INFO("[VolumePreviewAudit] end {} accepted={} error={}", entry._name, accepted, error);
        }
        CapturedTextureNativeDetail::EndFrame(false);
        const bool accepted = failed == 0u;
        std::ofstream summary(directory / "volume-preview-audit.json");
        summary << std::format("{{\"status\":\"{}\",\"cases\":{},\"passed\":{},\"failed\":{},\"rgb_channels_checked\":{},"
            "\"setup_failed\":{},\"numerical_failed\":{},\"cube_matches_legacy_shader_box\":{},\"width\":65,\"height\":65,\"source_extent\":8,"
            "\"oracle\":\"RGB=C*(1-exp(-2*d*ray_box_length))+.2*exp(-2*d*ray_box_length); default slice RGB=C\","
            "\"float_tolerance\":0.00001,\"rgba8_additional_tolerance\":0.00392156862745098,"
            "\"legacy_double_alpha_is_diagnostic_only\":true,\"product_modified\":true,\"alpha_channels_checked\":{},"
            "\"geometry_bounds_source\":\"GetVertices component min/max\","
            "\"rgb_plane_point_sampling\":\"off-axis camera; exact ray-plane nearest-texel oracle; avoid ideal UV=.5 raster boundaries\","
            "\"not_gpu_validated\":[\"nonuniform density convergence\"]}}\n",
            setup_failed ? "INCOMPLETE" : accepted ? "PASS" : "FAIL", entries.size(), passed, failed, checked_channels,
            setup_failed, failed - setup_failed, bounds_match, alpha_channels);
        summary.close();
        RequirePool(setup_failed == 0u, "Old volume audit setup/readback failed; numerical rendering acceptance is incomplete");
        RequirePool(accepted, "Old volume preview failed the independent correct single-volume premultiplied-over oracle; all cases were collected");
#else
        throw std::runtime_error("VOLUME-PREVIEW-AUDIT requires Debug with AILU_ENABLE_FRAME_DEBUGGER");
#endif
    }
}
