#include "Render/Shader.h"
#include "Render/RenderingData.h"
#include "Objects/Type.h"
#include "Render/Features/MiscPasses.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"

#include "Render/ShaderInterop.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "RHI/Device.h"

namespace Ailu
{
    namespace Render
    {
        namespace
        {
            bool TryVertexBounds(const Mesh &mesh, bool volume, AABB &bounds)
            {
                const auto vertices = mesh.GetVertices();
                if (vertices.empty()) return false;
                bounds = AABB(vertices.front(), vertices.front());
                for (const auto &vertex : vertices)
                    for (u32 axis = 0u; axis < 3u; ++axis)
                    {
                        if (!std::isfinite(vertex.data[axis])) return false;
                        bounds._min.data[axis] = std::min(bounds._min.data[axis], vertex.data[axis]);
                        bounds._max.data[axis] = std::max(bounds._max.data[axis], vertex.data[axis]);
                    }
                const auto extent = bounds._max - bounds._min;
                return std::isfinite(extent.x) && std::isfinite(extent.y) && std::isfinite(extent.z) &&
                    extent.x > 1e-6f && extent.z > 1e-6f && (!volume || extent.y > 1e-6f);
            }
        }

        VolumeTexturePreviewPass::VolumeTexturePreviewPass()
        {
            _slice_mat = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/texture3d_drawer.alasset").ResolveMutableSnapshot().get(),
                                           "Runtime/VolumeSliceView");
            _slice_mat->EnableKeyword("_DrawMode_Slice");
        }
        VolumeTexturePreviewPass::~VolumeTexturePreviewPass()
        {
        }
        void VolumeTexturePreviewPass::OnPropertyChanged(const PropertyInfo& prop)
        {
            if (prop.Name() == "_is_slice_mode")
            {
                if (_is_slice_mode)
                {
                    _slice_mat->EnableKeyword("_DrawMode_Slice");
                    _slice_mat->DisableKeyword("_DrawMode_Volume");
                }
                else
                {
                    _slice_mat->EnableKeyword("_DrawMode_Volume");
                    _slice_mat->DisableKeyword("_DrawMode_Slice");
                }
            }
        }
        
        void Ailu::Render::VolumeTexturePreviewPass::EnsureTarget()
        {
            static u32 id = 0u;
            if (_color_buffer == nullptr)
            {
                TextureDesc desc = TextureDesc(_view_size.x, _view_size.y, ERenderTargetFormat::kRGBAFloat);
                desc._is_linear = true;
                desc._load = ELoadStoreAction::kNotCare;
                desc._store = ELoadStoreAction::kNotCare;
                desc._clear_color = kBackgroundColor;
                desc._is_color_target = true;
                _color_buffer = RenderTexture::Create(desc, std::format("VolumeTexturePreview_ColorBuffer_{}", id));
                desc = TextureDesc(_view_size.x, _view_size.y, ERenderTargetFormat::kDepth);
                desc._is_depth_target = true;
                _depth_buffer = RenderTexture::Create(desc, std::format("VolumeTexturePreview_DepthBuffer_{}", id));
                ++id;
            }
            else if (_color_buffer->Width() != _view_size.x || _color_buffer->Height() != _view_size.y)
            {
                _color_buffer.reset();
                _depth_buffer.reset();
                TextureDesc desc = TextureDesc(_view_size.x, _view_size.y, ERenderTargetFormat::kRGBAFloat);
                desc._is_linear = true;
                desc._load = ELoadStoreAction::kNotCare;
                desc._store = ELoadStoreAction::kNotCare;
                desc._clear_color = kBackgroundColor;
                desc._is_color_target = true;
                _color_buffer = RenderTexture::Create(desc, std::format("VolumeTexturePreview_ColorBuffer_{}", id));
                desc = TextureDesc(_view_size.x, _view_size.y, ERenderTargetFormat::kDepth);
                desc._is_depth_target = true;
                _depth_buffer = RenderTexture::Create(desc, std::format("VolumeTexturePreview_DepthBuffer_{}", id));
                ++id;
            }
            if (_on_target_ready)
            {
                _on_target_ready(_color_buffer.get());
            }
        }

        bool VolumeTexturePreviewPass::PreparePreview(const RHI::TextureDesc &source_desc)
        {
            if (_view_size.x <= 0 || _view_size.y <= 0)
                return false;
            EnsureTarget();
            const auto plane = Mesh::s_plane.lock();
            const auto cube = Mesh::s_cube.lock();
            AABB &box = _box, &plane_box = _plane_box;
            const bool valid_geometry = cube && plane && TryVertexBounds(*cube, true, box) && TryVertexBounds(*plane, false, plane_box);
            const bool valid_camera = std::isfinite(_camera_pos.x) && std::isfinite(_camera_pos.y) && std::isfinite(_camera_pos.z);
            const f32 camera_distance = valid_camera ? std::sqrt(DotProduct(_camera_pos, _camera_pos)) : 0.0f;
            const Vector3f corner(std::max(std::abs(box._min.x), std::abs(box._max.x)),
                std::max(std::abs(box._min.y), std::abs(box._max.y)), std::max(std::abs(box._min.z), std::abs(box._max.z)));
            const f32 far_plane = std::max(100.0f, camera_distance + std::sqrt(DotProduct(corner, corner)) + 1.0f);
            const Vector3f forward = DotProduct(_camera_pos, _camera_pos) > 1e-8f ? Normalize(-_camera_pos) : Vector3f::kForward;
            Vector3f world_up = Vector3f::kUp;
            if (std::abs(DotProduct(forward, world_up)) > 0.999f)
                world_up = Vector3f::kForward;
            _per_camera_cbuf = {};
            _per_camera_cbuf._pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
            _per_camera_cbuf._pre_exposure = 1.0f;
            BuildViewMatrixLookToLH(_per_camera_cbuf._MatrixV, _camera_pos, forward, world_up);
            BuildPerspectiveFovLHMatrix(_per_camera_cbuf._MatrixP, 60.0f * k2Radius,
                                       static_cast<f32>(_view_size.x) / static_cast<f32>(_view_size.y), 0.1f, far_plane);
            _per_camera_cbuf._MatrixVP_NoJitter = _per_camera_cbuf._MatrixV * _per_camera_cbuf._MatrixP;
            _per_camera_cbuf._MatrixVP = _per_camera_cbuf._MatrixVP_NoJitter;
            const auto &source_info = RHI::GetFormatInfo(source_desc._format);
            const auto source_class = source_info._format_class;
            RHI::FormatCapabilities source_caps;
            const bool supported_source = source_desc._dimension == RHI::ETextureDimension::k3D && source_desc._sample_count == 1u &&
                (source_class == RHI::EFormatClass::kFloat || source_class == RHI::EFormatClass::kUnorm || source_class == RHI::EFormatClass::kSnorm) &&
                RHI::HasAnyFlags(source_info._aspects, RHI::EFormatAspect::kColor) &&
                RHI::HasAnyFlags(source_desc._usage, RHI::ETextureUsage::kSampled) &&
                GraphicsContext::Get().Device().QueryFormat(source_desc._format, RHI::ETextureDimension::k3D,
                    RHI::EFormatAspect::kColor, source_caps) == RHI::EFormatStatus::kSuccess && source_caps._sampled && source_caps._filterable;
            const bool valid_density_scale = _is_slice_mode || (std::isfinite(_density_scale) && _density_scale > 0.0f);
            const bool can_integrate = valid_geometry && valid_camera && supported_source && valid_density_scale &&
                (_is_slice_mode || _alpha_interpretation == EVolumeTextureAlphaInterpretation::kDensity);
            _status = !valid_geometry ? "Preview unavailable: missing, nonfinite or degenerate cube/plane geometry" :
                !valid_camera ? "Preview unavailable: nonfinite camera position" :
                !supported_source ? "Preview unavailable: requires a sampled/filterable single-sample float/normalized 3D color source" :
                !valid_density_scale ? "Volume unavailable: density scale must be finite and positive" :
                !can_integrate ? (_alpha_interpretation == EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance ?
                    "Volume unavailable: accumulated radiance/transmittance is already integrated; use raw slices" :
                    "Volume unavailable: the producer did not declare density; use raw slices") :
                _alpha_interpretation == EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance ?
                    "Raw accumulated radiance slices; source alpha is transmittance, not density" :
                _alpha_interpretation == EVolumeTextureAlphaInterpretation::kDensity ? "Source alpha is density; scale 2 per local length unit" :
                    "Raw slices; producer alpha meaning is unspecified";
            _slice_mat->SetVector("_DebugSourceParams", Vector4f(static_cast<f32>(source_info._channel_count), source_info._is_srgb ? 1.0f : 0.0f, 0, 0));
            _can_draw = can_integrate;
            return _can_draw;
        }

        std::function<void(Texture *, CommandBuffer *)> VolumeTexturePreviewPass::CreateDrawCallback(u16 source_view_index, u32 sample_mip)
        {
            if (!_color_buffer || !_depth_buffer || !_slice_mat) return {};
            const auto material = _slice_mat->CreateInstance();
            if (!material) return {};
            material->SetFloat("_Mipmap", static_cast<f32>(sample_mip));
            material->SetFloat("_DebugDisplayEnabled", _debug_display ? 1.0f : 0.0f);
            material->SetFloat("_DensityScale", _density_scale);
            material->SetVector("_DebugViewParams", _debug_view_params);
            return [camera_data = _per_camera_cbuf, camera_position = _camera_pos, is_slice_mode = _is_slice_mode,
                slices = Vector3f(_slice_x, _slice_y, _slice_z), color_owner = _color_buffer, depth_owner = _depth_buffer,
                material, plane = Mesh::s_plane.lock(), cube = Mesh::s_cube.lock(), box = _box, plane_box = _plane_box,
                can_integrate = _can_draw, source_view_index, background = kBackgroundColor](Texture *source, CommandBuffer *cmd) mutable
            {
                auto *color_target = color_owner.get();
                auto *depth_target = depth_owner.get();
                cmd->SetRenderTarget(color_target, depth_target);
                cmd->ClearRenderTarget(background);
                if (source == nullptr || material == nullptr || plane == nullptr || cube == nullptr || !can_integrate)
                    return;
                cmd->SetGlobalTexture("_MainTex", source, source_view_index);
                material->SetVector("_camera_pos", camera_position);
                material->SetVector("_BoxMin", Vector4f(box._min, 0.0f));
                material->SetVector("_BoxMax", Vector4f(box._max, 0.0f));
                cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &camera_data, sizeof(camera_data));
                if (is_slice_mode)
                {
                    const auto extent = box._max - box._min;
                    const auto center = (box._min + box._max) * 0.5f;
                    const auto plane_center = (plane_box._min + plane_box._max) * 0.5f;
                    const auto plane_extent = plane_box._max - plane_box._min;
                    const auto center_plane = MatrixTranslation(-plane_center);
                    const auto coordinate = [&box](u32 axis, f32 slice)
                    { return Lerp(box._min.data[axis], box._max.data[axis], std::clamp(slice, 0.0f, 1.0f)); };
                    const f32 inverse_x = 1.0f / std::max(plane_extent.x, 1e-6f);
                    const f32 inverse_z = 1.0f / std::max(plane_extent.z, 1e-6f);
                    auto world_matrix = center_plane * MatrixScale(extent.x * inverse_x, 1.0f, extent.z * inverse_z) *
                        MatrixTranslation(Vector3f(center.x, coordinate(1u, slices.y), center.z));
                    material->SetFloat("_Slice", slices.y);
                    material->SetFloat("_SliceAxis", 1.0f);
                    cmd->DrawMesh(plane.get(), material.get(), world_matrix, 0u, 0u, 1u);
                    world_matrix = center_plane * MatrixScale(extent.x * inverse_x, 1.0f, extent.y * inverse_z) * MatrixRotationX(k2Radius * 90.0f) *
                        MatrixTranslation(Vector3f(center.x, center.y, coordinate(2u, slices.z)));
                    material->SetFloat("_Slice", slices.z);
                    material->SetFloat("_SliceAxis", 2.0f);
                    cmd->DrawMesh(plane.get(), material.get(), world_matrix, 0u, 0u, 1u);
                    world_matrix = center_plane * MatrixScale(extent.y * inverse_x, 1.0f, extent.z * inverse_z) * MatrixRotationZ(k2Radius * 90.0f) *
                        MatrixTranslation(Vector3f(coordinate(0u, slices.x), center.y, center.z));
                    material->SetFloat("_Slice", slices.x);
                    material->SetFloat("_SliceAxis", 0.0f);
                    cmd->DrawMesh(plane.get(), material.get(), world_matrix, 0u, 0u, 1u);
                }
                else
                    cmd->DrawMesh(cube.get(), material.get(), MatrixTranslation(Vector3f::kZero), 0u, 0u, 1u);
            };
        }

        void VolumeTexturePreviewPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &)
        {
            if (_view_size.x <= 0 || _view_size.y <= 0) return;
            const bool can_draw = PreparePreview(_source_texture ? _source_texture->GetPhysicalTextureDesc() : RHI::TextureDesc{});
            const auto draw = CreateDrawCallback(Texture::kMainSRVIndex, static_cast<u32>(std::max(0.0f, _slice_mat->GetFloat("_Mipmap"))));
            const auto color = graph.Import(_color_buffer.get());
            const auto depth = graph.Import(_depth_buffer.get());
            const auto source = can_draw ? graph.Import(_source_texture.get()) : RDG::RGHandle{};
            graph.AddPass("VolumeTexturePreview", RDG::PassDesc(), [color, depth, source](RDG::RenderGraphBuilder &builder)
            {
                if (source.IsValid()) builder.Read(source);
                (void)builder.Write(color, EResourceUsage::kWriteRTV);
                (void)builder.Write(depth, EResourceUsage::kDSV);
            }, [color_owner = _color_buffer, depth_owner = _depth_buffer, source_owner = _source_texture, source, draw]
                (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                if (draw) draw(source.IsValid() ? pass_graph.Resolve<Texture>(source) : nullptr, cmd);
            });
            const auto presentation = graph.Import(_color_buffer.get());
            graph.AddPass("VolumeTexturePreviewReady", RDG::PassDesc(), [presentation](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(presentation);
            }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
        }
    }// namespace Render
    
} // namespace Ailu
