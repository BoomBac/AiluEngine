#pragma once

#include "Objects/Object.h"
#include "Assets/AssetRef.h"
#include "Render/2D/Sprite.h"
#include "generated/SpriteAtlas.gen.h"

namespace Ailu::Render
{
    ACLASS()
    class AILU_API SpriteAtlas : public Object, public ICpuPayloadProvider
    {
        GENERATED_BODY()

    public:
        SpriteAtlas() = default;
        explicit SpriteAtlas(const String& name) : Object(name) {}

        const Vector<Ref<Sprite>>& Sprites() const { return _sprites; }
        Vector<Ref<Sprite>>& Sprites() { return _sprites; }
        void SetTexture(const Ref<Texture2D>& texture) { _texture.Clear(); _texture_guid = Guid::EmptyGuid(); _runtime_texture = texture; }
        void SetTexture(const Guid &guid, Ref<Texture2D> texture) { _texture_guid = guid; _runtime_texture.reset(); _texture.Set(guid, std::move(texture)); }
        Ref<Texture2D> Texture() const { return !_texture_guid.IsEmpty() ? _texture.Get() : _runtime_texture; }
        const Guid &TextureGuid() const { return _texture_guid; }
        const AssetRef<Texture2D> &TextureRef() const { return _texture; }
        CpuPayloadUsage GetCpuPayloadUsage() const override
        {
            auto usage = CpuPayloadUsage::Known("Owned sprite reference-slot vector and external name; excludes referenced Sprite/Texture2D payloads");
            usage.AddString(_name);
            usage.AddVector(_sprites);
            return usage;
        }

    private:
        AssetRef<Texture2D> _texture;
        Guid _texture_guid = Guid::EmptyGuid();
        Ref<Texture2D> _runtime_texture;
        Vector<Ref<Sprite>> _sprites;
    };
}
