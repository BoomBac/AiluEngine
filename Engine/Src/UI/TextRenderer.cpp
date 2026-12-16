#include "Framework/Common/Log.h"
#include "Render/Shader.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineRuntime.h"
#include "Render/RenderDefaults.h"
//
// Created by 22292 on 2024/10/24.
//
#include "UI/TextRenderer.h"
#include "Render/Font.h"
#include "Render/Texture.h"
#include "Render/FontRasterCache.h"
#include "UI/UIRenderer.h"
#include "UI/UIFramework.h"
#include "UI/FontAtlasCache.h"
#include "Render/CommandBuffer.h"
#include "Render/Gizmo.h"
#include "Render/Material.h"
#include "Render/ShaderInterop.h"
#include <Framework/Common/Profiler.h>
#include <Framework/Common/AssetSystem.h>
#include <Framework/Common/Allocator.hpp>
#include <limits>
#include <map>
#include <vector>

namespace Ailu
{
    namespace UI
    {
        using Render::Material;

        namespace
        {
            bool IsUtf8Continuation(u8 value) { return (value & 0xc0u) == 0x80u; }

            size_t Utf8CodepointSize(const String &text, size_t offset)
            {
                const auto first = static_cast<u8>(text[offset]);
                if (first < 0x80u) return 1u;
                const size_t available = text.size() - offset;
                if (first >= 0xc2u && first <= 0xdfu && available >= 2u && IsUtf8Continuation(static_cast<u8>(text[offset + 1u])))
                    return 2u;
                if (first >= 0xe0u && first <= 0xefu && available >= 3u)
                {
                    const auto second = static_cast<u8>(text[offset + 1u]);
                    const auto third = static_cast<u8>(text[offset + 2u]);
                    const bool valid_second = IsUtf8Continuation(second) && (first != 0xe0u || second >= 0xa0u) &&
                                              (first != 0xedu || second <= 0x9fu);
                    if (valid_second && IsUtf8Continuation(third)) return 3u;
                }
                if (first >= 0xf0u && first <= 0xf4u && available >= 4u)
                {
                    const auto second = static_cast<u8>(text[offset + 1u]);
                    const bool valid_second = IsUtf8Continuation(second) && (first != 0xf0u || second >= 0x90u) &&
                                              (first != 0xf4u || second <= 0x8fu);
                    if (valid_second && IsUtf8Continuation(static_cast<u8>(text[offset + 2u])) &&
                        IsUtf8Continuation(static_cast<u8>(text[offset + 3u]))) return 4u;
                }
                return 1u;
            }

            size_t FittingPrefix(const String &text, f32 width, const std::function<f32(const String &)> &measure)
            {
                if (text.empty()) return 0u;
                std::vector<size_t> boundaries{0u};
                size_t low = 0u, high = 0u, target = 1u;
                while (true)
                {
                    while (boundaries.size() <= target && boundaries.back() < text.size())
                        boundaries.push_back(boundaries.back() + Utf8CodepointSize(text, boundaries.back()));
                    high = boundaries.size() - 1u;
                    if (measure(text.substr(0u, boundaries[high])) > width) break;
                    low = high;
                    if (boundaries[high] == text.size()) return boundaries[high];
                    target = target <= std::numeric_limits<size_t>::max() / 2u ? target * 2u : text.size();
                }
                while (low + 1u < high)
                {
                    const size_t middle = low + (high - low) / 2u;
                    if (measure(text.substr(0u, boundaries[middle])) <= width) low = middle;
                    else high = middle;
                }
                return boundaries[low];
            }
        }

        const static Matrix4x4f kIdentityMatrix = Matrix4x4f::Identity();
        Font *TextRenderer::GetDefaultFont()
        {
            const auto *manager = UIManager::Get();
            if (manager && manager->GetDefaultFont())
            {
                return manager->GetDefaultFont();
            }
            const auto *application = Application::Instance();
            const auto *defaults = application ? application->GetRenderDefaults() : nullptr;
            return defaults ? defaults->DefaultFont().get() : nullptr;
        }
        Font *TextRenderer::GetFont(EUIFontRole role)
        {
            const auto *manager = UIManager::Get();
            return manager && manager->GetFont(role) ? manager->GetFont(role) : GetDefaultFont();
        }
        u64 TextRenderer::FontRevision()
        {
            return UIManager::Get() ? UIManager::Get()->FontRevision() : 0u;
        }
        TextRenderer::TextRenderer()
        {
            TextRenderer::Initialize();
        }
        void TextRenderer::Initialize()
        {
            TIMER_BLOCK("TextRenderer::Init")
            Font *default_font = GetDefaultFont();
            _bitmap_mat = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/default_text.alasset").ResolveMutableSnapshot().get(),
                                            "DefaultTextMaterial");
            _msdf_mat = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/default_text.alasset").ResolveMutableSnapshot().get(),
                                          "DefaultTextMaterial");
            if (default_font != nullptr && !default_font->_pages.empty())
            {
                _bitmap_mat->SetTexture("_MainTex", default_font->_pages[0]._texture.get());
                _msdf_mat->SetTexture("_MainTex", default_font->_pages[0]._texture.get());
            }
            else
            {
                LOG_ERROR("TextRenderer::Initialize: default font is missing or has no atlas pages");
            }
            _msdf_mat->EnableKeyword("_MSDF");
            _default_block = AL_NEW_TAG(EMemoryTag::kUi, DrawerBlock, _bitmap_mat);
        }
        TextRenderer::~TextRenderer()
        {
            AL_DELETE(_default_block);
        }
        void TextRenderer::DrawText(const String &text, Vector2f pos, f32 font_size, Vector2f scale, Color color, Font *font)
        {
            font = font ? font : GetDefaultFont();
            AppendText(text, pos, kIdentityMatrix,font_size, scale, color, Vector2f::kZero, font, _default_block);
        }
        void TextRenderer::DrawText(const String &text, Vector2f pos, f32 font_size, Vector2f scale, Color color, Font *font, DrawerBlock *block)
        {
            font = font ? font : GetDefaultFont();
            AppendText(text, pos, kIdentityMatrix, font_size, scale, color, Vector2f::kZero, font, block);
        }
        void TextRenderer::DrawText(const String &text, Vector2f pos, f32 font_size, Vector2f scale, Color color, Matrix4x4f matrix, Font *font, DrawerBlock *block)
        {
            font = font ? font : GetDefaultFont();
            AppendText(text, pos, matrix, font_size, scale, color, Vector2f::kZero, font, block);
        }
        void TextRenderer::DrawTextLayout(const Render::TextLayoutResult &layout, Vector2f pos, f32 font_size, Vector2f scale, Color color, Font *font, DrawerBlock *block)
        {
            font = font ? font : GetDefaultFont();
            AppendTextLayout(layout, pos, kIdentityMatrix, color, font, block);
        }
        void TextRenderer::DrawTextLayout(const Render::TextLayoutResult &layout, Vector2f pos, f32 font_size, Vector2f scale, Color color, Matrix4x4f matrix, Font *font, DrawerBlock *block)
        {
            font = font ? font : GetDefaultFont();
            AppendTextLayout(layout, pos, matrix, color, font, block);
        }
        void TextRenderer::Render(RenderTexture *target, Render::CommandBuffer *cmd)
        {
            Render(target, cmd, _default_block);
            _default_block->ResetBuildData();
        }

        void TextRenderer::AppendText(const String &text, Vector2f pos, Matrix4x4f matrix, f32 font_size, Vector2f scale, Color color, Vector2f padding, Font *font, DrawerBlock *block)
        {
            if (text.empty())
                return;
            auto layout = BuildLayout(text, pos, font_size, font, scale);
            AppendTextLayout(layout, Vector2f::kZero, matrix, color, font, block);
        }

        void TextRenderer::AppendTextLayout(const Render::TextLayoutResult &layout, Vector2f pos, Matrix4x4f matrix, Color color, Font *font, DrawerBlock *block)
        {
            if (font == nullptr || layout._glyphs.empty())
                return;
            // Snap hinted glyphs only at unit scale. Per-glyph snapping after scale makes spacing jump during a tween.
            const bool snap_raster_origins = layout._raster_size && std::abs(matrix[0][0] - 1.0f) < 0.000001f &&
                std::abs(matrix[1][1] - 1.0f) < 0.000001f && std::abs(matrix[0][1]) < 0.000001f && std::abs(matrix[1][0]) < 0.000001f;
            for (auto &g: layout._glyphs)
            {
                if (!block->CanAppend(4, 6)) break;
                Ref<Render::Texture> atlas;
                if (layout._raster_size)
                {
                    auto manager = UIManager::Get();
                    if (!manager) continue;
                    atlas = manager->FontAtlases().Resolve(layout._raster_size, g._page, g._atlas_revision);
                    if (!atlas) continue;
                    block->RetainTexture(atlas);
                }
                Vector4f pos_rect = {g._pos.x + pos.x, g._pos.y + pos.y, g._size.x, g._size.y};
                Vector4f uv_rect = {g._uv.x, g._uv.y, g._uv_size.x, g._uv_size.y};
                u32 v_base = block->CurrentVertNum();
                u32 i_base = block->CurrentIndexNum();
                /*
                 0----1
                 |   /|
                 |  / |
                 | /  |
                 2----3
                */
                block->_uv_buf[v_base]     = {uv_rect.x, uv_rect.y};
                block->_uv_buf[v_base + 1] = {uv_rect.x + uv_rect.z, uv_rect.y};
                block->_uv_buf[v_base + 2] = {uv_rect.x, uv_rect.y + uv_rect.w};
                block->_uv_buf[v_base + 3] = {uv_rect.x + uv_rect.z, uv_rect.y + uv_rect.w};
                block->_pos_buf[v_base]     = {pos_rect.xy, 1.0};
                block->_pos_buf[v_base + 1] = {pos_rect.x + pos_rect.z, pos_rect.y, 1.0};
                block->_pos_buf[v_base + 2] = {pos_rect.x, pos_rect.y + pos_rect.w, 1.0};
                block->_pos_buf[v_base + 3] = {pos_rect.x + pos_rect.z, pos_rect.y + pos_rect.w, 1.0};
                TransformCoord(block->_pos_buf[v_base],matrix);
                TransformCoord(block->_pos_buf[v_base + 1], matrix);
                TransformCoord(block->_pos_buf[v_base + 2], matrix);
                TransformCoord(block->_pos_buf[v_base + 3], matrix);
                if (snap_raster_origins)
                {
                    const f32 ratio = layout._raster_pixel_ratio;
                    const auto origin = block->_pos_buf[v_base];
                    const Vector3f delta{std::round(origin.x * ratio) / ratio - origin.x,
                                         std::round(origin.y * ratio) / ratio - origin.y, 0.0f};
                    for (u32 vertex = 0; vertex < 4; ++vertex) block->_pos_buf[v_base + vertex] += delta;
                }
                block->_color_buf[v_base] = color;
                block->_color_buf[v_base + 1] = color;
                block->_color_buf[v_base + 2] = color;
                block->_color_buf[v_base + 3] = color;
                block->_rect_buf[v_base] = pos_rect;
                block->_rect_buf[v_base + 1] = pos_rect;
                block->_rect_buf[v_base + 2] = pos_rect;
                block->_rect_buf[v_base + 3] = pos_rect;
                block->_corner_radius_buf[v_base] = Vector4f::kZero;
                block->_corner_radius_buf[v_base + 1] = Vector4f::kZero;
                block->_corner_radius_buf[v_base + 2] = Vector4f::kZero;
                block->_corner_radius_buf[v_base + 3] = Vector4f::kZero;
                block->_border_thickness_buf[v_base] = Vector4f::kZero;
                block->_border_thickness_buf[v_base + 1] = Vector4f::kZero;
                block->_border_thickness_buf[v_base + 2] = Vector4f::kZero;
                block->_border_thickness_buf[v_base + 3] = Vector4f::kZero;
                block->_index_buf[i_base] = v_base;
                block->_index_buf[i_base + 1] = v_base + 1;
                block->_index_buf[i_base + 2] = v_base + 2;
                block->_index_buf[i_base + 3] = v_base + 1;
                block->_index_buf[i_base + 4] = v_base + 3;
                block->_index_buf[i_base + 5] = v_base + 2;

                Render::Texture *glyph_texture = atlas ? atlas.get()
                    : (g._page < font->_pages.size() ? font->_pages[g._page]._texture.get() : nullptr);
                if (glyph_texture == nullptr)
                    continue;
                UIRenderer::Get()->AppendNode(block,
                                              4u,
                                              6u,
                                              font->_is_msdf ? _msdf_mat.get() : _bitmap_mat.get(),
                                              glyph_texture,
                                              font->_is_msdf ? font->_msdf_distance_range : 0.0f);
            }
        }

        void TextRenderer::Render(RenderTexture *target, Render::CommandBuffer *cmd, DrawerBlock *b)
        {
            if (b->_nodes.empty())
                return;
            if (auto renderer = UIRenderer::Get(); renderer != nullptr)
                renderer->MutableStats()._ui_uploaded_bytes += b->SubmitVertexData();
            else
                b->SubmitVertexData();
            if (_is_draw_debug_line)
            {
                // for (u32 i = 0; i < _characters_count; ++i)
                // {
                //     Gizmo::DrawLine(_pos_stream[i * 4].xy, _pos_stream[i * 4 + 1].xy, Colors::kGreen);
                //     Gizmo::DrawLine(_pos_stream[i * 4 + 1].xy, _pos_stream[i * 4 + 3].xy, Colors::kGreen);
                //     Gizmo::DrawLine(_pos_stream[i * 4 + 3].xy, _pos_stream[i * 4 + 2].xy, Colors::kGreen);
                //     Gizmo::DrawLine(_pos_stream[i * 4 + 2].xy, _pos_stream[i * 4].xy, Colors::kGreen);
                // }
            }
            f32 w = (f32) target->Width();
            f32 h = (f32) target->Height();
            Render::CBufferPerCameraData cb_per_cam;
            Matrix4x4f view, proj;
            BuildViewMatrixLookToLH(view, Vector3f(0.f, 0.f, -50.f), Vector3f::kForward, Vector3f::kUp);
            BuildOrthographicMatrix(proj, 0.0f, w, 0.0f, h, 1.f, 200.f);
            //cb_per_cam._MatrixVP = Camera::GetDefaultOrthogonalViewProj(w, h);
            cb_per_cam._MatrixVP = view * proj;
            cb_per_cam._ScreenParams = Vector4f(1.0f / w, 1.0f / h, w, h);
            Render::CBufferPerObjectData per_obj_data;
            //per_obj_data._MatrixWorld = MatrixTranslation(-w * 0.5f, h * 0.5f, 0);
            per_obj_data._MatrixWorld = BuildIdentityMatrix();
            memcpy(b->_obj_cb->GetData(), &per_obj_data, sizeof(Render::CBufferPerObjectData));
            cmd->SetGlobalBuffer(Render::RenderConstants::kCBufNamePerCamera, &cb_per_cam, sizeof(Render::CBufferPerCameraData));
            for (const auto &node: b->_nodes)
            {
                cmd->DrawIndexed(b->_vbuf.get(), b->_ibuf.get(), b->_obj_cb.get(), node._mat, 0u, node._index_offset, node._index_num);
            }
        }
        void TextRenderer::Render(Render::CommandBuffer *cmd)
        {
            if (_default_block->_nodes.empty())
                return;
            if (auto renderer = UIRenderer::Get(); renderer != nullptr)
                renderer->MutableStats()._ui_uploaded_bytes += _default_block->SubmitVertexData();
            else
                _default_block->SubmitVertexData();
            Render::CBufferPerObjectData per_obj_data;
            per_obj_data._MatrixWorld = BuildIdentityMatrix();
            memcpy(_default_block->_obj_cb->GetData(), &per_obj_data, sizeof(Render::CBufferPerObjectData));
            for (const auto &node: _default_block->_nodes)
            {
                cmd->DrawIndexed(_default_block->_vbuf.get(), _default_block->_ibuf.get(), _default_block->_obj_cb.get(), node._mat, 0u, node._index_offset, node._index_num);
            }
            _default_block->ResetBuildData();
        }
        Render::TextLayoutResult TextRenderer::BuildLayout(const String &text, Vector2f pos, f32 font_size, Font *font,
                                                           Vector2f scale, f32 pixel_ratio)
        {
            font = font ? font : GetDefaultFont();
            if (text.empty() || font == nullptr)
                return {};
            if (pixel_ratio <= 0.0f)
                pixel_ratio = s_current_pixel_ratio;
            if (auto renderer = UIRenderer::Get(); renderer != nullptr)
                ++renderer->MutableStats()._ui_text_layout_count;
            auto layout = LayoutText(text, pos, font_size, scale, Vector2f::kZero, font, pixel_ratio);
            if (layout._raster_size)
            {
                static std::map<const Render::FontRasterSize *, u32> s_reported_failures;
                const u32 failures = layout._raster_size->FailedGlyphCount();
                auto &reported = s_reported_failures[layout._raster_size.get()];
                if (failures != reported)
                {
                    reported = failures;
                    LOG_ERROR("Dynamic font atlas skipped glyphs after {} rasterization failure(s); text remains partially drawn",
                              failures);
                }
            }
            return layout;
        }

        Vector2f TextRenderer::CalculateTextSize(const String &text, f32 font_size, Font *font, Vector2f scale,
                                                 f32 pixel_ratio)
        {
            if (text.empty())
                return Vector2f::kZero;

            return BuildLayout(text, Vector2f::kZero, font_size, font, scale, pixel_ratio)._size;
        }

        Vector4f TextRenderer::CalculateTextVisualBounds(const String &text, f32 font_size, Font *font,
                                                        Vector2f scale, f32 pixel_ratio)
        {
            if (text.empty())
                return Vector4f::kZero;

            const auto layout = BuildLayout(text, Vector2f::kZero, font_size, font, scale, pixel_ratio);
            return CalculateTextVisualBounds(layout);
        }

        TextWrapResult TextRenderer::WrapTextToWidthResult(const String &text, f32 width,
                                                           const std::function<f32(const String &)> &measure, u32 max_lines)
        {
            TextWrapResult result;
            result._source_offsets.push_back(0u);
            const auto append_source = [&result, &text](size_t begin, size_t end)
            {
                for (size_t source_offset = begin; source_offset < end; ++source_offset)
                {
                    result._text.push_back(text[source_offset]);
                    result._source_offsets.push_back(static_cast<u32>(source_offset + 1u));
                }
            };
            if (!(width > 0.0f) || !measure)
            {
                result._text = text;
                result._source_offsets.clear();
                result._source_offsets.reserve(text.size() + 1u);
                for (size_t source_offset = 0u; source_offset <= text.size(); ++source_offset)
                    result._source_offsets.push_back(static_cast<u32>(source_offset));
                return result;
            }

            u32 emitted_lines = 1u;
            size_t line_start = 0u;
            while (line_start < text.size())
            {
                const size_t newline = text.find('\n', line_start);
                const size_t line_end = newline == String::npos ? text.size() : newline;
                size_t cursor = line_start;
                while (cursor < line_end)
                {
                    const String remaining = text.substr(cursor, line_end - cursor);
                    size_t count = FittingPrefix(remaining, width, measure);
                    if (count == remaining.size())
                    {
                        append_source(cursor, line_end);
                        cursor = line_end;
                        break;
                    }

                    const size_t space = count > 0u ? remaining.rfind(' ', count - 1u) : String::npos;
                    size_t consumed = count;
                    if (space != String::npos && space > 0u) consumed = space + 1u;
                    if (consumed == 0u) consumed = Utf8CodepointSize(remaining, 0u);
                    append_source(cursor, cursor + consumed);
                    cursor += consumed;
                    if (cursor < line_end)
                    {
                        if (max_lines != 0u && emitted_lines >= max_lines)
                        {
                            result._truncated = true;
                            return result;
                        }
                        result._text.push_back('\n');
                        result._source_offsets.push_back(static_cast<u32>(cursor));
                        ++emitted_lines;
                    }
                }

                if (newline == String::npos) break;
                if (max_lines != 0u && emitted_lines >= max_lines)
                {
                    result._truncated = true;
                    return result;
                }
                append_source(line_end, line_end + 1u);
                ++emitted_lines;
                line_start = line_end + 1u;
            }
            return result;
        }

        String TextRenderer::WrapTextToWidth(const String &text, f32 width,
                                             const std::function<f32(const String &)> &measure)
        {
            return WrapTextToWidthResult(text, width, measure)._text;
        }

        Vector4f TextRenderer::CalculateTextVisualBounds(const Render::TextLayoutResult &layout)
        {
            if (layout._glyphs.empty())
                return Vector4f(0.0f, 0.0f, layout._size.x, layout._size.y);

            f32 min_x = std::numeric_limits<f32>::max();
            f32 min_y = std::numeric_limits<f32>::max();
            f32 max_x = std::numeric_limits<f32>::lowest();
            f32 max_y = std::numeric_limits<f32>::lowest();
            for (const auto &glyph: layout._glyphs)
            {
                min_x = std::min(min_x, glyph._pos.x);
                min_y = std::min(min_y, glyph._pos.y);
                max_x = std::max(max_x, glyph._pos.x + glyph._size.x);
                max_y = std::max(max_y, glyph._pos.y + glyph._size.y);
            }
            return Vector4f(min_x, min_y, max_x - min_x, max_y - min_y);
        }
    }// namespace UI
}// namespace Ailu
