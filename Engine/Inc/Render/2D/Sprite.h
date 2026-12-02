#pragma once
#include "Framework/Math/ALMath.hpp"
#include "Assets/AssetRef.h"
#include "Objects/Object.h"
#include "Render/Texture.h"
#include "generated/Sprite.gen.h"

namespace Ailu
{
    namespace Render
    {
        ACLASS()
        class AILU_API Sprite : public Object, public ICpuPayloadProvider
        {
            GENERATED_BODY()
        public:
            Sprite() = default;
            Sprite(const String& name) : Object(name) {};

            Vector2f GetRenderSize() const;
            CpuPayloadUsage GetCpuPayloadUsage() const override;

        public:
            AssetRef<Render::Texture2D> _texture;
            Vector4f _uv_rect = {0.0f, 0.0f, 1.0f, 1.0f};
            Vector2f _pivot = {0.5f, 0.5f};
            f32 _size = 1.0f;
            //九宫格slice,RLBT，靠近边界的像素不会被拉伸
            Vector4f _border = Vector4f::kZero;
        };
    }// namespace Render
}// namespace Ailu
