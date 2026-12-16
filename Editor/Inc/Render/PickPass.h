#pragma once
#ifndef __PICK_PASS__
#define __PICK_PASS__
#include "Render/CoreType.h"
#include <functional>
#include <utility>
#include "Assets/AssetRef.h"
#include "Render/BillboardMaterials.h"
#include <Render/Features/RenderFeature.h>
#include <Render/2D/SpriteBatcher.h>
#include <Render/2D/SpriteRenderData.h>
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Scene/Components/LightComponents.h"

namespace Ailu
{
    namespace SceneManagement
    {
        class Scene;
    }

    namespace Render
    {
        class Camera;
        class CommandBuffer;
        class ComputeShader;
        class GPUBuffer;
        class Material;
        class RenderTexture;

        class PickPass : public Render::RenderPass
        {
        public:
            PickPass();
            ~PickPass();
            void Setup(RenderTexture *pick_buf, RenderTexture *pick_buf_depth);
            void SetBillboardMaterials(BillboardMaterials materials) { _billboard_materials = std::move(materials); }
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;

        private:
            void DrawLightGizmo(const ECS::TransformComponent& transf, const ECS::LightComponent& comp);
            void CollectSprites(const SceneManagement::Scene &scene, const Camera &camera, bool selected_only);
            void RecordSpritePick(CommandBuffer *cmd, const RenderPassContext &rendering_data);
            void RecordSpriteSelection(CommandBuffer *cmd, const RenderPassContext &rendering_data);

        private:
            BillboardMaterials _billboard_materials;
            Scope<Material> _pick_gen;
            Scope<Material> _select_gen;
            Scope<Material> _sprite_pick_gen;
            Scope<Material> _sprite_select_gen;
            Scope<Material> _editor_outline;
            Scope<Render::SpriteBatcher> _sprite_batcher;
            Vector<Render::SpriteRenderData> _sprite_render_data;
            RenderTexture *_color;
            RenderTexture *_depth;
            RDG::RGHandle _color_handle;
            RDG::RGHandle _depth_handle;
        };
        class PickFeature : public RenderFeature
        {
        public:
            PickFeature();
            ~PickFeature();
            bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
            void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                 const ResolvedRenderViewConfig &view_config) final;
            /// @brief 通过读回来的uint值，前24位为entity index，后8位为submesh id
            /// @param x 
            /// @param y 
            /// @param on_value_get 
            /// Completion runs on the main thread and resolves entity indices only in the rendered scene.
            void GetPickID(u16 x, u16 y, std::function<void(ECS::Entity,u32)> on_value_get) const;

        private:
            PickPass _pick;
            u32 _pick_id = 0u;
            ObjectId _pick_scene_id = kInvalidObjectId;
            std::shared_ptr<const HashMap<u32, ECS::Entity>> _pick_entities;
            Ref<RenderTexture> _pick_buf = nullptr;
            Ref<RenderTexture> _pick_buf_depth = nullptr;
            AssetRef<ComputeShader> _read_pickbuf;
            ComputeShaderKernelId _read_pickbuf_kernel = kInvalidComputeShaderKernelId;
            Ref<GPUBuffer> _readback_buf;
            Vector4f _params;
        };
    }
}// namespace Ailu

#endif// !PICK_PASS__
