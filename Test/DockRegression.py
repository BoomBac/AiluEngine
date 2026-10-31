"""Run Dock control-flow regressions using production method bodies and lightweight host doubles.

This verifies ownership and state transitions without initializing DX12 or changing the saved layout.
Native event delivery and GPU teardown still require Editor runtime acceptance.
"""
import argparse
from pathlib import Path
import subprocess


def extract(source, marker):
    start = source.index(marker)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


HOST = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
using String = std::string;
using StringView = std::string_view;
using i32 = int;
using u16 = unsigned short;
using f32 = float;
template<class T> using Ref = std::shared_ptr<T>;
template<class T> using Scope = std::unique_ptr<T>;
template<class T, class... A> Ref<T> MakeRef(A&&... args) { return std::make_shared<T>(std::forward<A>(args)...); }
struct Vector2f { float x=0, y=0; static const Vector2f kZero; };
const Vector2f Vector2f::kZero{};
struct Window { void SetPosition(int, int) {} virtual ~Window() = default; void* GetNativeWindowPtr() { return this; } };
enum class EEventType { kWindowClose };
struct Event {
    bool handled=false;
    void* _window=nullptr;
    virtual ~Event() = default;
    EEventType GetEventType() { return EEventType::kWindowClose; }
    bool Handled() { return handled; }
    void SetHandled() { handled=true; }
};
struct WindowCloseEvent : Event { void* _handle; explicit WindowCloseEvent(void* handle) : _handle(handle) {} };
struct Application {
    std::atomic<bool> _is_multi_thread_rendering{false};
    void SetMultiThreadRendering(bool enabled) { _is_multi_thread_rendering.store(enabled); }
    Window window;
    static Application& Get() { static Application app; return app; }
    static Application* Instance() { return &Get(); }
    Window& GetWindow() { return window; }
    Window* GetWindowPtr() { return &window; }
};
namespace Render { struct GraphicsContext {
    static GraphicsContext& Get() { static GraphicsContext context; return context; }
    void WaitForGpu() {}
}; }
enum class EKey { kLBUTTON };
struct Input {
    inline static bool down = false;
    inline static Vector2f pos{};
    static Vector2f GetGlobalMousePos() { return pos; }
    static Vector2f GetMousePos() { return pos; }
    static bool IsKeyDown(EKey) { return down; }
};
#define LOG_INFO(...)
#define LOG_ERROR(...)
#define AL_ASSERT(x) assert(x)
enum class EDockArea { kFloat, kCenter, kLeft, kRight, kTop, kBottom };
template<class T> int StaticEnum() { return 0; }
enum EDockWindowFlag { kFullSize = 16, kKeepTabBar = 32 };
struct Type { String name = "test"; String FullName() { return name; } };
struct DockWindow;
struct IDockTabItem {
    virtual ~IDockTabItem() = default;
    virtual DockWindow* PrimaryWindow() = 0;
    virtual Vector2f Size() { return {}; }
};
struct DockWindow : IDockTabItem {
    Type type;
    bool title_visible = false;
    bool content_visible = false;
    Vector2f laid_out_position{}, laid_out_size{};
    Type* GetType() { return &type; }
    String GetTitle() { return type.name; }
    DockWindow* PrimaryWindow() override { return this; }
    void* TitleWidget() { return this; }
    void* ContentWidget() { return this; }
    void RestoreStandaloneFromTab() { title_visible = true; content_visible = true; }
    void SetTitleBarVisibility(bool visible) { title_visible = visible; }
    void SetContentVisibility(bool visible) { content_visible = visible; }
    void SetRect(float x, float y, float width, float height) {
        laid_out_position = {x, y}; laid_out_size = {width, height};
    }
};
struct DockTab {
    std::vector<Ref<IDockTabItem>> tabs;
    int active = 0;
    int TabCount() { return static_cast<int>(tabs.size()); }
    auto begin() { return tabs.begin(); }
    auto end() { return tabs.end(); }
    Ref<IDockTabItem> ActiveItem() {
        return active >= 0 && active < static_cast<int>(tabs.size()) ? tabs[active] : nullptr;
    }
    void SetActiveIndex(int index) { active = index; }
    Ref<IDockTabItem> RemoveActiveItem() {
        auto item = tabs.at(active); tabs.erase(tabs.begin()+active); active = 0; return item;
    }
    Ref<IDockTabItem> RemoveItemAt(int index) {
        auto item = tabs.at(index); tabs.erase(tabs.begin()+index); if (index <= active) active = 0; return item;
    }
    bool RemoveTab(DockWindow* window) {
        std::erase_if(tabs, [window](const auto& item) { return item->PrimaryWindow() == window; });
        return tabs.empty();
    }
};
struct DockNode : std::enable_shared_from_this<DockNode> {
    enum class EType { kSplit, kTab, kLeaf };
    inline static std::unordered_set<DockNode*> live;
    EType _type = EType::kLeaf;
    Ref<DockWindow> _window;
    Ref<DockTab> _tab;
    Ref<DockNode> _left, _right;
    DockNode* _parent = nullptr;
    Window* _own_window = &Application::Get().GetWindow();
    unsigned _flags = 0;
    Vector2f _position{}, _size{};
    bool _is_vertical_split = true;
    float _split_ratio = 0.5f;
    bool _is_valid = true;
    DockNode() { live.insert(this); }
    ~DockNode() { live.erase(this); }
    bool ContainsNode(DockNode* node) { return node == this; }
    void SetDockedWindowState(bool) {}
    void NormalizeTabNode();
    bool IsEmpty() const { return _type==EType::kLeaf ? !_window : false; }
    void AdjustSplitRatio(float);
    // Mirror production split layout so a ratio change must recurse through nested splits.
    void SetOwnWindow(Window* window) { _own_window=window; }
    void UpdateLayout(float) {
        if (_type == EType::kLeaf) {
            if (_window) _window->SetRect(_position.x, _position.y, _size.x, _size.y);
            return;
        }
        if (_type != EType::kSplit) return;
        if (_left) {
            _left->_position = _position;
            _left->_size = _is_vertical_split
                ? Vector2f{_size.x * _split_ratio, _size.y}
                : Vector2f{_size.x, _size.y * _split_ratio};
            _left->UpdateLayout(0.0f);
        }
        if (_right) {
            const Vector2f left_size = _is_vertical_split
                ? Vector2f{_size.x * _split_ratio, _size.y}
                : Vector2f{_size.x, _size.y * _split_ratio};
            _right->_position = _is_vertical_split
                ? Vector2f{_position.x + left_size.x, _position.y}
                : Vector2f{_position.x, _position.y + left_size.y};
            _right->_size = _is_vertical_split
                ? Vector2f{_size.x - left_size.x, _size.y}
                : Vector2f{_size.x, _size.y - left_size.y};
            _right->UpdateLayout(0.0f);
        }
    }
    void MoveContentFrom(DockNode* other) {
        _type=other->_type; _window=std::move(other->_window); _tab=std::move(other->_tab);
        _left=std::move(other->_left); _right=std::move(other->_right);
    }
    void ResetContent() { _window.reset(); _tab.reset(); _left.reset(); _right.reset(); _type=EType::kLeaf; }
    void RemoveNode() {
        if (_parent->_left.get() == this) _parent->_left.reset();
        else _parent->_right.reset();
    }
    void DockTo(DockNode*, EDockArea) { ++dock_calls; }
    inline static int dock_calls = 0;
};
static void SetNodeSubtreeVisibility(DockNode* node, bool visible) {
    if (!node) return;
    if (node->_type == DockNode::EType::kLeaf) {
        if (node->_window) {
            node->_window->SetTitleBarVisibility(visible);
            node->_window->SetContentVisibility(visible);
        }
        return;
    }
    SetNodeSubtreeVisibility(node->_left.get(), visible);
    SetNodeSubtreeVisibility(node->_right.get(), visible);
}
struct DockNodeTabItem : IDockTabItem {
    Ref<DockNode> node;
    Ref<DockNode> Node() { return node; }
    DockWindow* PrimaryWindow() override { return node->_window.get(); }
};
bool IsDockedNode(DockNode* node) { return node->_parent || (node->_flags & kFullSize); }
Vector2f GlobalToWindowPos(Window*, Vector2f pos) { return pos; }
struct UIManager {
    static UIManager* Get() { static UIManager manager; return &manager; }
    void UnRegisterWidget(void*) {}
};
namespace UI { using UIManager = ::UIManager; }
struct DockManager {
    std::unordered_map<Window*, std::vector<Ref<DockNode>>> _float_nodes;
    std::unordered_map<DockNode*, int> _workspace_restore_targets;
    std::unordered_map<DockWindow*, int> _float_restore_targets;
    std::vector<DockNode*> _roots;
    std::vector<DockWindow*> _pending_remove_docks;
    std::vector<Scope<Window>> _float_windows;
    std::vector<Window*> _pending_close_windows;
    DockNode *_focused_node=nullptr, *_floating_preview_node=nullptr, *_dock_quad_hover_node=nullptr;
    DockWindow *_focused_window=nullptr, *_floating_preview_window=nullptr;
    Window *_dock_preview_window=nullptr;
    EDockArea _dock_quad_hover_area=EDockArea::kFloat;
    bool _is_any_floating=false, _is_float_on_cancel_area=false, _can_draw_float_preview=false;
    bool _is_floating_whole_node=false, _is_float_node_external_window=false;
    Vector2f _float_node_start_pos{};
    int cleanup_calls=0, focus_calls=0;
    void RemoveDock(DockWindow*);
    bool ActivateDock(StringView);
    void EndFloatWindow(Vector2f);
    Window* CreateNewWindow(String, u16, u16) {
        _float_windows.push_back(std::make_unique<Window>()); return _float_windows.back().get();
    }
    void UntrackFloatNode(DockNode* node) {
        TryRemoveFloatNode(node); std::erase(_roots, node); node->_flags &= ~kFullSize;
    }
    void CancelFloatWindow();
    void CloseFloatWindow(Window*);
    void QueueClose(Event&);
    void UpdateDrag();
    void SaveWindowPlacement(DockWindow*, DockNode*) {}
    void ReleaseMouseCapture() {}
    void CleanupWindowIfEmpty(Window*) { ++cleanup_calls; }
    void RequestCleanupWindowIfEmpty(Window* window) { CleanupWindowIfEmpty(window); }
    void MarkDeleteNode(DockNode* node) {
        if (!DockNode::live.contains(node)) std::exit(42);
        node->_is_valid=false;
    }
    void TryRemoveFloatNode(DockNode* node) {
        std::erase_if(_float_nodes[node->_own_window], [node](const auto& item) { return item.get()==node; });
    }
    void TryAddFloatNode(Ref<DockNode>& node) { _float_nodes[node->_own_window].push_back(node); }
    int detach_calls=0;
    void DetachFromTree(DockNode*);
    void RequestFocus(DockWindow* window) { _focused_window=window; ++focus_calls; }
    DockNode* FindNodeByWindow(DockWindow* window) {
        for (auto& [host,nodes] : _float_nodes)
            for (auto& node : nodes) {
                if (node->_window.get()==window) return node.get();
                if (node->_left && node->_left->_window.get()==window) return node->_left.get();
            }
        return nullptr;
    }
    void OnWindowFloat(bool) {}
};
bool outside_hosts=false;
Window* FindDockPreviewWindow(const decltype(DockManager::_float_nodes)&, Vector2f) {
    return outside_hosts ? nullptr : Application::Get().GetWindowPtr();
}
'''

CHECKS = r'''
int main() {
    for (auto kind : {DockNode::EType::kLeaf, DockNode::EType::kTab, DockNode::EType::kSplit}) {
        for (bool sole : {false,true}) {
            DockManager manager;
            auto workspace=MakeRef<DockNode>(); workspace->_type=DockNode::EType::kTab; workspace->_tab=MakeRef<DockTab>();
            // The real main Workspace keeps its tab bar and is not normalized to a leaf.
            workspace->_flags=kKeepTabBar;
            auto source=MakeRef<DockNode>(); source->_type=kind; source->_parent=workspace.get();
            source->_window=MakeRef<DockWindow>();
            auto item=MakeRef<DockNodeTabItem>(); item->node=source;
            workspace->_tab->tabs.push_back(item);
            if(!sole) workspace->_tab->tabs.push_back(MakeRef<DockWindow>());
            workspace->_tab->active=0;
            manager._float_nodes[source->_own_window].push_back(workspace);
            auto* raw=source.get(); std::weak_ptr<DockNode> weak=source;
            item.reset(); source.reset();
            assert(!weak.expired()); // The Workspace tab is the only source owner.
            manager._floating_preview_node=raw; manager._dock_quad_hover_node=raw;
            manager._is_floating_whole_node=true; manager._is_any_floating=true;
            manager.EndFloatWindow({10,20});
            assert(!weak.expired() && raw->_parent==nullptr);
            assert(workspace->_tab->TabCount()==(sole?0:1));
            assert(manager._float_nodes[raw->_own_window].size()==2);
            assert(manager._float_nodes[raw->_own_window][1].get()==raw);
            assert(!manager._is_any_floating);
        }
    }
    std::cout << "PASS real Workspace detach: sole-owned leaf/tab/split, sole/multiple tab items, EndFloatWindow to DetachFromTree\n";
    // Removing a sole-owned split parent must not free it before DetachFromTree finishes.
    {
        DockManager manager;
        auto parent=MakeRef<DockNode>(); parent->_type=DockNode::EType::kSplit;
        parent->_left=MakeRef<DockNode>(); parent->_right=MakeRef<DockNode>();
        parent->_left->_window=MakeRef<DockWindow>(); parent->_right->_window=MakeRef<DockWindow>();
        parent->_left->_parent=parent.get(); parent->_right->_parent=parent.get();
        auto* raw=parent->_left.get(); std::weak_ptr<DockNode> parent_weak=parent;
        manager._float_nodes[parent->_own_window].push_back(parent); parent.reset();
        manager.DetachFromTree(raw);
        assert(parent_weak.expired() && raw->_parent==nullptr);
        assert(manager._float_nodes[raw->_own_window].size()==2);
    }
    std::cout << "PASS real split detach retains parent through final use\n";
    {
        // A split can be nested under a Workspace tab whose rect does not change while the
        // splitter moves. AdjustSplitRatio must re-run the nested layout itself.
        auto root=MakeRef<DockNode>(); root->_type=DockNode::EType::kSplit; root->_is_vertical_split=true;
        root->_position={0,0}; root->_size={400,200}; root->_split_ratio=0.5f;
        auto child=MakeRef<DockNode>(); child->_type=DockNode::EType::kSplit; child->_is_vertical_split=true;
        child->_position={0,0}; child->_size={200,200}; child->_split_ratio=0.5f;
        auto leaf=MakeRef<DockNode>(); leaf->_window=MakeRef<DockWindow>();
        leaf->_position={0,0}; leaf->_size={100,200};
        root->_left=child; child->_parent=root.get();
        child->_left=leaf; leaf->_parent=child.get();
        root->AdjustSplitRatio(0.25f);
        assert(child->_size.x==100.0f && leaf->_size.x==50.0f);
        std::cout << "PASS splitter ratio change re-runs nested layout without a rect change\n";
    }
    {
        // Dragging the active tab out normalizes the host tab into a leaf; the surviving window
        // must be laid out for the new leaf immediately, not on the next outer rect change.
        auto tab=MakeRef<DockNode>(); tab->_type=DockNode::EType::kTab;
        tab->_position={10,20}; tab->_size={300,200};
        tab->_tab=MakeRef<DockTab>();
        auto window=MakeRef<DockWindow>();
        tab->_tab->tabs.push_back(window);
        tab->_tab->active=0;
        tab->NormalizeTabNode();
        assert(tab->_type==DockNode::EType::kLeaf && tab->_window==window);
        assert(window->title_visible && window->content_visible);
        assert(window->laid_out_position.x==10.0f && window->laid_out_position.y==20.0f);
        assert(window->laid_out_size.x==300.0f && window->laid_out_size.y==200.0f);
        std::cout << "PASS tab normalization lays out the surviving window as a leaf\n";
    }
    for (auto kind : {DockNode::EType::kLeaf, DockNode::EType::kTab, DockNode::EType::kSplit}) {
        for (bool whole : {false,true}) {
            DockManager manager;
            auto source=MakeRef<DockNode>();
            source->_type=kind;
            source->_flags=kFullSize;
            if (kind==DockNode::EType::kTab) {
                source->_tab=MakeRef<DockTab>();
                source->_tab->tabs={MakeRef<DockWindow>(),MakeRef<DockWindow>()};
                source->_tab->active=1;
            }
            manager._float_nodes[source->_own_window].push_back(source);
            manager._floating_preview_node=source.get();
            manager._dock_quad_hover_node=source.get();
            manager._is_floating_whole_node=whole;
            manager._is_any_floating=true;
            manager._is_float_on_cancel_area=true;
            // Cancel also wins over a stale center hint, preserving tab identity/order and node ownership.
            manager._dock_quad_hover_area=EDockArea::kCenter;
            const auto docks=DockNode::dock_calls;
            manager.EndFloatWindow({20,30});
            assert(manager.detach_calls==0 && DockNode::dock_calls==docks);
            assert(manager._float_nodes[source->_own_window].size()==1);
            assert(manager._float_nodes[source->_own_window][0]==source);
            assert(!manager._is_any_floating && manager._floating_preview_node==nullptr);
            if(source->_tab) assert(source->_tab->TabCount()==2 && source->_tab->active==1);
        }
    }
    std::cout << "PASS cancellation precedes leaf/tab/split detach or transfer for item and whole-node drags\n";
    for (bool whole : {false, true}) {
        for (bool tab_source : {false, true}) {
            DockManager manager;
            auto source=MakeRef<DockNode>(); source->_own_window=Application::Get().GetWindowPtr();
            source->_size={300,200}; source->_flags=kFullSize;
            if (tab_source) {
                source->_type=DockNode::EType::kTab; source->_tab=MakeRef<DockTab>();
                source->_tab->tabs={MakeRef<DockWindow>(), MakeRef<DockWindow>()};
            } else { source->_window=MakeRef<DockWindow>(); }
            manager._float_nodes[source->_own_window].push_back(source); manager._roots.push_back(source.get());
            manager._floating_preview_node=source.get(); manager._is_floating_whole_node=whole;
            outside_hosts=true; manager.EndFloatWindow({}); outside_hosts=false;
            assert(manager._float_windows.size()==1);
            auto* host=manager._float_windows.front().get();
            assert(manager._float_nodes[host].size()==1);
            auto moved=manager._float_nodes[host].front();
            assert(moved->_own_window==host && (moved->_flags & kFullSize));
            assert(manager._floating_preview_node==nullptr);
            if (tab_source && !whole) assert(source->_window && moved.get()!=source.get());
            else assert(moved==source);
        }
    }
    std::cout << "PASS outside-host release creates native host for leaf, active tab and whole tab\n";
    {
        DockManager manager; auto source=MakeRef<DockNode>();
        source->_own_window=Application::Get().GetWindowPtr(); source->_size={400,300};
        source->_type=DockNode::EType::kSplit;
        source->_left=MakeRef<DockNode>(); source->_right=MakeRef<DockNode>();
        source->_left->_window=MakeRef<DockWindow>(); source->_right->_window=MakeRef<DockWindow>();
        source->_left->_parent=source.get(); source->_right->_parent=source.get();
        manager._float_nodes[source->_own_window].push_back(source);
        manager._floating_preview_node=source.get(); manager._is_floating_whole_node=true;
        outside_hosts=true; manager.EndFloatWindow({}); outside_hosts=false;
        assert(manager._float_windows.size()==1 && source->_left && source->_right);
        assert(source->_own_window==manager._float_windows.front().get());
    }
    {
        DockManager manager; auto source=MakeRef<DockNode>();
        source->_own_window=Application::Get().GetWindowPtr(); source->_size={300,200};
        source->_type=DockNode::EType::kTab; source->_tab=MakeRef<DockTab>();
        source->_tab->tabs={MakeRef<DockWindow>()};
        manager._float_nodes[source->_own_window].push_back(source); manager._roots.push_back(source.get());
        manager._floating_preview_node=source.get();
        outside_hosts=true; manager.EndFloatWindow({}); outside_hosts=false;
        assert(manager._float_windows.size()==1 && !source->_is_valid);
        assert(manager._float_nodes[Application::Get().GetWindowPtr()].empty());
    }
    std::cout << "PASS whole split transfer and sole-tab source cleanup\n";



    auto* host=&Application::Get().GetWindow();
    {
        DockManager manager;
        auto node=MakeRef<DockNode>(); node->_window=MakeRef<DockWindow>();
        auto* window=node->_window.get(); std::weak_ptr<DockNode> weak=node;
        manager._float_nodes[host].push_back(std::move(node));
        manager.RemoveDock(window);
        assert(weak.expired());
        std::cout << "PASS close sole-owned floating leaf\n";
    }
    {
        DockManager manager;
        auto parent=MakeRef<DockNode>(); parent->_left=MakeRef<DockNode>();
        parent->_left->_parent=parent.get(); parent->_left->_window=MakeRef<DockWindow>();
        auto* window=parent->_left->_window.get(); std::weak_ptr<DockNode> weak=parent->_left;
        manager._float_nodes[host].push_back(parent); manager.RemoveDock(window);
        assert(weak.expired() && !parent->_left);
        std::cout << "PASS close split-owned leaf\n";
    }
    {
        DockManager manager; auto node=MakeRef<DockNode>(); node->_window=MakeRef<DockWindow>();
        manager._float_nodes[host].push_back(node);
        assert(manager._roots.empty() && manager.ActivateDock("test") && manager.focus_calls==1);
        assert(!manager.ActivateDock("missing"));
        node->_is_valid=false; assert(!manager.ActivateDock("test"));
        std::cout << "PASS activate floating leaf and reject missing type\n";
    }
    for (bool tab : {false,true}) {
        DockManager manager; auto source=MakeRef<DockNode>(); auto target=MakeRef<DockNode>();
        source->_window=MakeRef<DockWindow>();
        if (tab) { source->_type=DockNode::EType::kTab; source->_tab=MakeRef<DockTab>();
                   source->_tab->tabs.push_back(source->_window); }
        manager._floating_preview_node=source.get(); manager._dock_quad_hover_node=target.get();
        manager._floating_preview_window=source->_window.get(); manager._is_any_floating=true;
        manager._can_draw_float_preview=true;
        manager.EndFloatWindow({});
        assert(!manager._is_any_floating && !manager._floating_preview_node && !manager._dock_quad_hover_node);
        assert(!tab || source->_tab->TabCount()==1);
        assert(DockNode::dock_calls==0);
        std::cout << "PASS invalid drop retains " << (tab?"tab":"leaf") << " and clears drag\n";
    }
    for (bool tab : {false,true}) {
        DockManager manager; auto source=MakeRef<DockNode>(); auto target=MakeRef<DockNode>();
        source->_window=MakeRef<DockWindow>();
        if (tab) { source->_type=DockNode::EType::kTab; source->_tab=MakeRef<DockTab>();
                   source->_tab->tabs.push_back(source->_window); }
        manager._floating_preview_node=source.get(); manager._dock_quad_hover_node=target.get();
        manager._floating_preview_window=source->_window.get(); manager._is_any_floating=true;
        manager._dock_quad_hover_area=EDockArea::kCenter; DockNode::dock_calls=0;
        manager.EndFloatWindow({});
        assert(DockNode::dock_calls==1 && !manager._is_any_floating);
        assert(!tab || source->_tab->TabCount()==0);
        std::cout << "PASS valid docking hint still transfers " << (tab?"tab":"leaf") << "\n";
    }
    {
        DockManager manager; manager._is_any_floating=true;
        manager._floating_preview_node=reinterpret_cast<DockNode*>(1);
        Input::down=false; manager.UpdateDrag();
        assert(!manager._is_any_floating && !manager._floating_preview_node);
        std::cout << "PASS release below drag threshold cancels\n";
    }
    {
        DockManager manager; auto child=std::make_unique<Window>(); auto* child_ptr=child.get();
        manager._float_windows.push_back(std::move(child));
        auto node=MakeRef<DockNode>(); node->_own_window=child_ptr; node->_window=MakeRef<DockWindow>();
        manager._focused_window=node->_window.get(); manager._focused_node=node.get();
        manager._pending_remove_docks.push_back(node->_window.get());
        manager._float_nodes[child_ptr].push_back(node); manager._roots.push_back(node.get());
        manager.CloseFloatWindow(child_ptr);
        assert(!manager._float_nodes.contains(child_ptr) && manager._roots.empty());
        assert(!manager._focused_window && !manager._focused_node && manager._pending_remove_docks.empty());
        assert(manager.cleanup_calls==1);
        std::cout << "PASS close child removes tree, focus and queued dock removal\n";
    }
    {
        DockManager manager; auto child=std::make_unique<NativeCloseHost>(); auto* native=child.get();
        native->_hwnd=native;
        native->_data.Handler=[&](Event& event) { manager.QueueClose(event); };
        manager._float_windows.push_back(std::move(child));
        assert(native->RequestNativeClose()==0 && native->RequestNativeClose()==0);
        assert(native->destroy_calls==0 && manager._pending_close_windows.size()==1);
        NativeCloseHost unmanaged; unmanaged._data.Handler=[](Event&) {};
        assert(unmanaged.RequestNativeClose()==1 && unmanaged.destroy_calls==1);
        std::cout << "PASS owned native close defers and deduplicates; unhandled close keeps default behavior\n";
    }
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--vcvars", type=Path, default=Path("D:/VS2026/VC/Auxiliary/Build/vcvars64.bat"))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    source = (root / "Editor/Src/Dock/DockManager.cpp").read_text(encoding="utf-8-sig")
    methods = [extract(source, "void DockManager::RemoveDock("),
               extract(source, "bool DockManager::ActivateDock("),
               extract(source, "void DockManager::CancelFloatWindow("),
               extract(source, "void DockManager::EndFloatWindow("),
               extract(source, "void DockManager::CloseFloatWindow("),
               extract(source, "void DockManager::DetachFromTree("),
               extract(source, "void DockNode::AdjustSplitRatio("),
               extract(source, "void DockNode::NormalizeTabNode(")]
    update = extract(source, "void DockManager::Update(")
    drag = extract(update, "if (_is_any_floating)")
    methods.append("void DockManager::UpdateDrag() {" + drag + "}")
    close = extract(source, "if (e.GetEventType() == EEventType::kWindowClose)")
    assert "_pending_close_windows.push_back(window)" in close and "e.SetHandled()" in close
    native = (root / "Engine/Src/Platform/WinWindow.cpp").read_text(encoding="utf-8-sig")
    native_close = native[native.index("case WM_CLOSE:"):native.index("case WM_DESTROY:")]
    assert "e.Handled()" in native_close and "_data.Handler(e)" in native_close
    native_host = r'''
struct NativeCloseHost : Window {
    void* _hwnd=nullptr;
    struct Data { std::function<void(Event&)> Handler; } _data;
    int destroy_calls=0;
    int RequestNativeClose() {
        constexpr int WM_CLOSE=1;
        switch (WM_CLOSE) {
''' + native_close + r'''
        }
        ++destroy_calls;
        return 1;
    }
};
'''
    methods.append("void DockManager::QueueClose(Event &e) {" + close + "}")
    args.output.mkdir(parents=True, exist_ok=True)
    cpp = args.output / "dock_regression.cpp"
    cpp.write_text(HOST + "\n".join(methods) + native_host + CHECKS, encoding="utf-8")
    command = args.output / "run.cmd"
    command.write_text(f'@echo off\ncall "{args.vcvars}" >nul\n'
                       'cl /nologo /utf-8 /std:c++20 /EHsc /Od /Zi dock_regression.cpp /Fe:dock_regression.exe\n'
                       'exit /b %errorlevel%\n', encoding="utf-8")
    subprocess.run(["cmd.exe", "/c", str(command)], cwd=args.output, check=True)
    subprocess.run([str((args.output / "dock_regression.exe").resolve())], cwd=args.output, check=True)
    print("Host-double regressions passed; real Win32 event delivery and GPU teardown not exercised.")


if __name__ == "__main__":
    main()
