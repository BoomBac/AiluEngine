#ifndef __DOCK_MGR_H__
#define __DOCK_MGR_H__
#include "DockWindow.h"
#include "generated/DockManager.gen.h"

namespace Ailu
{
    class Type;
    class Window;
    class Event;
    namespace Editor
    {
        AENUM()
        enum class EDockArea
        {
            kFloat,
            kCenter,
            kLeft,
            kRight,
            kTop,
            kBottom
        };

        ASTRUCT()
        struct DockWindowPlacement
        {
            GENERATED_BODY()
        public:
            APROPERTY()
            String _dock_id;
            APROPERTY()
            Vector2f _position;
            APROPERTY()
            Vector2f _size;
            APROPERTY()
            Vector2f _native_window_position;
            APROPERTY()
            Vector2f _native_window_size;
            APROPERTY()
            bool _is_external_window = false;
        };

        ASTRUCT()
        struct DockNodeData
        {
            GENERATED_BODY()
        public:
            APROPERTY()
            String _type_id;
            APROPERTY()
            u32 _id;       // 节点唯一 ID
            APROPERTY()
            u32 _parent_id;// 父节点 ID (根节点 parent_id = UINT32_MAX)
            APROPERTY()
            u32 _type;     // EType::kLeaf / kSplit
            APROPERTY()
            bool _is_vertical_split;
            APROPERTY()
            f32 _split_ratio;
            APROPERTY()
            String _title;
            APROPERTY()
            u32 _window_id;
            APROPERTY()
            String _tab_id;   // Tab 唯一名字或 ID
            APROPERTY()
            Vector2f _window_position;
            APROPERTY()
            Vector2f _window_size; 
            APROPERTY()
            Vector2f _position;
            APROPERTY()
            Vector2f _size;
            APROPERTY()
            u32 _flags;
            APROPERTY()
            String _window_state;
        };

        ASTRUCT()
        struct DockNodeDataArray
        {
            GENERATED_BODY()
        public:
            APROPERTY()
            Vector<DockNodeData> _node_data;
            APROPERTY()
            Vector<DockWindowPlacement> _window_placements;
        };

        
        struct DockNode;
        class DockManager
        {
        public:
            static void Init();
            static void Shutdown();
            static DockManager &Get();
            using NodeTravelFunc = bool(DockNode *);
            friend struct DockNode;
            friend class DockWindow;
        public:
            DockManager();
            ~DockManager();
            void AddDock(Ref<DockWindow> dock);
            bool ActivateDock(StringView type_name);
            void RemoveDock(DockWindow *dock);
            void RequestRemoveDock(DockWindow *dock);
            void OnEvent(Event &e);
            void Update(f32 dt);
            void SetMainDockArea(Vector2f position, Vector2f size);

            void BeginFloatWindow(DockWindow* w);
            void BeginFloatNode(DockNode* w);
            void EndFloatWindow(Vector2f drop_pos);
            void DrawFloatingShadow();
            void DrawFloatingPreview();
            void MarkDeleteNode(DockNode* node);
            bool IsFocused(DockWindow *w) const;
            bool IsTabItemFocused(const IDockTabItem *item) const;
            bool HasDock(StringView persistence_id) const;
        private:
            enum class EDockMouseInteraction : u8
            {
                kNone,
                kResizeEdge,
                kSplit,
                kMove
            };

            void OnWindowFloat(bool draw_preview);
            void DrawPreviewDockArea(Window *window, Vector2f pos, Vector2f size, Vector2f start_pos = Vector2f::kZero,
                                     bool draw_preview = true);
            void UpdateDockNode(DockNode *node);
            //处理节点move/resize/split size
            void HandleNodeResize();
            void ReleaseMouseCapture();
            void CancelFloatWindow();
            void CloseFloatWindow(Window *window);
            bool HasMouseCapture() const { return _mouse_interaction != EDockMouseInteraction::kNone; }
            void TryAddFloatNode(Ref<DockNode>& n);
            void TryRemoveFloatNode(DockNode* n);
            void UntrackFloatNode(DockNode *n);
            void DetachFromTree(DockNode* n);
            void CleanupWindowIfEmpty(Window *window);
            void WindowEventHandler(Event &e);
            //将docknode 保存为docknodedata用于序列化
            void WriteNodeData(DockNode *n);
            void SaveWindowPlacement(DockWindow *dock, DockNode *node);
            void SyncWindowPlacementArray();
            void EnsureMainWorkspaceTabs();
            Window *CreateNewWindow(String title,u16 w,u16 h,bool is_sync = false);
            void RequestFocus(DockWindow *w);
            DockNode *FindNodeByWindow(DockWindow *w);
            void BringNodeWidgetsToFront(DockNode *node);
            void SendNodeWidgetsToBack(DockNode *node);
            void NormalizeWindowWidgetOrder(Window *window);
            Vector4f MainDockArea() const;
        public:
            Vector<DockNode*> _roots;
        private:
            inline static const f32 kWindowDetachThreshold = 30.0f;
            DockWindow* _floating_preview_window;
            bool _is_any_floating = false;

            HashMap<Window *, Vector<Ref<DockNode>>> _float_nodes;
            bool _is_any_docked = false;//标记起始状态，false表示所有窗口都在浮动状态 
            Color _dock_quad_normal_color = {1.0f,1.0f,1.0f,0.2f};
            Color _dock_quad_hover_color = {1.0f,1.0f,1.0f,0.8f};
            EDockArea _dock_quad_hover_area = EDockArea::kFloat;
            DockNode *_dock_quad_hover_node = nullptr;
            Window *_dock_preview_window = nullptr;
            DockNode* _floating_preview_node = nullptr;
            DockNode *_resizing_node = nullptr;
            DockNode *_adj_split_node = nullptr;
            DockNode *_adj_split_node_cross = nullptr;
            DockNode *_drag_move_node = nullptr;
            EDockMouseInteraction _mouse_interaction = EDockMouseInteraction::kNone;
            Vector2f _drag_start_offset;//拖拽开始时节点位置与鼠标位置的偏移
            Vector2f _float_node_start_pos;//记录按下标题栏的鼠标位置，移动一定距离后才显示预览矩形
            bool _can_draw_float_preview = false;
            u32 _resizing_edge_dir = 0;
            bool _is_float_on_cancel_area = false;
            bool _is_any_float_node_invalid = false;
            bool _is_float_node_external_window = false;//当前浮动拖拽的节点是否属于子窗口
            bool _is_floating_whole_node = false;
            Vector<Scope<Window>> _float_windows;
            DockNodeDataArray _node_data_array;
            HashMap<String, DockWindowPlacement> _window_placement_map;
            WString _dock_layout_path;
            DockNode *_focused_node = nullptr;
            DockWindow *_focused_window = nullptr;
            u32 _next_serialize_node_id = 0u;
            Vector2f _main_dock_position = Vector2f::kZero;
            Vector2f _main_dock_size = Vector2f::kZero;
            Vector<DockWindow *> _pending_remove_docks;
            Vector<Window *> _pending_close_windows;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__DOCK_MGR_H__
