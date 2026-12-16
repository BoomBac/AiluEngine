#include "Framework/Common/Log.h"
#include "Render/Features/LensFlarePass.h"

#include "Framework/Common/AssetSystem.h"
#include "Framework/Math/TransformMath.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Texture.h"

#include <algorithm>
#include <cmath>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kMaxLensFlareElementCount = 64u;

        struct LensFlareElementGpuData
        {
            Vector4f _position_type;
            Vector4f _shape;
            Vector4f _color_intensity;
            Vector4f _optical_profile;
        };
        static_assert(sizeof(LensFlareElementGpuData) == sizeof(f32) * 16u);

        f32 ClampFinite(f32 value, f32 fallback, f32 minimum, f32 maximum)
        {
            return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
        }

        ELensFlareGhostProfileType ResolveGhostProfileType(ELensFlareGhostProfileType profile_type)
        {
            switch (profile_type)
            {
                case ELensFlareGhostProfileType::kGaussianAperture:
                case ELensFlareGhostProfileType::kSoftRim:
                case ELensFlareGhostProfileType::kMultiLobe:
                    return profile_type;
                default:
                    return ELensFlareGhostProfileType::kGaussianAperture;
            }
        }
    }

    LensFlarePass::LensFlarePass()
    {
        _shader = AssetSystem::Get().Load<Shader>("Shaders/hlsl/PostProcess/lens_flare.alasset");
        const auto shader_snapshot = _shader.Get();
        if (shader_snapshot == nullptr)
        {
            LOG_ERROR("LensFlarePass: failed to load shader asset 'Shaders/hlsl/PostProcess/lens_flare.alasset'");
        }
        else if (!shader_snapshot->Compile())
        {
            LOG_ERROR("LensFlarePass: failed to compile shader asset 'Shaders/hlsl/PostProcess/lens_flare.alasset'");
        }
        else
        {
            const auto shader_snapshot = _shader.Get();
            _material = MakeRef<Material>(shader_snapshot.get(), "LensFlare");
        }

        BufferDesc desc;
        desc._target = EGPUBufferTarget::kStructured;
        desc._element_size = sizeof(LensFlareElementGpuData);
        desc._element_num = kMaxLensFlareElementCount;
        desc._size = desc._element_size * desc._element_num;
        desc._is_readable = false;
        desc._is_random_write = false;
        desc._is_create_srv = true;
        desc._is_create_uav = false;
        _element_buffer = GPUBuffer::Create(desc, "LensFlareElements");
    }

    RDG::RGHandle LensFlarePass::Record(RDG::RenderGraph &graph, RDG::RGHandle source, RDG::RGHandle visibility,
                                         const RenderPassContext &rendering_data, const LensFlareSettings &settings)
    {
        if (!settings._enabled || _material == nullptr || _element_buffer == nullptr || settings._elements.empty())
            return source;

        Vector<LensFlareElementGpuData> elements;
        elements.reserve(std::min<u32>(static_cast<u32>(settings._elements.size()), kMaxLensFlareElementCount));
        for (const LensFlareElementSettings &element : settings._elements)
        {
            if (elements.size() >= kMaxLensFlareElementCount)
                break;
            elements.emplace_back(LensFlareElementGpuData{
                Vector4f(element._position_factor, static_cast<f32>(element._type),
                         ClampFinite(element._gaussian_weight, 1.0f, 0.0f, 1.0f),
                         static_cast<f32>(ResolveGhostProfileType(element._ghost_profile_type))),
                Vector4f(element._radius, element._ring_radius, element._edge_width, element._chromatic_aberration),
                Vector4f(element._color.x, element._color.y, element._color.z, element._intensity),
                Vector4f(ClampFinite(element._ellipticity, 0.0f, -0.35f, 0.35f),
                         ClampFinite(element._cat_eye_strength, 0.0f, 0.0f, 1.0f),
                         ClampFinite(element._rim_weight, 0.0f, 0.0f, 0.25f),
                         ClampFinite(element._secondary_lobe_weight, 0.0f, 0.0f, 1.0f))});
        }
        if (elements.empty())
            return source;
        _element_buffer->SetData(elements);

        const auto source_request = graph.GetTextureCreateDesc(source);
        const auto &source_desc = source_request._key._resource;
        const Ref<RDG::RGHandle> output = MakeRef<RDG::RGHandle>();
        const Ref<GPUBuffer> element_buffer = _element_buffer;
        const u32 element_count = static_cast<u32>(elements.size());
        const f32 intensity = settings._intensity;
        const i32 requested_aperture_blade_count = std::clamp(settings._aperture_blade_count, 0, 12);
        const i32 aperture_blade_count = requested_aperture_blade_count < 3 ? 0 : requested_aperture_blade_count;
        const f32 aperture_rotation = std::isfinite(settings._aperture_rotation_degrees)
            ? std::clamp(settings._aperture_rotation_degrees, -180.0f, 180.0f) * Math::kDegToRad
            : 0.0f;
        const Vector4f viewport(static_cast<f32>(source_desc._extent._width), static_cast<f32>(source_desc._extent._height),
                                1.0f / static_cast<f32>(source_desc._extent._width),
                                1.0f / static_cast<f32>(source_desc._extent._height));
        Vector4f sun_screen_pos = Vector4f::kZero;
        if (rendering_data._view._camera != nullptr)
        {
            const Vector3f sun_direction(-rendering_data._scene_data._mainlight_world_position.x,
                                         -rendering_data._scene_data._mainlight_world_position.y,
                                         -rendering_data._scene_data._mainlight_world_position.z);
            const Vector4f view_direction = Math::TransformVector(rendering_data._view._camera->GetView(),
                                                                   Vector4f(sun_direction, 0.0f));
            const Vector4f sun_clip = Math::TransformVector(rendering_data._view._camera->GetProjNoJitter(), view_direction);
            if (sun_clip.w > 1.0e-6f && std::isfinite(sun_clip.x) && std::isfinite(sun_clip.y) &&
                std::isfinite(sun_clip.w))
                sun_screen_pos = Vector4f(sun_clip.x / sun_clip.w * 0.5f + 0.5f,
                                          0.5f - sun_clip.y / sun_clip.w * 0.5f, 1.0f, 0.0f);
        }

        graph.AddPass("LensFlare", RDG::PassDesc(),
            [source, visibility, output, element_buffer](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(source, EResourceUsage::kWriteRTV);
                if (visibility.IsValid())
                    builder.Read(visibility);
                (void)builder.Read(builder.Import(element_buffer.get()));
                *output = builder.Write(source);
            }, [this, visibility, output, element_buffer, element_count, intensity, aperture_blade_count,
                aperture_rotation, viewport, sun_screen_pos]
               (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                cmd->SetRenderTargetLoadAction(*output, ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(pass_graph.Resolve<RenderTexture>(*output));
                _material->SetTexture("_SunVisibility", visibility.IsValid()
                    ? pass_graph.Resolve<Texture>(visibility) : Texture::s_p_default_white);
                _material->SetBuffer("_LensFlareElements", element_buffer.get());
                _material->SetFloat("_LensFlareIntensity", intensity);
                _material->SetInt("_LensFlareElementCount", static_cast<i32>(element_count));
                _material->SetInt("_LensFlareApertureBladeCount", aperture_blade_count);
                _material->SetFloat("_LensFlareApertureRotation", aperture_rotation);
                _material->SetVector("_LensFlareViewport", viewport);
                _material->SetVector("_SunScreenPos", sun_screen_pos);
                cmd->DrawProcedural(_material.get(), 0u, 6u, element_count);
            });
        return *output;
    }
}
