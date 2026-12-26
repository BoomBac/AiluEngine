#include "Render/RenderDefaults.h"

#include "Framework/Common/AssetSystem.h"
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Common/Allocator.hpp"
#include "Assets/AssetDatabase.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Font.h"
#include "Render/GraphicsContext.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Shader.h"
#include "Render/Texture.h"

#include <array>
#include <cstdlib>
#include <cstring>

namespace Ailu::Render
{
    RenderDefaults::~RenderDefaults()
    {
        Shutdown();
    }

    bool RenderDefaults::Initialize(AssetSystem &resources)
    {
        const auto keep_builtin = [&](const String &uri)
        {
            const auto record = resources.Database().Find(AssetSystem::NormalizeAssetPath(uri));
            if (record)
                _builtin_pins.emplace_back(resources.PinAsset(record->_guid, EAssetPinReason::kExplicitKeep));
        };
        TimeMgr stage_timer;
        stage_timer.MarkLocal();
        const auto log_initialize_stage = [&](const char *stage)
        {
            LOG_INFO("[StartupTiming] RenderDefaults stage={} ms={}", stage, stage_timer.GetElapsedSinceLastLocalMark());
            stage_timer.MarkLocal();
        };
        Vector<String> shader_asset_paths = {
                "Shaders/hlsl/deferred_lighting.alasset",
                "Shaders/hlsl/wireframe.alasset",
                "Shaders/hlsl/gizmo.alasset",
                "Shaders/hlsl/cubemap_gen.alasset",
                "Shaders/hlsl/filter_irradiance.alasset",
                                "Shaders/hlsl/blit.alasset",
                                "Shaders/hlsl/skybox.alasset",
                                "Shaders/hlsl/texture_sky.alasset",
                                "Shaders/hlsl/PostProcess/bloom.alasset",
                "Shaders/hlsl/forwardlit.alasset",
                "Shaders/hlsl/default_ui.alasset",
                "Shaders/hlsl/color_picker_sv.alasset",
                "Shaders/hlsl/ui_shadow.alasset",
                "Shaders/hlsl/default_text.alasset",
                "Shaders/hlsl/voxel_drawer.alasset",
                "Shaders/hlsl/texture3d_drawer.alasset",
                "Shaders/hlsl/standard_volume.alasset",
                "Shaders/hlsl/motion_vector.alasset",
                "Shaders/hlsl/terrain.alasset",
                "Shaders/hlsl/default_sprite.alasset",
                "Shaders/hlsl/vfx_particle.alasset",
                "Shaders/hlsl/water.alasset"};
        Vector<String> shader_paths = {
                "Shaders/hlsl/debug.alasset",
                "Shaders/hlsl/billboard.alasset",
                "Shaders/hlsl/ssao.alasset",
                "Shaders/hlsl/plane_grid.alasset",
                "Shaders/hlsl/cubemap_debug.alasset",
                "Shaders/hlsl/light_probe_preview.alasset",
                "Shaders/hlsl/taa.alasset",
                "Shaders/hlsl/pick_buffer.alasset",
                "Shaders/hlsl/select_buffer.alasset",
                "Shaders/hlsl/editor_outline.alasset",
                "Shaders/hlsl/sprite_pick_buffer.alasset",
                "Shaders/hlsl/sprite_select_buffer.alasset",
        };

        TimeMgr shader_wait_timer;
        shader_wait_timer.MarkLocal();
        Shader::s_p_defered_standart_lit = resources.LoadSnapshot<Shader>("Shaders/hlsl/defered_standard_lit.alasset");
        keep_builtin("Shaders/hlsl/defered_standard_lit.alasset");
        Vector<String> compute_shader_paths = {
                "Shaders/hlsl/Compute/cs_mipmap_gen.alasset",
                "Shaders/hlsl/Compute/compute_skinning.alasset",
                "Shaders/hlsl/Compute/voxelize.alasset",
                "Shaders/hlsl/Compute/ssao_cs.alasset",
                                "Shaders/hlsl/Compute/taa.alasset",
                                "Shaders/hlsl/Compute/hzb.alasset",
                                "Shaders/hlsl/Compute/environment_sh_project.alasset",
                };
        for (const auto &path : shader_asset_paths)
        {
            resources.LoadSnapshot<Shader>(path);
            keep_builtin(path);
        }
        // Built-in shader assets publish one notification per ready variant. Consume the completed
        // rendering-shader batch on Main before loading the editor/debug batch (bounded queue).
        GraphicsContext::Get().ProcessPendingShaderUpdates();
        for (const auto &path : shader_paths)
        {
            resources.LoadSnapshot<Shader>(path);
            keep_builtin(path);
        }
        for (const auto &path : compute_shader_paths)
        {
            resources.LoadSnapshot<ComputeShader>(path);
            keep_builtin(path);
        }
        const auto mipmap_record = resources.Database().Find("engine://Shaders/hlsl/Compute/cs_mipmap_gen.alasset");
        if (!mipmap_record)
            return false;
        GraphicsContext::Get().SetMipmapShader(resources.Load<ComputeShader>(mipmap_record->_guid));
        LOG_INFO("[StartupTiming] ResourceMgr owner=shader_loads ms={}", shader_wait_timer.GetElapsedSinceLastLocalMark());
        {
            std::array<u8, 64> default_data{};
            memset(default_data.data(), 255, 64);
            auto default_white = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
            default_white->SetPixelData(default_data.data(), 0);
            default_white->Name("default_white");
            default_white->Apply();
            _white_texture = default_white;

            memset(default_data.data(), 0, 64);
            for (int i = 3; i < 64; i += 4)
            {
                default_data[i] = 255;
            }
            auto default_black = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
            default_black->SetPixelData(default_data.data(), 0);
            default_black->Name("default_black");
            default_black->Apply();
            _black_texture = default_black;
            memset(default_data.data(), 128, 64);
            for (int i = 3; i < 64; i += 4)
            {
                default_data[i] = 255;
            }
            auto default_gray = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
            default_gray->SetPixelData(default_data.data(), 0);
            default_gray->Name("default_gray");
            default_gray->Apply();
            _gray_texture = default_gray;
            memset(default_data.data(), 255, 64);
            for (int i = 0; i < 64; i += 4)
            {
                default_data[i] = 128;
                default_data[i + 1] = 128;
            }
            auto default_normal = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
            default_normal->SetPixelData(default_data.data(), 0);
            default_normal->Name("default_normal");
            default_normal->Apply();
            _normal_texture = default_normal;
            Texture::s_p_default_white = default_white.get();
            Texture::s_p_default_black = default_black.get();
            Texture::s_p_default_gray = default_gray.get();
            Texture::s_p_default_normal = default_normal.get();
            TextureImportSetting setting;
            setting._is_srgb = false;
            setting._generate_mipmap = false;
            auto lut1 = resources.LoadExternalTexture(resources.GetResSysPath(EnginePath::kEngineTexturePath + "ltc_1.dds"), setting);
            auto lut2 = resources.LoadExternalTexture(resources.GetResSysPath(EnginePath::kEngineTexturePath + "ltc_2.dds"), setting);
            _ltc_lut1 = lut1;
            _ltc_lut2 = lut2;

            resources.LoadSnapshot<Texture2D>(EnginePath::kEngineTexturePath + "blue_noise.alasset", &TextureImportSetting::Default());
            keep_builtin(EnginePath::kEngineTexturePath + "blue_noise.alasset");
        }
        log_initialize_stage("default_resources_and_texture_jobs");
        String mesh_path_cube = "Meshs/src_res/cube.alasset";
        String mesh_path_sphere = "Meshs/src_res/sphere.alasset";
        String mesh_path_plane = "Meshs/src_res/plane.alasset";
        String mesh_path_monkey = "Meshs/src_res/monkey.alasset";
        String mesh_path_capsule = "Meshs/src_res/capsule.alasset";
        String mesh_path_cone = "Meshs/src_res/cone.alasset";
        String mesh_path_cylinder = "Meshs/src_res/cylinder.alasset";
        String mesh_path_torus = "Meshs/src_res/torus.alasset";

        Mesh::s_cube = resources.LoadSnapshot<Mesh>(mesh_path_cube);
        Mesh::s_sphere = resources.LoadSnapshot<Mesh>(mesh_path_sphere);
        Mesh::s_plane = resources.LoadSnapshot<Mesh>(mesh_path_plane);
        Mesh::s_capsule = resources.LoadSnapshot<Mesh>(mesh_path_capsule);
        Mesh::s_monkey = resources.LoadSnapshot<Mesh>(mesh_path_monkey);
        Mesh::s_cone = resources.LoadSnapshot<Mesh>(mesh_path_cone);
        Mesh::s_cylinder = resources.LoadSnapshot<Mesh>(mesh_path_cylinder);
        Mesh::s_torus = resources.LoadSnapshot<Mesh>(mesh_path_torus);
        resources.LoadSnapshot<Mesh>("Meshs/src_res/terrain_plane.alasset");
        for (const auto &uri : {mesh_path_cube, mesh_path_sphere, mesh_path_plane, mesh_path_monkey, mesh_path_capsule, mesh_path_cone,
                               mesh_path_cylinder, mesh_path_torus, String("Meshs/src_res/terrain_plane.alasset")})
            keep_builtin(uri);

        auto fullscreen_quad = MakeRef<Mesh>("FullScreenQuad");
        Vector<u32> indices = {0, 1, 2, 1, 3, 2};
        fullscreen_quad->SetVertices({{-1.0f, 1.0f, 0.0f},
                                     {1.0f, 1.0f, 0.0f},
                                     {-1.0f, -1.0f, 0.0f},
                                     {1.0f, -1.0f, 0.0f}});
        fullscreen_quad->AddSubmesh(indices);
        fullscreen_quad->SetUVs({{0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}, {1.f, 1.f}}, 0);
        fullscreen_quad->Apply();
        _fullscreen_quad = fullscreen_quad;
        auto fullscreen_triangle = MakeRef<Mesh>("FullScreenTriangle");
        fullscreen_triangle->SetVerticesCount(3);
        fullscreen_triangle->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0, 1, 2});
        fullscreen_triangle->Apply();
        _fullscreen_triangle = fullscreen_triangle;
        Mesh::s_quad = _fullscreen_quad;
        Mesh::s_fullscreen_triangle = _fullscreen_triangle;
        TimeMgr resource_wait_timer;
        resource_wait_timer.MarkLocal();
        LOG_INFO("[StartupTiming] ResourceMgr owner=resource_jobs ms={}", resource_wait_timer.GetElapsedSinceLastLocalMark());
        log_initialize_stage("resource_jobs");
        {
            TimeMgr pso_cache_timer;
            pso_cache_timer.MarkLocal();
            GraphicsPipelineStateMgr::BuildPSOCache();
            LOG_INFO("[StartupTiming] ResourceMgr stage=pso_cache ms={}",
                     pso_cache_timer.GetElapsedSinceLastLocalMark());
            TimeMgr material_timer;
            material_timer.MarkLocal();
            resources.LoadSnapshot<Material>("Materials/StandardPBR.alasset");
            keep_builtin("Materials/StandardPBR.alasset");
            Material::s_standard_defered_lit = resources.GetHandle<Material>("Materials/StandardPBR.alasset").ResolveMutableSnapshot();
            _wireframe_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/wireframe.alasset").get(), "Wireframe");
            _skybox_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/skybox.alasset").get(), "Skybox");
            _cubemap_gen_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/cubemap_gen.alasset").get(), "CubemapGen");
            _envmap_filter_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/filter_irradiance.alasset").get(), "EnvmapFilter");
            _blit_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/blit.alasset").get(), "Blit");
            _gizmo_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/gizmo.alasset").get(), "GizmoDrawer");
            _grid_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/plane_grid.alasset").get(), "GridPlane");
            _grid_material->SetFloat("_grid_alpha", 1.0f);
            _forward_lit_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/forwardlit.alasset").get(), "ForwardLit");
            _texture3d_drawer_material = MakeRef<Material>(resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/texture3d_drawer.alasset").get(), "Texture3dDrawer");
            Material::s_standard_forward_lit = _forward_lit_material;
            Material::s_standard_forward_lit.lock()->SetVector("_AlbedoValue", Math::Colors::kWhite);
            LOG_INFO("[StartupTiming] ResourceMgr stage=materials ms={}",
                     material_timer.GetElapsedSinceLastLocalMark());
        }
        TimeMgr font_timer;
        font_timer.MarkLocal();
        _default_font = Font::Create(resources.GetResSysPath("Fonts/msdf/Open_Sans/atlas.png"),
                                     resources.GetResSysPath("Fonts/msdf/Open_Sans/atlas.json"));
        if (!_default_font)
        {
            LOG_ERROR("ResourceMgr initialization requires the native UI MSDF font atlas");
            return false;
        }
        for (auto &page : _default_font->_pages)
        {
            auto setting = TextureImportSetting::Default();
            setting._is_srgb = false;
            setting._generate_mipmap = false;
            page._texture = resources.LoadExternalTexture(page._file, setting);

        }
        LOG_INFO("[StartupTiming] ResourceMgr stage=default_font ms={}", font_timer.GetElapsedSinceLastLocalMark());
        log_initialize_stage("initialize_complete");
        const char *failure_stage = std::getenv("AILU_TEST_RESOURCE_INIT_FAILURE_STAGE");
        if (failure_stage != nullptr && String(failure_stage) == "after_gpu_runtime")
        {
            LOG_ERROR("RenderDefaults: test initialization failure injected at stage 'after_gpu_runtime'");
            return false;
        }
        return true;
    }

    void RenderDefaults::Shutdown()
    {
        GraphicsContext::Get().SetMipmapShader({});
        Texture::s_p_default_white = nullptr;
        Texture::s_p_default_black = nullptr;
        Texture::s_p_default_gray = nullptr;
        Texture::s_p_default_normal = nullptr;
        Mesh::s_quad.reset();
        Mesh::s_fullscreen_triangle.reset();
        Material::s_standard_forward_lit.reset();
        _default_font.reset();
        _texture3d_drawer_material.reset();
        _forward_lit_material.reset();
        _grid_material.reset();
        _gizmo_material.reset();
        _blit_material.reset();
        _envmap_filter_material.reset();
        _cubemap_gen_material.reset();
        _skybox_material.reset();
        _wireframe_material.reset();
        _fullscreen_triangle.reset();
        _fullscreen_quad.reset();
        _ltc_lut2.reset();
        _ltc_lut1.reset();
        _normal_texture.reset();
        _gray_texture.reset();
        _black_texture.reset();
        _white_texture.reset();
        _builtin_pins.clear();
    }
}
