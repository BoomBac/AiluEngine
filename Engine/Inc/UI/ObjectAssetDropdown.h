#pragma once

#include "UI/Container.h"
#include "UI/DragDrop.h"
#include "Assets/AssetDatabase.h"

namespace Ailu
{
    class Object;
    class Type;

    namespace Render
    {
        class Texture;
    }

    namespace UI
    {
        class AILU_API ObjectAssetDropdown final : public Dropdown
        {
            DECLARE_DELEGATE(on_object_asset_selected, const Guid &, const Ref<Object> &);

        public:
            // Cache-only lookup. Opening or filtering a picker must not request asset loads.
            using AssetIconProvider = std::function<Render::Texture *(const Guid &, const Type *, const Ref<Object> &)>;

            explicit ObjectAssetDropdown(const Type *object_type = nullptr);

            static void SetAssetIconProvider(AssetIconProvider provider);

            void SetObjectType(const Type *object_type);
            const Type *GetObjectType() const { return _object_type; }
            void SetAllowNone(bool allow_none);
            bool AllowsNone() const { return _allow_none; }
            void SetSelectedGuid(const Guid &guid, bool notify = false);
            void SetUnregisteredSelectionLabel(const String &label);
            const Guid &GetSelectedGuid() const { return _selected_guid; }
            Ref<Object> GetSelectedObject() const;
            void RefreshItems();
            void SetRecordFilter(std::function<bool(const AssetRecord &)> filter) { _record_filter = std::move(filter); RefreshItems(); }

        private:
            struct Entry
            {
                AssetRecord _record;
                Guid _guid = Guid::EmptyGuid();
                String _name;
                bool _is_missing = false;
            };

            static bool IsTypeCompatible(const Type *requested_type, const Type *actual_type);
            void SelectEntry(i32 index);
            i32 FindEntryIndex(const Guid &guid) const;
            Ref<UIElement> BuildPopup(Vector2f anchor_size);
            void PopulateListView(ListView *list_view, const String &search_text);
            Ref<UIElement> BuildPopupItem(i32 index);
            Ref<Render::Texture> GetPreviewTexture(Entry &entry) const;

        private:
            std::function<bool(const AssetRecord &)> _record_filter;
            const Type *_object_type = nullptr;
            Vector<Entry> _entries;
            Guid _selected_guid = Guid::EmptyGuid();
            String _unregistered_selection_label;
            bool _allow_none = true;
            inline static AssetIconProvider s_asset_icon_provider;
        };
    }// namespace UI
}// namespace Ailu
