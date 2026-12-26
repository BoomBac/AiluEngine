//
// Created by 22292 on 2024/10/29.
//

#ifndef AILU_UIRENDERER_H
#define AILU_UIRENDERER_H
#include "Assets/AssetRef.h"
#include "Framework/Core/Delegate.h"
#include "Framework/Math/Transform2D.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Array.h"
#include "Render/TextureTypes.h"
#include "Render/CoreType.h"
#include "Render/FrameResourceConstants.h"
#include "Style/UIStyleBasic.h"
#include "Style/UIStyles.h"
#include <functional>
#include <utility>

#undef DrawText

namespace Ailu
{
    class Window;
    namespace Render
    {
        class Texture;
        class RenderTexture;
        class Material;
        class VertexBuffer;
        class IndexBuffer;
        class ConstantBuffer;
        class CommandBuffer;
        class ComputeShader;
        struct Font;
        struct TextLayoutResult;
    }

    using Render::RTHandle;
    using Render::RenderTexture;
    using Render::Material;
    using Render::VertexBuffer;
    using Render::IndexBuffer;
    using Render::ConstantBuffer;
    using Render::CommandBuffer;

    namespace UI
    {
        class Widget;
        class UIElement;
        class TextRenderer;
        struct DrawerBlock;

        struct ImageDrawOptions
        {
            Matrix4x4f _transform = Matrix4x4f::Identity();// 可选的世界变换
            Vector4f _uv_rect = {0.f, 0.f, 1.f, 1.f};     // UV 坐标（左上 + 宽高，归一化）
            Color _tint = Colors::kWhite;                 // 颜色混合
            f32 _depth = 0.0f;                            // Z 深度排序
            Vector2f _size_override = {0.f, 0.f};         // 手动指定绘制大小（默认取纹理大小）
            Vector4f _corner_radius = Vector4f::kZero;
        };

        enum class EWidgetTextureCacheStatus : u8 { kGeometry, kRepaint, kHit };

        struct UIWidgetDrawStats
        {
            String _widget_name;
            u64 _draw_node_count = 0u;
        };

        struct UIRenderStats
        {
            u64 _ui_animation_active_count = 0u;
            u64 _ui_animation_evaluated_count = 0u;
            u64 _ui_animation_sample_count = 0u;
            u64 _ui_animation_widget_wake_count = 0u;
            f64 _ui_animation_tick_time = 0.0;
            u64 _ui_widget_update_executed_count = 0u;
            u64 _ui_widget_update_skipped_count = 0u;
            u64 _ui_texture_cache_hit_count = 0u;
            u64 _ui_texture_cache_miss_count = 0u;
            u64 _ui_texture_cache_dirty_count = 0u;
            u64 _ui_texture_cache_composite_draw_count = 0u;
            u64 _ui_texture_cache_resident_bytes = 0u;
            f32 _ui_texture_cache_repaint_time = 0.0f;
            u64 _ui_element_visit_count = 0u;
            u64 _ui_render_impl_count = 0u;
            u64 _ui_layout_count = 0u;
            u64 _ui_text_layout_count = 0u;
            u64 _ui_generated_vertex_count = 0u;
            u64 _ui_generated_index_count = 0u;
            u64 _ui_uploaded_bytes = 0u;
            u64 _ui_draw_node_count = 0u;
            u64 _ui_draw_call_count = 0u;
            u64 _ui_cache_hit_count = 0u;
            u64 _ui_cache_miss_count = 0u;
            f32 _ui_paint_build_time = 0.0f;
            f32 _ui_gpu_upload_time = 0.0f;
            f32 _ui_submit_time = 0.0f;
        };

        class AILU_API UIRenderer
        {
        public:
            static constexpr f32 kWindowShadowSpread = 16.0f;
            static constexpr f32 kWindowShadowOpacity = 0.26f;
            class AILU_API OpacityScope
            {
            public:
                OpacityScope(UIRenderer *renderer, f32 local_opacity);
                ~OpacityScope();
                OpacityScope(const OpacityScope &) = delete;
                OpacityScope &operator=(const OpacityScope &) = delete;
            private:
                UIRenderer *_renderer = nullptr;
                f32 _previous_opacity = 1.0f;
            };
            static void Init();
            static void Shutdown();
            static UIRenderer* Get();
            
        public:
            UIRenderer();
            ~UIRenderer();
            void Prepare();
            void PrepareFrontend();
            // Main-thread subscribers run after the fenced slot is acquired and before widgets consume frontend resources.
            Delegate<>::EventView FrontendUpdate() { return _frontend_update.GetEventView(); }
            void Record(CommandBuffer *cmd, RenderTexture *scene_color = nullptr, RenderTexture *scene_target = nullptr);
            // Submit only the listed widgets into their own bound output target. Used by the game HUD pass,
            // which owns its own command buffer and must not be mixed with the editor overlay pass.
            void RecordWidgets(CommandBuffer *cmd, const Vector<Widget *> &widgets);
            void Render(CommandBuffer* cmd);
            using OverlayDrawCallback = std::function<void()>;
            void SetOverlayDrawCallback(OverlayDrawCallback callback) { _overlay_draw_callback = std::move(callback); }
            void DrawQuad(Vector4f rect, const UIBrush& brush, f32 depth = 0.0f);
            void DrawQuad(Vector4f rect, const UIBrush& brush, Vector4f corner_radius, f32 depth = 0.0f);
            void DrawQuad(Vector4f rect, Matrix4x4f matrix, const UIBrush& brush, f32 depth = 0.0f);
            void DrawQuad(Vector4f rect, Matrix4x4f matrix, const UIBrush& brush, Vector4f corner_radius, f32 depth = 0.0f);
            void DrawWindowQuad(Window *window, Vector4f rect, const UIBrush &brush, f32 depth = 0.0f);
            void DrawWindowQuad(Window *window, Vector4f rect, const UIBrush &brush, Vector4f corner_radius, f32 depth = 0.0f);
            void DrawWindowShadow(Window *window, Vector4f rect, Color color, Vector4f corner_radius);
            // Paint the shared floating-window shadow around a body rectangle in the current widget's draw order.
            void DrawShadow(Vector4f rect, Matrix4x4f matrix, Vector4f corner_radius);
            // Affects subsequent window overlay draws. Restore identity before drawing other overlays.
            void SetWindowDrawTransform(const Matrix4x4f &transform);
            // Replay current prepared geometry into a clipped, uniformly scaled preview. Call during the overlay callback.
            bool DrawWindowWidgetPreview(Window *window, const Widget *widget, Vector4f destination);
            void DrawWindowText(Window *window, const String &text, Vector2f pos, f32 font_size = 14u, Color color = Colors::kWhite,
                                Vector2f scale = Vector2f::kOne, Render::Font *font = nullptr);
            void DrawVisual(Vector4f rect, Matrix4x4f matrix, const UIControlVisual &visual,
                            const UIElement *element = nullptr);
            UIBrush ResolveBackdropBrush(const UIElement *element, const UIBrush &brush) const;
            void DrawText(const String &text, Vector2f pos, f32 font_size = 14u, Color color = Colors::kWhite,Vector2f scale = Vector2f::kOne, Render::Font *font = nullptr);
            void DrawText(const String &text, Vector2f pos, Matrix4x4f matrix,f32 font_size = 14u, Color color = Colors::kWhite,Vector2f scale = Vector2f::kOne, Render::Font *font = nullptr);
            void DrawTextLayout(const Render::TextLayoutResult &layout, Vector2f pos, Matrix4x4f matrix, f32 font_size = 14u, Color color = Colors::kWhite, Vector2f scale = Vector2f::kOne, Render::Font *font = nullptr);
            void DrawImage(Render::Texture *texture, Vector4f rect, const ImageDrawOptions &opts = {},
                           Render::Material *material = nullptr);
            void DrawLine(Vector2f a, Vector2f b, f32 thickness = 1.0f, Color color = Colors::kWhite, f32 depth = 0.0f);
            void DrawLine(Vector2f a, Vector2f b, Matrix4x4f matrix,f32 thickness = 1.0f, Color color = Colors::kWhite, f32 depth = 0.0f);
            void DrawBezier(Vector2f start, Vector2f start_tangent, Vector2f end_tangent, Vector2f end,
                            f32 thickness = 1.0f, Color color = Colors::kWhite, f32 depth = 0.0f, u32 segments = 24u);
            void DrawBox(Vector2f pos, Vector2f size, f32 thickness = 1.0f, Color color = Colors::kWhite, f32 depth = 0.0f);
            void DrawBox(Vector2f pos, Vector2f size, Matrix4x4f matrix, f32 thickness = 1.0f, Color color = Colors::kWhite, f32 depth = 0.0f);
            void DrawBorder(Vector4f rect, Matrix4x4f matrix, Vector4f thickness, Vector4f corner_radius,
                           Color color = Colors::kWhite, f32 depth = 0.0f);
            void PushScissor(Vector4f scissor);
            void PopScissor();
            Vector2f CalculateTextSize(const String &text, u16 font_size = 14u, Vector2f scale = Vector2f::kOne,
                                       Render::Font *font = nullptr);
            f32 CurrentContentScale() const { return _current_content_scale; }
            //统一走这个接口方便设置裁切矩形
            void AppendNode(DrawerBlock *block, u32 vert_num, u32 index_num, Render::Material *mat, Render::Texture *tex = nullptr,
                            f32 msdf_px_range = 0.0f, bool is_backdrop_blur = false);
            void ResetFrameStats() { _stats = {}; }
            UIRenderStats &MutableStats() { return _stats; }
            const UIRenderStats &GetFrameStats() const { return _stats; }
            // Read the latest Prepare result; intended for main-thread diagnostics.
            EWidgetTextureCacheStatus GetWidgetTextureCacheStatus(const Widget *widget) const;
            const Vector<UIWidgetDrawStats> &GetWidgetDrawStats() const { return _widget_draw_stats; }
            // Main-thread diagnostics only; pointers remain owned by this renderer and are invalidated by Prepare.
            Vector<const DrawerBlock *> GetPreparedWidgetBlocks(const Widget *widget) const;
        private:
            void SetCurrentContentScale(f32 scale);
            void DrawDebugPannel();
            Vector<struct DrawerBlock *> &FrameBlocks() {return _drawer_blocks[_frame_index];};
            struct WidgetDrawerBlocks;
            struct WidgetSubmitEntry
            {
                Widget *_widget = nullptr;
                RenderTexture *_color = nullptr;
                RenderTexture *_depth = nullptr;
                bool _use_texture_cache = false;
                bool _use_cache_materials = false;
                bool _texture_cache_needs_repaint = false;
                Vector2f _texture_cache_origin = Vector2f::kZero;
                Ref<RenderTexture> _texture_cache;
                DrawerBlock *_texture_cache_quad = nullptr;
                struct WidgetDrawerBlocks *_texture_cache_state = nullptr;
            };
            WidgetDrawerBlocks *GetWidgetBlockEntry(Widget *widget);
            void ReleaseTextureCacheQuad(WidgetDrawerBlocks &entry, u16 frame_slot);
            void ReleaseTextureCacheQuads(WidgetDrawerBlocks &entry);
            Vector<DrawerBlock *> &GetWidgetCpuBlocks(Widget *widget);
            Vector<DrawerBlock *> &GetWidgetFrameBlocks(Widget *widget);
            void SyncWidgetFrameBlocks(Widget *widget);
            DrawerBlock *GetAvailableBlock(u32 vert_num,u32 index_num);
            DrawerBlock *GetAvailableWindowBlock(Window *window, u32 vert_num, u32 index_num, Render::Material *material = nullptr);
            void DrawDirtyStateOverlay(UIElement *root);
            void DrawDirtyStateOverlayRecursive(UIElement *element, DrawerBlock *block);
            void AppendQuadToBlock(DrawerBlock *block, Vector4f rect, Matrix4x4f matrix, const UIBrush &brush,
                                   Vector4f corner_radius, f32 depth, Render::Material *material = nullptr,
                                   Vector4f border_thickness = Vector4f::kZero);
            Render::Texture *GetOrCreateBackdropBlurTexture(Render::Texture *source, CommandBuffer *cmd);
            void SubmitPopupBackdrop(Widget *widget, CommandBuffer *cmd, RenderTexture *color, RenderTexture *depth);
            void SubmitBlock(DrawerBlock *block, CommandBuffer *cmd, RenderTexture *color, RenderTexture *depth = nullptr,
                             Vector2f origin = Vector2f::kZero, bool use_cache_materials = false,
                             Vector2f viewport_scale = Vector2f::kOne, Vector2f viewport_offset = Vector2f::kZero,
                             Vector4f viewport_clip_rect = Vector4f::kZero);
        private:
            Delegate<> _frontend_update;
            u64 _last_frontend_frame = ~u64(0);
            inline static const Matrix4x4f kIdentityMatrix = Matrix4x4f::Identity();
            u16 _frame_index = 0u;
            f32 _current_content_scale = 1.0f;
            f32 _current_opacity = 1.0f;
            Ref<ConstantBuffer> _obj_cb;
            Scope<TextRenderer> _text_renderer;
            Array<Vector<DrawerBlock *>, Render::FrameConstants::kFrameResourceSlotCount> _drawer_blocks;
            Array<HashMap<Window *, Vector<DrawerBlock *>>, Render::FrameConstants::kFrameResourceSlotCount>
                    _window_drawer_blocks;
            struct WidgetDrawerBlocks
            {
                Widget *_widget = nullptr;
                Vector<DrawerBlock *> _cpu_blocks = {};
                Array<Vector<DrawerBlock *>, Render::FrameConstants::kFrameResourceSlotCount> _blocks = {};
                Array<u64, Render::FrameConstants::kFrameResourceSlotCount> _gpu_revisions = {};
                u64 _build_revision = 0u;
                bool _cache_built = false;
                Array<DrawerBlock *, Render::FrameConstants::kFrameResourceSlotCount> _texture_cache_quads = {};
                Array<Vector4f, Render::FrameConstants::kFrameResourceSlotCount> _texture_cache_quad_rects = {};
                bool _texture_cache_valid = false;
                u64 _texture_cache_upload_revision = 0u;
            };
            Vector<WidgetDrawerBlocks> _widget_drawer_blocks;
            Vector<WidgetSubmitEntry> _submit_entries;
            HashMap<Window *, u32> _window_block_indices;
            Matrix4x4f _window_draw_transform = Matrix4x4f::Identity();
            u32 _window_draw_group = 0u;
            DrawerBlock *_text_block;
            Array<Vector<DrawerBlock *>, Render::FrameConstants::kFrameResourceSlotCount> _popup_backdrop_blocks;
            u32 _popup_backdrop_block_index = 0u;
            //暂时每个widget独立一个block,0保留为全局绘制
            u16 _cur_widget_index = 0u;
            u32 _cur_global_block_index = 0u;
            DrawerBlock *_cur_widget_block = nullptr;
            Vector<DrawerBlock *> *_cur_widget_blocks = nullptr;
            u32 _cur_widget_block_index = 0u;
            Ref<Material> _default_material;
            Ref<Material> _shadow_material;
            Ref<Material> _viewport_glass_material;
            Ref<Material> _texture_cache_composite_material;
            Ref<Material> _texture_cache_alpha_composite_material;
            Ref<Material> _texture_cache_ui_material;
            Ref<Material> _texture_cache_text_material;
            Ref<Material> _texture_cache_msdf_material;
            AssetRef<Render::ComputeShader> _backdrop_blur_cs;
            Render::ComputeShaderKernelId _backdrop_blur_x_kernel = Render::kInvalidComputeShaderKernelId;
            Render::ComputeShaderKernelId _backdrop_blur_y_kernel = Render::kInvalidComputeShaderKernelId;
            OverlayDrawCallback _overlay_draw_callback;
            Vector<RTHandle> _pending_backdrop_blur_release_handles;
            HashMap<Render::Texture *, Render::Texture *> _frame_backdrop_blur_cache;
            bool _cache_build_pending_resource = false;
            HashMap<u64, u32> _on_sort_order_changed_handle_map;
            Vector<Rect> _scissor_stack;//stack一直报错？
            UIRenderStats _stats;
            Vector<UIWidgetDrawStats> _widget_draw_stats;
        };

    }// namespace UI
}// namespace Aliu

#endif//AILU_UIRENDERER_H
