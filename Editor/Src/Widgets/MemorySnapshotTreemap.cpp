#include "Widgets/MemorySnapshotTreemap.h"
#include "Framework/Math/TransformMath.h"
#include "UI/Style/UITheme.h"
#include "UI/TextRenderer.h"
#include "UI/UIRenderer.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>

namespace Ailu::Editor
{
    namespace
    {
        constexpr size_t kNoHit = std::numeric_limits<size_t>::max();
        constexpr f32 kTitleHeight = 21.0f;
        struct Tile
        {
            size_t _index;
            u64 _bytes;
            Vector4f _rect{};
        };

        bool Inside(Vector2f point, Vector4f rect)
        { return rect.z > 0.0f && rect.w > 0.0f && point.x >= rect.x && point.y >= rect.y && point.x < rect.x + rect.z && point.y < rect.y + rect.w; }

        String Bytes(u64 bytes)
        {
            if (bytes >= 1024u * 1024u) return std::format("{:.2f} MiB ({} bytes)", static_cast<f64>(bytes) / (1024.0 * 1024.0), bytes);
            if (bytes >= 1024u) return std::format("{:.2f} KiB ({} bytes)", static_cast<f64>(bytes) / 1024.0, bytes);
            return std::format("{} bytes", bytes);
        }

        // Integer prefix sums preserve tiny weights. The final coordinate conversion never enlarges a small tile.
        void Partition(Vector<Tile> &tiles, const Vector<u64> &prefix, size_t begin, size_t end, Vector4f rect)
        {
            if (end <= begin) return;
            if (end == begin + 1u)
            {
                tiles[begin]._rect = rect;
                return;
            }
            const u64 total = prefix[end] - prefix[begin];
            const u64 target = prefix[begin] + total / 2u;
            auto candidate = std::lower_bound(prefix.begin() + begin + 1u, prefix.begin() + end, target);
            size_t split = std::min(end - 1u, static_cast<size_t>(std::distance(prefix.begin(), candidate)));
            const auto distance = [target](u64 value) { return value > target ? value - target : target - value; };
            if (split > begin + 1u && distance(prefix[split - 1u]) < distance(prefix[split])) --split;
            const f64 fraction = static_cast<f64>(prefix[split] - prefix[begin]) / static_cast<f64>(total);
            Vector4f first = rect, second = rect;
            if (rect.z >= rect.w)
            {
                first.z = static_cast<f32>(rect.z * fraction);
                second.x += first.z;
                second.z -= first.z;
            }
            else
            {
                first.w = static_cast<f32>(rect.w * fraction);
                second.y += first.w;
                second.w -= first.w;
            }
            Partition(tiles, prefix, begin, split, first);
            Partition(tiles, prefix, split, end, second);
        }

        void LayoutTiles(Vector<Tile> &tiles, Vector4f rect)
        {
            Vector<u64> prefix(tiles.size() + 1u, 0u);
            for (size_t index = 0; index < tiles.size(); ++index) prefix[index + 1u] = prefix[index] + tiles[index]._bytes;
            if (!tiles.empty() && prefix.back()) Partition(tiles, prefix, 0u, tiles.size(), rect);
        }

        UI::UIBrush Brush(Color color)
        {
            UI::UIBrush brush;
            brush._type = UI::EUIBrushType::kColor;
            brush._tint = color;
            return brush;
        }

        Color GroupColor(u32 index, bool light)
        {
            // Indices come from the full captured type set, before search/drill. No modulo-palette collisions or filter recoloring.
            const f64 hue = std::fmod(0.56 + static_cast<f64>(index) * 0.618033988749895, 1.0) * 6.0;
            const i32 sector = static_cast<i32>(hue);
            const f32 fraction = static_cast<f32>(hue - sector), value = light ? 0.78f : 0.42f, saturation = light ? 0.38f : 0.46f;
            const f32 low = value * (1.0f - saturation), falling = value * (1.0f - saturation * fraction);
            const f32 rising = value * (1.0f - saturation * (1.0f - fraction));
            const Color colors[] = {Color(value, rising, low, 1.0f),  Color(falling, value, low, 1.0f), Color(low, value, rising, 1.0f),
                                    Color(low, falling, value, 1.0f), Color(rising, low, value, 1.0f),  Color(value, low, falling, 1.0f)};
            const auto color = colors[sector];
            return Color::FromSrgb(color);
        }

        String GroupLabel(const String &group)
        {
            const auto separator = group.rfind("::");
            return separator == String::npos ? group : group.substr(separator + 2u);
        }

        Vector4f VisibleItemRect(Vector4f rect, Vector4f group_rect)
        {
            // The group title is an overlay: outline the complete visible object rectangle below it, not through the title text.
            const f32 bottom = rect.y + rect.w;
            if (group_rect.z >= 70.0f && group_rect.w >= 26.0f) rect.y = std::max(rect.y, group_rect.y + kTitleHeight);
            rect.w = std::max(0.0f, bottom - rect.y);
            return rect;
        }

        void TextClipped(UI::UIRenderer &renderer, const String &text, Vector4f rect, f32 size, Color color, UI::EUIFontRole role)
        {
            if (rect.z < 5.0f || rect.w < size) return;
            renderer.PushScissor(rect);
            renderer.DrawText(text, rect.xy, size, color, Vector2f::kOne, UI::TextRenderer::GetFont(role));
            renderer.PopScissor();
        }

        void CollapsedLabel(UI::UIRenderer &renderer, const String &name, Vector4f rect, Color color)
        {
            constexpr f32 kFontSize = 12.0f;
            auto *font = UI::TextRenderer::GetFont(UI::EUIFontRole::kEmphasis);
            const auto bounds = UI::TextRenderer::CalculateTextVisualBounds(name, kFontSize, font);
            const bool rotate = bounds.z + 8.0f > rect.z && rect.w > rect.z;
            const Vector2f center(rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f);
            const auto matrix = Math::MatrixRotationZ(rotate ? -1.57079632679f : 0.0f) * Math::MatrixTranslation(center.x, center.y, 0.0f);
            renderer.PushScissor(rect);
            renderer.DrawText(name, {-bounds.x - bounds.z * 0.5f, -bounds.y - bounds.w * 0.5f}, matrix, kFontSize, color, Vector2f::kOne, font);
            renderer.PopScissor();
        }
    }// namespace

    MemorySnapshotTreemap::MemorySnapshotTreemap() : UIElement("MemoryInsights.Snapshots.Treemap")
    {
        SetWantsMouseEvents(true);
        SetInteractiveEnabled(true);
        OnMouseMove() += [this](UI::UIEvent &event) { UpdateHover(event._mouse_position); };
        OnMouseExit() += [this](UI::UIEvent &)
        {
            _hover_group = _hover_item = kNoHit;
            SetTooltip("");
            InvalidatePaint();
        };
        OnMouseClick() += [this](UI::UIEvent &event)
        {
            EnsureLayout();
            const size_t group = HitGroup(event._mouse_position);
            if (group == kNoHit) return;
            const size_t item = IsCollapsed(_groups[group]) || InTitle(_groups[group], event._mouse_position) ? kNoHit : HitItem(group, event._mouse_position);
            const String selected_group = _groups[group]._name;
            const String selected_id = item == kNoHit ? String() : _items[item]._id;
            Select(selected_group, selected_id);
            // The host may synchronously replace/filter items. No references into them survive this call.
            if (_on_selected) _on_selected(selected_group, selected_id);
            event._is_handled = true;
        };
        OnMouseDoubleClick() += [this](UI::UIEvent &event)
        {
            EnsureLayout();
            const size_t group = HitGroup(event._mouse_position);
            if (group == kNoHit) return;
            const String selected_group = _groups[group]._name;
            Select(selected_group, "");
            if (_on_selected) _on_selected(selected_group, "");
            event._is_handled = true;
        };
    }

    void MemorySnapshotTreemap::SetItems(Vector<MemorySnapshotTreemapItem> items)
    {
        if (_items == items) return;
        _items = std::move(items);
        _groups.clear();
        _item_rects.assign(_items.size(), Vector4f{});
        _total_bytes = _domain_bytes = 0u;
        _overflow = false;
        std::map<String, size_t> group_indices;
        for (size_t index = 0; index < _items.size(); ++index)
        {
            auto &item = _items[index];
            _domain_bytes = std::max(_domain_bytes, item._domain_bytes);
            if (!item._bytes) continue;
            if (item._group.empty()) item._group = "Unknown";
            if (item._bytes > std::numeric_limits<u64>::max() - _total_bytes)
            {
                _overflow = true;
                break;
            }
            _total_bytes += item._bytes;
            auto [found, added] = group_indices.emplace(item._group, _groups.size());
            if (added)
            {
                Group group;
                group._name = item._group;
                group._color_index = item._color_index;
                _groups.push_back(std::move(group));
            }
            auto &group = _groups[found->second];
            group._bytes += item._bytes;
            group._items.push_back(index);
            group._captured_bytes = std::max(group._captured_bytes, item._group_bytes);
        }
        std::sort(_groups.begin(), _groups.end(), [](const auto &a, const auto &b) { return a._bytes != b._bytes ? a._bytes > b._bytes : a._name < b._name; });
        for (auto &group: _groups)
            std::sort(group._items.begin(), group._items.end(),
                      [this](size_t a, size_t b)
                      {
                          if (_items[a]._bytes != _items[b]._bytes) return _items[a]._bytes > _items[b]._bytes;
                          if (_items[a]._id != _items[b]._id) return _items[a]._id < _items[b]._id;
                          return _items[a]._name < _items[b]._name;
                      });
        _layout_dirty = true;
        _hover_group = _hover_item = kNoHit;
        SetTooltip("");
        InvalidatePaint();
    }

    void MemorySnapshotTreemap::Select(const String &group, const String &id)
    {
        _selected_group = group;
        _selected_id = id;
        InvalidatePaint();
    }

    void MemorySnapshotTreemap::EnsureLayout()
    {
        const auto rect = GetContentRect();
        if (!_layout_dirty && rect.x == _layout_rect.x && rect.y == _layout_rect.y && rect.z == _layout_rect.z && rect.w == _layout_rect.w) return;
        _layout_rect = rect;
        _layout_dirty = false;
        if (_overflow || !_total_bytes || rect.z <= 0.0f || rect.w <= 0.0f) return;
        Vector<Tile> tiles;
        tiles.reserve(_groups.size());
        for (size_t index = 0; index < _groups.size(); ++index) tiles.push_back({index, _groups[index]._bytes});
        LayoutTiles(tiles, rect);
        for (const auto &tile: tiles) _groups[tile._index]._rect = tile._rect;
        for (auto &group: _groups)
        {
            tiles.clear();
            for (size_t index: group._items) tiles.push_back({index, _items[index]._bytes});
            LayoutTiles(tiles, group._rect);
            for (const auto &tile: tiles) _item_rects[tile._index] = tile._rect;
        }
    }

    size_t MemorySnapshotTreemap::HitGroup(Vector2f point) const
    {
        if (_overflow || !_total_bytes) return kNoHit;
        for (size_t index = 0; index < _groups.size(); ++index)
            if (Inside(point, _groups[index]._rect)) return index;
        return kNoHit;
    }

    size_t MemorySnapshotTreemap::HitItem(size_t group, Vector2f point) const
    {
        for (size_t index: _groups[group]._items)
            if (Inside(point, _item_rects[index])) return index;
        return kNoHit;
    }

    bool MemorySnapshotTreemap::InTitle(const Group &group, Vector2f point) const
    { return group._rect.z >= 70.0f && group._rect.w >= 26.0f && point.y < group._rect.y + kTitleHeight; }

    bool MemorySnapshotTreemap::IsCollapsed(const Group &group) const
    { return group._name != _selected_group && (group._rect.z < 120.0f || group._rect.w < 60.0f); }

    String MemorySnapshotTreemap::GroupTooltip(const Group &group) const
    {
        const u64 captured_group = group._captured_bytes ? group._captured_bytes : group._bytes;
        const u64 domain = _domain_bytes ? _domain_bytes : _total_bytes;
        return std::format("{}\nVisible: {} ({:.3f}% of original group)\nOriginal group: {} ({:.3f}% of captured domain)\n"
                           "{} visible objects | Click {} to expand all objects in this type.",
                           group._name, Bytes(group._bytes), 100.0 * static_cast<f64>(group._bytes) / captured_group, Bytes(captured_group),
                           100.0 * static_cast<f64>(captured_group) / domain, group._items.size(), IsCollapsed(group) ? "group" : "title");
    }

    String MemorySnapshotTreemap::ItemTooltip(size_t group, size_t item) const
    {
        const auto &entry = _items[item];
        const u64 captured_group = entry._group_bytes               ? entry._group_bytes
                                   : _groups[group]._captured_bytes ? _groups[group]._captured_bytes
                                                                    : _groups[group]._bytes;
        const u64 domain = entry._domain_bytes ? entry._domain_bytes : _domain_bytes ? _domain_bytes : _total_bytes;
        return std::format("{} / {}\n{}\n{:.3f}% of group | {:.3f}% of captured domain\n{}{}", _groups[group]._name, entry._name, Bytes(entry._bytes),
                           100.0 * static_cast<f64>(entry._bytes) / captured_group, 100.0 * static_cast<f64>(entry._bytes) / domain,
                           entry._id.empty() ? "Aggregate; individual identity unavailable.\n" : "", entry._details);
    }

    void MemorySnapshotTreemap::UpdateHover(Vector2f point)
    {
        EnsureLayout();
        const size_t group = HitGroup(point);
        const size_t item = group == kNoHit || IsCollapsed(_groups[group]) || InTitle(_groups[group], point) ? kNoHit : HitItem(group, point);
        if (group != _hover_group || item != _hover_item)
        {
            _hover_group = group;
            _hover_item = item;
            InvalidatePaint();
        }
        SetTooltip(group == kNoHit ? String() : item == kNoHit ? GroupTooltip(_groups[group]) : ItemTooltip(group, item));
    }

    void MemorySnapshotTreemap::RenderImpl(UI::UIRenderer &renderer)
    {
        EnsureLayout();
        const UI::UIColorTokens fallback;
        const auto &colors = GetTheme() ? GetTheme()->_colors : fallback;
        const bool light = colors._surface.r > 0.4f;
        renderer.PushScissor(_layout_rect);
        renderer.DrawQuad(_layout_rect, Brush(colors._surface));
        if (_overflow || !_total_bytes)
        {
            TextClipped(renderer, _overflow ? "Unavailable: captured byte total exceeds uint64." : "No nonzero bytes in this captured domain / filter.",
                        {_layout_rect.x + 8.0f, _layout_rect.y + 8.0f, _layout_rect.z - 16.0f, 24.0f}, 13.0f, colors._text_disabled, UI::EUIFontRole::kBody);
            renderer.PopScissor();
            return;
        }
        // Paint every fill first. Later neighboring fills must never cover a previous tile's boundary.
        for (const auto &group: _groups) renderer.DrawQuad(group._rect, Brush(GroupColor(group._color_index, light)));
        for (size_t group_index = 0; group_index < _groups.size(); ++group_index)
        {
            const auto &group = _groups[group_index];
            const auto base = GroupColor(group._color_index, light);
            if (IsCollapsed(group))
            {
                CollapsedLabel(renderer, GroupLabel(group._name), group._rect, colors._text_primary);
                continue;
            }
            for (size_t item_index: group._items)
            {
                const auto &item = _items[item_index];
                const auto rect = _item_rects[item_index];
                if (rect.z <= 0.0f || rect.w <= 0.0f) continue;
                const f32 label_y = std::max(rect.y + 4.0f, group._rect.y + kTitleHeight + 3.0f);
                const u64 captured_group = item._group_bytes ? item._group_bytes : group._captured_bytes ? group._captured_bytes : group._bytes;
                if (rect.z >= 65.0f && rect.y + rect.w - label_y >= 28.0f)
                    TextClipped(renderer, std::format("{}\n{:.1f}% of group", item._name, 100.0 * static_cast<f64>(item._bytes) / captured_group),
                                {rect.x + 5.0f, label_y, rect.z - 10.0f, rect.y + rect.w - label_y - 3.0f}, 11.5f, colors._text_primary,
                                UI::EUIFontRole::kBody);
            }
            if (group._rect.z >= 70.0f && group._rect.w >= 26.0f)
            {
                const Vector4f title(group._rect.x, group._rect.y, group._rect.z, kTitleHeight);
                auto title_color = base;
                title_color.r *= 0.8f;
                title_color.g *= 0.8f;
                title_color.b *= 0.8f;
                renderer.DrawQuad(title, Brush(title_color));
                const u64 captured_group = group._captured_bytes ? group._captured_bytes : group._bytes;
                const u64 domain = _domain_bytes ? _domain_bytes : _total_bytes;
                TextClipped(renderer, std::format("{}  {:.1f}% domain", GroupLabel(group._name), 100.0 * static_cast<f64>(captured_group) / domain),
                            {title.x + 5.0f, title.y + 2.0f, title.z - 10.0f, title.w - 2.0f}, 12.0f, colors._text_primary, UI::EUIFontRole::kEmphasis);
            }
        }
        // Title fills are complete too. Inset borders close every visible tile without later fills erasing shared edges.
        for (const auto &group: _groups)
            if (!IsCollapsed(group))
                for (size_t item_index: group._items)
                {
                    const auto rect = VisibleItemRect(_item_rects[item_index], group._rect);
                    if (rect.z > 0.0f && rect.w > 0.0f) renderer.DrawBorder(rect, Matrix4x4f::Identity(), Vector4f(1.0f), Vector4f(0.0f), colors._surface);
                }
        // Inset native borders stay inside the outer clip. Draw selection last so shared edges remain complete.
        for (size_t group_index = 0; group_index < _groups.size(); ++group_index)
        {
            const auto &group = _groups[group_index];
            const bool selected_group = group._name == _selected_group && _selected_id.empty();
            const bool hovered_group = IsCollapsed(group) && group_index == _hover_group;
            renderer.DrawBorder(group._rect, Matrix4x4f::Identity(), Vector4f(selected_group ? 2.0f : 1.0f), Vector4f(0.0f),
                                selected_group  ? colors._accent
                                : hovered_group ? colors._text_primary
                                                : colors._border);
            if (IsCollapsed(group)) continue;
            for (size_t item_index: group._items)
            {
                const auto &item = _items[item_index];
                const bool selected = group._name == _selected_group && !_selected_id.empty() && item._id == _selected_id;
                const auto rect = VisibleItemRect(_item_rects[item_index], group._rect);
                if (rect.z > 0.0f && rect.w > 0.0f && (selected || item_index == _hover_item))
                    renderer.DrawBorder(rect, Matrix4x4f::Identity(), Vector4f(selected ? 2.0f : 1.0f), Vector4f(0.0f),
                                        selected ? colors._accent : colors._text_primary);
            }
        }
        renderer.PopScissor();
    }
}// namespace Ailu::Editor
