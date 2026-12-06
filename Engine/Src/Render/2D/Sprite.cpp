#include "Render/2D/Sprite.h"

#include "Render/Texture.h"

namespace Ailu::Render
{
    CpuPayloadUsage Sprite::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Inline sprite authoring values and external name bytes; excludes referenced Texture2D");
        const u64 bytes = sizeof(_uv_rect) + sizeof(_pivot) + sizeof(_size) + sizeof(_border);
        usage.AddBytes(bytes, bytes);
        usage.AddString(_name);
        return usage;
    }

    Vector2f Sprite::GetRenderSize() const
    {
        const auto texture = Texture();
        f32 aspect = 1.0f;
        if (texture && texture->Width() > 0 && texture->Height() > 0 && _uv_rect.w > 0.0f)
        {
            const f32 pixel_width = _uv_rect.z * static_cast<f32>(texture->Width());
            const f32 pixel_height = _uv_rect.w * static_cast<f32>(texture->Height());
            if (pixel_width > 0.0f && pixel_height > 0.0f)
                aspect = pixel_width / pixel_height;
        }

        return Vector2f(_size * aspect, _size);
    }
}
