//
// Created by 22292 on 2024/11/13.
//

#include "Inc/Render/Features/VoxelGI.h"
#include "Render/ShaderInterop.h"
#include "Framework/Common/Profiler.h"
#include "Render/Material.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/ResourceMgr.h"
#include "Inc/Render/CommandBuffer.h"
#include "Inc/Render/Renderer.h"

namespace Ailu::Render
{
    //---------------------------------------------------------------------------VoxelizePass-----------------------------------------------------------------------------
    VoxelizePass::VoxelizePass() : RenderPass("VoxelizePass")
    {
        _standard_lit_forward = Shader::s_p_defered_standart_lit.lock();
        _voxel_pass_index = _standard_lit_forward->FindPass("VoxelLit");
        _cam_cbuf = ConstantBuffer::Create(sizeof(CBufferPerCameraData), "VoxelCbuf");
        _voxelize_cs = ResourceMgr::Get().LoadAssetRef<ComputeShader>("Shaders/hlsl/Compute/voxelize.alasset");
        _fill_texture3d_kernel = _voxelize_cs->FindKernel("FillTexture3D");
    }
    VoxelizePass::~VoxelizePass()
    {
    }
    void VoxelizePass::Execute(GraphicsContext *context, RenderingData &rendering_data)
    {
        auto cmd = CommandBufferPool::Get("Voxelize");
        {
            auto *cbuf_cam = ConstantBuffer::As<CBufferPerCameraData>(_cam_cbuf.get());
            Vector3f cam_pos = rendering_data._vxgi_data._center;
            cam_pos.z -= rendering_data._vxgi_data._size.z * 0.5f;
            BuildOrthographicMatrix(cbuf_cam->_MatrixP, -rendering_data._vxgi_data._size.x * 0.5f, rendering_data._vxgi_data._size.x * 0.5f,
                                    rendering_data._vxgi_data._size.y * 0.5f, -rendering_data._vxgi_data._size.y, 0.01f, rendering_data._vxgi_data._size.z);
            BuildViewMatrixLookToLH(cbuf_cam->_MatrixV, cam_pos, Vector3f::kForward, Vector3f::kUp);
            cbuf_cam->_MatrixVP = cbuf_cam->_MatrixV * cbuf_cam->_MatrixP;
            auto color = cmd->GetTempRT(_data._grid_num.x, _data._grid_num.y, "VoxelColorRT", ERenderTargetFormat::kDefault, false, false, false);
            {
                PROFILE_BLOCK_GPU(cmd.get(), "Voxelize")
                cmd->SetRenderTarget(color);
                //voxelize
                for (const auto &it: *rendering_data._cull_results)
                {
                    auto &[queue, obj_list] = it;
                    if (queue < Shader::kRenderQueueTransparent)
                    {
                        for (auto &obj: obj_list)
                        {
                            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _cam_cbuf.get());
                            cmd->SetGlobalBuffer("g_voxel_data_block", _voxel_buf.get());
                            cmd->DrawSceneMesh(obj._vertex_buffer, obj._index_buffer, obj._material, obj._submesh_index,
                                               _voxel_pass_index, CBufferPrimitiveDrawData{obj._primitive_index}, 1u);
                        }
                    }
                }
            }

            Vector4f grid_num = Vector4f((f32) _data._grid_num.x, (f32) _data._grid_num.y, (f32) _data._grid_num.z, 1.f);
            _voxelize_cs->SetVector("_grid_num", grid_num);
            //write to texture3d
            _voxelize_cs->SetTexture(_fill_texture3d_kernel, "_VoxelTex", _voxel_tex.get());
            _voxelize_cs->SetBuffer("_VoxelBuffer", _voxel_buf.get());
            u16 x, y, z;
            _voxelize_cs->GetThreadNum(_fill_texture3d_kernel, x, y, z);
            {
                PROFILE_BLOCK_GPU(cmd.get(), "FillTexture3D")
                auto [gx,gy,gz] = _voxelize_cs->CalculateDispatchNum(_fill_texture3d_kernel,(u16)_data._grid_num.x,(u16)_data._grid_num.y,(u16)_data._grid_num.z);
                cmd->Dispatch(_voxelize_cs.get(), _fill_texture3d_kernel,gx,gy,gz);
            }
            //release res
            cmd->ReleaseTempRT(color);
        }
        context->ExecuteCommandBuffer(cmd);
        //filter
        _voxel_tex->GenerateMipmap();
        Shader::SetGlobalTexture("_VoxelLightTex", _voxel_tex.get());
        CommandBufferPool::Release(cmd);
    }
    void VoxelizePass::BeginPass(GraphicsContext *context)
    {
        if (_pre_grid_num != _data._grid_num)
        {
            _voxel_tex.reset();
            BufferDesc desc;
            desc._is_random_write = true;
            desc._is_readable = false;
            desc._format = EALGFormat::kALGFormatR32_UINT;
            desc._element_num = _data._grid_num.x * _data._grid_num.y * _data._grid_num.z;
            desc._element_size = sizeof(Vector4f);
            desc._size = desc._element_size * desc._element_num;
            desc._target = EGPUBufferTarget::kStructured;
            _voxel_buf = GPUBuffer::Create(desc, "VoexlBuffer");
            if (_voxel_tex)
                _voxel_tex.reset();
            TextureDesc initializer;
            initializer._width = _data._grid_num.x;
            initializer._height = _data._grid_num.y;
            initializer._depth = _data._grid_num.z;
            initializer._format = ConvertTextureFormatToPixelFormat(ETextureFormat::kRGBAFloat);
            initializer._is_random_access = true;
            initializer._dimension = ETextureDimension::kTex3D;
            _voxel_tex = Texture3D::Create(initializer);
            _voxel_tex->Name("VoxelTex");
            _voxel_tex->Apply();
            for (u16 i = 0; i < _voxel_tex->MipmapLevel(); i++)
            {
                _voxel_tex->CreateView(Texture::ETextureViewType::kSRV, i, -1);
                _voxel_tex->CreateView(Texture::ETextureViewType::kUAV, i, -1);
            }
        }
    }
    void VoxelizePass::EndPass(GraphicsContext *context)
    {
        _pre_grid_num = _data._grid_num;
    }
    void VoxelizePass::Setup(const VoxelGIData &data)
    {
        _data = data;
    }

    //---------------------------------------------------------------------------VoxelizePass-------------------------------------------------------------------------------
    //---------------------------------------------------------------------------VoxelDebugPass-----------------------------------------------------------------------------
    VoxelDebugPass::VoxelDebugPass() : RenderPass("VoxelDebugPass")
    {
        _voxel_debug = ResourceMgr::Get().GetRef<Shader>("Shaders/hlsl/voxel_drawer.alasset");
        _voxel_debug_mat = MakeRef<Material>(_voxel_debug.get(), "Runtime/VoxelDrawer");
        _data._grid_num = {32, 32, 1};
        _data._grid_size = Vector3f::kOne;
        _voxel_debug_mat->SetVector("_GridNum", Vector4Int(_data._grid_num.x, _data._grid_num.y, _data._grid_num.z, 1));
        _voxel_debug_mat->SetVector("_GridSize", Vector4f::kOne * 2.1f);

        //_event = (ERenderPassEvent)(ERenderPassEvent::kAfterTransparent - 1);//before copy color
        _event = ERenderPassEvent::kAfterPostprocess;
    }
    VoxelDebugPass::~VoxelDebugPass()
    {
    }
    void VoxelDebugPass::Setup(const VoxelGIData &data, Texture3D *voxel_tex)
    {
        _data = data;
        _voxel_tex = voxel_tex;
    }
    void VoxelDebugPass::Execute(GraphicsContext *context, RenderingData &rendering_data)
    {
        auto cmd = CommandBufferPool::Get("VoxelDebug");
        {
            PROFILE_BLOCK_GPU(cmd.get(), "VoxelDebug")
            cmd->SetRenderTarget(rendering_data._camera_color_target_handle, rendering_data._camera_depth_target_handle);
            u16 mip = rendering_data._vxgi_debug_mipmap;
            i32 mip_grid_num_x = _data._grid_num.x >> mip;
            i32 mip_grid_num_y = _data._grid_num.y >> mip;
            i32 mip_grid_num_z = _data._grid_num.z >> mip;
            _voxel_debug_mat->SetVector("_GridCenter", _data._center);
            _voxel_debug_mat->SetVector("_GridNum", Vector4Int(mip_grid_num_x, mip_grid_num_y, mip_grid_num_z, 1));
            _voxel_debug_mat->SetVector("_GridSize", _data._grid_size * powf(2.f, (f32) mip));
            _voxel_debug_mat->SetTexture("_VoxelSrc", _voxel_tex);
            _voxel_debug_mat->SetInt("_DebugMip", rendering_data._vxgi_debug_mipmap);
            auto world_matrix = BuildIdentityMatrix();//MatrixScale(_data._grid_size / 2.0f);
            u32 inst_count = mip_grid_num_x * mip_grid_num_y * mip_grid_num_z;
            cmd->DrawMesh(Mesh::s_cube.lock().get(), _voxel_debug_mat.get(), world_matrix, 0u, 0u, inst_count);
        }
        context->ExecuteCommandBuffer(cmd);
        CommandBufferPool::Release(cmd);
    }
    void VoxelDebugPass::BeginPass(GraphicsContext *context)
    {
        RenderPass::BeginPass(context);
    }
    void VoxelDebugPass::EndPass(GraphicsContext *context)
    {
        RenderPass::EndPass(context);
    }
    //---------------------------------------------------------------------------VoxelDebugPass-----------------------------------------------------------------------------

    //---------------------------------------------------------------------------VoxelGI------------------------------------------------------------------------------------
    VoxelGI::VoxelGI() : RenderFeature("VoxelGI")
    {
        _voxelize_data._grid_num = {32, 32, 32};
    }
    VoxelGI::~VoxelGI()
    {
    }
    void Ailu::Render::VoxelGI::AddRenderPasses(Renderer &renderer, const RenderingData & rendering_data)
    {
        _voxelize_pass.Setup(rendering_data._vxgi_data);
        renderer.EnqueuePass(&_voxelize_pass);
        if (_is_draw_debug_voxel)
        {
            _voxel_debug_pass.Setup(rendering_data._vxgi_data, _voxelize_pass._voxel_tex.get());
            renderer.EnqueuePass(&_voxel_debug_pass);
        }
    }

    //---------------------------------------------------------------------------VoxelGI-----------------------------------------------------------------------------
}// namespace Ailu
