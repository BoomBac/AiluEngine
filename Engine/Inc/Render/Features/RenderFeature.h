#pragma once
#ifndef __RENDER_PASS__
#define __RENDER_PASS__
#include "Framework/Common/NonCopyable.h"
#include "Objects/Object.h"
#include "Render/RenderGraph/RenderGraphFwd.h"
#include <atomic>
#include "generated/RenderFeature.gen.h"
namespace Ailu
{
    namespace Render
    {
        class GraphicsContext;
        struct RenderingData;
        class Material;
        class Mesh;
        class Texture;
        class Texture2D;
        class Texture3D;
        class RenderTexture;
        class Shader;
        class ComputeShader;
        class VertexBuffer;
        class IndexBuffer;
        class ConstantBuffer;
    }
}

namespace Ailu
{
    namespace Render
    {
        AENUM()
        enum class ERenderPassEvent : u16
        {
            KBeforeRender = 0,
            kBeforeShaodwMap = 50,
            kAfterShadowMap = 100,
            kBeforeGbuffer = 150,
            kAfterGbuffer = 200,
            kBeforeDeferedLighting = 250,
            kAfterDeferedLighting = 300,
            kBeforeSkybox = 350,
            kAfterSkybox = 400,
            kBeforeTransparent = 450,
            kAfterMotionVector = 455,
            kBeforeSprite = 460,
            kAfterSprite = 490,
            kAfterTransparent = 500,
            kBeforePostprocess = 550,
            kAfterPostprocess = 600,
            kAfterRender = 650
        };
        class AILU_API IRenderPass
        {
        public:
            virtual ~IRenderPass() = default;
            /// <summary>
            /// 执行RenderGraph setup工作，声明输入输出
            /// </summary>
            /// <param name="graph"></param>
            virtual void OnRecordRenderGraph(RDG::RenderGraph& graph, RenderingData& rendering_data) = 0;
            virtual void Execute(GraphicsContext *context, RenderingData &rendering_data) = 0;
            virtual void BeginPass(GraphicsContext *context) = 0;
            virtual void EndPass(GraphicsContext *context) = 0;
            virtual const String &GetName() const = 0;
            virtual const bool IsActive() const = 0;
            virtual const void SetActive(bool is_active) = 0;
        };
        ACLASS()
        class AILU_API RenderPass : public Object, public IRenderPass, public NonCopyable
        {
            GENERATED_BODY();
        public:
            RenderPass() : Object(), _is_active(true) {};
            RenderPass(const String &name) : Object(name), _is_active(true) {};
            virtual void OnRecordRenderGraph(RDG::RenderGraph& graph, RenderingData& rendering_data) override {};
            virtual void Execute(GraphicsContext *context, RenderingData &rendering_data) override {};
            virtual void BeginPass(GraphicsContext *context) override {};
            virtual void EndPass(GraphicsContext *context) override
            {

            };
            virtual const String &GetName() const final { return _name; };
            virtual const bool IsActive() const final { return _is_active; };
            virtual const void SetActive(bool is_active) final { _is_active = is_active; };
            ERenderPassEvent _event = ERenderPassEvent::KBeforeRender;
            bool operator<(const RenderPass &other) const { return _event < other._event; }

        protected:
            bool _is_active;
        };

        class Renderer;
        enum class ERenderFeatureOverride : u8
        {
            kDefault,
            kDisabled,
            kEnabled
        };

        class AILU_API RenderFeature : public Object, public NonCopyable
        {
        public:
            RenderFeature(const String &name) : Object(name) {};
            ~RenderFeature() {};
            virtual void AddRenderPasses(Renderer &renderer, const RenderingData & rendering_data) {};
            bool IsActive(bool default_active = true) const
            {
                const auto value = ActiveOverride();
                return value == ERenderFeatureOverride::kDefault ? default_active : value == ERenderFeatureOverride::kEnabled;
            }
            virtual void SetActive(bool is_active)
            {
                _active_override.store(is_active ? ERenderFeatureOverride::kEnabled : ERenderFeatureOverride::kDisabled);
            }
            void ClearActiveOverride() { _active_override.store(ERenderFeatureOverride::kDefault); }
            ERenderFeatureOverride ActiveOverride() const { return _active_override.load(); }

        private:
            std::atomic<ERenderFeatureOverride> _active_override{ERenderFeatureOverride::kDefault};
        };
    }
}// namespace Ailu

#endif// !RENDER_PASS__
