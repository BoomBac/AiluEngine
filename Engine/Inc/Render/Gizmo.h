#pragma once
#ifndef __GIZMO_H__
#define __GIZMO_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/MatrixMath.h"
#include "Framework/Math/Rect.h"
#undef DrawText
namespace Ailu
{
    using Math::Color;
    using Math::Rect;
    using Math::Vector4f;
    using Math::BuildIdentityMatrix;

    namespace UI
    {
        class TextRenderer;
    }
    namespace Render
    {
        class Mesh;
        class Material;
        class Texture;
        class CommandBuffer;
        class Buffer;
        class GPUBuffer;
        class VertexBuffer;
        struct RenderPassContext;

        class AILU_API Gizmo
        {
        private:
            inline static List<std::tuple<std::function<void()>, std::chrono::system_clock::time_point, std::chrono::seconds>> s_geometry_draw_list;

        public:
            static void Initialize();
            static void Shutdown();

            static void DrawLine(const Vector3f &from, const Vector3f &to, Color color = Gizmo::s_color);
            static void DrawLine(const Vector3f &from, const Vector3f &to, f32 duration_sec, Color color = Gizmo::s_color);
            static void DrawCircle(const Vector3f &center, float radius, u16 num_segments, Color color = Gizmo::s_color, Matrix4x4f mat = BuildIdentityMatrix());
            static void DrawCircle(const Vector3f &center, float radius, u16 num_segments, f32 duration_sec, Color color = Gizmo::s_color, Matrix4x4f mat = BuildIdentityMatrix());
            static void DrawCircle(const Vector3f &center, const Vector3f &forward, const Vector3f &right, u16 num_segments = kSegments, Color color = Gizmo::s_color);
            static void DrawSphere(const Sphere &s, Color color = Gizmo::s_color);
            static void DrawSphere(const Sphere &s, f32 duration_sec, Color color = Gizmo::s_color);
            static void DrawAABB(const AABB &aabb, Color color = Gizmo::s_color);
            static void DrawAABB(const Vector3f &minPoint, const Vector3f &maxPoint, Color color = Gizmo::s_color);
            static void DrawOBB(const OBB &obb, Color color = Gizmo::s_color);
            static void DrawCube(const Vector3f &center, const Vector3f &size, u32 sec_duration, Color color = Gizmo::s_color);
            static void DrawLine(const Vector3f &from, const Vector3f &to, const Color &color_from, const Color &color_to);
            static void DrawGrid(const int &grid_size, const int &grid_spacing, const Vector3f &center, Color color);
            static void DrawCube(const Vector3f &center, const Vector3f &size, Vector4f color = Math::Colors::kGray);
            static void DrawCapsule(const Capsule &capsule, Color color = Gizmo::s_color);
            static void DrawCylinder(const Vector3f &start, Vector3f end, f32 radius, u16 segments = kSegments, Color color = Gizmo::s_color);

            static void DrawLine(const Vector2f &from, const Vector2f &to, Color color = Gizmo::s_color);
            static void DrawRect(const Vector2f &top_left, const Vector2f &bottom_right, Color color = Gizmo::s_color);
            static void DrawMesh(Mesh *mesh, const Matrix4x4f &matrix, Material *mat);
            static void DrawMeshInstanced(Mesh *mesh, const Vector<Matrix4x4f> &matrices, Material *mat);
            static void DrawPreviewMesh(Mesh *mesh, const Matrix4x4f &matrix, Material *mat);
            static void DrawTexture(const Rect &rect, Texture *tex);
            static void DrawText(const String &text, Vector2f pos, f32 font_size = 10.0f, Color color = Gizmo::s_color);

            static void Submit(CommandBuffer *cmd, const RenderPassContext* data);

            //当GizmoPass未激活时，实际可能还会有数据在填充，所以将顶点偏移置空。一定要调用
            //当激活时，实际就不用调用
            static void EndFrame();

            explicit Gizmo();

        public:
            inline static Color s_color = Math::Colors::kGray;
            inline static u32 kMaxVertexNum = 20000u;
            inline static u32 kMaxDrawTextureNum = 32u;
            inline static const int kSegments = 24;

        private:
            static void DrawHemisphere(const Vector3f &center, const Vector3f &axis, f32 radius, Color color = Gizmo::s_color);

        private:
            struct GeometryBuffers
            {
                Ref<VertexBuffer> _world_vbuf;
                Ref<VertexBuffer> _screen_vbuf;
                Vector<Ref<VertexBuffer>> _tex_screen_vbufs;
            };
            struct FrameGeometry
            {
                Vector<GeometryBuffers> _buffers;
                u64 _frame_index = UINT64_MAX;
                u32 _next_buffers = 0u;
            };
            GeometryBuffers &AcquireGeometryBuffers(u64 frame_index);

            u32 _world_vertex_num = 0u;
            u32 _screen_vertex_num = 0u;
            u32 _tex_screen_item_num = 0u;
            Vector<FrameGeometry> _frame_geometry;
            Ref<Material> _line_drawer;
            Vector<Vector3f> _world_pos;
            Vector<Vector4f> _world_color;
            Vector<Vector3f> _screen_pos;
            Vector<Vector4f> _screen_color;
            UI::TextRenderer* _text_renderer;
            struct DrawTextureItem
            {
                Rect _rect;
                Texture *_tex;
            };
            Vector<DrawTextureItem> _draw_tex_items;
            struct MeshRendererNode
            {
                Mesh *_mesh;
                Material *_material;
                Matrix4x4f _matrix;
            };
            Vector<MeshRendererNode> _mesh_renderers;
            struct InstancedMeshRendererNode
            {
                Mesh *_mesh;
                Material *_material;
                Vector<Matrix4x4f> _matrices;
            };
            Vector<InstancedMeshRendererNode> _instanced_mesh_renderers;
            Vector<Ref<GPUBuffer>> _instanced_mesh_buffers;
            MeshRendererNode _preview_mesh_renderer{};
            bool _has_preview_mesh_renderer = false;
        };
    }
};// namespace Ailu

#endif // !GIZMO_H__

