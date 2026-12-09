#pragma once
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Geometry.h"
#include "Vfx/VfxTypes.h"
#include <span>

namespace Ailu
{
    class VfxInstance;
}
namespace Ailu::Render
{
    class FrameAllocator;
    class Material;
    class Mesh;
    class Texture2D;
    inline constexpr f32 kVfxStretchSeconds = 1.0f;
    inline constexpr f32 kVfxMaxStretchExtension = 100.0f;
    struct VfxRenderParticle
    {
        Vector3f _position;
        f32 _rotation = 0.0f;
        Vector3f _velocity;
        f32 _normalized_age = 0.0f;
        Vector2f _size;
        Vector4f _color;
        u64 _stable_id = 0u;
    };
    struct VfxCpuEmitterPacket
    {
        Guid _emitter_id;
        u64 _entity_identity = 0u;
        u64 _tick = 0u;
        f64 _elapsed = 0.0;
        Vector<VfxRenderParticle> _particles;
        Vector<VfxRendererDesc> _renderers;
        // Owner-thread resolved versions, aligned with renderer indices; never resolve/load on a render worker.
        Vector<Ref<const Material>> _material_snapshots;
        Vector<Ref<const Texture2D>> _texture_snapshots;
        Vector<Ref<const Mesh>> _mesh_snapshots;
        Vector<Vector<VfxTrailPoint>> _trail_points;
        AABB _bounds = AABB::Infinity();
    };
    struct VfxCpuRenderSnapshot
    {
        // Stable composition-node identity assigned by the owner; root=0, owned children>=1.
        u64 _instance_serial = 0u;
        Vector<VfxCpuEmitterPacket> _emitters;
        u64 _invalid_particles = 0u;
    };
    struct VfxRenderDrawSource
    {
        u64 _instance_serial = 0u;
        u64 _entity_identity = 0u;
        Guid _emitter_id = Guid::EmptyGuid();
        Guid _renderer_id = Guid::EmptyGuid();
        u32 _particle_count = 0u;
        u32 _trail_points = 0u;
    };
    // CPU-owned output boundary. No simulator container/pointer is exposed to the renderer.
    // The owner may finish resource binding before publishing this value as Ref<const VfxCpuRenderSnapshot>.
    AILU_API Ref<VfxCpuRenderSnapshot> BuildVfxRenderSnapshot(const VfxInstance &instance, const VfxEffectDesc &description, u64 entity_identity);
    struct VfxTrailGeometry
    {
        std::span<Vector3f> _positions;
        std::span<Vector2f> _uvs;
        std::span<Vector4f> _colors;
        std::span<f32> _normalized_ages;
        std::span<u32> _indices;
        u32 _point_count = 0u;
        u32 _invalid_points = 0u;
        u32 _degenerate_segments = 0u;
    };
    // CPU-only geometry extraction. Values borrow allocator storage until Reset; buffer upload must copy them before that boundary.
    // view_forward points from camera into the scene; perspective facing uses view_position-to-point instead.
    AILU_API bool BuildVfxTrailGeometry(std::span<const VfxTrailPoint> points, const VfxTrailDesc &description, f64 elapsed,
                                       const Vector3f &view_position, const Vector3f &view_forward, bool perspective,
                                       FrameAllocator &allocator, VfxTrailGeometry &geometry);
    struct VfxGpuInstance
    {
        Vector4f _position_rotation;
        Vector4f _velocity_age;
        Vector4f _size_stretch;
        Vector4f _color;
    };
    static_assert(sizeof(VfxGpuInstance) == 64u);
}// namespace Ailu::Render
