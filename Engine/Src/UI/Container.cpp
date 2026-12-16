#include "Framework/Common/Log.h"
#include <algorithm>
#include "UI/Container.h"
#include "UI/Style/UITheme.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "UI/Basic.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "pch.h"

namespace Ailu
{
    namespace UI
    {
        namespace
        {
            LinearSlot *GetLinearSlot(UIElement *element)
            {
                return dynamic_cast<LinearSlot *>(element->GetSlot().get());
            }

            const LinearSlot *GetLinearSlot(const UIElement *element)
            {
                return dynamic_cast<const LinearSlot *>(element->GetSlot().get());
            }

            ESizePolicy GetSizePolicy(const UIElement *element, bool is_horizontal)
            {
                const LinearSlot *slot = GetLinearSlot(element);
                if (slot == nullptr)
                    return ESizePolicy::kAuto;
                return is_horizontal ? slot->_size_policy_h : slot->_size_policy_v;
            }

            f32 CanvasChildAvailableWidth(const CanvasSlot &slot, f32 inner_width)
            {
                if (inner_width < 0.0f)
                    return -1.0f;
                if (!slot._use_anchor_layout)
                    return std::max(0.0f, inner_width - slot._position.x);
                const f32 anchor_x = std::clamp(slot._position.x + slot._anchor.x * inner_width, 0.0f, inner_width);
                if (slot._alignment_h == EAlignment::kCenter)
                    return std::max(0.0f, 2.0f * std::min(anchor_x, inner_width - anchor_x));
                if (slot._alignment_h == EAlignment::kRight)
                    return anchor_x;
                return inner_width - anchor_x;
            }

            EAlignment GetCrossAlignment(const UIElement *element, bool vertical_layout)
            {
                const LinearSlot *slot = GetLinearSlot(element);
                if (slot == nullptr)
                    return EAlignment::kCenter;
                return slot->_cross_align;
            }

            UIBrush ColorBrush(const Color &color)
            {
                UIBrush brush;
                brush._type = EUIBrushType::kColor;
                brush._tint = color;
                return brush;
            }

            void SetVisualOverride(UIControlVisualOverride &style_override, const UIControlVisual &visual)
            {
                style_override.SetBackground(visual._background);
                style_override.SetContentColor(visual._content_color);
                style_override.SetBorderColor(visual._border_color);
                style_override.SetBorderWidth(visual._border_width);
                style_override.SetCornerRadius(visual._corner_radius);
            }
        }

#undef max
#pragma region Canvas
        Canvas::Canvas() : UIElement("Canvas")
        {
            _desired_rect = Vector4f(0.0f, 0.0f, 100.0f, 100.0f);
        }
        Canvas::~Canvas()
        {
        }

        Vector2f Canvas::MeasureDesiredSize()
        {
            return MeasureDesiredSize(-1.0f);
        }
        Vector2f Canvas::MeasureDesiredSize(f32 available_width)
        {
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                available_width = GetSlot()->_size.x;
            f32 w = 0.0f, h = 0.0f;
            const f32 inner_width = available_width >= 0.0f
                                        ? std::max(0.0f, available_width - _padding._l - _padding._r)
                                        : -1.0f;
            for (auto &c: _children)
            {
                if (c->IsLayoutCollapsed())
                    continue;
                auto &slot = c->GetSlotAs<CanvasSlot>();
                auto p = slot._position;
                const f32 child_width = slot._size_to_content ? CanvasChildAvailableWidth(slot, inner_width) : -1.0f;
                auto s = slot._size_to_content ? c->MeasureDesiredSize(child_width) : slot._size;
                w = std::max(w, p.x + s.x);
                h = std::max(h, p.y + s.y);
            }
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                w = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                h = GetSlot()->_size.y;
            return {w, h};
        }

        UIElement *Canvas::HitTest(Vector2f pos)
        {
            if (!IsVisible() || !_is_hit_test_visible)
                return nullptr;
            Vector2f lpos = TransformCoord(_inv_matrix, {pos, 0.0f}).xy;
            if (!IsPointInside(lpos))
                return nullptr;

            for (auto it = _children.rbegin(); it != _children.rend(); ++it)
            {
                if (auto *hit = (*it)->HitTest(pos))
                    return hit;
            }
            return WantsMouseEvents() ? this : nullptr;
        }

        void Canvas::MeasureAndArrange(f32 dt)
        {
            for (auto &c: _children)
            {
                if (c->IsLayoutCollapsed())
                    continue;
                auto &slot = c->GetSlotAs<CanvasSlot>();
                Vector2f pos = slot._position;
                const f32 child_width = slot._size_to_content ? CanvasChildAvailableWidth(slot, _content_rect.z) : -1.0f;
                Vector2f s = slot._size_to_content ? c->MeasureDesiredSize(child_width) : slot._size;
                if (slot._use_anchor_layout)
                {
                    const f32 align_x = slot._alignment_h == EAlignment::kCenter ? 0.5f :
                                        slot._alignment_h == EAlignment::kRight ? 1.0f : 0.0f;
                    const f32 align_y = slot._alignment_v == EAlignment::kCenter ? 0.5f :
                                        slot._alignment_v == EAlignment::kBottom ? 1.0f : 0.0f;
                    pos.x += _padding._l + slot._anchor.x * _content_rect.z - align_x * s.x;
                    pos.y += _padding._t + slot._anchor.y * _content_rect.w - align_y * s.y;
                }
                c->Arrange(pos.x, pos.y, s.x, s.y);
            }
        }

        void Canvas::RenderImpl(UIRenderer &r)
        {
            r.DrawVisual(_arrange_rect, _matrix, _resolved_visual, this);
            if (_clip_children)
                r.PushScissor(GetContentRect());
            for (auto &child: _children)
            {
                child->Render(r);
            }
            if (_clip_children)
                r.PopScissor();
        }

        void Canvas::ResolveStyle(const UIStyleContext &context)
        {
            _resolved_visual = context._theme ? context._theme->_element_visual_style._visual : UIControlVisual{};
            _style_override.ApplyTo(_resolved_visual);
        }

        const UIControlVisual *Canvas::GetVisual(EUIVisualState state) const
        {
            return &_resolved_visual;
        }
        Ref<UISlot> Canvas::CreateSlotForChild()
        {
            return MakeRef<CanvasSlot>();
        }

#pragma endregion

#pragma region LinearBox
        LinearBox::LinearBox(EOrientation orientation) : _orientation(orientation)
        {
            _name = std::format("{}_{}", orientation == EOrientation::kHorizontal ? "HorizontalBox" : "VerticalBox", ID());
        }
        Ref<UISlot> LinearBox::CreateSlotForChild()
        {
            return MakeRef<LinearSlot>();
        }
        Vector2f LinearBox::MeasureDesiredSize()
        {
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed && GetSizePolicy(this, false) == ESizePolicy::kFixed)
                return GetSlot()->_size;
            f32 total_len = 0.0f;
            f32 max_cross = 0.0f;
            Vector2f desired_size = Vector2f::kZero;
            for (auto &c: _children)
            {
                if (c->IsLayoutCollapsed())
                    continue;
                const auto &margin = c->GetSlot()->_margin;
                const auto &slot = c->GetSlotAs<LinearSlot>();
                Vector2f child_size = c->MeasureDesiredSize();

                // Keep desired-size calculation consistent with MeasureAndArrange. In particular, a vertical
                // container with fixed-height rows must report those fixed heights to a parent ScrollView.
                if (_orientation == EOrientation::kVertical && slot._size_policy_v == ESizePolicy::kFixed)
                    child_size.y = std::max(0.0f, slot._size.y);
                else if (_orientation == EOrientation::kHorizontal && slot._size_policy_h == ESizePolicy::kFixed)
                    child_size.x = std::max(0.0f, slot._size.x);
                if (_orientation == EOrientation::kVertical && slot._size_policy_h == ESizePolicy::kFixed)
                    child_size.x = std::max(0.0f, slot._size.x);
                else if (_orientation == EOrientation::kHorizontal && slot._size_policy_v == ESizePolicy::kFixed)
                    child_size.y = std::max(0.0f, slot._size.y);

                if (_orientation == EOrientation::kVertical)
                {
                    total_len += margin._t + child_size.y + margin._b;
                    // A Fill child gets its cross-axis size from the parent during arrangement. Its
                    // intrinsic width must not make an otherwise constrained vertical container wider.
                    const f32 child_cross_size = slot._size_policy_h == ESizePolicy::kFill ? 0.0f : child_size.x;
                    max_cross = std::max(max_cross, child_cross_size + margin._l + margin._r);
                }
                else
                {
                    total_len += margin._l + child_size.x + margin._r;
                    // A Fill child gets its cross-axis size from the parent during arrangement. Its
                    // intrinsic height must not make an otherwise constrained horizontal container taller.
                    const f32 child_cross_size = slot._size_policy_v == ESizePolicy::kFill ? 0.0f : child_size.y;
                    max_cross = std::max(max_cross, child_cross_size + margin._t + margin._b);
                }
            }

            if (_orientation == EOrientation::kVertical)
            {
                desired_size.x = max_cross + _padding._l + _padding._r;
                desired_size.y = total_len + _padding._t + _padding._b;
            }
            else
            {
                desired_size.x = total_len + _padding._l + _padding._r;
                desired_size.y = max_cross + _padding._t + _padding._b;
            }
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                desired_size.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                desired_size.y = GetSlot()->_size.y;
            return desired_size;
        }
        Vector2f LinearBox::MeasureDesiredSize(f32 available_width)
        {
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed && GetSizePolicy(this, false) == ESizePolicy::kFixed)
                return GetSlot()->_size;
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                available_width = GetSlot()->_size.x;
            if (!(available_width >= 0.0f))
                return MeasureDesiredSize();

            const f32 inner_width = std::max(0.0f, available_width - _padding._l - _padding._r);
            Vector2f desired_size = Vector2f::kZero;
            f32 total_len = 0.0f, max_cross = 0.0f;
            if (_orientation == EOrientation::kVertical)
            {
                for (auto &child: _children)
                {
                    if (child->IsLayoutCollapsed()) continue;
                    const auto &slot = child->GetSlotAs<LinearSlot>();
                    const auto &margin = slot._margin;
                    f32 child_width = -1.0f;
                    if (slot._size_policy_h == ESizePolicy::kFixed)
                        child_width = std::max(0.0f, slot._size.x);
                    else if (slot._size_policy_h == ESizePolicy::kFill)
                        child_width = std::max(0.0f, inner_width - margin._l - margin._r);
                    Vector2f child_size = child->MeasureDesiredSize(child_width);
                    if (slot._size_policy_h == ESizePolicy::kFixed) child_size.x = std::max(0.0f, slot._size.x);
                    if (slot._size_policy_v == ESizePolicy::kFixed) child_size.y = std::max(0.0f, slot._size.y);
                    total_len += margin._t + child_size.y + margin._b;
                    const f32 cross = slot._size_policy_h == ESizePolicy::kFill ? 0.0f : child_size.x;
                    max_cross = std::max(max_cross, cross + margin._l + margin._r);
                }
                desired_size = {max_cross + _padding._l + _padding._r, total_len + _padding._t + _padding._b};
            }
            else
            {
                Vector<Vector2f> sizes(_children.size(), Vector2f::kZero);
                Vector<f32> widths(_children.size(), 0.0f);
                f32 occupied_width = 0.0f, fill_margin_width = 0.0f, fill_rate_total = 0.0f;
                for (size_t i = 0; i < _children.size(); ++i)
                {
                    auto *child = _children[i].get();
                    if (child->IsLayoutCollapsed()) continue;
                    const auto &slot = child->GetSlotAs<LinearSlot>();
                    const auto &margin = slot._margin;
                    const f32 width = slot._size_policy_h == ESizePolicy::kFixed ? std::max(0.0f, slot._size.x) : -1.0f;
                    sizes[i] = child->MeasureDesiredSize(width);
                    if (slot._size_policy_h == ESizePolicy::kFixed) sizes[i].x = std::max(0.0f, slot._size.x);
                    if (slot._size_policy_v == ESizePolicy::kFixed) sizes[i].y = std::max(0.0f, slot._size.y);
                    if (slot._size_policy_h == ESizePolicy::kFill)
                    {
                        fill_margin_width += margin._l + margin._r;
                        fill_rate_total += std::max(0.0f, slot._fill_rate);
                    }
                    else
                    {
                        occupied_width += margin._l + sizes[i].x + margin._r;
                    }
                }
                const f32 remaining_width = std::max(0.0f, inner_width - occupied_width - fill_margin_width);
                for (size_t i = 0; i < _children.size(); ++i)
                {
                    auto *child = _children[i].get();
                    if (child->IsLayoutCollapsed()) continue;
                    const auto &slot = child->GetSlotAs<LinearSlot>();
                    const auto &margin = slot._margin;
                    widths[i] = slot._size_policy_h == ESizePolicy::kFill
                                    ? (fill_rate_total > 0.0f ? remaining_width * std::max(0.0f, slot._fill_rate) / fill_rate_total : 0.0f)
                                    : sizes[i].x;
                    const f32 width = slot._size_policy_h == ESizePolicy::kAuto ? -1.0f : widths[i];
                    sizes[i] = child->MeasureDesiredSize(width);
                    if (slot._size_policy_h == ESizePolicy::kFixed) sizes[i].x = std::max(0.0f, slot._size.x);
                    if (slot._size_policy_v == ESizePolicy::kFixed) sizes[i].y = std::max(0.0f, slot._size.y);
                    total_len += margin._l + widths[i] + margin._r;
                    const f32 cross = slot._size_policy_v == ESizePolicy::kFill ? 0.0f : sizes[i].y;
                    max_cross = std::max(max_cross, cross + margin._t + margin._b);
                }
                desired_size = {total_len + _padding._l + _padding._r, max_cross + _padding._t + _padding._b};
            }
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                desired_size.x = GetSlot()->_size.x;
            else if (GetSizePolicy(this, true) == ESizePolicy::kFill)
                desired_size.x = available_width;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed)
                desired_size.y = GetSlot()->_size.y;
            return desired_size;
        }
        void LinearBox::RenderImpl(UIRenderer &r)
        {
            r.DrawVisual(_arrange_rect, _matrix, _resolved_visual, this);
            for (auto &child: _children)
            {
                child->Render(r);
            }
        }

        void LinearBox::ResolveStyle(const UIStyleContext &context)
        {
            _resolved_visual = context._theme ? context._theme->_element_visual_style._visual : UIControlVisual{};
            _style_override.ApplyTo(_resolved_visual);
        }

        const UIControlVisual *LinearBox::GetVisual(EUIVisualState state) const
        {
            return &_resolved_visual;
        }
        void LinearBox::MeasureAndArrange(f32 dt)
        {
            if (_children.empty())
                return;

            const f32 inner_w = std::max(0.0f, _content_rect.z);
            const f32 inner_h = std::max(0.0f, _content_rect.w);
            const f32 content_x = _padding._l;
            const f32 content_y = _padding._t;
            f32 occupied_main_size = 0.0f;
            f32 fill_margin_size = 0.0f;
            f32 fill_rate_total = 0.0f;
            Vector<Vector2f> desired_sizes(_children.size(), Vector2f::kZero);

            // 统计主轴上非 Fill 元素占用的空间，以及 Fill 元素的权重和 margin。
            for (size_t i = 0; i < _children.size(); ++i)
            {
                auto &child = _children[i];
                if (child->IsLayoutCollapsed())
                    continue;
                const auto &slot = child->GetSlotAs<LinearSlot>();
                const Padding margin = slot._margin;
                f32 measure_width = -1.0f;
                if (slot._size_policy_h == ESizePolicy::kFixed)
                    measure_width = std::max(0.0f, slot._size.x);
                else if (_orientation == EOrientation::kVertical && slot._size_policy_h == ESizePolicy::kFill)
                    measure_width = std::max(0.0f, inner_w - margin._l - margin._r);
                desired_sizes[i] = child->MeasureDesiredSize(measure_width);
                const Vector2f desired_size = desired_sizes[i];
                const Vector2f slot_size = slot._size;

                if (_orientation == EOrientation::kVertical)
                {
                    const ESizePolicy main_policy = slot._size_policy_v;

                    if (main_policy == ESizePolicy::kFill)
                    {
                        fill_rate_total += std::max(0.0f, slot._fill_rate);
                        fill_margin_size += margin._t + margin._b;
                    }
                    else
                    {
                        const f32 child_h = main_policy == ESizePolicy::kFixed
                                        ? slot_size.y
                                        : desired_size.y;

                        occupied_main_size +=
                                margin._t +
                                std::max(0.0f, child_h) +
                                margin._b;
                    }
                }
                else
                {
                    const ESizePolicy main_policy = slot._size_policy_h;

                    if (main_policy == ESizePolicy::kFill)
                    {
                        fill_rate_total += std::max(0.0f, slot._fill_rate);
                        fill_margin_size += margin._l + margin._r;
                    }
                    else
                    {
                        const f32 child_w =
                                main_policy == ESizePolicy::kFixed
                                        ? slot_size.x
                                        : desired_size.x;

                        occupied_main_size +=
                                margin._l +
                                std::max(0.0f, child_w) +
                                margin._r;
                    }
                }
            }

            const f32 available_main_size =
                    _orientation == EOrientation::kVertical
                            ? inner_h
                            : inner_w;

            const f32 remaining_main_size = std::max(
                    0.0f,
                    available_main_size -
                            occupied_main_size -
                            fill_margin_size);

            f32 offset = 0.0f;

            for (size_t i = 0; i < _children.size(); ++i)
            {
                auto &child = _children[i];
                if (child->IsLayoutCollapsed())
                    continue;
                const auto &slot = child->GetSlotAs<LinearSlot>();
                const Padding margin = slot._margin;
                Vector2f desired_size = desired_sizes[i];
                const Vector2f slot_size = slot._size;

                f32 child_w = 0.0f;
                f32 child_h = 0.0f;
                f32 x = content_x;
                f32 y = content_y;

                if (_orientation == EOrientation::kVertical)
                {
                    // 主轴：高度
                    switch (slot._size_policy_v)
                    {
                        case ESizePolicy::kFixed:
                            child_h = std::max(0.0f, slot_size.y);
                            break;

                        case ESizePolicy::kAuto:
                            child_h = std::max(0.0f, desired_size.y);
                            break;

                        case ESizePolicy::kFill:
                        {
                            const f32 fill_rate =
                                    std::max(0.0f, slot._fill_rate);

                            child_h =
                                    fill_rate_total > 0.0f
                                            ? remaining_main_size *
                                                      (fill_rate / fill_rate_total)
                                            : 0.0f;
                            break;
                        }
                    }

                    // 交叉轴：宽度
                    switch (slot._size_policy_h)
                    {
                        case ESizePolicy::kFixed:
                            child_w = std::max(0.0f, slot_size.x);
                            break;

                        case ESizePolicy::kAuto:
                            child_w = std::max(0.0f, desired_size.x);
                            break;

                        case ESizePolicy::kFill:
                            child_w = std::max(
                                    0.0f,
                                    inner_w - margin._l - margin._r);
                            break;
                    }

                    desired_size = child->MeasureDesiredSize(child_w);
                    if (slot._size_policy_v == ESizePolicy::kAuto)
                        child_h = std::max(0.0f, desired_size.y);

                    const f32 available_cross_size = std::max(
                            0.0f,
                            inner_w - margin._l - margin._r);

                    switch (slot._cross_align)
                    {
                        case EAlignment::kFill:
                        case EAlignment::kLeft:
                            x = content_x + margin._l;
                            break;

                        case EAlignment::kCenter:
                            x = content_x +
                                margin._l +
                                (available_cross_size - child_w) * 0.5f;
                            break;

                        case EAlignment::kRight:
                            x = content_x +
                                inner_w -
                                child_w -
                                margin._r;
                            break;

                        default:
                            x = content_x + margin._l;
                            break;
                    }

                    y = content_y + offset + margin._t;

                    child->Arrange(x, y, child_w, child_h);

                    offset += margin._t + child_h + margin._b;
                }
                else
                {
                    // 主轴：宽度
                    switch (slot._size_policy_h)
                    {
                        case ESizePolicy::kFixed:
                            child_w = std::max(0.0f, slot_size.x);
                            break;

                        case ESizePolicy::kAuto:
                            child_w = std::max(0.0f, desired_size.x);
                            break;

                        case ESizePolicy::kFill:
                        {
                            const f32 fill_rate =
                                    std::max(0.0f, slot._fill_rate);

                            child_w =
                                    fill_rate_total > 0.0f
                                            ? remaining_main_size *
                                                      (fill_rate / fill_rate_total)
                                            : 0.0f;
                            break;
                        }
                    }

                    desired_size = child->MeasureDesiredSize(child_w);
                    if (slot._size_policy_v == ESizePolicy::kAuto)
                        child_h = std::max(0.0f, desired_size.y);

                    // 交叉轴：高度
                    switch (slot._size_policy_v)
                    {
                        case ESizePolicy::kFixed:
                            child_h = std::max(0.0f, slot_size.y);
                            break;

                        case ESizePolicy::kAuto:
                            child_h = std::max(0.0f, desired_size.y);
                            break;

                        case ESizePolicy::kFill:
                            child_h = std::max(
                                    0.0f,
                                    inner_h - margin._t - margin._b);
                            break;
                    }

                    const f32 available_cross_size = std::max(
                            0.0f,
                            inner_h - margin._t - margin._b);

                    switch (slot._cross_align)
                    {
                        case EAlignment::kFill:
                        case EAlignment::kTop:
                            y = content_y + margin._t;
                            break;

                        case EAlignment::kCenter:
                            y = content_y +
                                margin._t +
                                (available_cross_size - child_h) * 0.5f;
                            break;

                        case EAlignment::kBottom:
                            y = content_y +
                                inner_h -
                                child_h -
                                margin._b;
                            break;

                        default:
                            y = content_y + margin._t;
                            break;
                    }
                    x = content_x + offset + margin._l;
                    child->Arrange(x, y, child_w, child_h);
                    offset += margin._l + child_w + margin._r;
                }

                child->Update(dt);
            }
        }
#pragma endregion

#pragma region ScrollView
        ScrollView::ScrollView() : UIElement("ScrollView")
        {
            OnMouseScroll() += [this](UIEvent &e)
            {
                Vector2f old_target_offset = _target_offset;
                if (_is_vertical)
                {
                    _target_offset.y += e._scroll_delta;
                    _target_offset.y = std::clamp(_target_offset.y, _max_offset.y, 0.0f);
                }
                else
                {
                    _target_offset.x += e._scroll_delta;
                    _target_offset.x = std::clamp(_target_offset.x, _max_offset.x, 0.0f);
                }
                if (!NearbyEqual(old_target_offset, _target_offset))
                    InvalidatePaint();
                e._is_handled = true;
            };
            OnMouseMove() += [this](UIEvent &e)
            {
                const Vector2f local_mouse = TransformCoord(_inv_matrix, Vector3f{e._mouse_position, 0.0f}).xy;
                if (!_is_dragging_bar)
                {
                    bool old_is_hover_hbar = _is_hover_hbar;
                    bool old_is_hover_vbar = _is_hover_vbar;
                    _is_hover_hbar = HasHorizontalBar() && IsPointInside(local_mouse, CalculateHorizontalBarRect());
                    _is_hover_vbar = HasVerticalBar() && IsPointInside(local_mouse, CalculateVerticalBarRect());
                    _is_vertical = !_is_hover_hbar;
                    if (old_is_hover_hbar != _is_hover_hbar || old_is_hover_vbar != _is_hover_vbar)
                        InvalidatePaint();
                }
            };

            OnMouseDown() += [this](UIEvent &e)
            {
                const Vector2f local_mouse = TransformCoord(_inv_matrix, Vector3f{e._mouse_position, 0.0f}).xy;
                if (HasVerticalBar() && IsPointInside(local_mouse, CalculateVerticalBarRect()))
                {
                    _is_vertical = true;
                    _is_dragging_bar = true;
                    _drag_start_mouse = Input::GetGlobalMousePosAccurate();
                    _drag_start_offset = _target_offset.y;
                    e._is_handled = true;
                    _scroll_speed *= 100.0f;
                    InvalidatePaint();
                }
                else if (HasHorizontalBar() && IsPointInside(local_mouse, CalculateHorizontalBarRect()))
                {
                    _is_vertical = false;
                    _is_dragging_bar = true;
                    _drag_start_mouse = Input::GetGlobalMousePosAccurate();
                    _drag_start_offset = _target_offset.x;
                    e._is_handled = true;
                    _scroll_speed *= 100.0f;
                    InvalidatePaint();
                }
                else
                {
                }
            };
            OnMouseUp() += [this](UIEvent &e)
            {
                if (_is_dragging_bar)
                {
                    _is_dragging_bar = false;
                    e._is_handled = true;
                    _scroll_speed *= 0.01f;
                    InvalidatePaint();
                }
            };
            OnMouseExit() += [this](UIEvent &e)
            {
                if (!_is_dragging_bar)
                {
                    if (_is_hover_hbar || _is_hover_vbar)
                    {
                        _is_hover_hbar = false;
                        _is_hover_vbar = false;
                        InvalidatePaint();
                    }
                }
            };
        }
        void ScrollView::PreUpdate(f32 dt)
        {
            UIElement::PreUpdate(dt);
            Vector2f old_target_offset = _target_offset;
            if (_is_dragging_bar)
            {
                auto mpos = Input::GetGlobalMousePosAccurate();
                if (_is_vertical)
                {
                    f32 delta = mpos.y - _drag_start_mouse.y;
                    // 根据滚动条比例转换到内容偏移
                    const f32 viewport_height = GetScrollViewportSize().y;
                    f32 scrollable_height = _content_size.y - viewport_height;
                    if (scrollable_height > 0.0f && viewport_height > 0.0f)
                    {
                        f32 bar_movable_height = viewport_height - CalculateVerticalBarRect().w;// _bar_rect.w = 滚动条高度
                        if (bar_movable_height > 0.0f)
                        {
                            f32 offset_delta = -(delta * (scrollable_height / bar_movable_height));
                            _target_offset.y = std::clamp(_drag_start_offset + offset_delta, -scrollable_height, 0.0f);
                        }
                    }
                }
                else
                {
                    f32 delta = mpos.x - _drag_start_mouse.x;
                    const f32 viewport_width = GetScrollViewportSize().x;
                    f32 scrollable_width = _content_size.x - viewport_width;
                    if (scrollable_width > 0.0f && viewport_width > 0.0f)
                    {
                        f32 bar_movable_width = viewport_width - CalculateHorizontalBarRect().z;// _bar_rect.z = 滚动条宽度
                        if (bar_movable_width > 0.0f)
                        {
                            f32 offset_delta = -(delta * (scrollable_width / bar_movable_width));
                            _target_offset.x = std::clamp(_drag_start_offset + offset_delta, -scrollable_width, 0.0f);
                        }
                    }
                }
                if (!Input::IsKeyDown(EKey::kLBUTTON))
                {
                    bool needs_paint = _is_hover_hbar || _is_hover_vbar;
                    _is_hover_hbar = false;
                    _is_hover_vbar = false;
                    if (_is_dragging_bar)
                    {
                        _is_dragging_bar = false;
                        _scroll_speed *= 0.01f;
                        needs_paint = true;
                    }
                    if (needs_paint)
                        InvalidatePaint();
                }
            }
            constexpr f32 kScrollOffsetSnapEpsilon = 0.05f;
            Vector2f old_current_offset = _current_offset;
            Vector2f new_current_offset = Lerp(_current_offset, _target_offset, std::clamp(dt * _scroll_speed, 0.0f, 1.0f));
            if (std::abs(new_current_offset.x - _target_offset.x) <= kScrollOffsetSnapEpsilon &&
                std::abs(new_current_offset.y - _target_offset.y) <= kScrollOffsetSnapEpsilon)
            {
                new_current_offset = _target_offset;
            }
            if (!NearbyEqual(old_current_offset, new_current_offset))
            {
                _current_offset = new_current_offset;
                for (auto &c: _children)
                    c->InvalidateTransform();
            }
            if (!NearbyEqual(old_target_offset, _target_offset) || !NearbyEqual(old_current_offset, _current_offset))
                InvalidatePaint();
        }

        void ScrollView::ResetScrollOffset()
        {
            _current_offset = Vector2f::kZero;
            _target_offset = Vector2f::kZero;
            for (auto &child: _children)
                child->InvalidateTransform();
            InvalidateLayout();
        }

        void ScrollView::RenderImpl(UIRenderer &r)
        {
            if (const UIControlVisual *visual = GetCurrentVisual())
                r.DrawVisual(_arrange_rect, _matrix, *visual, this);
            r.PushScissor(GetScrollViewportRect());
            for (auto &child: _children)
            {
                child->Render(r);
            }
            r.PopScissor();
            // Vertical scrollbar
            if (HasVerticalBar())
            {
                _vbar_rect = CalculateVerticalBarRect();
                const auto &sb_style = _resolved_style._vertical_scrollbar;
                const UIBrush *thumb = &sb_style._thumb;
                if (!IsInteractiveEnabled())
                    thumb = &sb_style._thumb_disabled;
                else if (_is_dragging_bar && _is_vertical)
                    thumb = &sb_style._thumb_pressed;
                else if (_is_hover_vbar)
                    thumb = &sb_style._thumb_hovered;
                r.DrawQuad(_vbar_rect, _matrix, *thumb);
            }
            // Horizontal scrollbar
            if (HasHorizontalBar())
            {
                _hbar_rect = CalculateHorizontalBarRect();
                const auto &sb_style = _resolved_style._horizontal_scrollbar;
                const UIBrush *thumb = &sb_style._thumb;
                if (!IsInteractiveEnabled())
                    thumb = &sb_style._thumb_disabled;
                else if (_is_dragging_bar && !_is_vertical)
                    thumb = &sb_style._thumb_pressed;
                else if (_is_hover_hbar)
                    thumb = &sb_style._thumb_hovered;
                r.DrawQuad(_hbar_rect, _matrix, *thumb);
            }
        }

        void ScrollView::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
                _resolved_style = context._theme->_scroll_view_style;
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_style = s_default_theme._scroll_view_style;
            }
            _style_override.ApplyTo(_resolved_style);
        }

        const UIControlVisual *ScrollView::GetVisual(EUIVisualState state) const
        {
            switch (state)
            {
                case EUIVisualState::kHovered:
                    return &_resolved_style._hovered;
                case EUIVisualState::kFocused:
                    return &_resolved_style._focused;
                case EUIVisualState::kDisabled:
                    return &_resolved_style._disabled;
                default:
                    return &_resolved_style._normal;
            }
        }
        void ScrollView::PostDeserialize()
        {
            UIElement::PostDeserialize();
            _content_size = Vector2f::kZero;
            for (auto &c: _children)
                if (!c->IsLayoutCollapsed())
                    _content_size = Max(c->MeasureDesiredSize(), _content_size);
            UpdateScrollBarVisibility();
            _max_offset = Min(Vector2f::kZero, GetScrollViewportSize() - _content_size);
        }
        void ScrollView::MeasureAndArrange(f32 dt)
        {
            _has_vertical_bar = false;
            _has_horizontal_bar = false;
            for (u32 pass = 0u; pass < 4u; ++pass)
            {
                const bool old_vertical_bar = _has_vertical_bar;
                const bool old_horizontal_bar = _has_horizontal_bar;
                const Vector2f viewport_size = GetScrollViewportSize();
                _content_size = Vector2f::kZero;
                for (auto &child: _children)
                {
                    if (child->IsLayoutCollapsed()) continue;
                    const auto &slot = child->GetSlotAs<LinearSlot>();
                    const f32 child_width = slot._size_policy_h == ESizePolicy::kFixed
                                                ? std::max(0.0f, slot._size.x)
                                                : slot._size_policy_h == ESizePolicy::kFill ? viewport_size.x : -1.0f;
                    Vector2f child_size = child->MeasureDesiredSize(child_width);
                    if (slot._size_policy_h == ESizePolicy::kFixed) child_size.x = std::max(0.0f, slot._size.x);
                    if (slot._size_policy_v == ESizePolicy::kFixed) child_size.y = std::max(0.0f, slot._size.y);
                    _content_size = Max(_content_size, child_size);
                }
                UpdateScrollBarVisibility();
                if (old_vertical_bar == _has_vertical_bar && old_horizontal_bar == _has_horizontal_bar)
                    break;
            }
            const Vector2f viewport_size = GetScrollViewportSize();
            _max_offset = Min(Vector2f::kZero, viewport_size - _content_size);
            _target_offset = Max(_max_offset, Min(Vector2f::kZero, _target_offset));
            const Vector2f old_offset = _current_offset;
            _current_offset = Max(_max_offset, Min(Vector2f::kZero, _current_offset));
            for (auto &c: _children)
            {
                if (c->IsLayoutCollapsed())
                    continue;
                if (!NearbyEqual(old_offset, _current_offset))
                    c->InvalidateTransform();
                const auto &slot = c->GetSlotAs<LinearSlot>();
                const f32 measure_width = slot._size_policy_h == ESizePolicy::kFixed
                                              ? std::max(0.0f, slot._size.x)
                                              : slot._size_policy_h == ESizePolicy::kFill ? viewport_size.x : -1.0f;
                const Vector2f s = c->MeasureDesiredSize(measure_width);
                const f32 content_width = slot._size_policy_h == ESizePolicy::kFixed
                                               ? std::max(0.0f, slot._size.x)
                                               : _has_horizontal_bar ? (std::max)(viewport_size.x, s.x) : viewport_size.x;
                const f32 content_height = _has_vertical_bar ? (std::max)(viewport_size.y, s.y) : s.y;
                c->Arrange(_padding._l, _padding._t, content_width, content_height);
                c->MeasureAndArrange(dt);
            }
        }
        void ScrollView::PostArrange()
        {
            //_max_offset = Min(Vector2f::kZero, _arrange_rect.zw - _content_size);
            //_max_offset = Min(Vector2f::kZero, _arrange_rect.zw - _content_size);
            //LOG_INFO("ScrollView::PostArrange: view{} update max_offset, y is {}",_name, _max_offset.y);
        }
        Vector2f ScrollView::MeasureDesiredSize()
        {
            return GetSlot()->_size;
        }
        Ref<UISlot> ScrollView::CreateSlotForChild()
        {
            return MakeRef<LinearSlot>();
        }
        bool ScrollView::HasVerticalBar() const
        {
            return _has_vertical_bar && _content_rect.w > 0.0f;
        }
        bool ScrollView::HasHorizontalBar() const
        {
            return _has_horizontal_bar && _content_rect.z > 0.0f;
        }
        Vector2f ScrollView::GetScrollViewportSize() const
        {
            return {(std::max)(0.0f, _content_rect.z - (_has_vertical_bar ? kScrollBarWidth : 0.0f)),
                    (std::max)(0.0f, _content_rect.w - (_has_horizontal_bar ? kScrollBarWidth : 0.0f))};
        }
        Vector4f ScrollView::GetScrollViewportRect() const
        {
            const Vector2f size = GetScrollViewportSize();
            const Vector2f origin = _content_rect.xy;
            if (size.x <= 0.0f || size.y <= 0.0f)
            {
                const Vector2f position = TransformCoord(_matrix, {origin.x, origin.y, 0.0f}).xy;
                return {position, Vector2f::kZero};
            }
            const Vector2f corners[] = {
                TransformCoord(_matrix, {origin.x, origin.y, 0.0f}).xy,
                TransformCoord(_matrix, {origin.x + size.x, origin.y, 0.0f}).xy,
                TransformCoord(_matrix, {origin.x, origin.y + size.y, 0.0f}).xy,
                TransformCoord(_matrix, {origin.x + size.x, origin.y + size.y, 0.0f}).xy
            };
            Vector2f min_pos = corners[0], max_pos = corners[0];
            for (const Vector2f &corner: corners)
            {
                min_pos = Min(min_pos, corner);
                max_pos = Max(max_pos, corner);
            }
            return {min_pos, max_pos - min_pos};
        }
        void ScrollView::UpdateScrollBarVisibility()
        {
            const f32 viewport_width = (std::max)(0.0f, _content_rect.z);
            const f32 viewport_height = (std::max)(0.0f, _content_rect.w);
            _has_vertical_bar = _content_size.y > viewport_height;
            _has_horizontal_bar = _content_size.x > viewport_width - (_has_vertical_bar ? kScrollBarWidth : 0.0f);
            _has_vertical_bar = _content_size.y > viewport_height - (_has_horizontal_bar ? kScrollBarWidth : 0.0f);
            _has_horizontal_bar = _content_size.x > viewport_width - (_has_vertical_bar ? kScrollBarWidth : 0.0f);
        }
        Vector4f ScrollView::CalculateVerticalBarRect() const
        {
            if (!HasVerticalBar())
                return Vector4f::kZero;
            const f32 viewport_height = GetScrollViewportSize().y;
            f32 bar_height = viewport_height * (viewport_height / _content_size.y);
            f32 bar_y = -_current_offset.y * (viewport_height / _content_size.y) + _content_rect.y;
            return {_content_rect.x + _content_rect.z - kScrollBarWidth, bar_y, kScrollBarWidth, bar_height};
        }
        Vector4f ScrollView::CalculateHorizontalBarRect() const
        {
            if (!HasHorizontalBar())
                return Vector4f::kZero;
            const f32 viewport_width = GetScrollViewportSize().x;
            f32 bar_width = viewport_width * (viewport_width / _content_size.x);
            f32 bar_x = -_current_offset.x * (viewport_width / _content_size.x) + _content_rect.x;
            return {bar_x, _content_rect.y + _content_rect.w - kScrollBarWidth, bar_width, kScrollBarWidth};
        }
        UIElement *ScrollView::HitTest(Vector2f pos)
        {
            if (!IsVisible())
                return nullptr;
            Vector2f local_pos = TransformCoord(_inv_matrix, Vector3f{pos, 0.0f}).xy;
            if (!IsPointInside(local_pos))
                return nullptr;

            if ((HasVerticalBar() && IsPointInside(local_pos, CalculateVerticalBarRect())) ||
                (HasHorizontalBar() && IsPointInside(local_pos, CalculateHorizontalBarRect())))
                return this;
            const Vector2f viewport_size = GetScrollViewportSize();
            if (!IsPointInside(local_pos, {_content_rect.x, _content_rect.y, viewport_size.x, viewport_size.y}))
                return this;

            for (auto &child: _children)
                if (auto *hit = child->HitTest(pos))
                    return hit;

            return this;
        }
#pragma endregion

#pragma region ListView
        ListView::ListView()
        {
            _content_box = AddChild<VerticalBox>();
            _content_box->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            OnMouseMove() += [this](UIEvent &e)
            {
                UIElement *hovered_item = nullptr;
                for (int i = 0; i < _content_box->GetChildren().size(); i++)
                {
                    auto &child = _content_box->GetChildren()[i];
                    if (!child->IsVisible())
                        continue;
                    if (UIElement::IsPointInside(e._mouse_position, child->GetArrangeRect()))
                    {
                        hovered_item = child.get();
                        break;
                    }
                }
                if (_hovered_item != hovered_item)
                {
                    _hovered_item = hovered_item;
                    InvalidatePaint();
                }
            };

            OnMouseExit() += [this](UIEvent &e)
            {
                if (_hovered_item == nullptr)
                    return;
                _hovered_item = nullptr;
                InvalidatePaint();
            };

            OnMouseClick() += [this](UIEvent &e)
            {
                UIElement *selected_item = nullptr;
                for (auto &child : _content_box->GetChildren())
                {
                    if (!child->IsVisible())
                        continue;
                    if (UIElement::IsPointInside(e._mouse_position, child->GetArrangeRect()))
                    {
                        selected_item = child.get();
                        break;
                    }
                }
                if (selected_item == nullptr)
                    return;

                const i32 index = _content_box->IndexOf(selected_item);
                if (index == -1)
                    return;

                const bool control_down = Input::IsKeyDown(EKey::kCONTROL) || Input::IsKeyDown(EKey::kLCONTROL) ||
                                           Input::IsKeyDown(EKey::kRCONTROL) || Input::IsKeyDownAccurate(EKey::kCONTROL) ||
                                           Input::IsKeyDownAccurate(EKey::kLCONTROL) || Input::IsKeyDownAccurate(EKey::kRCONTROL);
                const bool shift_down = Input::IsKeyDown(EKey::kSHIFT) || Input::IsKeyDown(EKey::kLSHIFT) ||
                                        Input::IsKeyDown(EKey::kRSHIFT) || Input::IsKeyDownAccurate(EKey::kSHIFT) ||
                                        Input::IsKeyDownAccurate(EKey::kLSHIFT) || Input::IsKeyDownAccurate(EKey::kRSHIFT);
                auto is_selected = [this](i32 item_index)
                {
                    return std::find(_selected_indices.begin(), _selected_indices.end(), item_index) != _selected_indices.end();
                };
                auto add_index = [this, &is_selected](i32 item_index)
                {
                    if (!is_selected(item_index))
                        _selected_indices.push_back(item_index);
                };

                if (shift_down && _selection_anchor >= 0 && _selection_anchor < static_cast<i32>(_content_box->GetChildren().size()))
                {
                    if (!control_down)
                        _selected_indices.clear();
                    const i32 begin = std::min(_selection_anchor, index);
                    const i32 end = std::max(_selection_anchor, index);
                    for (i32 i = begin; i <= end; ++i)
                        add_index(i);
                }
                else if (control_down)
                {
                    auto it = std::find(_selected_indices.begin(), _selected_indices.end(), index);
                    if (it != _selected_indices.end())
                        _selected_indices.erase(it);
                    else
                        _selected_indices.push_back(index);
                    _selection_anchor = index;
                }
                else
                {
                    _selected_indices = {index};
                    _selection_anchor = index;
                }

                if (is_selected(index))
                    _selected_item = selected_item;
                else if (_selected_indices.empty())
                    _selected_item = nullptr;
                else
                    _selected_item = _content_box->GetChildren()[_selected_indices.back()].get();
                _on_item_clicked_delegate.Invoke(selected_item, index);
                InvalidatePaint();
                e._is_handled = true;
            };
        }
        void ListView::AddItem(Ref<UIElement> item)
        {
            _content_box->AddChild(item);
            InvalidateHierarchy();
        }
        void ListView::ClearItems()
        {
            _hovered_item = nullptr;
            _selected_item = nullptr;
            _selected_indices.clear();
            _selection_anchor = -1;
            _content_box->ClearChildren();
            InvalidateHierarchy();
        }
        void ListView::SetSelectedIndex(i32 index)
        {
            Vector<i32> indices;
            if (index >= 0 && index < static_cast<i32>(_content_box->GetChildren().size()))
                indices.push_back(index);
            SetSelectedIndices(indices);
        }
        void ListView::ScrollItemIntoView(i32 index)
        {
            const auto &items = _content_box->GetChildren();
            if (index < 0 || index >= static_cast<i32>(items.size()) || items[index]->IsLayoutCollapsed())
                return;
            const Vector4f item_rect = items[index]->GetArrangeRect();
            const f32 item_top = TransformCoord(_inv_matrix, Vector3f{item_rect.x, item_rect.y, 0.0f}).y;
            const f32 item_bottom = TransformCoord(
                _inv_matrix, Vector3f{item_rect.x, item_rect.y + item_rect.w, 0.0f}).y;
            const f32 viewport_height = GetScrollViewportSize().y;
            if (viewport_height <= 0.0f)
                return;
            const f32 top = item_top - _current_offset.y + _target_offset.y;
            const f32 bottom = item_bottom - _current_offset.y + _target_offset.y;
            f32 offset = _target_offset.y;
            if (top < _content_rect.y)
                offset += _content_rect.y - top;
            else if (bottom > _content_rect.y + viewport_height)
                offset -= bottom - (_content_rect.y + viewport_height);
            offset = std::clamp(offset, _max_offset.y, 0.0f);
            if (!NearbyEqual(offset, _target_offset.y))
            {
                _target_offset.y = offset;
                InvalidateLayout();
            }
        }
        void ListView::SetSelectedIndices(const Vector<i32> &indices)
        {
            _selected_indices.clear();
            for (i32 index : indices)
            {
                if (index >= 0 && index < static_cast<i32>(_content_box->GetChildren().size()) &&
                    std::find(_selected_indices.begin(), _selected_indices.end(), index) == _selected_indices.end())
                    _selected_indices.push_back(index);
            }
            _selected_item = _selected_indices.empty()
                ? nullptr : _content_box->GetChildren()[_selected_indices.back()].get();
            _selection_anchor = _selected_indices.empty() ? -1 : _selected_indices.back();
            InvalidatePaint();
        }
        void ListView::SizeToContent(bool enable)
        {
            if (_is_size_to_content == enable)
                return;
            _is_size_to_content = enable;
            InvalidateLayout();
        }
        void ListView::SetBackgroundBrush(const UIBrush &brush)
        {
            _background_brush = brush;
            _is_background_brush_set = true;
            InvalidatePaint();
        }
        void ListView::SetBorder(Color color, f32 width)
        {
            _border_color = color;
            _border_width = width;
            InvalidatePaint();
        }
        void ListView::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }
        void ListView::ResolveStyle(const UIStyleContext &context)
        {
            ScrollView::ResolveStyle(context);
            if (context._theme)
            {
                _resolved_list_style = context._theme->_list_view_style;
                if (const auto *named_style = context._theme->FindListViewStyle(_style_id))
                    _resolved_list_style = *named_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_list_style = s_default_theme._list_view_style;
            }
            if (!_is_background_brush_set)
                _background_brush = _resolved_list_style._background;
            _corner_radius = _resolved_list_style._corner_radius;
            _border_color = _resolved_list_style._border_color;
            _border_width = _resolved_list_style._border_width;
        }
        Vector2f ListView::MeasureDesiredSize()
        {
            Vector2f size = ScrollView::MeasureDesiredSize();
            if (_is_size_to_content && _content_box != nullptr)
                size.y = _content_box->MeasureDesiredSize().y;
            return size;
        }
        Vector2f ListView::MeasureDesiredSize(f32 available_width)
        {
            Vector2f size = ScrollView::MeasureDesiredSize();
            if (_is_size_to_content && _content_box != nullptr)
            {
                f32 content_width = available_width;
                if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                    content_width = GetSlot()->_size.x;
                size.y = _content_box->MeasureDesiredSize(content_width).y;
            }
            return size;
        }

        void ListView::PostDeserialize()
        {
            _content_box = nullptr;
            for (auto &child: _children)
                if ((_content_box = dynamic_cast<VerticalBox *>(child.get())) != nullptr)
                    break;
            if (_content_box == nullptr)
            {
                _content_box = AddChild<VerticalBox>();
                _content_box->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            }
            _hovered_item = nullptr;
            _selected_item = nullptr;
            _selected_indices.clear();
            _selection_anchor = -1;
            ScrollView::PostDeserialize();
        }

        void ListView::RenderImpl(UIRenderer &r)
        {
            if (_background_brush._type != EUIBrushType::kNone && _background_brush._tint.a > 0.0f)
            {
                UIBrush background_brush = _background_brush;
                if (background_brush._type == EUIBrushType::kBackdropBlur && _backdrop_source_rect.z > 1.0f &&
                    _backdrop_source_rect.w > 1.0f)
                {
                    background_brush._uv_rect = {
                            (_abs_rect.x - _backdrop_source_rect.x) / _backdrop_source_rect.z,
                            (_abs_rect.y - _backdrop_source_rect.y) / _backdrop_source_rect.w,
                            _abs_rect.z / _backdrop_source_rect.z,
                            _abs_rect.w / _backdrop_source_rect.w};
                }
                background_brush = r.ResolveBackdropBrush(this, background_brush);
                r.DrawQuad(_arrange_rect, _matrix, background_brush, _corner_radius);
            }
            if (_border_width > 0.0f && _border_color.a > 0.0f)
                r.DrawBorder(_arrange_rect, _matrix, Vector4f(_border_width), _corner_radius, _border_color);

            r.PushScissor(GetScrollViewportRect());
            for (auto &c: _content_box->GetChildren())
            {
                if (!c->IsVisible())
                    continue;
                const Color *item_color = nullptr;
                const i32 index = _content_box->IndexOf(c.get());
                if (std::find(_selected_indices.begin(), _selected_indices.end(), index) != _selected_indices.end())
                    item_color = &_resolved_list_style._item_selected_color;
                else if (c.get() == _hovered_item)
                    item_color = &_resolved_list_style._item_hovered_color;
                if (item_color != nullptr)
                    r.DrawQuad(c->GetArrangeRect(), Matrix4x4f::Identity(), ColorBrush(*item_color));
            }
            for (auto &child: _children)
            {
                if (auto *text = child->As<Text>())
                    text->_color = _resolved_list_style._item_text_color;
                child->Render(r);
            }
            r.PopScissor();

            if (HasVerticalBar())
            {
                _vbar_rect = CalculateVerticalBarRect();
                const auto &sb_style = _resolved_style._vertical_scrollbar;
                const UIBrush *thumb = &sb_style._thumb;
                if (!IsInteractiveEnabled())
                    thumb = &sb_style._thumb_disabled;
                else if (_is_dragging_bar && _is_vertical)
                    thumb = &sb_style._thumb_pressed;
                else if (_is_hover_vbar)
                    thumb = &sb_style._thumb_hovered;
                r.DrawQuad(_vbar_rect, _matrix, *thumb);
            }
            if (HasHorizontalBar())
            {
                _hbar_rect = CalculateHorizontalBarRect();
                const auto &sb_style = _resolved_style._horizontal_scrollbar;
                const UIBrush *thumb = &sb_style._thumb;
                if (!IsInteractiveEnabled())
                    thumb = &sb_style._thumb_disabled;
                else if (_is_dragging_bar && !_is_vertical)
                    thumb = &sb_style._thumb_pressed;
                else if (_is_hover_hbar)
                    thumb = &sb_style._thumb_hovered;
                r.DrawQuad(_hbar_rect, _matrix, *thumb);
            }

        }

#pragma endregion

#pragma region Dropdown
        Dropdown::Dropdown() : Dropdown(Vector<String>())
        {
        }
        void Dropdown::CreateContent()
        {
            _border = AddChild<Border>();
            _root = _border->AddChild<HorizontalBox>();
            _root->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _text = _root->AddChild<Text>();
            _text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _button = _root->AddChild<Text>("");
            _button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFill).Size({20.0f, 20.0f});
            _button->_horizontal_align = EAlignment::kCenter;
        }
        Dropdown::Dropdown(const Vector<String> &items) : UIElement("Dropdown")
        {
            SetFocusable(true);
            CreateContent();
            _items = items;
            OnMouseClick() += [this](UIEvent &e)
            {
                if (_is_dropdown_open)
                {
                    UIManager::Get()->HidePopup();
                    _is_dropdown_open = false;
                    return;
                }
                if (_on_popup_opening)
                    _on_popup_opening();
                const auto abs_rect = GetArrangeRect();
                if (_popup_builder)
                {
                    Ref<UIElement> popup = _popup_builder({abs_rect.z, abs_rect.w});
                    if (popup != nullptr)
                    {
                        UIManager::Get()->ShowPopupAt(abs_rect.x, abs_rect.y + abs_rect.w, popup, [this]()
                        { _is_dropdown_open = false; }, nullptr, false, _render_popup_backdrop);
                        _is_dropdown_open = true;
                        return;
                    }
                }
                auto list_view = MakeRef<ListView>();
                UIBrush transparent_brush;
                transparent_brush._type = EUIBrushType::kColor;
                transparent_brush._tint = Colors::kTransparent;
                list_view->SetBackgroundBrush(transparent_brush);
                list_view->SetSlot(MakeRef<LinearSlot>());
                list_view->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kAuto);
                list_view->Name(std::format("Dropdown_{}", _name));
                list_view->GetSlot()->Size({abs_rect.z, list_view->GetSlot()->_size.y});
                for (u16 i = 0; i < (u16) _items.size(); i++)
                {
                    Ref<UIElement> item = _popup_item_builder ? _popup_item_builder(i) : MakeRef<Text>(_items[i]);
                    if (item == nullptr)
                        item = MakeRef<Text>(_items[i]);
                    item->OnMouseClick() += [this, i](UIEvent &e)
                    {
                        LOG_INFO("Dropdown item clicked: {}", _items[i]);
                        SetSelectedIndex(i);
                        UIManager::Get()->HidePopup();
                    };
                    list_view->AddItem(item);
                }
                list_view->SizeToContent(true);
                Vector2f size = list_view->MeasureDesiredSize();
                if (size.y > 200.0f)
                {
                    list_view->SizeToContent(false);
                    list_view->SetViewportHeight(200.0f);
                }
                Vector2f popup_size = list_view->MeasureDesiredSize();
                popup_size.x = abs_rect.z;
                list_view->GetSlot()->Size(popup_size);
                list_view->SetStyleId("DropdownPopup");
                if (_popup_backdrop_texture != nullptr && _popup_backdrop_source_rect.z > 1.0f && _popup_backdrop_source_rect.w > 1.0f)
                    list_view->SetBackdropSourceRect(_popup_backdrop_source_rect);
                UIManager::Get()->ShowPopupAt(abs_rect.x, abs_rect.y + abs_rect.w, list_view, [this]()
                                              { _is_dropdown_open = false; }, nullptr, false, _render_popup_backdrop);
                _is_dropdown_open = true;
            };
        }
        void Dropdown::SetMixed(bool mixed)
        {
            if (_is_mixed == mixed)
                return;
            _is_mixed = mixed;
            if (_text != nullptr)
                _text->SetText(GetSelectedText());
            InvalidatePaint();
        }
        void Dropdown::SetSelectedIndex(i32 index, bool notify)
        {
            SetMixed(false);
            if (_selected_index == index)
            {
                if (_selected_index >= 0 && _selected_index < static_cast<i32>(_items.size()))
                    _text->SetText(_items[_selected_index]);
                return;
            }
            _selected_index = index;
            if (notify)
                _on_selected_changed_delegate.Invoke(_selected_index);
            if (_selected_index >= 0 && _selected_index < static_cast<i32>(_items.size()))
                _text->SetText(_items[_selected_index]);
            if (_is_dropdown_open)
                _is_dropdown_open = false;
            InvalidatePaint();
        }

        String Dropdown::GetSelectedText() const
        {
            if (_is_mixed)
                return "Multiple values";
            if (_selected_index >= 0 && _selected_index < static_cast<i32>(_items.size()))
                return _items[_selected_index];
            return _items.empty() ? "null" : _items[0];
        }

        void Dropdown::SetDisplayText(const String &text)
        {
            if (_text == nullptr)
                return;
            _text->SetText(text, false);
            InvalidatePaint();
        }
        void Dropdown::SetPopupBackdrop(Render::Texture *texture, const Vector4f &source_rect)
        {
            _popup_backdrop_texture = texture;
            _popup_backdrop_source_rect = source_rect;
        }
        void Dropdown::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }
        void Dropdown::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
            {
                const UIButtonStyle *theme_style = context._theme->FindButtonStyle(_style_id);
                if (theme_style)
                    _resolved_style = *theme_style;
                else
                    _resolved_style = context._theme->_button_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_style = s_default_theme._button_style;
            }
            _style_override.ApplyTo(_resolved_style);
            _text->FontSize(_resolved_style._font_size, false);
            _button->FontSize(_resolved_style._font_size, false);
            _border->SetPadding(Padding(_resolved_style._padding));
        }
        const UIControlVisual *Dropdown::GetVisual(EUIVisualState state) const
        {
            switch (state)
            {
                case EUIVisualState::kHovered:
                    return &_resolved_style._hovered;
                case EUIVisualState::kPressed:
                    return &_resolved_style._pressed;
                case EUIVisualState::kFocused:
                    return &_resolved_style._focused;
                case EUIVisualState::kDisabled:
                    return &_resolved_style._disabled;
                default:
                    return &_resolved_style._normal;
            }
        }
        Vector2f Dropdown::MeasureDesiredSize()
        {
            EnsureStyleResolved();
            Vector2f size = GetSlot()->_size;
            if (GetSizePolicy(this, true) == ESizePolicy::kAuto)
            {
                size.x = 0.0f;
                for (auto &c: _children)
                {
                    if (c.get() != _border || c->IsLayoutCollapsed())
                        continue;
                    auto margin = c->GetSlot()->_margin;
                    auto c_size = c->MeasureDesiredSize();
                    size.x += c_size.x + margin._l + margin._r;
                }
            }
            if (GetSizePolicy(this, false) == ESizePolicy::kAuto)
            {
                size.y = 0.0f;
                for (auto &c: _children)
                {
                    if (c.get() != _border || c->IsLayoutCollapsed())
                        continue;
                    auto margin = c->GetSlot()->_margin;
                    auto c_size = c->MeasureDesiredSize();
                    size.y = std::max(size.y, c_size.y + margin._t + margin._b);
                }
            }
            if (GetSizePolicy(this, true) == ESizePolicy::kAuto)
                size.x = std::max(size.x, _resolved_style._min_size.x);
            if (GetSizePolicy(this, false) == ESizePolicy::kAuto)
                size.y = std::max(size.y, _resolved_style._min_size.y);
            return size;
        }
        void Dropdown::RenderImpl(UIRenderer &r)
        {
            if (const UIControlVisual *visual = GetCurrentVisual())
            {
                _text->_color = visual->_content_color;

                r.DrawVisual(_arrange_rect, _matrix, *visual, this);
            }
            _root->Render(r);
            if (const auto *visual = GetCurrentVisual())
            {
                const Vector2f center{_arrange_rect.x + _arrange_rect.z - _resolved_style._padding._r - 10.0f,
                                      _arrange_rect.y + _arrange_rect.w * 0.5f};
                r.DrawLine(center + Vector2f{-3.0f, -1.5f}, center + Vector2f{0.0f, 1.5f},
                           _matrix, 1.0f, visual->_content_color);
                r.DrawLine(center + Vector2f{0.0f, 1.5f}, center + Vector2f{3.0f, -1.5f},
                           _matrix, 1.0f, visual->_content_color);
            }
        }
        void Dropdown::PostDeserialize()
        {
            UIElement::PostDeserialize();
            _border = nullptr;
            _root = nullptr;
            _text = nullptr;
            _button = nullptr;
            for (const auto &child: _children)
            {
                auto *border = dynamic_cast<Border *>(child.get());
                if (border == nullptr || border->GetChildren().empty())
                    continue;
                auto *root = dynamic_cast<HorizontalBox *>(border->GetChildren()[0].get());
                if (root == nullptr || root->GetChildren().size() < 2)
                    continue;
                auto *text = dynamic_cast<Text *>(root->GetChildren()[0].get());
                auto *button = dynamic_cast<Text *>(root->GetChildren()[1].get());
                if (text == nullptr || button == nullptr)
                    continue;
                _border = border;
                _root = root;
                _text = text;
                _button = button;
                break;
            }
            if (_border == nullptr)
            {
                LOG_WARNING("Dropdown({}): rebuilding missing content hierarchy", _name);
                CreateContent();
            }
            _text->SetText(GetSelectedText());
            _button->SetText("");
            _button->GetSlot()->Size({GetSlot()->_size.y, GetSlot()->_size.y});
        }
        UIElement *Dropdown::HitTest(Vector2f pos)
        {
            if (!IsVisible())
                return nullptr;
            Vector2f lpos = TransformCoord(_inv_matrix, Vector3f{pos, 0.0f}).xy;
            return IsPointInside(lpos) ? this : nullptr;
        }
        void Dropdown::PostArrange()
        {
            InvalidateTransform();
            _border->SetPadding(Padding(_resolved_style._padding));
            _border->Arrange(0.0f, 0.0f, _content_rect.z, _content_rect.w);
        }
#pragma endregion

#pragma region CollapsibleView
        CollapsibleView::CollapsibleView() : CollapsibleView("CollapsibleView")
        {
            if (auto slot = GetLinearSlot(this))
                slot->SizePolicy(ESizePolicy::kAuto, ESizePolicy::kAuto);
        }
        CollapsibleView::CollapsibleView(String title) : UIElement("CollapsibleView")
        {
            if (auto slot = GetLinearSlot(this))
                slot->SizePolicy(ESizePolicy::kAuto, ESizePolicy::kAuto);
            _header = AddChild<HorizontalBox>();
            _header->GetSlot()->Size({_header->GetSlot()->_size.x, s_header_height});
            _title_text = title;
            _title = _header->AddChild<Text>(title);
            _title->OnMouseClick() += [this](UIEvent &e)
            {
                SetCollapsed(!_is_collapsed, false);
                LOG_INFO("CollapsibleView: collapsed {}", _is_collapsed);
            };
            auto content = AddChild<Border>();
            _content = content;
        }
        void CollapsibleView::Update(f32 dt)
        {
            UIElement::Update(dt);
            //_header->Update(dt);
            //_content->Update(dt);
        }
        void CollapsibleView::SetCollapsed(bool collapsed, bool animated)
        {
            if (_is_collapsed == collapsed && _is_animated == animated)
                return;
            _is_collapsed = collapsed;
            _is_animated = animated;
            _content->SetVisible(!_is_collapsed);
            InvalidateLayout();
        }
        void CollapsibleView::SetStyleId(const UIStyleId &id)
        {
            if (_style_id == id)
                return;
            _style_id = id;
            InvalidateStyle();
        }

        void CollapsibleView::ResolveStyle(const UIStyleContext &context)
        {
            if (context._theme)
            {
                const UICollapsibleViewStyle *theme_style = context._theme->FindCollapsibleViewStyle(_style_id);
                _resolved_style = theme_style != nullptr ? *theme_style : context._theme->_collapsible_view_style;
            }
            else
            {
                static UITheme s_default_theme = UITheme::DefaultDark();
                _resolved_style = s_default_theme._collapsible_view_style;
            }

            _style_override.ApplyTo(_resolved_style);
            if (auto *header = dynamic_cast<LinearBox *>(_header))
            {
                SetVisualOverride(header->GetStyleOverride(), _resolved_style._header);
                const Padding &style_padding = _resolved_style._header_padding;
                header->SetPadding(style_padding);
                header->InvalidateStyle();
                header->EnsureStyleResolved();
            }
            if (auto *content = dynamic_cast<Border *>(_content))
            {
                SetVisualOverride(content->GetStyleOverride(), _resolved_style._content);
                content->InvalidateStyle();
                content->EnsureStyleResolved();

                const Vector4f border_width = _resolved_style._content._border_width;
                const Padding &content_padding = _resolved_style._content_padding;
                const Padding combined_padding(border_width.x + content_padding._l,
                                               border_width.y + content_padding._t,
                                               border_width.z + content_padding._r,
                                               border_width.w + content_padding._b);
                content->SetPadding(combined_padding);
            }
            if (_title != nullptr)
            {
                _title->GetStyleOverride().SetContentColor(_resolved_style._header._content_color);
                _title->GetStyleOverride().SetFontSize(_resolved_style._title_font_size);
                _title->SetFontRole(_resolved_style._title_font_role);
                String display_title = _title_text;
                if (_resolved_style._uppercase_title)
                    for (char &ch : display_title)
                        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
                _title->SetText(display_title, false);
                _title->InvalidateStyle(EStyleInvalidation::kLayoutAndPaint);
            }
        }

        Vector2f CollapsibleView::MeasureDesiredSize()
        {
            EnsureStyleResolved();
            const f32 header_height = _header->IsLayoutCollapsed() ? 0.0f :
                                      (std::max)(0.0f, _resolved_style._header_height);
            Vector2f sz;
            if (!_is_collapsed && !_content->IsLayoutCollapsed() && !_content->GetChildren().empty())
                sz = _content->MeasureDesiredSize();
            if (!_header->IsLayoutCollapsed())
                sz.x = std::max(sz.x, _header->MeasureDesiredSize().x);
            sz.y += header_height;
            return sz;
        }
        Vector2f CollapsibleView::MeasureDesiredSize(f32 available_width)
        {
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                available_width = GetSlot()->_size.x;
            if (!(available_width >= 0.0f))
                return MeasureDesiredSize();
            EnsureStyleResolved();
            const f32 header_height = _header->IsLayoutCollapsed() ? 0.0f :
                                      (std::max)(0.0f, _resolved_style._header_height);
            Vector2f sz;
            if (!_is_collapsed && !_content->IsLayoutCollapsed() && !_content->GetChildren().empty())
                sz = _content->MeasureDesiredSize(available_width);
            if (!_header->IsLayoutCollapsed())
                sz.x = std::max(sz.x, _header->MeasureDesiredSize(available_width).x);
            sz.y += header_height;
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed) sz.x = GetSlot()->_size.x;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed) sz.y = GetSlot()->_size.y;
            return sz;
        }
        void CollapsibleView::SetTitle(const String &title)
        {
            _title_text = title;
            _title->SetText(title);
            InvalidateStyle(EStyleInvalidation::kLayoutAndPaint);
        }
        String CollapsibleView::GetTitle() const
        {
            return _title_text;
        }
        void CollapsibleView::RenderImpl(UIRenderer &r)
        {
            _header->Render(r);
            if (!_is_collapsed)
                _content->Render(r);
        }
        void CollapsibleView::PostDeserialize()
        {
            _header = _children[0].get();
            _content = _children[1].get();
            _title = nullptr;
            for (const auto &child : _header->GetChildren())
                if (auto *text = dynamic_cast<UI::Text *>(child.get())) { _title = text; break; }
            if (_title == nullptr) _title = _header->AddChild<UI::Text>(_title_text);
            if (_title_text.empty()) _title_text = _title->GetText();
            _title->OnMouseClick() += [this](UIEvent &e)
            {
                SetCollapsed(!_is_collapsed, false);
                LOG_INFO("CollapsibleView: collapsed {}", _is_collapsed);
            };
        }
        void CollapsibleView::MeasureAndArrange(f32 dt)
        {
            EnsureStyleResolved();
            const f32 header_height = _header->IsLayoutCollapsed() ? 0.0f :
                                      (std::max)(0.0f, _resolved_style._header_height);
            if (!_header->IsLayoutCollapsed())
                _header->Arrange(0.0f, 0.0f, _content_rect.z, header_height);
            if (!_is_collapsed && !_content->IsLayoutCollapsed())
            {
                Vector2f sz = _content->GetChildren().empty() ? Vector2f::kZero : _content->MeasureDesiredSize(_content_rect.z);
                _content->Arrange(0.0f, header_height, _content_rect.z, sz.y);
            }
        }
#pragma endregion
#pragma region SplitView
        SplitView::SplitView() : UIElement("SplitView")
        {
            _on_child_add += [this](UIElement *child)
            {
                if (_children.size() > 2)
                {
                    LOG_WARNING("SplitView: splitview({}) can only have two child!", _name);
                    RemoveChild(_children.back());
                }
            };
            OnMouseMove() += [this](UIEvent &e)
            {
                if (_children.size() != 2 || _children[0]->IsLayoutCollapsed() || _children[1]->IsLayoutCollapsed())
                {
                    _is_hover_bar = false;
                    _is_dragging_bar = false;
                    return;
                }
                bool is_hover_bar = IsPointInside(e._mouse_position, CalculateSplitBarRect(true));
                if (is_hover_bar != _is_hover_bar)
                {
                    _is_hover_bar = is_hover_bar;
                }
                if (_is_hover_bar || _is_dragging_bar)
                    Application::Get().SetCursor(_is_horizontal ? ECursorType::kSizeEW : ECursorType::kSizeNS,
                                                 ECursorPriority::kHigh);
                else
                    Application::Get().SetCursor(ECursorType::kArrow);

                if (_is_dragging_bar)
                {
                    Vector2f local_pos = e._mouse_position - _abs_rect.xy;
                    if (_is_horizontal)
                    {
                        SetRatio(local_pos.x / _abs_rect.z);
                    }
                    else
                    {
                        SetRatio(local_pos.y / _abs_rect.w);
                    }
                    e._is_handled = true;
                }
            };
            OnMouseDown() += [this](UIEvent &e)
            {
                if (_is_hover_bar)
                {
                    _is_dragging_bar = true;
                    Application::Get().SetCursor(_is_horizontal ? ECursorType::kSizeEW : ECursorType::kSizeNS,
                                                 ECursorPriority::kHigh);
                    e._is_handled = true;
                }
            };
            OnMouseUp() += [this](UIEvent &e)
            {
                if (_is_dragging_bar)
                {
                    _is_dragging_bar = false;
                    e._is_handled = true;
                }
            };
        }
        void SplitView::Update(f32 dt)
        {
            UIElement::Update(dt);
        }
        void SplitView::SetRatio(f32 ratio)
        {
            ratio = std::clamp(ratio, 0.1f, 0.9f);
            if (NearbyEqual(_ratio, ratio))
                return;
            _ratio = ratio;
            InvalidateLayout();
        }
        UIElement *SplitView::HitTest(Vector2f pos)
        {
            if (!IsVisible())
                return nullptr;
            Vector2f local_pos = TransformCoord(_inv_matrix, {pos, 0.0f}).xy;
            if (!IsPointInside(local_pos))
                return nullptr;
            if (_children.size() == 2 && !_children[0]->IsLayoutCollapsed() && !_children[1]->IsLayoutCollapsed() &&
                IsPointInside(pos, CalculateSplitBarRect(true)))
                return this;
            return UIElement::HitTest(pos);
        }
        void SplitView::RenderImpl(UIRenderer &r)
        {
            r.DrawVisual(_arrange_rect, _matrix, _resolved_visual, this);
            for (auto &child: _children)
            {
                child->Render(r);
            }
            if (_children.size() != 2 || _children[0]->IsLayoutCollapsed() || _children[1]->IsLayoutCollapsed())
                return;
            Vector4f bar_rect = CalculateSplitBarRect(false);
            constexpr f32 kDividerVisualScale = 0.70f;
            if (_is_horizontal)
            {
                bar_rect.x += bar_rect.z * (1.0f - kDividerVisualScale) * 0.5f;
                bar_rect.z *= kDividerVisualScale;
            }
            else
            {
                bar_rect.y += bar_rect.w * (1.0f - kDividerVisualScale) * 0.5f;
                bar_rect.w *= kDividerVisualScale;
            }
            UIBrush bar_brush;
            bar_brush._type = EUIBrushType::kColor;
            bar_brush._tint = _is_hover_bar ? _resolved_split_view_style._divider_hovered_color :
                                               _resolved_split_view_style._divider_color;
            r.DrawQuad(bar_rect, _matrix, bar_brush);
        }

        void SplitView::ResolveStyle(const UIStyleContext &context)
        {
            _resolved_split_view_style = context._theme ? context._theme->_split_view_style : UISplitViewStyle{};
            _resolved_visual = _resolved_split_view_style._visual;
            _style_override.ApplyTo(_resolved_visual);
        }

        const UIControlVisual *SplitView::GetVisual(EUIVisualState state) const
        {
            return &_resolved_visual;
        }
        void SplitView::PostDeserialize()
        {
        }
        Vector4f SplitView::CalculateSplitBarRect(bool is_absolute) const
        {
            Vector4f bar_rect = is_absolute ? _abs_rect : _content_rect;
            if (_is_horizontal)
            {
                bar_rect.x += bar_rect.z * _ratio - kSplitBarThickness * 0.5f;
                bar_rect.z = kSplitBarThickness;
            }
            else
            {
                bar_rect.y += bar_rect.w * _ratio - kSplitBarThickness * 0.5f;
                bar_rect.w = kSplitBarThickness;
            }
            return bar_rect;
        }
        Vector2f SplitView::MeasureDesiredSize(f32 available_width)
        {
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed)
                available_width = GetSlot()->_size.x;
            if (!(available_width >= 0.0f) || _children.size() != 2)
                return UIElement::MeasureDesiredSize();
            if (_children[0]->IsLayoutCollapsed() && _children[1]->IsLayoutCollapsed())
                return Vector2f::kZero;

            const f32 inner_width = std::max(0.0f, available_width - _padding._l - _padding._r);
            Vector2f desired = Vector2f::kZero;
            if (_children[0]->IsLayoutCollapsed() || _children[1]->IsLayoutCollapsed())
            {
                UIElement *child = _children[0]->IsLayoutCollapsed() ? _children[1].get() : _children[0].get();
                desired = child->MeasureDesiredSize(inner_width);
            }
            else if (_is_horizontal)
            {
                const f32 first_width = std::max(0.0f, inner_width * _ratio - kSplitBarThickness * 0.5f);
                const f32 second_width = std::max(0.0f, inner_width - inner_width * _ratio - kSplitBarThickness * 0.5f);
                const Vector2f first = _children[0]->MeasureDesiredSize(first_width);
                const Vector2f second = _children[1]->MeasureDesiredSize(second_width);
                desired = {first_width + kSplitBarThickness + second_width, std::max(first.y, second.y)};
            }
            else
            {
                const Vector2f first = _children[0]->MeasureDesiredSize(inner_width);
                const Vector2f second = _children[1]->MeasureDesiredSize(inner_width);
                desired = {std::max(first.x, second.x), first.y + kSplitBarThickness + second.y};
            }
            desired.x += _padding._l + _padding._r;
            desired.y += _padding._t + _padding._b;
            if (GetSizePolicy(this, true) == ESizePolicy::kFixed) desired.x = GetSlot()->_size.x;
            else if (GetSizePolicy(this, true) == ESizePolicy::kFill) desired.x = available_width;
            if (GetSizePolicy(this, false) == ESizePolicy::kFixed) desired.y = GetSlot()->_size.y;
            return desired;
        }
        void SplitView::MeasureAndArrange(f32 dt)
        {
            if (_children.size() != 2)
            {
                LOG_WARNING("SplitView: splitview({}) must have exactly two children!", _name);
                return;
            }
            if (_children[0]->IsLayoutCollapsed() || _children[1]->IsLayoutCollapsed())
            {
                _is_hover_bar = false;
                _is_dragging_bar = false;
                for (auto &child: _children)
                    if (!child->IsLayoutCollapsed())
                        child->Arrange(0.0f, 0.0f, _content_rect.z, _content_rect.w);
                return;
            }
            if (_is_horizontal)
            {
                const f32 split_pos = _content_rect.z * _ratio;
                const f32 half_bar = kSplitBarThickness * 0.5f;
                _children[0]->Arrange(0.0f, 0.0f, std::max(0.0f, split_pos - half_bar), _content_rect.w);
                _children[1]->Arrange(split_pos + half_bar, 0.0f, std::max(0.0f, _content_rect.z - split_pos - half_bar), _content_rect.w);
            }
            else
            {
                const f32 split_pos = _content_rect.w * _ratio;
                const f32 half_bar = kSplitBarThickness * 0.5f;
                _children[0]->Arrange(0.0f, 0.0f, _content_rect.z, std::max(0.0f, split_pos - half_bar));
                _children[1]->Arrange(0.0f, split_pos + half_bar, _content_rect.z, std::max(0.0f, _content_rect.w - split_pos - half_bar));
            }
        }
#pragma endregion
    }// namespace UI
}// namespace Ailu
