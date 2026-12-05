#pragma once

#include "Common/CameraControllers.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Geometry.h"

#include <functional>

namespace Ailu::Render
{
    class CommandBuffer;
    class Material;
    class Mesh;
    class RenderTexture;
    class VertexBuffer;
}

namespace Ailu::UI { class Image; }

namespace Ailu::Editor
{
    struct AssetPreviewCameraSnapshot
    {
        Vector3f _position = Vector3f::kZero;
        Vector3f _target = Vector3f::kZero;
        Vector3f _forward = Vector3f::kForward;
        Vector3f _model_center = Vector3f::kZero;
        f32 _vertical_fov_degrees = 60.0f;
        f32 _near_plane = 0.001f;
        f32 _far_plane = 1000000.0f;
        u32 _width = 0u;
        u32 _height = 0u;
    };

    class AssetPreviewViewport3D
    {
    public:
        using OverlayCallback = std::function<void(Render::CommandBuffer *, const Matrix4x4f &, const Vector3f &,
                                                   const Vector3f &)>;

        bool SetViewportSize(Vector2f size);
        void SetMesh(Render::Mesh *mesh);
        // Borrowed completed skin output; its owner must outlive rendering and clear it before releasing the cache.
        void SetVertexBufferOverride(Render::VertexBuffer *vertex_buffer);
        void SetPreviewBounds(const AABB &bounds);
        // Optional conservative bounds for a fixed sample set; ordinary Editor previews retain their existing default framing.
        void SetFramingBounds(const AABB &bounds);
        bool ReadCamera(AssetPreviewCameraSnapshot &out) const;
        void SetMaterial(Render::Material *material);
        void SetOverlayCallback(OverlayCallback callback) { _overlay_callback = std::move(callback); }
        void SetShowGrid(bool show_grid);
        void SetWireframe(bool wireframe);

        void BeginCameraDrag(Vector2f local_position);
        void EndCameraDrag();
        void DragCamera(Vector2f local_position);
        void BeginCameraPan(Vector2f local_position);
        void EndCameraPan();
        void PanCamera(Vector2f local_position);
        void ZoomCamera(f32 scroll_delta);
        void ResetCamera();
        // The image is owned by the editor; the viewport must outlive its input callbacks.
        void BindViewportInput(UI::Image *image, std::function<void(Vector2f)> on_click = {});
        static bool GetMeshBounds(Render::Mesh *mesh, Vector3f &center, Vector3f &size);
        static bool IsDrawableMesh(Render::Mesh *mesh);
        bool GetCameraRay(Vector2f local_position, Vector3f &origin, Vector3f &direction) const;
        bool ProjectWorldPoint(const Vector3f &world_position, Vector2f &screen_position, f32 &depth) const;
        f32 GetScreenRadius(f32 world_radius, f32 depth) const;
        void Render();
        bool IsRenderPending() const { return _render_pending; }

        Render::RenderTexture *GetRenderTexture() const { return _render_texture.get(); }

    private:
        //预览材质的变体与 PSO 都是异步准备，就绪后需要再连续重绘几帧才能画出来
        static constexpr u8 kSettleFrameCount = 2u;
        void RequestRender();

        Render::Mesh *_mesh = nullptr;
        Render::VertexBuffer *_vertex_buffer_override = nullptr;
        Render::Material *_material = nullptr;
        Ref<Render::Material> _preview_material;
        Ref<Render::Material> _default_preview_material;
        Ref<Render::Material> _grid_material;
        Ref<Render::Material> _wireframe_material;
        Ref<Render::RenderTexture> _render_texture;
        OverlayCallback _overlay_callback;
        OrbitCameraController _orbit_controller;
        AABB _preview_bounds;
        AABB _framing_bounds;
        bool _has_framing_bounds = false;
        Vector2f _viewport_size{360.0f, 300.0f};
        bool _camera_initialized = false;
        bool _show_grid = true;
        bool _wireframe = false;
        bool _has_preview_bounds = false;
        bool _render_pending = false;
        u8 _settle_frame_count = 0u;
        u16 _render_width = 0u;
        u16 _render_height = 0u;
    };
}
