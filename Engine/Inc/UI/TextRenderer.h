//
// Created by 22292 on 2024/10/24.
//
#ifndef __TEXTRENDERER_H__
#define __TEXTRENDERER_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "DrawerBlock.h"
#include "Render/Font.h"
#include <functional>

#undef DrawText
namespace Ailu
{
    namespace Render
    {
        class CommandBuffer;
        class RenderTexture;
    }
    namespace UI
    {
        enum class EUIFontRole : u32;
        using Render::Font;
        using Render::RenderTexture;
        struct TextWrapResult
        {
            String _text;
            Vector<u32> _source_offsets;
            bool _truncated = false;
        };
        class AILU_API TextRenderer
        {
        public:
            inline static u16 kMaxCharacters = 1024u;
            static Render::TextLayoutResult BuildLayout(const String &text, Vector2f pos, f32 font_size = 14u,
                                                        Font *font = nullptr, Vector2f scale = Vector2f::kOne,
                                                        f32 pixel_ratio = -1.0f);
            static Vector2f CalculateTextSize(const String &text, f32 font_size = 14u, Font *font = nullptr,
                                              Vector2f scale = Vector2f::kOne, f32 pixel_ratio = -1.0f);
            static Vector4f CalculateTextVisualBounds(const String &text, f32 font_size = 14u, Font *font = nullptr,
                                                      Vector2f scale = Vector2f::kOne, f32 pixel_ratio = -1.0f);
            // max_lines=0 is unlimited; truncated results map only the consumed source prefix.
            static TextWrapResult WrapTextToWidthResult(const String &text, f32 width,
                                                        const std::function<f32(const String &)> &measure, u32 max_lines = 0u);
            static String WrapTextToWidth(const String &text, f32 width, const std::function<f32(const String &)> &measure);
            // Scoped host scale for direct-draw calls that have no owning widget argument.
            static void SetCurrentPixelRatio(f32 ratio) { s_current_pixel_ratio = ratio > 0.0f ? ratio : 1.0f; }
            static f32 CurrentPixelRatio() { return s_current_pixel_ratio; }
            static Vector4f CalculateTextVisualBounds(const Render::TextLayoutResult &layout);
        public:
            static Font *GetDefaultFont();
            static Font *GetFont(EUIFontRole role);
            static u64 FontRevision();
            TextRenderer();
            void Initialize();
            ~TextRenderer();
            /// <summary>
            /// 独立绘制，用于简单gui
            /// </summary>
            void DrawText(const String &text, Vector2f pos, f32 font_size, Vector2f scale, Color color, Font *font = nullptr);
            /// <summary>
            /// 外部传入drawerblock，用于UI系统中批量绘制
            /// </summary>
            void DrawText(const String &text, Vector2f pos, f32 font_size, Vector2f scale, Color color, Font *font,DrawerBlock* block);
            void DrawText(const String &text, Vector2f pos, f32 font_size, Vector2f scale, Color color,Matrix4x4f matrix, Font *font,DrawerBlock* block);
            void DrawTextLayout(const Render::TextLayoutResult &layout, Vector2f pos, f32 font_size, Vector2f scale, Color color, Font *font, DrawerBlock *block);
            void DrawTextLayout(const Render::TextLayoutResult &layout, Vector2f pos, f32 font_size, Vector2f scale, Color color, Matrix4x4f matrix, Font *font, DrawerBlock *block);

            void Render(RenderTexture *target, Render::CommandBuffer *cmd);
            void Render(RenderTexture *target, Render::CommandBuffer *cmd, DrawerBlock *b);
            //适用于外部设置好目标和矩阵
            void Render(Render::CommandBuffer *cmd);
            bool _is_draw_debug_line = true;
        private:
            void AppendText(const String &text, Vector2f pos,Matrix4x4f matrix, f32 font_size, Vector2f scale, Color color, Vector2f padding,Font *font, DrawerBlock *block);
            void AppendTextLayout(const Render::TextLayoutResult &layout, Vector2f pos, Matrix4x4f matrix, Color color, Font *font, DrawerBlock *block);
        private:
            inline static Font* s_default_font;
            inline static f32 s_current_pixel_ratio = 1.0f;
            Ref<Render::Material> _bitmap_mat,_msdf_mat;
            DrawerBlock *_default_block = nullptr;
        };
    }// namespace UI
}// namespace Ailu::Render
#endif//__TEXTRENDERER_H__
