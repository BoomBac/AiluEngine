#include "Framework/Common/Application.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Platform/WinWindow.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Shader.h"
#include "Render/Texture.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Render;

namespace
{
    constexpr u16 kDepthWidth = 128u;
    constexpr u16 kDepthHeight = 128u;
    constexpr f32 kAngularRadiusDegrees = 4.0f;

    void Require(bool value, const char *message)
    {
        if (!value) throw std::runtime_error(message);
    }

    enum class EOcclusionPattern
    {
        kNone,
        kHalf,
        kFull
    };

    struct VisibilityCase
    {
        const char *_name;
        EOcclusionPattern _occlusion_pattern = EOcclusionPattern::kNone;
        bool _sun_behind_camera = false;
        bool _sun_offscreen = false;
        bool _has_directional_light = true;
        f32 _minimum = 0.0f;
        f32 _maximum = 1.0f;
    };

    struct VisibilityResult
    {
        f32 _visibility;
        f32 _depth_top_left;
        f32 _depth_bottom_right;
    };

    VisibilityResult RunCase(ComputeShader *visibility_shader, ComputeShaderKernelId visibility_kernel,
                ComputeShader *readback_shader, ComputeShaderKernelId readback_kernel,
                Texture2D *visibility, GPUBuffer *result, const VisibilityCase &test_case, const Camera &camera)
    {
        const f32 far_depth = Shader::GetPreDefinedMacros().contains("_REVERSED_Z") ? 0.0f : 1.0f;
        const f32 near_depth = 1.0f - far_depth;
        auto depth = Texture2D::Create(kDepthWidth, kDepthHeight, ETextureFormat::kR32Float, false, false);
        Require(depth != nullptr, "test depth texture must be created");
        for (u16 y = 0; y < kDepthHeight; ++y)
        {
            for (u16 x = 0; x < kDepthWidth; ++x)
            {
                const bool occluded = test_case._occlusion_pattern == EOcclusionPattern::kFull ||
                                      (test_case._occlusion_pattern == EOcclusionPattern::kHalf && x < kDepthWidth / 2u);
                depth->SetPixel(x, y, Color(occluded ? near_depth : far_depth, 0.0f, 0.0f, 1.0f), 0u);
            }
        }
        depth->ApplySync();

        CBufferPerSceneData scene_data{};
        scene_data._MainlightWorldPosition = test_case._has_directional_light ? Vector3f(0.0f, 0.0f, -1.0f) : Vector3f::kZero;
        scene_data._ActiveLightCount.x = test_case._has_directional_light ? 1.0f : 0.0f;
        scene_data._DirectionalLights[0]._LightParam0 = kAngularRadiusDegrees;
        scene_data._DeltaTime = Vector4f(1.0f, 1.0f, 1.0f, 1.0f);

        CBufferPerCameraData camera_data{};
        camera_data._MatrixVP_NoJitter = camera.GetViewProjNoJitter();
        camera_data._ScreenParams = Vector4f(1.0f / kDepthWidth, 1.0f / kDepthHeight,
                                             static_cast<f32>(kDepthWidth), static_cast<f32>(kDepthHeight));

        if (test_case._sun_behind_camera)
            scene_data._MainlightWorldPosition = Vector3f(0.0f, 0.0f, 1.0f);
        else if (test_case._sun_offscreen)
            scene_data._MainlightWorldPosition = Vector3f(-1.0f, 0.0f, -0.01f);

        visibility_shader->SetFloat(Shader::PropertyID("_tan_half_fov_y"),
                                    std::tan(camera.VerticalFov() * Math::kDegToRad * 0.5f));
        visibility_shader->SetFloat(Shader::PropertyID("_depth_tex_width"), static_cast<f32>(kDepthWidth));
        visibility_shader->SetFloat(Shader::PropertyID("_depth_tex_height"), static_cast<f32>(kDepthHeight));
        visibility_shader->SetTexture(visibility_kernel, "_CameraDepthTexture", depth.get());
        visibility_shader->SetTexture(visibility_kernel, "_SunVisibility", visibility);

        readback_shader->SetTexture(readback_kernel, "_Visibility", visibility);
        readback_shader->SetTexture(readback_kernel, "_Depth", depth.get());
        readback_shader->SetBuffer(readback_kernel, "_Result", result);

        auto command = CommandBufferPool::Get(test_case._name);
        command->SetGlobalBuffer(RenderConstants::kCBufNamePerScene, &scene_data, sizeof(scene_data));
        command->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &camera_data, sizeof(camera_data));
        command->Dispatch(visibility_shader, visibility_kernel, 1u, 1u, 1u);
        command->Dispatch(readback_shader, readback_kernel, 1u, 1u, 1u);
        GraphicsContext::Get().ExecuteCommandBufferSync(command);
        GraphicsContext::Get().WaitForGpu();
        CommandBufferPool::Release(command);

        VisibilityResult values{};
        GraphicsContext::Get().ReadBack(result, reinterpret_cast<u8 *>(&values), sizeof(values));
        return values;
    }

    class SunVisibilityApplication final : public Application
    {
    };
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2) return 2;
    const auto directory = std::filesystem::absolute(argv[1]);
    std::filesystem::create_directories(directory);
    const auto project = directory / L"SunVisibility.ailuproject";
    const auto config = directory / L"EngineConfig.json";
    if (std::filesystem::exists(project) || std::filesystem::exists(config)) return 2;
    std::filesystem::current_path(directory);
    std::ofstream(project) << R"({"_file_version":1,"_project_name":"Sun Visibility GPU Smoke","_project_guid":"6cfe5140-1c90-4c9d-a91b-5ab105c3b906"})";
    std::ofstream(config) << R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false,"_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})";
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    LogMgr::Init();
    InstallCrashHandler();
    Application::SetEngineConfigPath(config.wstring());

    SunVisibilityApplication app;
    ApplicationInitContext init;
    init._project_file_path = project.wstring();
    init._enable_audio = false;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    const auto root = std::filesystem::path(Application::GetAiluRoot());
    std::filesystem::create_directories(directory / L"Engine/Inc/Render");
    std::filesystem::copy_file(root / L"Engine/Inc/Render/ShaderInterop.h", directory / L"Engine/Inc/Render/ShaderInterop.h");
    std::filesystem::copy(root / L"Engine/Res", directory / L"Engine/Res", std::filesystem::copy_options::recursive);
    init._runtime_engine_root = (directory / L"Engine/Res").wstring();
    ApplicationDesc window;
    window._window_width = window._gameview_width = 64u;
    window._window_height = window._gameview_height = 64u;
    if (app.Initialize(window, init) != 0) return 3;
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    app.SetMultiThreadRendering(false);

    int result_code = 0;
    try
    {
        auto visibility_shader = ComputeShader::Create((root / L"Engine/Res/Shaders/hlsl/Compute/sun_visibility.hlsl").wstring());
        auto readback_shader = ComputeShader::Create((std::filesystem::path(__FILE__).parent_path() / L"SunVisibilityReadback.hlsl").wstring());
        Require(visibility_shader != nullptr && visibility_shader->Compile(EShaderCompilePolicy::kForceCompile),
                "production SunVisibility kernel must compile");
        Require(readback_shader != nullptr && readback_shader->Compile(EShaderCompilePolicy::kForceCompile),
                "visibility readback kernel must compile");
        const auto visibility_kernel = visibility_shader->FindKernel("SunVisibility");
        const auto readback_kernel = readback_shader->FindKernel("ReadVisibility");
        Require(visibility_kernel != kInvalidComputeShaderKernelId && readback_kernel != kInvalidComputeShaderKernelId,
                "both compute kernels must resolve");

        auto visibility = Texture2D::Create(1u, 1u, ETextureFormat::kR32Float, false, true);
        Require(visibility != nullptr, "visibility texture must be created");
        visibility->ApplySync();

        BufferDesc result_desc;
        result_desc._size = sizeof(VisibilityResult);
        result_desc._element_num = 3u;
        result_desc._element_size = sizeof(f32);
        result_desc._target = kStructured;
        result_desc._is_random_write = result_desc._is_create_uav = result_desc._is_create_srv = true;
        auto result = GPUBuffer::CreateSync(result_desc, "SunVisibilityReadback");
        Require(result != nullptr, "readback buffer must be created");

        Camera camera(1.0f, 0.1f, 1000.0f);
        camera.Position(Vector3f::kZero);
        camera.OutputSize(kDepthWidth, kDepthHeight);
        camera.LookTo(Vector3f::kForward, Vector3f::kUp);
        camera.RecalculateMatrix(true);

        const VisibilityCase cases[]{
            {"empty_depth", EOcclusionPattern::kNone, false, false, true, 0.98f, 1.01f},
            {"fully_occluded", EOcclusionPattern::kFull, false, false, true, 0.0f, 0.02f},
            {"half_occluded", EOcclusionPattern::kHalf, false, false, true, 0.30f, 0.70f},
            {"no_directional_light", EOcclusionPattern::kNone, false, false, false, 0.0f, 0.02f},
            {"sun_behind_camera", EOcclusionPattern::kNone, true, false, true, 0.0f, 0.02f},
            {"sun_offscreen", EOcclusionPattern::kNone, false, true, true, 0.0f, 0.02f}};

        std::ofstream report(directory / L"results.csv");
        report << "case,visibility,depth_top_left,depth_bottom_right,min,max,status\n";
        u32 failures = 0u;
        for (const auto &test_case : cases)
        {
            const VisibilityResult values = RunCase(visibility_shader.get(), visibility_kernel, readback_shader.get(), readback_kernel,
                                                    visibility.get(), result.get(), test_case, camera);
            const bool passed = std::isfinite(values._visibility) && values._visibility >= test_case._minimum &&
                                values._visibility <= test_case._maximum;
            report << test_case._name << ',' << values._visibility << ',' << values._depth_top_left << ','
                   << values._depth_bottom_right << ',' << test_case._minimum << ',' << test_case._maximum << ','
                   << (passed ? "PASS" : "FAIL") << '\n';
            std::cout << test_case._name << ": visibility=" << values._visibility << " depth=" << values._depth_top_left
                      << ',' << values._depth_bottom_right << (passed ? " PASS\n" : " FAIL\n");
            if (!passed) ++failures;
        }
        report << "summary," << (sizeof(cases) / sizeof(cases[0]) - failures) << '/' << (sizeof(cases) / sizeof(cases[0]))
               << ",,,,," << (failures == 0u ? "PASS" : "FAIL") << '\n';
        result_code = failures == 0u ? 0 : 1;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        std::ofstream(directory / L"error.txt") << error.what() << '\n';
        result_code = 1;
    }
    app.SetMultiThreadRendering(false);
    app.Finalize();
    std::ofstream(directory / L"exit_code.txt") << result_code << '\n';
    return result_code;
}
