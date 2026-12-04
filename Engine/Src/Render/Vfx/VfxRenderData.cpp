#include "Render/Vfx/VfxRenderData.h"
#include "Vfx/VfxSimulator.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace Ailu::Render
{
    Ref<VfxCpuRenderSnapshot> BuildVfxRenderSnapshot(const VfxInstance &instance, const VfxEffectDesc &description, u64 entity_identity)
    {
        auto snapshot = MakeRef<VfxCpuRenderSnapshot>();
        if (!instance.IsValid()) return snapshot;
        snapshot->_emitters.reserve(description._emitters.size());
        std::map<Guid, size_t> emitter_indices;
        for (const auto &emitter: description._emitters)
        {
            if (!emitter._enabled) continue;
            VfxCpuEmitterPacket packet;
            packet._emitter_id = emitter._id;
            packet._entity_identity = entity_identity;
            packet._tick = instance.Diagnostics()._tick;
            packet._elapsed = instance.SimulationTime();
            packet._renderers = emitter._renderers;
            packet._material_snapshots.resize(packet._renderers.size());
            packet._texture_snapshots.resize(packet._renderers.size());
            packet._particles.reserve(instance.Diagnostics()._alive < emitter._capacity ? instance.Diagnostics()._alive : emitter._capacity);
            emitter_indices.emplace(emitter._id, snapshot->_emitters.size());
            snapshot->_emitters.push_back(std::move(packet));
        }
        Vector<VfxParticleSample> samples;
        instance.CopySamples(samples, true);
        for (const auto &sample: samples)
        {
            const auto found = emitter_indices.find(sample._emitter_id);
            if (found == emitter_indices.end()) continue;
            const f32 values[] = {sample._position.x, sample._position.y, sample._position.z, sample._rotation, sample._velocity.x,
                                  sample._velocity.y, sample._velocity.z, sample._size.x,     sample._size.y,   sample._color.x,
                                  sample._color.y,    sample._color.z,    sample._color.w,    sample._age,      sample._lifetime};
            if (std::any_of(std::begin(values), std::end(values), [](f32 value) { return !std::isfinite(value); }) || sample._lifetime <= 0.0f)
            {
                ++snapshot->_invalid_particles;
                continue;
            }
            auto &packet = snapshot->_emitters[found->second];
            VfxRenderParticle particle;
            particle._position = sample._position;
            particle._rotation = sample._rotation;
            particle._velocity = sample._velocity;
            particle._normalized_age = std::clamp(sample._age / sample._lifetime, 0.0f, 1.0f);
            particle._size = sample._size;
            particle._color = sample._color;
            particle._stable_id = sample._stable_id;
            packet._particles.push_back(particle);
            f64 extension = 0.0;
            if (std::any_of(packet._renderers.begin(), packet._renderers.end(),
                            [](const auto &renderer) { return renderer._type == EVfxRendererType::kStretchedBillboard; }))
                extension = std::min<f64>(std::hypot(static_cast<f64>(sample._velocity.x), sample._velocity.y, sample._velocity.z) * kVfxStretchSeconds,
                                          kVfxMaxStretchExtension);
            const f32 radius = static_cast<f32>(0.5 * std::hypot(static_cast<f64>(sample._size.x), static_cast<f64>(sample._size.y) + extension));
            AABB::Encapsulate(packet._bounds, sample._position - Vector3f(radius));
            AABB::Encapsulate(packet._bounds, sample._position + Vector3f(radius));
        }
        return snapshot;
    }
}// namespace Ailu::Render
