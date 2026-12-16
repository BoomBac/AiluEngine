#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Vector.hpp"

namespace Ailu::Render
{
    class FontRasterSize;
    using Math::Vector2f;

    struct GlyphRenderInfo
    {
        char _c;
        Vector2f _pos;    // 左上角屏幕坐标
        Vector2f _size;   // scaled width/height
        Vector2f _uv;     // u,v起点
        Vector2f _uv_size;// u,v宽高
        u32 _page;
        u64 _atlas_revision = 0u;
        f32 _xadvance;// 光标前进量
    };

    struct TextLayoutResult
    {
        Vector<GlyphRenderInfo> _glyphs;
        // Dynamic layouts retain the exact size/atlas owner through theme or family replacement.
        Ref<FontRasterSize> _raster_size;
        Vector<Vector2f> _caret_positions;
        f32 _raster_pixel_ratio = 1.0f;
        Vector2f _size = Vector2f::kZero;
    };

}
