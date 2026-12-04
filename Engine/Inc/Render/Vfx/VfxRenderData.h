#pragma once
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Geometry.h"
#include "Vfx/VfxTypes.h"

namespace Ailu
{
    class VfxInstance;
}
namespace Ailu::Render
{
    class Material;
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
        AABB _bounds = AABB::Infinity();
    };
    struct VfxCpuRenderSnapshot
    {
        Vector<VfxCpuEmitterPacket> _emitters;
        u64 _invalid_particles = 0u;
    };
    // CPU-owned output boundary. No simulator container/pointer is exposed to the renderer.
    // The owner may finish resource binding before publishing this value as Ref<const VfxCpuRenderSnapshot>.
    AILU_API Ref<VfxCpuRenderSnapshot> BuildVfxRenderSnapshot(const VfxInstance &instance, const VfxEffectDesc &description, u64 entity_identity);
    struct VfxGpuInstance
    {
        Vector4f _position_rotation;
        Vector4f _velocity_age;
        Vector4f _size_stretch;
        Vector4f _color;
    };
    static_assert(sizeof(VfxGpuInstance) == 64u);
}// namespace Ailu::Render
