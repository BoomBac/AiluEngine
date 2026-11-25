#include "Render/Features/MiscPasses.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ResourceMgr.h"

#include "Render/ShaderInterop.h"
#include "Render/RenderGraph/RenderGraph.h"

namespace Ailu
{
    namespace Render
    {
        VolumeTexturePreviewPass::VolumeTexturePreviewPass()
        {
            _slice_mat = MakeRef<Material>(ResourceMgr::Get().Get<Shader>("Shaders/hlsl/texture3d_drawer.alasset"),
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
                TextureDesc desc = TextureDesc(_view_size.x, _view_size.y, ERenderTargetFormat::kDefault);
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
                TextureDesc desc = TextureDesc(_view_size.x, _view_size.y, ERenderTargetFormat::kDefault);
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

        void VolumeTexturePreviewPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &)
        {
            if (_view_size.x <= 0 || _view_size.y <= 0)
                return;
            EnsureTarget();
            Vector3f forward = Normalize(-_camera_pos);
            Vector3f world_up = Vector3f::kUp;
            if (std::abs(DotProduct(forward, world_up)) > 0.999f)
                world_up = Vector3f::kForward;
            _per_camera_cbuf = {};
            _per_camera_cbuf._pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
            _per_camera_cbuf._pre_exposure = 1.0f;
            BuildViewMatrixLookToLH(_per_camera_cbuf._MatrixV, _camera_pos, forward, world_up);
            BuildPerspectiveFovLHMatrix(_per_camera_cbuf._MatrixP, 60.0f * k2Radius,
                                       static_cast<f32>(_view_size.x) / static_cast<f32>(_view_size.y), 0.1f, 100.0f);
            _per_camera_cbuf._MatrixVP_NoJitter = _per_camera_cbuf._MatrixV * _per_camera_cbuf._MatrixP;
            _per_camera_cbuf._MatrixVP = _per_camera_cbuf._MatrixVP_NoJitter;
            const auto color = graph.Import(_color_buffer.get());
            const auto depth = graph.Import(_depth_buffer.get());
            const auto source = graph.Import(_source_texture.get());
            auto camera_data = _per_camera_cbuf;
            const auto camera_position = _camera_pos;
            const bool is_slice_mode = _is_slice_mode;
            const Vector3f slices(_slice_x, _slice_y, _slice_z);
            // Keep the wrapper owners through recording; native packets retain the GPU work through its fence.
            const auto color_owner = _color_buffer;
            const auto depth_owner = _depth_buffer;
            const auto source_owner = _source_texture;
            const auto material = _slice_mat;
            const auto plane = Mesh::s_plane.lock();
            const auto cube = Mesh::s_cube.lock();
            graph.AddPass("VolumeTexturePreview", RDG::PassDesc(), [color, depth, source](RDG::RenderGraphBuilder &builder)
            {
                if (source.IsValid())
                    builder.Read(source);
                (void)builder.Write(color, EResourceUsage::kWriteRTV);
                (void)builder.Write(depth, EResourceUsage::kDSV);
            }, [color, depth, source, camera_data, camera_position, is_slice_mode, slices, color_owner, depth_owner,
                source_owner, material, plane, cube, background = kBackgroundColor]
                (RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &) mutable
            {
                auto *color_target = pass_graph.Resolve<RenderTexture>(color);
                auto *depth_target = pass_graph.Resolve<RenderTexture>(depth);
                cmd->SetRenderTarget(color_target, depth_target);
                cmd->ClearRenderTarget(background);
                if (!source.IsValid() || material == nullptr || plane == nullptr || cube == nullptr)
                    return;
                material->SetTexture("_MainTex", pass_graph.Resolve<Texture>(source));
                material->SetVector("_camera_pos", camera_position);
                cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &camera_data, sizeof(camera_data));
                const auto slice_to_world = [](f32 slice) { return Lerp(-1.0f, 1.0f, std::clamp(slice, 0.0f, 1.0f)); };
                if (is_slice_mode)
                {
                    material->SetFloat("_Slice", slices.y);
                    material->SetFloat("_SliceAxis", 1.0f);
                    auto world_matrix = MatrixTranslation(Vector3f{0.0f, slice_to_world(1.0f - slices.y), 0.0f});
                    cmd->DrawMesh(plane.get(), material.get(), world_matrix, 0u, 0u, 1u);
                    material->SetFloat("_Slice", slices.z);
                    material->SetFloat("_SliceAxis", 2.0f);
                    world_matrix = MatrixRotationX(k2Radius * 90.0f) * MatrixTranslation(Vector3f{0.0f, 0.0f, slice_to_world(1.0f - slices.z)});
                    cmd->DrawMesh(plane.get(), material.get(), world_matrix, 0u, 0u, 1u);
                    material->SetFloat("_Slice", slices.x);
                    material->SetFloat("_SliceAxis", 0.0f);
                    world_matrix = MatrixRotationZ(k2Radius * 90.0f) * MatrixTranslation(Vector3f{slice_to_world(1.0f - slices.x), 0.0f, 0.0f});
                    cmd->DrawMesh(plane.get(), material.get(), world_matrix, 0u, 0u, 1u);
                }
                else
                    cmd->DrawMesh(cube.get(), material.get(), MatrixTranslation(Vector3f::kZero), 0u, 0u, 1u);
            });
            const auto presentation = graph.Import(_color_buffer.get());
            graph.AddPass("VolumeTexturePreviewReady", RDG::PassDesc(), [presentation](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(presentation);
            }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
        }
    }// namespace Render
    
} // namespace Ailu
