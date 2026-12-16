#include "Render/Shader.h"
#include "Render/ShaderBindingLayout.h"
#pragma once

#include "Render/FrameResource.h"
#include "Render/Material.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace Ailu::Tests
{
    inline void RunMaterialCaptureValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        const auto check = [](bool valid, const char *message)
        {
            if (!valid) throw std::runtime_error(message);
        };
        const auto path = directory / "MaterialCapture.hlsl";
        std::ofstream(path) << "//info begin\n//pass begin::\n//name: Capture\n//vert: FullscreenVSMain\n//pixel: PSMain\n"
            "//Cull: Back\n//ZTest: Always\n//ZWrite: Off\n//pass end::\n//info end\n"
            "#include \"Engine/Res/Shaders/hlsl/fullscreen_quad.hlsli\"\n"
            "Texture2D<float4> _CaptureTexture : register(t0);\n"
            "float4 PSMain(FullScreenPSInput input):SV_TARGET{return _CaptureTexture.Load(int3(0,0,0));}\n";
        auto shader = Shader::Create(path.wstring());
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Material capture shader compile");
        const auto *layout = shader->GetBindingLayout(0u, 0u);
        const auto property = Shader::PropertyID("_CaptureTexture");
        const auto *declaration = layout != nullptr ? layout->Find(property) : nullptr;
        check(declaration != nullptr, "Material capture texture reflection");
        Material material(shader.get(), "Material capture regression");
        ShaderGlobalResourceSnapshot globals;
        globals._resources.emplace(property, GlobalResourceBinding{Texture::s_p_default_white});
        globals._layout_version = globals._binding_version = 1u;
        auto &frames = FrameResourceManager::Get();
        auto *allocator = frames.GetActiveFrameAllocator();
        check(allocator != nullptr, "Material capture requires an active frame allocator");
        Vector<Material::ResolvedCommandBinding> overrides(2u);
        for (auto &binding : overrides)
        {
            binding._property_id = property;
            binding._bind_slot = declaration->_bind_slot;
            binding._layout_type = static_cast<i32>(declaration->_resource_type);
            binding._is_ok = true;
            binding._binding._resource_type = EBindResDescType::kTexture2D;
        }
        overrides[0]._binding._resource = Texture::s_p_default_black;
        overrides[1]._binding._resource = Texture::s_p_default_normal;
        const auto capture = [&](const Vector<Material::ResolvedCommandBinding> *commands)
        {
            return material.CaptureDrawState(0u, frames.GetActiveFrameSlot(), 1u, *allocator, globals, commands);
        };
        const auto first = capture(&overrides);
        const auto next = capture(nullptr);
        check(first._is_ready && first._bindings._entry_count == 1u, "Texture-only pass captures without a material CBV");
        check(first._bindings._entries[0]._resource == Texture::s_p_default_normal->Handle(), "Last command override wins");
        check(first._bindings._entries[0]._priority == PipelineResource::kPriorityCmd, "Command priority is preserved");
        check(next._bindings._entry_count == 1u && next._bindings._entries[0]._resource == Texture::s_p_default_white->Handle(),
              "Command overrides do not leak into the next draw");
        material.SetTexture("_CaptureTexture", Texture::s_p_default_black);
        const auto local = capture(&overrides);
        check(local._bindings._entries[0]._resource == Texture::s_p_default_black->Handle() &&
              local._bindings._entries[0]._priority == PipelineResource::kPriorityLocal, "Local material binding keeps priority over commands");
        check(first._bindings._entries[0]._resource == Texture::s_p_default_normal->Handle() &&
              next._bindings._entries[0]._resource == Texture::s_p_default_white->Handle(), "Earlier snapshots remain immutable after cache mutation");
        overrides[0]._bind_slot = 32;
        bool rejected = false;
        try { capture(&overrides); } catch (const std::invalid_argument &) { rejected = true; }
        check(rejected, "Out-of-range command slots still reject before indexing");

        std::ofstream(directory / "material-capture-validation.json") <<
            "{\"override_precedence\":true,\"snapshot_isolation\":true,\"texture_only_pass\":true,\"passed\":true}\n";
    }
}
