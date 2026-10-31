#ifndef __DOCK_WINDOW_H__
#define __DOCK_WINDOW_H__
#include "UI/Widget.h"
#include "Objects/Object.h"
#include "UI/InteractionZone.h"
#include "generated/DockWindow.gen.h"
namespace Ailu
{
    class JsonArchive;
    class Window;
    namespace UI
    {
        class Text;
        class Button;
        class Border;
        class HorizontalBox;
    }
    namespace Editor
    {
        class DockManager;
        enum EHoverEdgeDir
        {
            kLeft = 1,
            kRight = 4,
            kTop = 2,
            kBottom = 8
        };
        enum EDockWindowFlag
        {
            kNoTitleBar = 1 << 0,
            kNoResize = 1 << 1,
            kNoMove = 1 << 2,
            kNoCollapse = 1 << 3,
            kFullSize = 1 << 4,//窗口内容区撑满整个窗口
            kKeepTabBar = 1 << 5//即使只剩一个标签，也保留标签宿主
        };

        class DockWindow;
        class IDockTabItem
        {
        public:
            virtual ~IDockTabItem() = default;
            virtual String GetTitle() const = 0;
            virtual Vector2f Position() const = 0;
            virtual Vector2f Size() const = 0;
            virtual void SetHostTitleHeight(f32 height) = 0;
            virtual void SetRect(Vector4f rect) = 0;
            virtual void Update(f32 dt) = 0;
            virtual void TickBackground(f32 dt) { (void) dt; }
            virtual bool IsHover(Vector2f pos) const = 0;
            virtual void SetFocus(bool is_focus) = 0;
            virtual void CaptureStandaloneRect() = 0;
            virtual void SetTabActive(bool is_active) = 0;
            virtual void RestoreStandaloneFromTab() = 0;
            virtual bool ContainsWindow(DockWindow *w) const = 0;
            virtual DockWindow *PrimaryWindow() const = 0;
            virtual void AttachToWindow(Window *w) = 0;
            virtual bool ContainsWidget(UI::Widget *widget) const = 0;
            virtual bool CanClose() const = 0;
            virtual void RequestClose() = 0;
        };

        using UI::Widget;
        ACLASS()
        class DockWindow : public Object, public IDockTabItem
        {
            GENERATED_BODY()
            friend class DockManager;
            DECLARE_DELEGATE(on_size_change, Vector2f);
            DECLARE_DELEGATE(on_get_focus, DockWindow*);
            DECLARE_DELEGATE(on_lost_focus, DockWindow*);
        public:
            inline static const f32 kBorderThickness = 5.0f;// 边缘可拖拽区域
            inline static const Vector2f kMinSize = {100.0f, 100.0f};// 最小窗口大小
            u32 _resize_dir = 0;// 1:left, 2:right, 4:top, 8:bottom
        public:
            static u32 HoverEdge(Vector2f pos, Vector2f size, Vector2f mpos, f32 thickness = kBorderThickness);
            DockWindow();
            DockWindow(const String &title, Vector2f size = {640.0f,360.0f});
            virtual ~DockWindow();
            static f32 ContentOffset(f32 title_height);
            f32 TitleContentOffset() const;
            void SetHostTitleHeight(f32 height) override { if (_host_title_height != height) { _host_title_height = height; _is_dirty = true; } }
            void SetRect(Vector4f rect);
            virtual void Update(f32 dt);
            void TickBackground(f32 dt) override { (void) dt; }
            bool IsHover(Vector2f pos) const;
            void SetTitleBarVisibility(bool is_visibility,bool is_expand_content = false);
            void SetContentVisibility(bool is_visibility);
            String GetTitle() const;
            virtual String GetDockPersistenceId() const
            {
                return const_cast<DockWindow *>(this)->GetType()->FullName();
            }
            void SetTitle(String title);
            void SetFocus(bool is_focus);
            bool IsFocus() const { return _is_focused; }
            void InvalidateDockState();
            /// <summary>
            /// 获取鼠标悬浮边缘情况
            /// </summary>
            /// <param name="pos"></param>
            /// <returns>combine of EHoverEdgeDir</returns>
            u32 HoverEdge(Vector2f pos) const;
            Vector4f DragArea() const;
            u32 _flags = 0u;
            Widget *ContentWidget() { return _content_widget.get(); };
            Widget *TitleWidget() { return _title_widget.get(); };
            Ref<Widget> ContentWidgetRef() const { return _content_widget; };
            Ref<Widget> TitleWidgetRef() const { return _title_widget; };
            UI::Button *GetCloseButton() { return _btn_close; }
            UI::Button *GetWorkspaceButton() { return _btn_workspace; }
            Vector2f Position() const override { return _position; };
            Vector2f Size() const override { return _size; };
            void SetSize(Vector2f size);
            void SetPosition(Vector2f position);
            void CaptureStandaloneRect() override;
            void SetTabActive(bool is_active) override;
            void RestoreStandaloneFromTab() override;
            bool ContainsWindow(DockWindow *w) const override { return this == w; }
            bool ContainsWidget(UI::Widget *widget) const override
            {
                return widget == _title_widget.get() || widget == _content_widget.get();
            }
            DockWindow *PrimaryWindow() const override { return const_cast<DockWindow *>(this); }
            void AttachToWindow(Window *w) override;
            void RequestClose() override;
            bool CanClose() const override { return true; }
            virtual void SaveDockLayoutState(JsonArchive &ar) {}
            virtual void LoadDockLayoutState(JsonArchive &ar) {}
            virtual void OnDockLayoutLoaded() {}
        private:
            inline static DockWindow* s_cur_resizing_window = nullptr;
        private:
            void UpdateResizeState(Vector2f mouse_pos, bool is_mouse_down);
        protected:
            Vector2f _position, _size;
            Ref<Widget> _title_widget;// 可拖拽
            Ref<Widget> _content_widget;  // Canvas / LinearBox
            bool _is_focused;
            bool _is_dragging;
            bool _is_resizing;
            UI::Text *_title;
            UI::Button *_btn_close;
            UI::Button *_btn_workspace;
            UI::Border * _title_bar_root;
            UI::Border *_title_drag_area;
            UI::HorizontalBox *_title_actions = nullptr;
            void SetHeaderActionsVisible(bool visible);
            UI::Border * _content_root;
            Vector2f _drag_start_pos;
            Vector2f _drag_start_mouse_pos;
            Vector2f _drag_start_offset;
            Vector2f _pre_mouse_pos;
            Vector2f _standalone_position;
            Vector2f _standalone_size;
            bool _has_standalone_rect = false;
            f32 _host_title_height = 20.0f;
            f32 _layout_title_height = -1.0f;
            f32 _layout_content_offset = -1.0f;
            bool _is_dirty = true;
            bool _is_title_bar_visible = true;
            bool _is_expand_content_when_title_hidden = false;
            Vector<Ailu::UI::ZoneHandle> _resize_zone_handles;
        };

        class DockTab
        {
        public:
            f32 TitleHeight() const;
            DockTab();
            ~DockTab();
            bool AddTab(const Ref<DockWindow> &w);
            bool AddTabItem(const Ref<IDockTabItem> &item);
            /// <summary>
            /// 移除一个标签，返回移除后是否为空
            /// </summary>
            /// <param name="w"></param>
            /// <returns></returns>
            bool RemoveTab(DockWindow *w);
            Ref<IDockTabItem> RemoveActiveItem();
            // Removes one item by index, activating it first so the remaining tab keeps a valid active item.
            Ref<IDockTabItem> RemoveItemAt(i32 index);
            // Inserts a window item at the requested tab order and makes it active.
            bool InsertTab(i32 index, const Ref<DockWindow> &w);
            i32 IndexOf(const DockWindow *w) const;
            i32 IndexOf(const IDockTabItem *item) const;
            void Update(f32 dt);
            void UpdateLayout();
            void TickBackground(f32 dt);
            void SetVisible(bool is_visible);
            /// <summary>
            /// 获取鼠标悬浮边缘情况
            /// </summary>
            /// <param name="pos"></param>
            /// <returns>combine of EHoverEdgeDir</returns>
            u32 HoverEdge(Vector2f pos) const;
            bool HoverDragArea(Vector2f pos) const;
            Vector4f DragArea() const;
            bool HoverTabBar(Vector2f pos) const;
            Vector4f DropPreviewRect(f32 desired_width) const;
            bool IsHover(Vector2f pos) const;
            Ref<IDockTabItem> ActiveItem() const;
            DockWindow *ActivePrimaryWindow() const;
            i32 ActiveIndex() const { return _active_index; }
            i32 TabCount() const { return static_cast<i32>(_tabs.size()); }
            void SetActiveIndex(i32 new_index);
            bool Contains(DockWindow *w) const;
            void SetFocus(bool is_focus);
            bool IsFocus() const { return _is_focused; }
            auto begin() { return _tabs.begin(); }
            auto end() { return _tabs.end(); }
            Widget *TitleWidget() { return _tab_bar.get(); }
        public:
            Vector2f _position, _size;
            u32 _flags = 0u;

        private:
            bool IsActiveTab(UI::UIElement *e) const;
            void OnActiveTabChanged(i32 new_index);
            void AddTabTitleWidget(const Ref<IDockTabItem> &item);
            void RebuildTabTitles();
        private:
            Vector<Ref<IDockTabItem>> _tabs;
            int _active_index = -1;
            Ref<Widget> _tab_bar;
            UI::Border *_tab_root;
            UI::HorizontalBox *_tab_hb;
            UI::HorizontalBox *_tab_titles;
            UI::Button *_btn_close;
            UI::Button *_btn_workspace;
            UI::Border *_drag_area;
            UI::Text *_workspace_hint = nullptr;
            UI::Button *_btn_reset_layout = nullptr;
            bool _is_focused;
            bool _is_visible = true;
            i32 _content_focus_handle = -1;//保存当前活跃window content foucs 代理句柄，用于点击窗口内容区使标签栏也获得焦点
        };
    }
}

#endif// !__DOCK_WINDOW_H__
