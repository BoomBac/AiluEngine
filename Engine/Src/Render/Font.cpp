//
// Created by 22292 on 2024/10/24.
//

#include "Framework/Common/StringConversion.h"
#include "Render/Font.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include <fstream>
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/istreamwrapper.h>

namespace Ailu::Render
{
    CpuPayloadUsage Font::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Glyph/kerning values, page slots and external strings; excludes shared raster-face/cache and Texture payloads");
        usage.AddString(_name);
        usage.AddString(_file_path);
        usage.AddEntries(_char_list);
        usage.AddEntries(_kerning_list);
        for (const auto &[first, pairs] : _kerning_list) usage.AddEntries(pairs);
        usage.AddVector(_pages);
        for (const auto &page : _pages) usage.AddString(page._file);
        return usage;
    }

    namespace
    {
        f32 GetSpaceAdvance(const Font *font, const Vector2f &font_scale, f32 font_size, const Vector2f &scale, f32 multiplier = 1.0f)
        {
            const auto space_it = font->_char_list.find(' ');
            const f32 advance = space_it != font->_char_list.end()
                                      ? space_it->second._xadvance * font_scale.x
                                      : font_size * scale.x * 0.25f;
            return advance * multiplier;
        }

        bool TryConsumeHorizontalWhitespace(const String &text, u32 &index, const Font *font, const Vector2f &font_scale, f32 font_size, const Vector2f &scale, f32 &advance)
        {
            const auto byte = static_cast<unsigned char>(text[index]);
            if (byte == ' ' || byte == '\r' || byte == '\f' || byte == '\v')
            {
                advance = GetSpaceAdvance(font, font_scale, font_size, scale);
                return true;
            }
            if (byte == '\t')
            {
                advance = GetSpaceAdvance(font, font_scale, font_size, scale, 4.0f);
                return true;
            }

            const auto remaining = text.size() - index;
            if (remaining >= 2u && byte == 0xC2u && static_cast<unsigned char>(text[index + 1u]) == 0xA0u)
            {
                // U+00A0 no-break space
                advance = GetSpaceAdvance(font, font_scale, font_size, scale);
                ++index;
                return true;
            }
            if (remaining >= 3u && byte == 0xE3u && static_cast<unsigned char>(text[index + 1u]) == 0x80u && static_cast<unsigned char>(text[index + 2u]) == 0x80u)
            {
                // U+3000 ideographic space
                advance = font_size * scale.x;
                index += 2u;
                return true;
            }
            if (remaining >= 3u && byte == 0xE2u)
            {
                const auto byte1 = static_cast<unsigned char>(text[index + 1u]);
                const auto byte2 = static_cast<unsigned char>(text[index + 2u]);
                if (byte1 == 0x80u && ((byte2 >= 0x80u && byte2 <= 0x8Au) || byte2 == 0xAFu))
                {
                    // U+2000..U+200A and U+202F
                    advance = GetSpaceAdvance(font, font_scale, font_size, scale);
                    index += 2u;
                    return true;
                }
                if (byte1 == 0x81u && byte2 == 0x9Fu)
                {
                    // U+205F medium mathematical space
                    advance = GetSpaceAdvance(font, font_scale, font_size, scale);
                    index += 2u;
                    return true;
                }
            }
            return false;
        }
    }

    Ref<Font> Font::Create(const WString &file_path)
    {
        auto parent = PathUtils::Parent(file_path);
        Ref<Font> font = MakeRef<Font>();
        std::stringstream ss;
        String line;
        if (!FileManager::ReadFile(file_path, ss))
        {
            LOG_ERROR(L"Failed to read font file: {}", file_path);
            return nullptr;
        }
        f32 tex_w = 1.0f, tex_h = 1.0f;
        while (std::getline(ss, line))
        {
            std::istringstream iss(line);
            std::string keyword;
            if (line.find("info") == 0)
            {
                // Parse font info
                std::getline(iss, keyword, ' ');// "info"
                while (iss >> keyword)
                {
                    if (keyword.find("face=") == 0)
                    {
                        size_t first_quote = keyword.find('"');
                        size_t second_quote = keyword.find('"', first_quote + 1);
                        font->_name = ToWChar(keyword.substr(6, second_quote - first_quote - 1));
                    }
                    else if (keyword.find("size=") == 0)
                    {
                        font->_size = std::stoi(keyword.substr(5));
                    }
                    else if (keyword.find("lineHeight=") == 0)
                    {
                        font->_line_height = std::stof(keyword.substr(11));
                    }
                    else if (keyword.find("base=") == 0)
                    {
                        font->_base_height = std::stof(keyword.substr(5));
                    }
                    else if (keyword.find("bold=") == 0)
                    {
                        font->_is_bold = std::stoi(keyword.substr(5));
                    }
                    else if (keyword.find("italic=") == 0)
                    {
                        font->_is_italic = std::stoi(keyword.substr(7));
                    }
                    else if (keyword.find("padding") == 0)
                    {
                        String padding_str = keyword.substr(8);
                        Vector4f padding;
                        padding.FromString(padding_str);
                        font->_top_padding = padding.x;
                        font->_right_padding = padding.y;
                        font->_bottom_padding = padding.z;
                        font->_left_padding = padding.w;
                    }
                }
            }
            else if (line.find("common") == 0)
            {
                // Parse common settings
                std::getline(iss, keyword, ' ');// "common"
                while (iss >> keyword)
                {
                    if (keyword.find("scaleW=") == 0)
                    {
                        font->_tex_width = std::stoi(keyword.substr(7));
                        tex_w = (f32) font->_tex_width;
                    }
                    else if (keyword.find("scaleH=") == 0)
                    {
                        font->_tex_height = std::stoi(keyword.substr(7));
                        tex_h = (f32) font->_tex_height;
                    }
                    else if (keyword.find("pages=") == 0)
                    {
                        font->_page_num = std::stoi(keyword.substr(6));
                    }
                    else if (keyword.find("packed=") == 0)
                    {
                        font->_is_packed = std::stoi(keyword.substr(7));
                    }
                    else if (keyword.find("lineHeight=") == 0)
                    {
                        font->_line_height = std::stof(keyword.substr(11));
                    }
                    else if (keyword.find("base=") == 0)
                    {
                        font->_base_height = std::stof(keyword.substr(5));
                    }
                }
            }
            else if (line.find("page") == 0)
            {
                // Parse page info
                std::getline(iss, keyword, ' ');// "page"
                Page p;
                while (iss >> keyword)
                {
                    if (keyword.find("id=") == 0)
                    {
                        p._id = std::stoi(keyword.substr(3));
                    }
                    else if (keyword.find("file=") == 0)
                    {
                        size_t first_quote = keyword.find('"');
                        size_t second_quote = keyword.find('"', first_quote + 1);
                        p._file = parent + ToWChar(keyword.substr(6, second_quote - first_quote - 1));
                    }
                }
                font->_pages.push_back(p);
            }
            else if (line.find("char id") == 0)
            {
                // Parse character info
                FontChar fontChar;
                std::getline(iss, keyword, ' ');// "char"
                while (iss >> keyword)
                {
                    if (keyword.find("id=") == 0)
                    {
                        fontChar._id = std::stoi(keyword.substr(3));
                    }
                    else if (keyword.find("x=") == 0)
                    {
                        fontChar._u = std::stof(keyword.substr(2)) / tex_w;
                    }
                    else if (keyword.find("y=") == 0)
                    {
                        fontChar._v = std::stof(keyword.substr(2)) / tex_h;
                    }
                    else if (keyword.find("width=") == 0)
                    {
                        fontChar._width = std::stof(keyword.substr(6));
                        fontChar._twidth = fontChar._width / tex_w;
                    }
                    else if (keyword.find("height=") == 0)
                    {
                        fontChar._height = std::stof(keyword.substr(7));
                        fontChar._theight = fontChar._height / tex_h;
                    }
                    else if (keyword.find("xoffset=") == 0)
                    {
                        fontChar._xoffset = std::stof(keyword.substr(8));
                    }
                    else if (keyword.find("yoffset=") == 0)
                    {
                        fontChar._yoffset = std::stof(keyword.substr(8));
                    }
                    else if (keyword.find("xadvance=") == 0)
                    {
                        fontChar._xadvance = std::stof(keyword.substr(9));
                    }
                    else if (keyword.find("page=") == 0)
                    {
                        fontChar._page = std::stoi(keyword.substr(5));
                    }
                }
                font->_char_list[(char) fontChar._id] = fontChar;
            }
            else if (line.find("kerning first") == 0)
            {
                FontKerning fontKerning;
                std::getline(iss, keyword, ' ');
                while (iss >> keyword)
                {
                    if (keyword.find("first=") == 0)
                    {
                        fontKerning._first = std::stoi(keyword.substr(6));
                    }
                    else if (keyword.find("second=") == 0)
                    {
                        fontKerning._second = std::stoi(keyword.substr(7));
                    }
                    else if (keyword.find("amount=") == 0)
                    {
                        fontKerning._amount = std::stof(keyword.substr(7));
                    }
                }
                if (font->_kerning_list.find((char) fontKerning._first) == font->_kerning_list.end())
                {
                    font->_kerning_list[(char) fontKerning._first] = {};
                }
                else
                {
                    font->_kerning_list[(char) fontKerning._first][(char) fontKerning._second] = fontKerning._amount;
                }
            }
        }
        return font;
    }
    Ref<Font> Font::Create(const Path &bitmap_path, const Path &json_path)
    {
        if (!fs::exists(bitmap_path) || !fs::exists(json_path))
        {
            LOG_ERROR("Font::Create: bitmap_path({}) or json_path({}) does not exist!", bitmap_path.string(), json_path.string())
            return nullptr;
        }
        auto font = MakeRef<Font>();
        std::ifstream input(json_path, std::ios::binary);
        rapidjson::IStreamWrapper stream(input);
        rapidjson::Document document;
        document.ParseStream(stream);
        if (!input.is_open() || document.HasParseError() || !document.IsObject() ||
            !document.HasMember("atlas") || !document["atlas"].IsObject() ||
            !document.HasMember("metrics") || !document["metrics"].IsObject() ||
            !document.HasMember("glyphs") || !document["glyphs"].IsArray())
        {
            LOG_ERROR("Font::Create: invalid MSDF atlas {}", json_path.string());
            return nullptr;
        }
        const auto read_number = [](const rapidjson::Value &object, const char *key) -> f32
        {
            if (!object.IsObject()) return 0.0f;
            const auto member = object.FindMember(key);
            return member != object.MemberEnd() && member->value.IsNumber() ? static_cast<f32>(member->value.GetDouble()) : 0.0f;
        };
        const auto &atlas = document["atlas"];
        const auto &metrics = document["metrics"];
        const auto &glyphs = document["glyphs"];
        const String y_origin = atlas.HasMember("yOrigin") && atlas["yOrigin"].IsString() ? atlas["yOrigin"].GetString() : "bottom";
        const f32 tex_w = read_number(atlas, "width");
        const f32 tex_h = read_number(atlas, "height");
        const f32 em_size = read_number(metrics, "emSize");
        if (tex_w <= 0.0f || tex_h <= 0.0f || em_size <= 0.0f) return nullptr;
        font->_tex_width = (u16) tex_w;
        font->_tex_height = (u16) tex_h;
        font->_size = (u16) read_number(atlas, "size");
        font->_msdf_distance_range = (f32) read_number(atlas, "distanceRange");
        // --- metrics (values are in ems; typically emSize == 1)
        font->_line_height = (f32)read_number(metrics, "lineHeight") / em_size;
        font->_base_height = (f32)read_number(metrics, "ascender") / em_size;
        font->_ascent = (f32) read_number(metrics, "ascender") / em_size;
        font->_descent = (f32) read_number(metrics, "descender") / em_size;
        for (const auto &glyph : glyphs.GetArray())
        {
            if (!glyph.IsObject()) return nullptr;
            const rapidjson::Value empty_bounds(rapidjson::kObjectType);
            const auto &plane = glyph.HasMember("planeBounds") ? glyph["planeBounds"] : empty_bounds;
            const auto &bounds = glyph.HasMember("atlasBounds") ? glyph["atlasBounds"] : empty_bounds;
            FontChar font_char;
            font_char._id = read_number(glyph, "unicode");
            font_char._xadvance = (f32) (f32)read_number(glyph, "advance");
            font_char._page = 0u;

            Vector4f plane_bounds;
            plane_bounds.x = (f32)read_number(plane, "left");
            plane_bounds.y = (f32)read_number(plane, "top");
            plane_bounds.z = (f32)read_number(plane, "right");
            plane_bounds.w = (f32)read_number(plane, "bottom");
            font_char._xoffset = plane_bounds.x;
            font_char._yoffset = plane_bounds.y;
            font_char._width = plane_bounds.z - plane_bounds.x;
            font_char._height = plane_bounds.w - plane_bounds.y;

            Vector4f atlas_bounds;
            f32 a_left = (f32)(f32)read_number(bounds, "left");
            f32 a_bottom = (f32) (f32)read_number(bounds, "bottom");
            f32 a_top = (f32) (f32)read_number(bounds, "top");
            f32 a_right = (f32) (f32)read_number(bounds, "right");
            f32 pixel_w = a_right - a_left;
            f32 pixel_h = a_top - a_bottom;
            // normalized UVs (注意 yOrigin)
            // we will set u = left / tex_w, v = bottom / tex_h if yOrigin == "bottom"
            if (y_origin == "bottom")
            {
                font_char._u = a_left / tex_w;
                font_char._v = (tex_h - a_top) / tex_h;
            }
            else// assume "top"
            {
                AL_ASSERT(false);
                // if top-origin, atlas y=0 is top; you may want to flip v accordingly when sampling
                font_char._u = a_left / tex_w;
                // convert top-origin to bottom-origin normalized v:
                font_char._v = (tex_h - a_top) / tex_h;
            }
            font_char._twidth = pixel_w / tex_w;
            font_char._theight = pixel_h / tex_h;
            font->_char_list[(char) font_char._id] = font_char;
        }
        Page p;
        p._id = 0u;
        p._file = bitmap_path.wstring();
        font->_pages.push_back(p);
        font->_is_msdf = true;
        return font;
    }
    /*
    Vector<GlyphRenderInfo> LayoutText(const String &text, Vector2f pos, u16 font_size, Vector2f scale, Vector2f padding, Font *font)
    {
        if (text.empty() || font == nullptr)
            return {};
        Vector<GlyphRenderInfo> result;
        result.reserve(text.size());
        scale *= (f32) font_size / (f32) font->_size;
        f32 x = pos.x, y = pos.y;
        f32 h_padding = (font->_left_padding + font->_right_padding) * padding.x;
        f32 v_padding = (font->_top_padding + font->_bottom_padding) * padding.y;
        i32 last_char = -1;
        f32 y_adjust = 0.0f;
        for (u32 i = 0; i < text.size(); i++)
        {
            char c = text[i];
            auto &char_info = font->GetChar(c);
            if (c == '\0')
                continue;
            // 换行
            if (c == '\n')
            {
                x = pos.x;
                y -= (font->_line_height + v_padding) * scale.y;
                last_char = -1;
                continue;
            }

            // 如果是空格或不可见字符（宽度为0但有advance）
            if (char_info._width == 0 && char_info._height == 0)
            {
                x += char_info._xadvance * scale.x;
                last_char = c;
                continue;
            }

            f32 kerning = (last_char >= 0) ? font->GetKerning(last_char, c) : 0.f;
            Vector4f uv_rect = Vector4f(char_info._u, char_info._v, char_info._twidth, char_info._theight);
            Vector4f pos_rect = {
                    x + (char_info._xoffset + kerning) * scale.x,
                    y + char_info._yoffset * scale.y,
                    char_info._width,
                    char_info._height};
            if (i == 0)
            {
                auto &cc = font->GetChar('A');
                y_adjust = (pos.y - (y + cc._yoffset * scale.y));
            }
            pos_rect.y += y_adjust;
            pos_rect.z *= scale.x;
            pos_rect.w *= scale.y;
            GlyphRenderInfo info;
            info._c = c;
            info._pos = pos_rect.xy;
            info._size = pos_rect.zw;
            info._uv = uv_rect.xy;
            info._uv_size = uv_rect.zw;
            info._page = char_info._page;
            info._xadvance = char_info._xadvance * scale.x;
            x += info._xadvance;
            last_char = c;
            result.push_back(info);
        }
        return result;
    }
    */
    TextLayoutResult LayoutText(const String &text, Vector2f pos, f32 font_size, Vector2f scale, Vector2f padding,
                                Font *font, f32 pixel_ratio)
    {
        if (font && font->_raster_face)
            return LayoutRasterText(text, pos, font_size, scale, font->_raster_face,
                                    font->_raster_hinting, pixel_ratio);
        if (text.empty() || font == nullptr)
            return {};

        TextLayoutResult result;
        result._glyphs.reserve(text.size());

        if (!font->_is_msdf)
        {
            const Vector2f font_scale = scale * (font_size / static_cast<f32>(font->_size));
            f32 x = pos.x;
            f32 y = pos.y;
            const f32 v_padding = (font->_top_padding + font->_bottom_padding) * padding.y;
            const f32 line_height = font->_line_height * font_scale.y;
            const f32 line_gap = v_padding * font_scale.y;
            f32 max_width = 0.0f;
            u32 line_count = 1u;
            i32 last_char = -1;

            for (u32 i = 0; i < text.size(); i++)
            {
                const char c = text[i];
                if (c == '\0')
                    continue;

                if (c == '\n')
                {
                    max_width = std::max(max_width, x - pos.x);
                    x = pos.x;
                    y += line_height + line_gap;
                    last_char = -1;
                    ++line_count;
                    continue;
                }

                f32 whitespace_advance = 0.0f;
                if (TryConsumeHorizontalWhitespace(text, i, font, font_scale, font_size, scale, whitespace_advance))
                {
                    x += whitespace_advance;
                    max_width = std::max(max_width, x - pos.x);
                    last_char = -1;
                    continue;
                }

                const auto &char_info = font->GetChar(c);
                const f32 kerning = last_char >= 0 ? font->GetKerning(last_char, c) * font_scale.x : 0.0f;
                const f32 advance = char_info._xadvance * font_scale.x;
                x += kerning;

                if (char_info._width == 0 && char_info._height == 0)
                {
                    x += advance;
                    max_width = std::max(max_width, x - pos.x);
                    last_char = c;
                    continue;
                }

                const Vector4f uv_rect = Vector4f(char_info._u, char_info._v, char_info._twidth, char_info._theight);
                const Vector4f pos_rect = {
                    x + char_info._xoffset * font_scale.x,
                    y + char_info._yoffset * font_scale.y,
                    char_info._width * font_scale.x,
                    char_info._height * font_scale.y};

                GlyphRenderInfo info;
                info._c = c;
                info._pos = pos_rect.xy;
                info._size = pos_rect.zw;
                info._uv = uv_rect.xy;
                info._uv_size = uv_rect.zw;
                info._page = char_info._page;
                info._xadvance = advance;
                x += advance;
                max_width = std::max({max_width, x - pos.x, pos_rect.x + pos_rect.z - pos.x});
                last_char = c;
                result._glyphs.push_back(info);
            }

            max_width = std::max(max_width, x - pos.x);
            result._size = {
                max_width,
                line_count * line_height + (line_count - 1u) * line_gap};
            return result;
        }

        const Vector2f font_scale = scale * font_size;
        f32 x = pos.x;
        f32 baseline_y = pos.y + font->_ascent * font_scale.y;
        const f32 v_padding = (font->_top_padding + font->_bottom_padding) * padding.y;
        const f32 line_height = font->_line_height * font_scale.y;
        const f32 line_gap = v_padding * font_scale.y;
        f32 max_width = 0.0f;
        u32 line_count = 1u;
        i32 last_char = -1;

        for (u32 i = 0; i < text.size(); i++)
        {
            const char c = text[i];
            if (c == '\0')
                continue;

            if (c == '\n')
            {
                max_width = std::max(max_width, x - pos.x);
                x = pos.x;
                baseline_y += line_height + line_gap;
                last_char = -1;
                ++line_count;
                continue;
            }

            f32 whitespace_advance = 0.0f;
            if (TryConsumeHorizontalWhitespace(text, i, font, font_scale, font_size, scale, whitespace_advance))
            {
                x += whitespace_advance;
                max_width = std::max(max_width, x - pos.x);
                last_char = -1;
                continue;
            }

            const auto &char_info = font->GetChar(c);
            const f32 kerning = last_char >= 0 ? font->GetKerning(last_char, c) * font_scale.x : 0.0f;
            const f32 advance = char_info._xadvance * font_scale.x;
            x += kerning;

            if (char_info._width == 0 && char_info._height == 0)
            {
                x += advance;
                max_width = std::max(max_width, x - pos.x);
                last_char = c;
                continue;
            }

            const Vector4f uv_rect = Vector4f(char_info._u, char_info._v, char_info._twidth, char_info._theight);
            const Vector4f pos_rect = {
                    x + char_info._xoffset * font_scale.x,
                    baseline_y - char_info._yoffset * font_scale.y,
                    char_info._width * font_scale.x,
                    std::abs(char_info._height) * font_scale.y};

            GlyphRenderInfo info;
            info._c = c;
            info._pos = pos_rect.xy;
            info._size = pos_rect.zw;
            info._uv = uv_rect.xy;
            info._uv_size = uv_rect.zw;
            info._page = char_info._page;
            info._xadvance = advance;
            x += advance;
            max_width = std::max({max_width, x - pos.x, pos_rect.x + pos_rect.z - pos.x});
            last_char = c;
            result._glyphs.push_back(info);
        }

        max_width = std::max(max_width, x - pos.x);
        result._size = {
            max_width,
            line_count * line_height + (line_count - 1u) * line_gap};
        return result;
    }

}// namespace Ailu::Render
