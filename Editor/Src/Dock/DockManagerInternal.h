#pragma once
#include "Framework/Common/Log.h"
#include "Dock/DockManager.h"
#include "Framework/Common/Allocator.hpp"
#include "Dock/GraphicsAnalyzerLayoutMigration.h"
#include "Common/EditorStyle.h"
#include "EditorApp.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Window.h"
#include "Render/Texture.h"
#include "Framework/Events/Event.h"
#include "UI/Basic.h"
#include "UI/DragDrop.h"
#include "UI/Widget.h"
#include "UI/UIFramework.h"
#include "UI/UILayer.h"
#include "UI/UIRenderer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <memory>
#include <ranges>

#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/GraphicsContext.h"

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            UI::UIBrush ColorBrush(const Color &color)
            {
                UI::UIBrush brush;
                brush._type = UI::EUIBrushType::kColor;
                brush._tint = color;
                return brush;
            }

            // Shared transient paint for tab, split and workspace targets; no layout or input mutation.
            Vector2f PlaceDockPreview(Vector2f cursor, Vector2f size, Vector2f window_size, f32 angle)
            {
                constexpr f32 kCursorGap = 24.0f;
                constexpr f32 kWindowInset = 4.0f;
                const f32 cosine = std::abs(std::cos(angle)), sine = std::abs(std::sin(angle));
                const Vector2f rotated_size = {size.x * cosine + size.y * sine, size.x * sine + size.y * cosine};
                Vector2f corner = cursor + Vector2f{kCursorGap, kCursorGap};
                if (corner.x + rotated_size.x > window_size.x - kWindowInset)
                    corner.x = cursor.x - kCursorGap - rotated_size.x;
                if (corner.y + rotated_size.y > window_size.y - kWindowInset)
                    corner.y = cursor.y - kCursorGap - rotated_size.y;
                corner.x = std::clamp(corner.x, kWindowInset, std::max(kWindowInset, window_size.x - rotated_size.x - kWindowInset));
                corner.y = std::clamp(corner.y, kWindowInset, std::max(kWindowInset, window_size.y - rotated_size.y - kWindowInset));
                return corner + (rotated_size - size) * 0.5f;
            }

            Vector4f DockCancelDropRect(Vector2f position, Vector2f size, f32 title_height)
            {
                return {position, Vector2f{std::max(0.0f, size.x), std::clamp(title_height, 0.0f, std::max(0.0f, size.y))}};
            }

            void DrawDockTargetBackdrop(Window *window, Vector4f rect)
            {
                // Dim only the hovered destination; draw hints afterward so their contrast is preserved in either theme.
                constexpr f32 kTargetDimOpacity = 0.30f;
                UI::UIRenderer::Get()->DrawWindowQuad(window, rect, ColorBrush(Color(0.0f, 0.0f, 0.0f, kTargetDimOpacity)));
            }

            void DrawDockDropTarget(Window *window, Vector4f rect, const String &label, bool dashed = true, bool fill = true)
            {
                if (rect.z < 4.0f || rect.w < 4.0f)
                    return;
                auto *renderer = UI::UIRenderer::Get();
                const Color accent = g_editor_style._dock_hint_border_color;
                if (fill)
                    renderer->DrawWindowQuad(window, rect, ColorBrush(g_editor_style._dock_hint_color), Vector4f(6.0f));
                const f32 thickness = dashed ? 1.0f : std::clamp(g_editor_style._dock_hint_border_thickness, 1.0f, 2.0f);
                const f32 step = dashed ? 10.0f : std::max(rect.z, rect.w);
                for (f32 offset = 0.0f; offset < rect.z; offset += step)
                {
                    const f32 length = std::min(dashed ? 6.0f : rect.z, rect.z - offset);
                    renderer->DrawWindowQuad(window, {rect.x + offset, rect.y, length, thickness}, ColorBrush(accent));
                    renderer->DrawWindowQuad(window, {rect.x + offset, rect.y + rect.w - thickness, length, thickness}, ColorBrush(accent));
                }
                for (f32 offset = 0.0f; offset < rect.w; offset += step)
                {
                    const f32 length = std::min(dashed ? 6.0f : rect.w, rect.w - offset);
                    renderer->DrawWindowQuad(window, {rect.x, rect.y + offset, thickness, length}, ColorBrush(accent));
                    renderer->DrawWindowQuad(window, {rect.x + rect.z - thickness, rect.y + offset, thickness, length}, ColorBrush(accent));
                }
                const Vector2f text_size = renderer->CalculateTextSize(label, 12);
                if (!label.empty() && text_size.x + 24.0f <= rect.z && text_size.y + 8.0f <= rect.w)
                {
                    if (rect.w <= 40.0f)
                    {
                        renderer->DrawWindowText(window, label, rect.xy + (rect.zw - text_size) * 0.5f, 12.0f, accent);
                        return;
                    }
                    const Vector2f badge_size = text_size + Vector2f{16.0f, 6.0f};
                    const Vector2f badge_pos = rect.xy + (rect.zw - badge_size) * 0.5f;
                    renderer->DrawWindowQuad(window, {badge_pos, badge_size}, ColorBrush(g_editor_style._window_bg_color), Vector4f(5.0f));
                    renderer->DrawWindowText(window, label, badge_pos + Vector2f{8.0f, 3.0f}, 12.0f, accent);
                }
            }

            void SaveDockLayoutState(DockWindow *window, String &out_state)
            {
                out_state.clear();
                if (window == nullptr)
                    return;

                JsonArchive ar;
                window->SaveDockLayoutState(ar);
                out_state = ar.SaveToString();
                if (out_state == "{}")
                    out_state.clear();
            }

            void LoadDockLayoutState(DockWindow *window, const String &saved_state)
            {
                if (window == nullptr)
                    return;

                if (!saved_state.empty())
                {
                    JsonArchive ar;
                    if (ar.LoadFromString(saved_state))
                    {
                        window->LoadDockLayoutState(ar);
                    }
                    else
                    {
                        LOG_WARNING("DockManager: failed to parse dock layout state for {}", window->GetType()->FullName());
                    }
                }
                window->OnDockLayoutLoaded();
            }
        }

        struct DockNode : public std::enable_shared_from_this<DockNode>
        {
            inline static constexpr f32 kSplitLineWidth = 4.0f;
            enum class EType
            {
                kSplit,//左右/上下分割
                kTab,  //包含多个dockwindow
                kLeaf  //只有一页的tab
            };
            static void SafeRemove(Ref<DockNode> node)
            {
                if (node)
                    node->RemoveNode();
            }
            DockNode(Window *win = Application::FocusedWindow()) : _own_window(win), _id(s_global_id++) {}
            //other为空时，则表示停靠至主窗口
            void DockTo(DockNode *other, EDockArea area);
            u32 HoverEdge(Vector2f pos, DockNode **out);
            bool IsHover(Vector2f pos) const;
            bool HoverDragArea(Vector2f pos) const;
            bool IsHoverSplitLine(Vector2f pos) const;
            void AdjustSplitRatio(f32 ratio);
            void SetDockedWindowState(bool is_docked);
            void NormalizeTabNode();
            Ref<DockNode> Clone() const
            {
                auto n = MakeRef<DockNode>();
                n->_type = _type;
                n->_left = _left;
                n->_right = _right;
                n->_is_vertical_split = _is_vertical_split;
                n->_split_ratio = _split_ratio;
                n->_parent = _parent;
                n->_position = _position;
                n->_size = _size;
                n->_own_window = _own_window;
                if (_type == EType::kLeaf)
                    n->_window = _window;
                else if (_type == EType::kTab)
                    n->_tab = _tab;
                return n;
            }
            void ResetContent()
            {
                _type = EType::kLeaf;
                _left = nullptr;
                _right = nullptr;
                _window = nullptr;
                _tab = nullptr;
                _is_vertical_split = true;
                _split_ratio = 0.5f;
            }
            void MoveContentFrom(DockNode *other)
            {
                if (other == nullptr || other == this)
                    return;
                _type = other->_type;
                _left = std::move(other->_left);
                _right = std::move(other->_right);
                _is_vertical_split = other->_is_vertical_split;
                _split_ratio = other->_split_ratio;
                _window = std::move(other->_window);
                _tab = std::move(other->_tab);
                if (_left)
                    _left->_parent = this;
                if (_right)
                    _right->_parent = this;
                other->ResetContent();
            }
            Ref<DockNode> ExtractContent(DockNode *new_parent)
            {
                auto extracted = MakeRef<DockNode>(_own_window);
                extracted->_parent = new_parent;
                extracted->_position = _position;
                extracted->_size = _size;
                extracted->_flags = _flags & ~EDockWindowFlag::kFullSize;
                extracted->_own_window = _own_window;
                extracted->_is_valid = _is_valid;
                extracted->MoveContentFrom(this);
                return extracted;
            }
            static void ConfigureSplitNode(DockNode *parent, Ref<DockNode> first, Ref<DockNode> second, bool is_vertical, bool is_second_prime)
            {
                AL_ASSERT(parent != nullptr);
                parent->_type = EType::kSplit;
                parent->_window = nullptr;
                parent->_tab = nullptr;
                parent->_is_vertical_split = is_vertical;
                parent->_split_ratio = 0.5f;
                if (is_second_prime)
                {
                    parent->_left = second;
                    parent->_right = first;
                }
                else
                {
                    parent->_left = first;
                    parent->_right = second;
                }
                if (parent->_left)
                    parent->_left->_parent = parent;
                if (parent->_right)
                    parent->_right->_parent = parent;
            }
            bool ContainsNode(const DockNode *node) const;
            bool ContainsWidget(UI::Widget *widget) const
            {
                if (widget == nullptr)
                    return false;
                if (_type == EType::kLeaf)
                {
                    return _window && (_window->TitleWidget() == widget || _window->ContentWidget() == widget);
                }
                if (_type == EType::kTab)
                {
                    if (_tab && _tab->TitleWidget() == widget)
                        return true;
                    if (_tab)
                    {
                        for (const auto &tab_item : *_tab)
                        {
                            if (tab_item->ContainsWidget(widget))
                                return true;
                        }
                    }
                    return false;
                }
                return (_left && _left->ContainsWidget(widget)) || (_right && _right->ContainsWidget(widget));
            }
            void UpdateLayout(f32 dt)
            {
                PROFILE_BLOCK_CPU("DockNode::UpdateLayout")
                auto inset_panel_rect = [](Vector2f position, Vector2f size) -> Vector4f
                {
                    const f32 gap = g_editor_style._dock_panel_gap;
                    const Vector2f inset_pos = position + Vector2f(gap, gap);
                    const Vector2f inset_size = Max(size - Vector2f(gap * 2.0f, gap * 2.0f), DockWindow::kMinSize);
                    return {inset_pos, inset_size};
                };
                if (_type == EType::kLeaf)
                {
                    if (!_window)
                        return;
                    const bool is_docked = _parent != nullptr || (_flags & EDockWindowFlag::kFullSize) != 0u;
                    const u32 docked_flags = EDockWindowFlag::kNoMove | EDockWindowFlag::kNoResize;
                    const u32 old_flags = _window->_flags;
                    if (is_docked)
                        _window->_flags |= docked_flags;
                    else
                        _window->_flags &= ~docked_flags;
                    if (_window->_flags != old_flags)
                        _window->InvalidateDockState();
                    _window->SetRect(inset_panel_rect(_position, _size));
                }
                else if (_type == EType::kSplit)
                {
                    if (_left)
                    {
                        _left->_position = _position;
                        if (_is_vertical_split)
                        {
                            _left->_size = Vector2f(_size.x * _split_ratio, _size.y);
                        }
                        else
                        {
                            _left->_size = Vector2f(_size.x, _size.y * _split_ratio);
                        }
                        _left->UpdateLayout(dt);
                    }
                    if (_right)
                    {
                        Vector2f left_size = _size * _split_ratio;
                        if (_is_vertical_split)
                        {
                            _right->_position = Vector2f(_position.x + left_size.x, _position.y);
                            _right->_size = Vector2f(_size.x - left_size.x, _size.y);
                        }
                        else
                        {
                            _right->_position = Vector2f(_position.x, _position.y + left_size.y);
                            _right->_size = Vector2f(_size.x, _size.y - left_size.y);
                        }
                        _right->UpdateLayout(dt);
                    }
                }
                else
                {
                    if (!_tab)
                        return;
                    const Vector4f rect = inset_panel_rect(_position, _size);
                    _tab->_flags = _flags;
                    _tab->_position = rect.xy;
                    _tab->_size = rect.zw;
                    _tab->UpdateLayout();
                }
            }

            void Update(f32 dt)
            {
                PROFILE_BLOCK_CPU("DockNode::Update")
                if (_type == EType::kSplit)
                {
                        if (_left)
                            _left->Update(dt);
                        if (_right)
                            _right->Update(dt);
                }
                else if (_type == EType::kTab && _tab)
                    _tab->Update(dt);
                else
                {
                    if (_window)
                        _window->Update(dt);
                }
            }

            void TickBackground(f32 dt)
            {
                if (_type == EType::kSplit)
                {
                    if (_left)
                        _left->TickBackground(dt);
                    if (_right)
                        _right->TickBackground(dt);
                }
                else if (_type == EType::kTab && _tab)
                    _tab->TickBackground(dt);
                else if (_window)
                    _window->TickBackground(dt);
            }

            void SetOwnWindow(Window *w)
            {
                _own_window = w;
                if (_type == EType::kLeaf)
                {
                    if (_window)
                    {
                        auto new_target = Render::RenderTexture::WindowBackBuffer(w);
                        _window->ContentWidget()->BindOutput(new_target);
                        _window->TitleWidget()->BindOutput(new_target);
                        _window->ContentWidget()->SetParent(w);
                        _window->TitleWidget()->SetParent(w);
                    }
                }
                else if (_type == EType::kSplit)
                {
                        if (_left)
                            _left->SetOwnWindow(w);
                        if (_right)
                            _right->SetOwnWindow(w);
                }
                else
                {
                    auto new_target = Render::RenderTexture::WindowBackBuffer(w);
                    _tab->TitleWidget()->BindOutput(new_target);
                    _tab->TitleWidget()->SetParent(w);
                    for (auto &t : *_tab)
                        t->AttachToWindow(w);
                }
            }
            void RemoveNode()
            {
                if (!_parent)
                {
                    // 根节点删除，需要特殊处理
                    HandleRootRemoval();
                    return;
                }
                if (_parent->_type != EType::kSplit)
                {
                    // 父节点不是split类型，直接从tab中移除
                    HandleTabRemoval();
                    return;
                }
                // 父节点是split类型，需要重新整理结构
                HandleSplitNodeRemoval();
            }
            // 检查节点是否为空（用于清理空节点）
            bool IsEmpty() const
            {
                switch (_type)
                {
                    case EType::kLeaf:
                        return _window == nullptr;
                    case EType::kTab:
                        return _tab == nullptr;// 或者 _tab->IsEmpty()
                    case EType::kSplit:
                        return (_left == nullptr || _left->IsEmpty()) &&
                               (_right == nullptr || _right->IsEmpty());
                }
                return true;
            }
            // 递归清理空节点
            void CleanupEmptyNodes()
            {
                if (_type == EType::kSplit)
                {
                    if (_left && _left->IsEmpty())
                    {
                        _left = nullptr;
                    }
                    if (_right && _right->IsEmpty())
                    {
                        _right = nullptr;
                    }

                    // 如果只剩一个子节点，提升它
                    if (_left && !_right)
                    {
                        PromoteSibling(this, _left);
                    }
                    else if (_right && !_left)
                    {
                        PromoteSibling(this, _right);
                    }
                    else if (!_left && !_right)
                    {
                        // 两个子节点都为空，删除当前节点
                        RemoveNode();
                    }
                    else
                    {
                        // 递归清理子节点
                        if (_left) _left->CleanupEmptyNodes();
                        if (_right) _right->CleanupEmptyNodes();
                    }
                }
            }
            bool ContainsWindow(DockWindow *w) const
            {
                if (_type == EType::kLeaf)
                {
                    return _window.get() == w;
                }
                else if (_type == EType::kTab)
                {
                    return _tab->Contains(w);
                }
                else if (_type == EType::kSplit)
                {
                    return (_left && _left->ContainsWindow(w)) ||
                           (_right && _right->ContainsWindow(w));
                }
                return false;
            }
        private:
            // 处理根节点被移除的情况
            void HandleRootRemoval()
            {
                LOG_INFO("{}", "HandleRootRemoval not impl yet");
            }
            void HandleTabRemoval()
            {
                LOG_INFO("{}", "HandleTabRemoval not impl yet");
            }
            void HandleSplitNodeRemoval()
            {
                DockNode *parent = _parent;
                Ref<DockNode> sibling = nullptr;
                // 找到兄弟节点
                if (parent->_left.get() == this)
                {
                    sibling = parent->_right;
                }
                else if (parent->_right.get() == this)
                {
                    sibling = parent->_left;
                }
                if (!sibling)
                {
                    // 没有兄弟节点，删除父节点
                    parent->RemoveNode();
                    return;
                }

                // 将兄弟节点提升到父节点的位置
                PromoteSibling(parent, sibling);
            }

            void PromoteSibling(DockNode *parent, Ref<DockNode> sibling)
            {
                // 保存父节点的信息
                DockNode *grandParent = parent->_parent;
                Vector2f parentPosition = parent->_position;
                Vector2f parentSize = parent->_size;

                // 将兄弟节点的内容复制到父节点
                parent->_type = sibling->_type;
                parent->_position = parentPosition;
                parent->_size = parentSize;

                switch (sibling->_type)
                {
                    case EType::kLeaf:
                        parent->_window = sibling->_window;
                        parent->_left = nullptr;
                        parent->_right = nullptr;
                        break;

                    case EType::kTab:
                        parent->_tab = sibling->_tab;
                        parent->_left = nullptr;
                        parent->_right = nullptr;
                        break;

                    case EType::kSplit:
                        parent->_left = sibling->_left;
                        parent->_right = sibling->_right;
                        parent->_is_vertical_split = sibling->_is_vertical_split;
                        parent->_split_ratio = sibling->_split_ratio;

                        // 更新子节点的父指针
                        if (parent->_left)
                            parent->_left->_parent = parent;
                        if (parent->_right)
                            parent->_right->_parent = parent;
                        break;
                }

                // 清理兄弟节点引用，避免循环引用
                sibling->_left = nullptr;
                sibling->_right = nullptr;
                sibling->_parent = nullptr;
            }

        public:
            EType _type = EType::kLeaf;
            // 分割布局
            Ref<DockNode> _left = nullptr;
            Ref<DockNode> _right = nullptr;
            bool _is_vertical_split = true;// true表示左右分割，false表示上下分割
            f32 _split_ratio = 0.5f;       // 左右/上下分割比
            DockNode *_parent = nullptr;
            Ref<DockWindow> _window = nullptr;
            Ref<DockTab> _tab = nullptr;
            Vector2f _position = Vector2f::kZero;
            Vector2f _size = Vector2f::kZero;
            bool _is_valid = true;
            Window *_own_window = nullptr;
            u32 _flags = 0u;
            u32 _id = 0u;
            inline static u32 s_global_id = 0u;
        };

        namespace DockManagerDetail
        {
            inline DockWindow *FindPrimaryWindow(const DockNode *node)
            {
                if (node == nullptr)
                    return nullptr;
                if (node->_type == DockNode::EType::kLeaf)
                    return node->_window.get();
                if (node->_type == DockNode::EType::kSplit)
                {
                    if (auto *left_window = FindPrimaryWindow(node->_left.get()))
                        return left_window;
                    return FindPrimaryWindow(node->_right.get());
                }
                return node->_tab ? node->_tab->ActivePrimaryWindow() : nullptr;
            }
        } // namespace DockManagerDetail

        static void RecoverFloatingNodePosition(DockNode *node, Vector4f area)
        {
            if (node == nullptr || node->_parent != nullptr || (node->_flags & EDockWindowFlag::kFullSize) != 0u ||
                area.z <= 0.0f || area.w <= 0.0f)
                return;
            const Vector2f position{std::clamp(node->_position.x, area.x, area.x + std::max(0.0f, area.z - node->_size.x)),
                                    std::clamp(node->_position.y, area.y, area.y + std::max(0.0f, area.w - node->_size.y))};
            if (position == node->_position)
                return;
            node->_position = position;
            node->UpdateLayout(0.0f);
        }

        namespace DockManagerDetail
        {
            inline void SetNodeSubtreeVisibility(DockNode *node, bool is_visible)
            {
                if (node == nullptr)
                    return;
                if (node->_type == DockNode::EType::kLeaf)
                {
                    if (node->_window)
                    {
                        node->_window->SetTitleBarVisibility(is_visible);
                        node->_window->SetContentVisibility(is_visible);
                    }
                    return;
                }
                if (node->_type == DockNode::EType::kSplit)
                {
                    SetNodeSubtreeVisibility(node->_left.get(), is_visible);
                    SetNodeSubtreeVisibility(node->_right.get(), is_visible);
                    return;
                }
                if (node->_tab)
                    node->_tab->SetVisible(is_visible);
            }
        } // namespace DockManagerDetail
        using DockManagerDetail::FindPrimaryWindow;
        using DockManagerDetail::SetNodeSubtreeVisibility;


        class DockNodeTabItem final : public IDockTabItem
        {
        public:
            explicit DockNodeTabItem(Ref<DockNode> node) : _node(std::move(node)) {}
            f32 _host_title_height = 20.0f;
            // Promoted windows live in the main Workspace tab until the user restores them.
            bool _is_transient_workspace = false;

            String GetTitle() const override
            {
                if (_node && _node->_type == DockNode::EType::kSplit)
                    return "Workspace";
                if (auto *primary_window = PrimaryWindow())
                    return primary_window->GetTitle();
                return "DockNode";
            }
            Vector2f Position() const override
            {
                return _node ? _node->_position : Vector2f::kZero;
            }
            Vector2f Size() const override
            {
                return _node ? _node->_size : Vector2f::kZero;
            }
            void SetHostTitleHeight(f32 height) override { _host_title_height = height; }
            void SetRect(Vector4f rect) override
            {
                if (!_node)
                    return;
                const f32 content_offset = DockWindow::ContentOffset(_host_title_height);
                const Vector2f position = rect.xy + Vector2f(0.0f, content_offset);
                const Vector2f size{rect.z, std::max(0.0f, rect.w - content_offset)};
                if (!NearbyEqual(_node->_position, position) || !NearbyEqual(_node->_size, size))
                {
                    _node->_position = position;
                    _node->_size = size;
                    _node->UpdateLayout(0.0f);
                }
            }
            void Update(f32 dt) override
            {
                if (!_node)
                    return;
                _node->Update(dt);
            }
            void TickBackground(f32 dt) override
            {
                if (_node)
                    _node->TickBackground(dt);
            }
            bool IsHover(Vector2f pos) const override
            {
                return _node && _node->IsHover(pos);
            }
            void SetFocus(bool is_focus) override
            {
                if (auto *primary_window = PrimaryWindow())
                    primary_window->SetFocus(is_focus);
            }
            void CaptureStandaloneRect() override
            {
                if (!_node)
                    return;
                _standalone_position = _node->_position;
                _standalone_size = _node->_size;
                _has_standalone_rect = true;
            }
            void SetTabActive(bool is_active) override
            {
                SetNodeSubtreeVisibility(_node.get(), is_active);
            }
            void RestoreStandaloneFromTab() override
            {
                if (_node && _has_standalone_rect)
                {
                    _node->_position = _standalone_position;
                    _node->_size = _standalone_size;
                    _node->UpdateLayout(0.0f);
                }
                SetNodeSubtreeVisibility(_node.get(), true);
            }
            bool ContainsWindow(DockWindow *w) const override
            {
                return _node && _node->ContainsWindow(w);
            }
            bool ContainsWidget(UI::Widget *widget) const override
            {
                return _node && _node->ContainsWidget(widget);
            }
            DockWindow *PrimaryWindow() const override
            {
                return FindPrimaryWindow(_node.get());
            }
            void AttachToWindow(Window *w) override
            {
                if (_node)
                    _node->SetOwnWindow(w);
            }
            bool CanClose() const override { return _is_transient_workspace; }
            void RequestClose() override
            {
                if (!_is_transient_workspace)
                    return;
                if (auto *window = PrimaryWindow())
                    DockManager::Get().RestoreFromWorkspace(window);
            }

            Ref<DockNode> Node() const { return _node; }

        private:
            Ref<DockNode> _node;
            Vector2f _standalone_position;
            Vector2f _standalone_size;
            bool _has_standalone_rect = false;
        };









        static bool IsFocusedNodeBlockingInteraction(DockNode *candidate, DockNode *focused_node, Vector2f local_pos)
        {
            if (candidate == nullptr || focused_node == nullptr)
                return false;
            if (candidate->ContainsNode(focused_node))
                return false;
            for (DockNode *node = focused_node; node != nullptr; node = node->_parent)
            {
                if ((node->_flags & EDockWindowFlag::kFullSize) != 0u)
                    return false;
            }
            return focused_node->IsHover(local_pos);
        }

        static void FindHoverDragNode(const Ref<DockNode> &node, Vector2f pos, DockNode **out)
        {
            if (node == nullptr || !node->_is_valid || out == nullptr || *out != nullptr)
                return;
            if (node->_type == DockNode::EType::kSplit)
            {
                FindHoverDragNode(node->_left, pos, out);
                FindHoverDragNode(node->_right, pos, out);
                return;
            }
            if (node->HoverDragArea(pos))
                *out = node.get();
        }

        static bool IsDockedNode(const DockNode *node)
        {
            return node == nullptr || node->_parent != nullptr || (node->_flags & EDockWindowFlag::kFullSize) != 0u;
        }











        static void UpdateResizeMouseCursor(u32 resize_dir)
        {
            if (!resize_dir)
                return;
            ECursorType cursor_type = ECursorType::kArrow;
            // 左右
            if (resize_dir == 1 || resize_dir == 4)
                cursor_type = ECursorType::kSizeEW;
            // 上下
            else if (resize_dir == 2 || resize_dir == 8)
                cursor_type = ECursorType::kSizeNS;
            // 对角 ↘↖
            else if ((resize_dir & 1 && resize_dir & 2) || (resize_dir & 4 && resize_dir & 8))
                cursor_type = ECursorType::kSizeNWSE;
            // 对角 ↗↙
            else if ((resize_dir & 4 && resize_dir & 2) || (resize_dir & 1 && resize_dir & 8))
                cursor_type = ECursorType::kSizeNESW;
            Application::Get().SetCursor(cursor_type);
            Application::Get().SetCursor(cursor_type, ECursorPriority::kHigh);
        }

        static void UpdateSplitResizeMouseCursor(const DockNode *split_node, const DockNode *cross_node = nullptr)
        {
            if (split_node != nullptr && cross_node != nullptr &&
                split_node->_is_vertical_split != cross_node->_is_vertical_split)
            {
                Application::Get().SetCursor(ECursorType::kSizeAll, ECursorPriority::kHigh);
                return;
            }
            if (split_node != nullptr)
                UpdateResizeMouseCursor(split_node->_is_vertical_split ? EHoverEdgeDir::kLeft : EHoverEdgeDir::kTop);
        }
        //输入屏幕鼠标坐标
        static bool IsMouseInWindow(Window *window, Vector2f pos)
        {
            if (!window)
                return false;
            auto [x, y] = window->GetClientPosition();
            auto [w, h] = window->GetClientSize();
            pos.x = pos.x - (f32) x;
            pos.y = pos.y - (f32) y;
            Vector2f wsize = Vector2f{(f32) w, (f32) h};
            return pos.x >= 0.0f && pos.x <= w && pos.y >= 0.0f && pos.y <= h;
        }

        static Vector2f GlobalToWindowPos(Window *window, Vector2f pos)
        {
            if (!window)
                return pos;
            auto [x, y] = window->GetClientPosition();
            return {pos.x - (f32) x, pos.y - (f32) y};
        }

        static UI::Widget *FindTopHoverWidget(Window *window, Vector2f local_pos)
        {
            auto &widgets = UI::UIManager::Get()->_widgets;
            for (i32 index = static_cast<i32>(widgets.size()) - 1; index >= 0; --index)
            {
                UI::Widget *widget = widgets[index].get();
                if (widget->_visibility != UI::EVisibility::kVisible || !widget->_is_receive_event ||
                    widget->Parent() != window)
                {
                    continue;
                }
                if (widget->IsHover(local_pos))
                    return widget;
            }
            return nullptr;
        }

        static Window *FindDockPreviewWindow(const HashMap<Window *, Vector<Ref<DockNode>>> &float_nodes, Vector2f pos)
        {
            Window *focused_window = Application::FocusedWindow();
            if (IsMouseInWindow(focused_window, pos))
                return focused_window;
            for (auto &it: float_nodes)
            {
                if (IsMouseInWindow(it.first, pos))
                    return it.first;
            }
            Window *main_window = &Application::Get().GetWindow();
            return IsMouseInWindow(main_window, pos) ? main_window : nullptr;
        }
    } // namespace Editor
} // namespace Ailu
