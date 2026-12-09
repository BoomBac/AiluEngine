#include "Framework/Common/Application.h"
#include "Framework/Common/EngineRuntime.h"
#include "Render/RenderDefaults.h"
#include "Render/AssetPreviewMaterial.h"

#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Shader.h"

namespace Ailu::Editor
{
    Ref<Render::Material> CreatePerObjectPreviewMaterial(Render::Material *source_material)
    {
        if (source_material == nullptr)
            return nullptr;

        auto preview_material = source_material->CreateInstance();
        if (preview_material == nullptr)
            return nullptr;

        //标准 Lit 切到 forwardlit；自定义 shader 保留原 shader，并使用其提供的 per-object 预览变体。
        const auto forward_lit_shader = AssetSystem::Get().GetHandle<Render::Shader>("Shaders/hlsl/forwardlit.alasset").ResolveMutableSnapshot();
        if (!source_material->IsStandardLit() && source_material->GetShader() != forward_lit_shader.get())
        {
            const auto *shader = source_material->GetShader();
            if (shader != nullptr && shader->PassCount() > 0 && shader->IsKeywordValid(0, kPerObjectCBKeyword))
                preview_material->EnableKeyword(kPerObjectCBKeyword);
            return preview_material;
        }
        if (forward_lit_shader == nullptr)
        {
            LOG_ERROR("ForwardLit shader is unavailable for preview material!");
            return nullptr;
        }

        preview_material->SetActiveShader(forward_lit_shader.get());
        preview_material->EnableKeyword(kPerObjectCBKeyword);
        preview_material->SetCullMode(source_material->GetCullMode());
        return preview_material;
    }

    u16 GetPerObjectPreviewPass(Render::Material *preview_material)
    {
        if (preview_material == nullptr || preview_material->SurfaceType() == Render::ESurfaceType::kTransparent)
            return 0u;
        auto *shader = preview_material->GetActiveShader();
        const i16 preview_pass = shader != nullptr ? shader->FindPass("forward_standard_lit_preview") : -1;
        return preview_pass >= 0 ? static_cast<u16>(preview_pass) : 0u;
    }

    Ref<Render::Material> CreatePerObjectPreviewWireframeMaterial()
    {
        auto source_material = Application::Get().GetRenderDefaults()->WireframeMaterial().get();
        if (source_material == nullptr)
        {
            LOG_ERROR("Wireframe material is unavailable for preview material!");
            return nullptr;
        }

        //场景绘制走 scene primitive 缓冲，预览只提供 per-object cbuffer，需切到对应变体
        auto preview_material = source_material->CreateInstance();
        if (preview_material == nullptr)
            return nullptr;

        preview_material->EnableKeyword(kPerObjectCBKeyword);
        return preview_material;
    }
}
