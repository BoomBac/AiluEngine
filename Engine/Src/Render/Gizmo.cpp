#include "Framework/Common/Log.h"
#include <algorithm>
#include "pch.h"
#include "Framework/Common/EngineRuntime.h"
#include "Framework/Common/Application.h"
#include "Render/RenderDefaults.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsContext.h"
#include "Render/FrameResource.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/CommandBuffer.h"
#include "UI/TextRenderer.h"
#include "Render/Camera.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include <chrono>
#include "Render/RenderingData.h"
#include "Render/ShaderInterop.h"
#include <stdexcept>

namespace Ailu::Render
{
    static Gizmo *s_pInstance = nullptr;
    static CBufferPerCameraData s_screen_camera_cb;

    Gizmo::Gizmo()
    {
        _frame_geometry.resize(FrameResourceManager::kFrameResourceSlotCount);
        _world_pos.resize(kMaxVertexNum);
        _world_color.resize(kMaxVertexNum);
        _screen_pos.resize(kMaxVertexNum);
        _screen_color.resize(kMaxVertexNum);
        _draw_tex_items.resize(kMaxDrawTextureNum);
        s_color.a = 0.75f;
        _line_drawer = Application::Get().GetRenderDefaults()->GizmoMaterial();
        _text_renderer = AL_NEW_TAG(EMemoryTag::kUi, UI::TextRenderer);
    }
    Gizmo::GeometryBuffers &Gizmo::AcquireGeometryBuffers(u64 frame_index)
    {
        auto &context = GraphicsContext::Get();
        if (context.HasProducingFrame() && frame_index != context.GetProducingFrameId())
            throw std::logic_error("Gizmo geometry requires the matching producing frame context");
        // NewFrame has retired this slot's exact CPU ticket and GPU fence before completed native readers are released.
        const u32 frame_slot = FrameResourceManager::Get().GetActiveFrameSlot();
        auto &frame = _frame_geometry.at(frame_slot);
        if (frame._frame_index != frame_index)
        {
            frame._frame_index = frame_index;
            frame._next_buffers = 0u;
        }
        // A second view/Submit in the same frame must not overwrite geometry already captured by the first.
        const u32 buffer_index = frame._next_buffers;
        if (buffer_index == frame._buffers.size())
        {
            const VertexBufferLayout layout = {
                {EVertexSemantic::kPosition, EShaderDateType::kFloat3, 0},
                {EVertexSemantic::kColor, EShaderDateType::kFloat4, 1},
            };
            const auto create_line_buffer = [&](const char *name)
            {
                auto buffer = VertexBuffer::Create(layout, std::format("{}_{}_{}", name, frame_slot, buffer_index));
                buffer->EnableBindlessSRV(false);
                buffer->SetStream(nullptr, kMaxVertexNum * sizeof(Vector3f), 0u, true);
                buffer->SetStream(nullptr, kMaxVertexNum * sizeof(Vector4f), 1u, true);
                GraphicsContext::Get().CreateResourceSync(buffer.get());
                return buffer;
            };
            GeometryBuffers buffers;
            buffers._world_vbuf = create_line_buffer("GizmoWorldBuffer");
            buffers._screen_vbuf = create_line_buffer("GizmoScreenBuffer");
            buffers._tex_screen_vbufs.resize(kMaxDrawTextureNum);
            frame._buffers.push_back(std::move(buffers));
        }
        return frame._buffers[frame._next_buffers++];
    }
    void Gizmo::Initialize()
    {
        s_pInstance = AL_NEW_TAG(EMemoryTag::kRenderer, Gizmo);
    }
    void Gizmo::Shutdown()
    {
        if (s_pInstance == nullptr)
            return;
        s_geometry_draw_list.clear();
        AL_DELETE(s_pInstance->_text_renderer);
        AL_DELETE(s_pInstance);
    }

    void Gizmo::DrawLine(const Vector3f &from, const Vector3f &to, Color color)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        DrawLine(from, to, color, color);
    }

    void Gizmo::DrawLine(const Vector3f &from, const Vector3f &to, f32 duration_sec, Color color)
    {
        s_geometry_draw_list.emplace_back(std::make_tuple([=]()
                                                          { DrawLine(from, to, color); }, std::chrono::system_clock::now(), (u32) duration_sec));
    }

    void Gizmo::DrawCircle(const Vector3f &center, float radius, u16 num_segments, Color color, Matrix4x4f mat)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        float angleIncrement = 360.0f / static_cast<float>(num_segments);

        for (int i = 0; i < num_segments; ++i)
        {
            float angle1 = ToRadius(angleIncrement * static_cast<float>(i));
            float angle2 = ToRadius(angleIncrement * static_cast<float>(i + 1));
            Vector3f point1(center.x + radius * cos(angle1), center.y, center.z + radius * sin(angle1));
            Vector3f point2(center.x + radius * cos(angle2), center.y, center.z + radius * sin(angle2));
            point1 -= center;
            point2 -= center;
            TransformCoord(point1, mat);
            TransformCoord(point2, mat);
            point1 += center;
            point2 += center;
            DrawLine(point1, point2, color);
        }
    }
    void Gizmo::DrawCircle(const Vector3f &center, float radius, u16 num_segments, f32 duration_sec, Color color, Matrix4x4f mat)
    {
        s_geometry_draw_list.emplace_back(std::make_tuple([=]()
                                                          { DrawCircle(center, radius, num_segments, color, mat); }, std::chrono::system_clock::now(), (u32) duration_sec));
    }
    void Gizmo::DrawSphere(const Sphere &s, Color color)
    {
        Gizmo::DrawCircle(s._center, s._radius, 24, color, MatrixRotationX(ToRadius(90.0f)));
        Gizmo::DrawCircle(s._center, s._radius, 24, color, MatrixRotationZ(ToRadius(90.0f)));
        Gizmo::DrawCircle(s._center, s._radius, 24, color);
    }
    void Gizmo::DrawSphere(const Sphere &s, f32 duration_sec, Color color)
    {
        DrawCircle(s._center, s._radius, 24, duration_sec, color, MatrixRotationX(ToRadius(90.0f)));
        DrawCircle(s._center, s._radius, 24, duration_sec, color, MatrixRotationZ(ToRadius(90.0f)));
        DrawCircle(s._center, s._radius, 24, duration_sec, color);
    }
    void Gizmo::DrawAABB(const AABB &aabb, Color color)
    {
        DrawAABB(aabb._min, aabb._max, color);
    }

    void Gizmo::DrawAABB(const Vector3f &minPoint, const Vector3f &maxPoint, Color color)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        Vector3f vertices[8];
        vertices[0] = minPoint;
        vertices[1] = Vector3f(minPoint.x, minPoint.y, maxPoint.z);
        vertices[2] = Vector3f(minPoint.x, maxPoint.y, minPoint.z);
        vertices[3] = Vector3f(minPoint.x, maxPoint.y, maxPoint.z);
        vertices[4] = Vector3f(maxPoint.x, minPoint.y, minPoint.z);
        vertices[5] = Vector3f(maxPoint.x, minPoint.y, maxPoint.z);
        vertices[6] = Vector3f(maxPoint.x, maxPoint.y, minPoint.z);
        vertices[7] = maxPoint;

        DrawLine(vertices[0], vertices[1], color);
        DrawLine(vertices[0], vertices[2], color);
        DrawLine(vertices[0], vertices[4], color);
        DrawLine(vertices[1], vertices[3], color);
        DrawLine(vertices[1], vertices[5], color);
        DrawLine(vertices[2], vertices[3], color);
        DrawLine(vertices[2], vertices[6], color);
        DrawLine(vertices[3], vertices[7], color);
        DrawLine(vertices[4], vertices[5], color);
        DrawLine(vertices[4], vertices[6], color);
        DrawLine(vertices[5], vertices[7], color);
        DrawLine(vertices[6], vertices[7], color);
    }

    void Gizmo::DrawOBB(const OBB &obb, Color color)
    {
        Vector3f vertices[8];
        const Vector3f &center = obb._center;
        const Vector3f &half = obb._half_axis_length;
        const Vector3f *axis = obb._local_axis;
        vertices[0] = center + axis[0] * half.x + axis[1] * half.y + axis[2] * half.z;// +X +Y +Z
        vertices[1] = center - axis[0] * half.x + axis[1] * half.y + axis[2] * half.z;// -X +Y +Z
        vertices[2] = center + axis[0] * half.x - axis[1] * half.y + axis[2] * half.z;// +X -Y +Z
        vertices[3] = center - axis[0] * half.x - axis[1] * half.y + axis[2] * half.z;// -X -Y +Z
        vertices[4] = center + axis[0] * half.x + axis[1] * half.y - axis[2] * half.z;// +X +Y -Z
        vertices[5] = center - axis[0] * half.x + axis[1] * half.y - axis[2] * half.z;// -X +Y -Z
        vertices[6] = center + axis[0] * half.x - axis[1] * half.y - axis[2] * half.z;// +X -Y -Z
        vertices[7] = center - axis[0] * half.x - axis[1] * half.y - axis[2] * half.z;// -X -Y -Z
        DrawLine(vertices[0], vertices[1], color);
        DrawLine(vertices[1], vertices[3], color);
        DrawLine(vertices[3], vertices[2], color);
        DrawLine(vertices[2], vertices[0], color);
        DrawLine(vertices[4], vertices[5], color);
        DrawLine(vertices[5], vertices[7], color);
        DrawLine(vertices[7], vertices[6], color);
        DrawLine(vertices[6], vertices[4], color);
        DrawLine(vertices[0], vertices[4], color);
        DrawLine(vertices[1], vertices[5], color);
        DrawLine(vertices[2], vertices[6], color);
        DrawLine(vertices[3], vertices[7], color);
    }

    void Gizmo::DrawCube(const Vector3f &center, const Vector3f &size, u32 sec_duration, Color color)
    {
        s_geometry_draw_list.emplace_back(std::make_tuple([=]()
                                                          { DrawCube(center, size, color); }, std::chrono::system_clock::now(), std::chrono::seconds(sec_duration)));
    }
    void Gizmo::DrawLine(const Vector3f &from, const Vector3f &to, const Color &color_from, const Color &color_to)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        if (s_pInstance->_world_vertex_num + 2 >= kMaxVertexNum)
        {
            LOG_WARNING("Gizmo vertex buffer is full, some lines may not be drawn. Please increase the size of the vertex buffer.")
            return;
        }
        s_pInstance->_world_pos[s_pInstance->_world_vertex_num] = from;
        s_pInstance->_world_pos[s_pInstance->_world_vertex_num + 1] = to;
        s_pInstance->_world_color[s_pInstance->_world_vertex_num] = color_from * s_color.a;
        s_pInstance->_world_color[s_pInstance->_world_vertex_num + 1] = color_to * s_color.a;
        s_pInstance->_world_vertex_num += 2;
    }

    void Gizmo::DrawGrid(const int &grid_size, const int &grid_spacing, const Vector3f &center, Color color)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        float halfWidth = static_cast<float>(grid_size * grid_spacing) * 0.5f;
        float halfHeight = static_cast<float>(grid_size * grid_spacing) * 0.5f;
        static Color lineColor = color;

        for (int i = -grid_size / 2; i <= grid_size / 2; ++i)
        {
            float xPos = static_cast<float>(i * grid_spacing) + center.x;
            lineColor.a = color.a * s_color.a;
            lineColor.a *= Lerp(1.0f, 0.0f, abs(xPos - center.x) / halfWidth);
            auto color_start = lineColor;
            auto color_end = lineColor;
            if (DotProduct(Camera::sCurrent->Forward(), {0, 0, 1}) > 0)
            {
                color_start.a *= 0.8f;
                color_end.a *= 0.2f;
            }
            else
            {
                color_start.a *= 0.2f;
                color_end.a *= 0.8f;
            }
            Gizmo::DrawLine(Vector3f(xPos, center.y, -halfHeight + center.z),
                            Vector3f(xPos, center.y, halfHeight + center.z), color_start, color_end);

            float zPos = static_cast<float>(i * grid_spacing) + center.z;
            lineColor.a = color.a * s_color.a;
            lineColor.a *= Lerp(1.0f, 0.0f, abs(zPos - center.z) / halfWidth);
            color_start = lineColor;
            color_end = lineColor;
            auto right = Camera::sCurrent->Right();
            if (DotProduct(Camera::sCurrent->Forward(), {1, 0, 0}) > 0)
            {
                color_start.a *= 0.8f;
                color_end.a *= 0.2f;
            }
            else
            {
                color_start.a *= 0.2f;
                color_end.a *= 0.8f;
            }
            Gizmo::DrawLine(Vector3f(-halfWidth + center.x, center.y, zPos),
                            Vector3f(halfWidth + center.x, center.y, zPos), color_start, color_end);
        }
    }

    void Gizmo::DrawCube(const Vector3f &center, const Vector3f &size, Vector4f color)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        // 计算立方体的 8 个顶点
        Vector3f v0 = center + Vector3f(-size.x, -size.y, -size.z);
        Vector3f v1 = center + Vector3f(size.x, -size.y, -size.z);
        Vector3f v2 = center + Vector3f(size.x, size.y, -size.z);
        Vector3f v3 = center + Vector3f(-size.x, size.y, -size.z);
        Vector3f v4 = center + Vector3f(-size.x, -size.y, size.z);
        Vector3f v5 = center + Vector3f(size.x, -size.y, size.z);
        Vector3f v6 = center + Vector3f(size.x, size.y, size.z);
        Vector3f v7 = center + Vector3f(-size.x, size.y, size.z);

        // 绘制底面四条边
        DrawLine(v0, v1, color);
        DrawLine(v1, v2, color);
        DrawLine(v2, v3, color);
        DrawLine(v3, v0, color);

        // 绘制顶面四条边
        DrawLine(v4, v5, color);
        DrawLine(v5, v6, color);
        DrawLine(v6, v7, color);
        DrawLine(v7, v4, color);

        // 绘制连接顶面和底面的四条边
        DrawLine(v0, v4, color);
        DrawLine(v1, v5, color);
        DrawLine(v2, v6, color);
        DrawLine(v3, v7, color);
    }

    void Gizmo::DrawCapsule(const Capsule &capsule, Color color)
    {
        DrawCylinder(capsule._top, capsule._bottom, capsule._radius, 4u, color);
        DrawHemisphere(capsule._top, capsule._bottom, capsule._radius, color);
        DrawHemisphere(capsule._bottom, capsule._top, capsule._radius, color);
    }
    void Gizmo::DrawCylinder(const Vector3f &start, const Vector3f end, f32 radius, u16 segments, Color color)
    {
        //Vector3f forward = Vector3.Slerp(up, -up, 0.5f).normalized * radius;// 找到轴向垂直方向的一个向量
        //Vector3f right = Vector3.Cross(up, forward).normalized * radius;    // 找到另一个垂直方向的向量
        Vector3f up = Normalize(end - start);
        Vector3f forward_base = Vector3f::kForward;
        if (forward_base == up || forward_base == (-up))
            forward_base = Vector3f::kRight;
        Vector3f forward = CrossProduct(forward_base, up);
        Vector3f right = Normalize(CrossProduct(up, forward));
        forward = Normalize(CrossProduct(right, up));
        forward *= radius;
        right *= radius;
        up *= radius;

        DrawCircle(start, forward, right, segments * 4, color);
        DrawCircle(end, forward, right, segments * 4, color);

        for (int i = 0; i < segments; i++)
        {
            float theta = (float) i / segments * kPi * 2;
            float nextTheta = (float) (i + 1) / segments * kPi * 2;
            Vector3f offset1 = right * std::cos(theta) + forward * std::sin(theta);
            Vector3f offset2 = right * std::cos(nextTheta) + forward * std::sin(nextTheta);
            DrawLine(start + offset1, end + offset1, color);
            DrawLine(start + offset2, end + offset2, color);
        }
    }
    void Gizmo::DrawHemisphere(const Vector3f &center, const Vector3f &axis, f32 radius, Color color)
    {
        Vector3f up = Normalize(axis - center);
        Vector3f forward_base = Vector3f::kForward;
        if (forward_base == up || forward_base == (-up))
            forward_base = Vector3f::kRight;
        Vector3f forward = Normalize(CrossProduct(forward_base, up));
        Vector3f right = Normalize(CrossProduct(up, forward));
        Vector3f lastPoint;
        radius *= -1;
        for (int i = 0; i <= kSegments; i++)
        {
            float theta = (float) i / kSegments * kPi;// 从 0 到 π，表示半球的上半部分
            Vector3f point = center + forward * radius * std::cos(theta) + up * radius * std::sin(theta);
            if (i > 0)
                DrawLine(lastPoint, point, color);
            lastPoint = point;
        }
        lastPoint = center + right * radius;// 左右弧线的起始点
        for (int i = 0; i <= kSegments; i++)
        {
            float theta = (float) i / kSegments * kPi;// 从 0 到 π
            Vector3f point = center + right * radius * std::cos(theta) + up * radius * std::sin(theta);
            if (i > 0)
                DrawLine(lastPoint, point, color);
            lastPoint = point;
        }
    }

    void Gizmo::DrawCircle(const Vector3f &center, const Vector3f &forward, const Vector3f &right, u16 num_segments, Color color)
    {
        u16 sgem = num_segments;
        Vector3f lastPoint = center + right * std::cosf(0) + forward * std::sinf(0);
        for (int i = 1; i <= sgem; i++)
        {
            float theta = (float) i / sgem * kPi * 2;
            Vector3f nextPoint = center + right * std::cos(theta) + forward * std::sin(theta);
            DrawLine(lastPoint, nextPoint, color);
            lastPoint = nextPoint;
        }
    }
    void Gizmo::DrawLine(const Vector2f &from, const Vector2f &to, Color color)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        if (s_pInstance->_screen_vertex_num + 2 >= kMaxVertexNum)
        {
            LOG_WARNING("Gizmo vertex buffer is full, some lines may not be drawn. Please increase the size of the vertex buffer.")
            return;
        }
        s_pInstance->_screen_pos[s_pInstance->_screen_vertex_num] = Vector3f{from, -48.5f};//default camera pos at z is -50,near is 1
        s_pInstance->_screen_pos[s_pInstance->_screen_vertex_num + 1] = Vector3f{to, -48.5f};
        s_pInstance->_screen_color[s_pInstance->_screen_vertex_num] = color * s_color.a;
        s_pInstance->_screen_color[s_pInstance->_screen_vertex_num + 1] = color * s_color.a;
        s_pInstance->_screen_vertex_num += 2;
    }
    void Gizmo::DrawRect(const Vector2f &top_left, const Vector2f &bottom_right, Color color)
    {
        if (Gizmo::s_color.a < 0.1f) return;
        Vector2f top_right = {bottom_right.x, top_left.y};
        Vector2f bottom_left = {top_left.x, bottom_right.y};
        DrawLine(top_left, top_right, color);
        DrawLine(top_right, bottom_right, color);
        DrawLine(bottom_right, bottom_left, color);
        DrawLine(bottom_left, top_left, color);
    }
    void Gizmo::DrawMesh(Mesh *mesh, const Matrix4x4f &matrix, Material *mat)
    {
        s_pInstance->_mesh_renderers.emplace_back(mesh, mat,matrix);
    }

    void Gizmo::DrawMeshInstanced(Mesh *mesh, const Vector<Matrix4x4f> &matrices, Material *mat)
    {
        if (mesh == nullptr || mat == nullptr || matrices.empty())
            return;
        s_pInstance->_instanced_mesh_renderers.push_back({mesh, mat, matrices});
    }

    void Gizmo::DrawPreviewMesh(Mesh *mesh, const Matrix4x4f &matrix, Material *mat)
    {
        if (mesh == nullptr || mat == nullptr)
            return;
        s_pInstance->_preview_mesh_renderer = {mesh, mat, matrix};
        s_pInstance->_has_preview_mesh_renderer = true;
    }

    void Gizmo::DrawTexture(const Rect &rect, Texture *tex)
    {
        if (s_pInstance->_tex_screen_item_num >= kMaxDrawTextureNum)
        {
            LOG_WARNING("[Gizmo] screen texture draw list is full, texture draw is skipped");
            return;
        }
        s_pInstance->_draw_tex_items[s_pInstance->_tex_screen_item_num++] = {rect, tex};
    }

    void Gizmo::DrawText(const String &text, Vector2f pos, f32 font_size, Color color)
    {
        s_pInstance->_text_renderer->DrawText(text, pos, font_size, Vector2f::kOne, color);
    }

    void Gizmo::Submit(CommandBuffer *cmd, const RenderPassContext *data)
    {
        //auto line_pso = GraphicsPipelineStateMgr::Get().GetLineGizmoPSO();
        //line_pso->BindImpl(cmd);
        //u8 camera_buf_slot = line_pso->NameToSlot(RenderConstants::kCBufNamePerCamera);
        //line_pso->SetPipelineResource(cmd, data._view._p_per_camera_cbuf, EBindResDescType::kConstBuffer, camera_buf_slot);
        if (s_pInstance->_world_vertex_num > kMaxVertexNum)
        {
            LOG_WARNING("[Gizmo] vertex num > KMaxDynamicVertexNum {},draw nothing", kMaxVertexNum);
            s_pInstance->_world_vertex_num = 0;
            return;
        }

        auto &geometry = s_pInstance->AcquireGeometryBuffers(data->_frame._frame_index);

        if (s_pInstance->_world_vertex_num > 0)
        {
            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera,data->_view._p_per_camera_cbuf);
            auto cur_time = std::chrono::system_clock::now();
            s_geometry_draw_list.erase(std::remove_if(s_geometry_draw_list.begin(), s_geometry_draw_list.end(),
                                                      [&](const auto &it) -> bool
                                                      {
                                                          return cur_time - std::get<2>(it) > std::get<1>(it);
                                                      }),
                                       s_geometry_draw_list.end());
            for (auto &it: s_geometry_draw_list)
            {
                auto &f = std::get<0>(it);
                f();
            }
            geometry._world_vbuf->SetData((u8 *) s_pInstance->_world_pos.data(), s_pInstance->_world_vertex_num * sizeof(Vector3f), 0u, 0);
            geometry._world_vbuf->SetData((u8 *) s_pInstance->_world_color.data(), s_pInstance->_world_vertex_num * sizeof(Color), 1u, 0);
            cmd->DrawInstanced(geometry._world_vbuf.get(), nullptr, s_pInstance->_line_drawer.get(), 0, 1);
            s_pInstance->_world_vertex_num = 0u;
        }
        auto submit_mesh = [&](const MeshRendererNode &r)
        {
            CBufferPerSceneData preview_scene_data{};
            preview_scene_data._DirectionalLights[0]._LightDir = Normalize(Vector3f(-0.45f, -1.0f, -0.65f));
            preview_scene_data._DirectionalLights[0]._LightColor = Vector3f(1.0f, 1.0f, 1.0f);
            preview_scene_data._DirectionalLights[0]._shadowmap_index = -1;
            preview_scene_data._ActiveLightCount.x = 1.0f;
            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerScene, &preview_scene_data, sizeof(preview_scene_data));
            cmd->SetGlobalTexture("_OcclusionTex", Texture::s_p_default_white);
            for (u16 i = 0; i < r._mesh->SubmeshCount(); ++i)
            {
                cmd->DrawMesh(r._mesh, r._material, r._matrix, i);
            }
        };
        auto submit_instanced_mesh = [&](const InstancedMeshRendererNode &r, u32 buffer_index)
        {
            if (r._matrices.empty())
                return;
            if (buffer_index >= s_pInstance->_instanced_mesh_buffers.size() ||
                s_pInstance->_instanced_mesh_buffers[buffer_index] == nullptr ||
                s_pInstance->_instanced_mesh_buffers[buffer_index]->GetSize() <
                    r._matrices.size() * sizeof(Matrix4x4f))
            {
                BufferDesc desc;
                desc._target = EGPUBufferTarget::kStructured;
                desc._element_num = static_cast<u32>(r._matrices.size());
                desc._element_size = sizeof(Matrix4x4f);
                desc._size = desc._element_num * desc._element_size;
                desc._is_random_write = false;
                desc._is_create_uav = false;
                if (buffer_index >= s_pInstance->_instanced_mesh_buffers.size())
                    s_pInstance->_instanced_mesh_buffers.resize(buffer_index + 1u);
                s_pInstance->_instanced_mesh_buffers[buffer_index] = GPUBuffer::Create(
                    desc, std::format("GizmoInstanceBuffer{}", buffer_index));
            }

            GPUBuffer *instance_buffer = s_pInstance->_instanced_mesh_buffers[buffer_index].get();
            instance_buffer->SetData(r._matrices);

            CBufferPerSceneData preview_scene_data{};
            preview_scene_data._DirectionalLights[0]._LightDir = Normalize(Vector3f(-0.45f, -1.0f, -0.65f));
            preview_scene_data._DirectionalLights[0]._LightColor = Vector3f(1.0f, 1.0f, 1.0f);
            preview_scene_data._DirectionalLights[0]._shadowmap_index = -1;
            preview_scene_data._ActiveLightCount.x = 1.0f;
            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerScene, &preview_scene_data, sizeof(preview_scene_data));
            cmd->SetGlobalTexture("_OcclusionTex", Texture::s_p_default_white);
            cmd->SetGlobalBuffer("_ProbeInstanceData", instance_buffer);
            for (u16 i = 0; i < r._mesh->SubmeshCount(); ++i)
            {
                cmd->DrawMesh(r._mesh, r._material, static_cast<ConstantBuffer *>(nullptr), i, 0u,
                              static_cast<u32>(r._matrices.size()));
            }
        };
        for (auto &r: s_pInstance->_mesh_renderers)
        {
            submit_mesh(r);
        }
        u32 instanced_mesh_index = 0u;
        for (const auto &r : s_pInstance->_instanced_mesh_renderers)
        {
            submit_instanced_mesh(r, instanced_mesh_index++);
        }
        if (s_pInstance->_has_preview_mesh_renderer)
        {
            const auto &r = s_pInstance->_preview_mesh_renderer;
            auto *vertex_buffer = r._mesh->GetVertexBuffer().get();
            auto *index_buffer = r._mesh->SubmeshCount() > 0u ? r._mesh->GetIndexBuffer().get() : nullptr;
            LOG_INFO("[Gizmo] Submit preview mesh={} submeshes={} vb={} vb_ready={} vb_handle=({}, {}) ib={} ib_ready={} ib_handle=({}, {})",
                     r._mesh->Name(), r._mesh->SubmeshCount(), reinterpret_cast<std::uintptr_t>(vertex_buffer), vertex_buffer->IsReady(),
                     vertex_buffer->Handle()._index, vertex_buffer->Handle()._generation, reinterpret_cast<std::uintptr_t>(index_buffer),
                     index_buffer != nullptr && index_buffer->IsReady(),
                     index_buffer != nullptr ? index_buffer->Handle()._index : kInvalidGpuHandleIndex,
                     index_buffer != nullptr ? index_buffer->Handle()._generation : 0u);
            submit_mesh(r);
            s_pInstance->_has_preview_mesh_renderer = false;
        }
        s_pInstance->_mesh_renderers.clear();
        s_pInstance->_instanced_mesh_renderers.clear();
        if (s_pInstance->_screen_vertex_num > 0)
        {
            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &s_screen_camera_cb, sizeof(CBufferPerCameraData));
            geometry._screen_vbuf->SetData((u8 *) s_pInstance->_screen_pos.data(), s_pInstance->_screen_vertex_num * sizeof(Vector3f), 0u, 0);
            geometry._screen_vbuf->SetData((u8 *) s_pInstance->_screen_color.data(), s_pInstance->_screen_vertex_num * sizeof(Color), 1u, 0);
            Matrix4x4f view, proj;
            f32 w = (f32) data->_view._width, h = (f32) data->_view._height;
            f32 half_width = w * 0.5f, half_height = h * 0.5f;
            BuildViewMatrixLookToLH(view, Vector3f(0.f, 0.f, -50.f), Vector3f::kForward, Vector3f::kUp);
            BuildOrthographicMatrix(proj, 0.0f, w, h,0.0f, 1.f, 200.f);
            s_screen_camera_cb._MatrixVP = view * proj;
            s_screen_camera_cb._MatrixVP_NoJitter = s_screen_camera_cb._MatrixVP;
            cmd->DrawInstanced(geometry._screen_vbuf.get(), nullptr, s_pInstance->_line_drawer.get(), 0, 1);
            s_pInstance->_screen_vertex_num = 0u;
        }
        if (s_pInstance->_tex_screen_item_num > 0)
        {
            for(u32 i = 0; i < s_pInstance->_tex_screen_item_num; ++i)
            {
                auto &item = s_pInstance->_draw_tex_items[i];
                static auto screen_pos_to_ndc = [](u16 x,u16 y,u16 vp_w,u16 vp_h)->Vector2f
                {
                    Vector2f ret;
                    ret.x = (f32)x / (f32)vp_w * 2.0f - 1.0f;
                    ret.y = 1.0f - (f32)y / (f32)vp_h * 2.0f;
                    return ret;
                };
                Vector2f lt = screen_pos_to_ndc(item._rect.left, item._rect.top, data->_view._width, data->_view._height);
                Vector2f rb = screen_pos_to_ndc(item._rect.left + item._rect.width, item._rect.top + item._rect.height, data->_view._width, data->_view._height);
                Vector2f rt = Vector2f{rb.x, lt.y};
                Vector2f lb = Vector2f{lt.x, rb.y};
                Vector2f buf[6];
                buf[0] = lt;
                buf[1] = rt;
                buf[2] = lb;
                buf[3] = rt;
                buf[4] = rb;
                buf[5] = lb;
                auto &texture_buffer = geometry._tex_screen_vbufs[i];
                if (!texture_buffer)
                {
                    texture_buffer = VertexBuffer::Create({{EVertexSemantic::kPosition, EShaderDateType::kFloat2, 0}},
                        std::format("{}_Texture_{}", geometry._screen_vbuf->Name(), i));
                    texture_buffer->EnableBindlessSRV(false);
                    texture_buffer->SetStream(nullptr, sizeof(buf), 0u, true);
                    GraphicsContext::Get().CreateResourceSync(texture_buffer.get());
                }
                texture_buffer->SetData((u8 *) buf, sizeof(buf), 0u, 0);
                s_pInstance->_line_drawer->SetTexture("_MainTex",item._tex);
                cmd->DrawInstanced(texture_buffer.get(), nullptr, s_pInstance->_line_drawer.get(), 1, 1);
            }
        }
        if (s_pInstance->_text_renderer != nullptr)
        {
            Render::CBufferPerCameraData cb_per_cam;
            Matrix4x4f view, proj;
            f32 w = (f32) data->_view._width, h = (f32) data->_view._height;
            BuildViewMatrixLookToLH(view, Vector3f(0.f, 0.f, -50.f), Vector3f::kForward, Vector3f::kUp);
            BuildOrthographicMatrix(proj, 0.0f, w, 0.0f, h, 1.f, 200.f);
            cb_per_cam._MatrixVP = view * proj;
            cb_per_cam._MatrixVP_NoJitter = cb_per_cam._MatrixVP;
            cb_per_cam._ScreenParams = Vector4f(1.0f / w, 1.0f / h, w, h);
            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &cb_per_cam, sizeof(CBufferPerCameraData));
            s_pInstance->_text_renderer->Render(cmd);
        }
    }
    //当GizmoPass未激活时，实际可能还会有数据在填充，所以将顶点偏移置空。一定要调用
    //当激活时，实际就不用调用
    void Gizmo::EndFrame()
    {
        s_pInstance->_has_preview_mesh_renderer = false;
        for(u32 i = 0; i < s_pInstance->_tex_screen_item_num; ++i)
        {
            s_pInstance->_draw_tex_items[i]._tex = nullptr;
        }
        s_pInstance->_tex_screen_item_num = 0u;
    }
}// namespace Ailu
