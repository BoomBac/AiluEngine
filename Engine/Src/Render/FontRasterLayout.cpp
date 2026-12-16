#include "Render/Font.h"
#include "Render/FontRasterCache.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace Ailu::Render
{
    namespace
    {
        uint32_t ReadCodepoint(const String &text, size_t &index)
        {
            const auto first = static_cast<uint8_t>(text[index++]);
            if (first < 0x80) return first;
            const auto count = first >= 0xc2 && first <= 0xdf ? 2 :
                               first >= 0xe0 && first <= 0xef ? 3 :
                               first >= 0xf0 && first <= 0xf4 ? 4 : 0;
            if (!count || index + count - 1 > text.size()) return '?';
            uint32_t codepoint = first & ((1u << (7 - count)) - 1);
            for (int i = 1; i < count; ++i)
            {
                const auto byte = static_cast<uint8_t>(text[index]);
                if ((byte & 0xc0) != 0x80) return '?';
                codepoint = (codepoint << 6) | (byte & 0x3f);
                ++index;
            }
            const uint32_t minimum = count == 2 ? 0x80 : count == 3 ? 0x800 : 0x10000;
            return codepoint < minimum || codepoint > 0x10ffff ||
                   (codepoint >= 0xd800 && codepoint <= 0xdfff) ? '?' : codepoint;
        }
    }

    TextLayoutResult LayoutRasterText(const String &text, Vector2f pos, f32 font_size, Vector2f scale,
                                      const Ref<FontRasterFace> &face, EFontHinting hinting, f32 pixel_ratio)
    {
        if (!face || !std::isfinite(pixel_ratio) || pixel_ratio <= 0 || !std::isfinite(font_size))
            throw std::invalid_argument("Dynamic text requires a face and finite positive pixel ratio/size");
        TextLayoutResult result;
        result._raster_size = face->GetSize(font_size * pixel_ratio, hinting);
        result._raster_pixel_ratio = pixel_ratio;
        result._caret_positions.resize(text.size() + 1, Vector2f::kZero);
        if (text.empty()) return result;
        const auto &size = result._raster_size;
        const auto metrics = size->Metrics();
        const float edge = static_cast<float>(size->PageSize());
        float pen_x = 0, line_y = 0, max_width = 0;
        uint32_t previous = 0, line_count = 1;
        for (size_t index = 0; index < text.size();)
        {
            const auto begin = index;
            auto codepoint = ReadCodepoint(text, index);
            if (codepoint == '\n')
            {
                max_width = std::max(max_width, pen_x);
                pen_x = 0;
                line_y += metrics._line_height;
                previous = 0;
                ++line_count;
            }
            else if (codepoint == ' ' || codepoint == '\t' || codepoint == '\r' || codepoint == '\f' ||
                     codepoint == '\v' || codepoint == 0xa0 || codepoint == 0x3000 ||
                     (codepoint >= 0x2000 && codepoint <= 0x200a) || codepoint == 0x202f ||
                     codepoint == 0x205f)
            {
                pen_x += codepoint == 0x3000 ? font_size * pixel_ratio :
                         metrics._space_advance * (codepoint == '\t' ? 4.0f : 1.0f);
                previous = 0;
            }
            else if (codepoint)
            {
                auto glyph_index = size->GlyphIndex(codepoint);
                if (!glyph_index) glyph_index = size->GlyphIndex('?');
                FontRasterGlyph glyph;
                const bool rasterized = size->TryEnsureGlyph(glyph_index, glyph);
                if (previous) pen_x += size->Kerning(previous, glyph_index);
                result._caret_positions[begin] = {pen_x / pixel_ratio * scale.x,
                                                   line_y / pixel_ratio * scale.y};
                if (rasterized && glyph._width && glyph._height)
                {
                    GlyphRenderInfo info{};
                    info._c = codepoint < 128 ? static_cast<char>(codepoint) : '?';
                    // Phase zero: snap the final physical baseline and bitmap origin, not the pen advance.
                    const float physical_x = std::round(pos.x * pixel_ratio + pen_x) + glyph._left;
                    const float physical_y = std::round(pos.y * pixel_ratio + line_y + metrics._ascent) - glyph._top;
                    info._pos = {pos.x + (physical_x / pixel_ratio - pos.x) * scale.x,
                                 pos.y + (physical_y / pixel_ratio - pos.y) * scale.y};
                    info._size = {glyph._width / pixel_ratio * scale.x, glyph._height / pixel_ratio * scale.y};
                    info._uv = {glyph._x / edge, glyph._y / edge};
                    info._uv_size = {glyph._width / edge, glyph._height / edge};
                    info._page = glyph._page;
                    info._atlas_revision = glyph._page_revision;
                    info._xadvance = glyph._advance / pixel_ratio * scale.x;
                    result._glyphs.push_back(info);
                }
                if (rasterized)
                    pen_x += glyph._advance;
                else
                {
                    // Budget/rasterization failure stays local: keep metrics and caret progression consistent.
                    try { pen_x += size->Advance(glyph_index); }
                    catch (const std::exception &) {}
                }
                previous = glyph_index;
            }
            const Vector2f caret = {pen_x / pixel_ratio * scale.x, line_y / pixel_ratio * scale.y};
            for (auto byte = begin + 1; byte <= index; ++byte) result._caret_positions[byte] = caret;
        }
        max_width = std::max(max_width, pen_x);
        result._size = {max_width / pixel_ratio * scale.x,
                         line_count * metrics._line_height / pixel_ratio * scale.y};
        return result;
    }
}
