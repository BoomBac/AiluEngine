#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Math/Guid.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"

namespace Ailu
{
    class Asset;
    class Type;
    namespace Render { class RenderTexture; }
    namespace Editor
    {
        struct ResourceBrowserState
        {
            char _search_buffer[256] = {};
            int _selected_index = -1;
            Guid _selected_guid = Guid::EmptyGuid();
            int _type_filter_index = -1;
            Vector<const Type *> _cached_types;
            bool _types_dirty = true;
            HashMap<ObjectId, Ref<Render::RenderTexture>> _sprite_previews;
        };

        void ShowResourceBrowserWindow(bool *is_show, ResourceBrowserState &state);
    }
}
