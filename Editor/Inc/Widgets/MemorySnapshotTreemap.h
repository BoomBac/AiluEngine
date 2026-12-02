#pragma once
#include "UI/UIElement.h"
#include <functional>

namespace Ailu::Editor
{
    struct MemorySnapshotTreemapItem
    {
        String _id, _group, _name, _details;
        u64 _bytes = 0u;
        // Optional original capture denominators; geometry still normalizes the visible subtotal.
        u64 _domain_bytes = 0u, _group_bytes = 0u;
        u32 _color_index = 0u;
        bool operator==(const MemorySnapshotTreemapItem &) const = default;
    };

    // Main-thread value presentation; the host supplies one already filtered accounting domain.
    class MemorySnapshotTreemap final : public UI::UIElement
    {
    public:
        MemorySnapshotTreemap();
        void SetItems(Vector<MemorySnapshotTreemapItem> items);
        void Select(const String &group, const String &id);
        void SetSelectionCallback(std::function<void(const String &, const String &)> callback) { _on_selected = std::move(callback); }

    protected:
        void RenderImpl(UI::UIRenderer &renderer) override;

    private:
        struct Group
        {
            String _name;
            u64 _bytes = 0u;
            u64 _captured_bytes = 0u;
            u32 _color_index = 0u;
            Vector<size_t> _items;
            Vector4f _rect{};
        };
        void EnsureLayout();
        void UpdateHover(Vector2f point);
        size_t HitGroup(Vector2f point) const;
        size_t HitItem(size_t group, Vector2f point) const;
        bool InTitle(const Group &group, Vector2f point) const;
        bool IsCollapsed(const Group &group) const;
        String GroupTooltip(const Group &group) const;
        String ItemTooltip(size_t group, size_t item) const;

        Vector<MemorySnapshotTreemapItem> _items;
        Vector<Group> _groups;
        Vector<Vector4f> _item_rects;
        Vector4f _layout_rect{};
        u64 _total_bytes = 0u, _domain_bytes = 0u;
        bool _layout_dirty = true, _overflow = false;
        size_t _hover_group = ~size_t(0u), _hover_item = ~size_t(0u);
        String _selected_group, _selected_id;
        std::function<void(const String &, const String &)> _on_selected;
    };
}// namespace Ailu::Editor
