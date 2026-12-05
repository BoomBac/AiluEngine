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
            const Guid &TextureGuid() const { return _texture_guid; }
            Ref<Texture2D> Texture() const { return !_texture_guid.IsEmpty() ? _texture.Get() : _runtime_texture; }
            void SetTexture(Ref<Texture2D> texture) { _texture.Clear(); _texture_guid = Guid::EmptyGuid(); _runtime_texture = std::move(texture); }
            void SetTexture(const Guid &guid, Ref<Texture2D> texture)
            {
                _texture_guid = guid;
                _runtime_texture.reset();
                _texture.Set(guid, std::move(texture));
            }
            CpuPayloadUsage GetCpuPayloadUsage() const override;

        public:
            AssetRef<Render::Texture2D> _texture;
            Vector4f _uv_rect = {0.0f, 0.0f, 1.0f, 1.0f};
            Vector2f _pivot = {0.5f, 0.5f};
            f32 _size = 1.0f;
            //九宫格slice,RLBT，靠近边界的像素不会被拉伸
            Vector4f _border = Vector4f::kZero;
        private:
            // Creator-owned procedural texture; mutually exclusive with the registered asset reference.
            Guid _texture_guid = Guid::EmptyGuid();
            Ref<Texture2D> _runtime_texture;
        };
    }// namespace Render
}// namespace Ailu
