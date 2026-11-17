#pragma once
#ifndef __RENDER_PIPELINE__
#define __RENDER_PIPELINE__
#include <atomic>
#include <utility>

#include "Framework/Common/NonCopyable.h"
#include "Camera.h"
#include "FrameResource.h"
#include "Renderer.h"

namespace Ailu::Render
{
    using SceneManagement::Scene;
    struct VisibilityObject
    {
        u32 _id;
        u32 _render_obj_handle;
        AABB _bounding_box;
        u16 _submesh;
        //如果其为0，那么该obj就进入销毁流程
        u16 _submesh_count;
        u32 _layer_mask;
        VisibilityObject(u32 render_obj_handle,u16 submesh,u16 submesh_count) : _id(s_global_id++),_render_obj_handle(render_obj_handle),
        _submesh(submesh),_submesh_count(submesh_count){}
    private:
        inline static u32 s_global_id = 0u;
    };
    struct RenderObject
    {
    public:
        inline const static u32 kDynamicMask = 1 << 1;
        inline const static u32 kSkinMask    = 1 << 2;
    public:
        u32 _id;
        ECS::Entity _game_obj_handle;
        bool _is_skin;
        bool _is_dynamic;
        ECS::EMotionVectorType _motion_type;
        Vector3f _world_pos = Vector3f::kZero;
        Mesh* _mesh;
        Vector<Material*> _materials;
        Matrix4x4f _world_matrix = Matrix4x4f::Identity();
        Matrix4x4f _prev_world_matrix = Matrix4x4f::Identity();
        bool operator<(const RenderObject& other) const 
        {
            return _type_mask < other._type_mask;
        }
        RenderObject(ECS::Entity entity,bool is_dynamic,bool is_skin,Mesh* mesh,const Vector<Ref<Material>>& mats) : _id(s_global_id++),_game_obj_handle(entity),_is_dynamic(is_dynamic),
        _is_skin(is_skin),_mesh(mesh)
        {
            if (is_dynamic) _type_mask |= kDynamicMask;
            if (is_skin) _type_mask |= kSkinMask;
            _materials.resize(mats.size());
            for(u16 i = 0; i < mats.size();i++)
                _materials[i] = mats[i].get();
        }
    private:
        u32 _type_mask = 0u;
        inline static u32 s_global_id = 0u;
    };

    struct RenderNode
    {
    public:
        u32 _game_obj_handle;
        u32 _render_obj_handle;
        u32 _submesh;
        f32 _sqr_distance;
        Material* _mat;
        Mesh* _mesh;
    };
    
    struct ViewEntity
    {
    public:
        static void FormCamera(const Camera &cam,ViewEntity& entry);
        ViewEntity() : _cam_hash(0u), _position(0.0f), _layer_mask(0){}
        ViewEntity(u32 id, const Vector3f &pos, u32 layer, ViewFrustum frustum) : _cam_hash(id), _position(pos),
            _layer_mask(layer), _frustum(std::move(frustum)) {}
        void PushRenderNode(const RenderNode& node);
        void Clear() {_render_node_count = 0u;}
        void SortRenderNode();
        [[nodiscard]] u32 NodeNum() const {return _render_node_count;}
        auto begin() {return _render_nodes.begin();}
        auto end() {return _render_nodes.begin() + _render_node_count;}
    public:
        //相机的哈希值
        u64 _cam_hash;
        Vector3f _position;
        u32 _layer_mask;
        ViewFrustum _frustum;
        CBufferPerCameraData _camera_data;
    private:
        Array<RenderNode,RenderConstants::kMaxRenderObjectCount> _render_nodes;
        u32 _render_node_count = 0u;
    };

    class FramePacket
    {
    public:
        inline const static u32 kMaxViewNum = 64u;
    public:
        FramePacket() : _view_num(0u) {};
        ~FramePacket();
        ViewEntity&FetchViewEntity() {
            return _views[_view_num++ % kMaxViewNum];
        }
        ViewEntity&GetView(u32 index) {return _views[index];}
        void ClearView() {_view_num = 0;}
        [[nodiscard]] u32 GetViewNum() const {return _view_num;}
        void CopyCameraConstBuffer(const ViewEntity& view);
        auto begin() {return _views.begin();}
        auto end() {return _views.begin() + _view_num;}
    private:
        Array<ViewEntity,kMaxViewNum> _views;
        u32 _view_num;
        HashMap<u64, Ref<ConstantBuffer>> _cam_cb;
    };

    class AILU_API RenderPipeline : public NonCopyable
    {
    public:
        static RenderPipeline &Get() { return *s_instance; };
        static RenderPipeline *Instance() { return s_instance; }
        static void Register(RenderPipeline *pipe) { s_instance = pipe; }

        using RenderEvent = std::function<void>();
        RenderPipeline();
        virtual ~RenderPipeline() = default;
        void Initialize();
        void Destory();
        void Render();
        // Configure before rendering starts; Editor keeps texture presentation by default.
        void SetWindowPresentation(bool enabled) { _present_to_window = enabled; }
        bool IsPresentingToWindow() const { return _present_to_window; }
        void RequestWindowCapture(u64 session_id) { _window_capture_session.store(session_id); }
        virtual void Setup();
        void SetPreviewCamera(Camera *camera, RenderTexture *target);
        bool HasPreviewCamera() const { return _preview_camera != nullptr && _preview_target != nullptr; }
        Renderer *GetRenderer(u16 index = 0) { return index < _renderers.size() ? _renderers[index].get() : nullptr; };
        RenderTexture *GetTarget(u16 index = 0);
        // LDR sRGB surface that receives the final scene image plus game HUD widgets. Both the editor
        // GameView and the packaged Player consume this surface so layering and color encoding match.
        RenderTexture *EnsureGameViewOutput(u16 width, u16 height);
        RenderTexture *GetGameViewOutput() const { return _game_view_output.get(); };
        // The image a view should display: HUD-composited when game UI is active, otherwise camera 0.
        RenderTexture *GetGameViewTarget();
        void FrameCleanup();
        FrameResource *CurFrameResource() { return _cur_frame_res; }
        bool NeedWaitForRenderThread() const { return _is_need_wait_for_render_thread.load(); }
        void SetRenderThreadFramePending(bool is_pending) { _is_need_wait_for_render_thread.store(is_pending); }
        //新添加网格组件时mesh不能为空
        void OnAddRenderObject(ECS::Entity e);
    public:
        std::atomic<bool> _is_need_wait_for_render_thread = true;
    private:
        void RenderSingleCamera(const Camera &cam, Renderer &renderer, const Scene &scene);
        void UpdateRenderObject(u32 start,u32 end);
        void UpdateVisibilityObject(u32 start,u32 end);
        void OnRenderObjectSubmeshCountChanged(u32 render_obj_id,u16 old_mesh_count,u32 new_mesh_count);
        void ProcessPendingRenderObjects();
    private:
        std::mutex _submesh_changed_lock;
    protected:
        virtual void BeforeReslove() {};
        RenderObject* GetRenderObject(u32 render_obj_handle);
        void CollectViews(const Scene& s);
        void CullView(ViewEntity& view_entity);
        void Test(ViewEntity& view_entity) {};
    protected:
        inline static RenderPipeline *s_instance;
        Array<FramePacket,RenderConstants::kFrameCount + 1> _frame_packets;
        Array<FrameResource, RenderConstants::kFrameCount + 1> _frame_res;
        Vector<Camera *> _cameras;
        Camera *_preview_camera = nullptr;
        RenderTexture *_preview_target = nullptr;
        u32 _preview_scene_id = 0u;
        u64 _preview_edit_revision = 0u;
        bool _is_preview_dirty = true;
        Vector<Scope<Renderer>> _renderers;
        Vector<RenderTexture *> _targets;
        Ref<RenderTexture> _game_view_output;
        Vector<Ref<RenderTexture>> _game_view_output_cache;
        bool _present_to_window = false;
        std::atomic<u64> _window_capture_session = 0u;
        FrameResource *_cur_frame_res;
        FramePacket *_cur_frame_packet;
        Vector<RenderObject> _render_objs;
        Map<u32,u32> _render_obj_lut;
        u32 _dynamic_obj_start_pos = 0u;
        Vector<VisibilityObject> _visiblity_objs;
        Queue<ECS::Entity> _pending_add_render_objs;
        FrameResourceManager *_frame_res_manager = nullptr;
    };
}// namespace Ailu

#endif// !RENDER_PIPELINE__
