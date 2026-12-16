#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Assets/AssetRef.h"
#include "Assets/AssetHandle.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "Render/2D/SpriteRenderData.h"

namespace Ailu
{
    namespace Render
    {
        class Sprite;
        class Material;
    }
}

namespace Ailu
{
    namespace ECS
    {
        using Math::Color;

        struct AILU_API SpriteRendererComponent
        {
            DECLARE_COMPONENT(SpriteRendererComponent, "Ailu.ECS.SpriteRendererComponent")

            void SetSprite(const Guid &guid, Ref<Render::Sprite> sprite);
            void SetSprite(Ref<Render::Sprite> sprite);
            Ref<Render::Sprite> SpriteSnapshot() const;
            void SetMaterial(const Guid &guid, Ref<Render::Material> material);
            Ref<Render::Material> MaterialSnapshot() const;
            // Procedural objects have an explicit creator-owned Ref; registered selections use only the asset pin.
            Ref<Render::Sprite> _sprite;
            AssetRef<Render::Sprite> _sprite_asset;
            Guid _sprite_guid = Guid::EmptyGuid();
            mutable Guid _sprite_handle_guid = Guid::EmptyGuid();
            mutable AssetHandle<Render::Sprite> _sprite_handle;
            Ref<Render::Material> _material;
            Guid _material_guid = Guid::EmptyGuid();
            mutable Guid _material_handle_guid = Guid::EmptyGuid();
            mutable AssetHandle<Render::Material> _material_handle;
            AssetRef<Render::Material> _material_asset;

            Color _color = Math::Colors::kWhite; // Runtime linear; JSON serialization stores sRGB.

            i16 _sorting_layer = 0;
            i32 _order_in_layer = 0;

            Render::ESpriteBlendMode _blend_mode = Render::ESpriteBlendMode::kAlpha;

            bool _flip_x = false;
            bool _flip_y = false;
            bool _visible = true;
        };
    }// namespace ECS
}// namespace Ailu
