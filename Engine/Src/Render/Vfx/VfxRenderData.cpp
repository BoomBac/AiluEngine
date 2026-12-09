#include "Render/Vfx/VfxRenderData.h"
#include "Vfx/VfxSimulator.h"
#include "Render/FrameAllocator.h"
#include <limits>
#include <algorithm>
#include <cmath>
#include <map>

namespace Ailu::Render
{
    namespace
    {
        bool FiniteTrailVector(const Vector3f &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        Vector3f TrailDirection(const Vector3f &from, const Vector3f &to, const Vector3f &fallback)
        {
            const f64 x = static_cast<f64>(to.x) - from.x;
            const f64 y = static_cast<f64>(to.y) - from.y;
            const f64 z = static_cast<f64>(to.z) - from.z;
            const f64 length = std::hypot(x, y, z);
            if (!std::isfinite(length) || length <= 1.0e-8)
                return fallback;
            return Vector3f(static_cast<f32>(x / length), static_cast<f32>(y / length), static_cast<f32>(z / length));
        }

        Vector3f TrailCross(const Vector3f &a, const Vector3f &b)
        {
            return Vector3f(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
        }

        f32 TrailDot(const Vector3f &a, const Vector3f &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    }

    bool BuildVfxTrailGeometry(std::span<const VfxTrailPoint> points, const VfxTrailDesc &description, f64 elapsed,
                               const Vector3f &view_position, const Vector3f &view_forward, bool perspective,
                               FrameAllocator &allocator, VfxTrailGeometry &geometry)
    {
        geometry = {};
        if (points.size() > 65536u || !std::isfinite(elapsed) || !FiniteTrailVector(view_position) || !FiniteTrailVector(view_forward) ||
            !std::isfinite(description._point_lifetime) || description._point_lifetime <= 0.0f ||
            !std::isfinite(description._width) || description._width < 0.0f || !std::isfinite(description._uv_distance) || description._uv_distance <= 0.0f)
            return false;
        if (points.empty())
            return true;
        auto *retained = allocator.Allocate<VfxTrailPoint>(points.size());
        if (retained == nullptr)
            return false;
        u32 count = 0u;
        bool segment_break = true;
        for (const auto &point: points)
        {
            if (!FiniteTrailVector(point._position) || !std::isfinite(point._time) || !std::isfinite(point._distance) || point._distance < 0.0 ||
                (count > 0u && point._distance < retained[count - 1u]._distance))
            {
                ++geometry._invalid_points;
                segment_break = true;
                continue;
            }
            if (elapsed - point._time > description._point_lifetime)
            {
                segment_break = true;
                continue;
            }
            if (count > 0u && !segment_break && !point._break_before &&
                TrailDirection(retained[count - 1u]._position, point._position, Vector3f(0.0f)) == Vector3f(0.0f))
            {
                ++geometry._degenerate_segments;
                continue;
            }
            retained[count] = point;
            retained[count]._break_before = segment_break || point._break_before || count == 0u;
            segment_break = false;
            ++count;
        }
        geometry._point_count = count;
        if (count < 2u)
            return true;
        const u32 vertex_count = count * 2u;
        auto *positions = allocator.Allocate<Vector3f>(vertex_count);
        auto *uvs = allocator.Allocate<Vector2f>(vertex_count);
        auto *colors = allocator.Allocate<Vector4f>(vertex_count);
        auto *ages = allocator.Allocate<f32>(vertex_count);
        auto *indices = allocator.Allocate<u32>((count - 1u) * 6u);
        if (positions == nullptr || uvs == nullptr || colors == nullptr || ages == nullptr || indices == nullptr)
            return false;
        const f64 retained_length = retained[count - 1u]._distance - retained[0]._distance;
        const Vector3f forward = TrailDirection(Vector3f(0.0f), view_forward, Vector3f(0.0f, 0.0f, 1.0f));
        Vector3f previous_side(0.0f);
        u32 index_count = 0u;
        for (u32 index = 0u; index < count; ++index)
        {
            const bool has_previous = index > 0u && !retained[index]._break_before;
            const bool has_next = index + 1u < count && !retained[index + 1u]._break_before;
            const auto &point = retained[index];
            const Vector3f next_direction = has_next ? TrailDirection(point._position, retained[index + 1u]._position, Vector3f(0.0f, 1.0f, 0.0f)) :
                                           has_previous ? TrailDirection(retained[index - 1u]._position, point._position, Vector3f(0.0f, 1.0f, 0.0f)) :
                                                          Vector3f(0.0f, 1.0f, 0.0f);
            const Vector3f tangent = has_previous && has_next ?
                    TrailDirection(retained[index - 1u]._position, retained[index + 1u]._position, next_direction) : next_direction;
            const Vector3f view_direction = perspective ? TrailDirection(view_position, point._position, forward) : forward;
            Vector3f side = TrailCross(view_direction, tangent);
            if (std::hypot(side.x, side.y, side.z) <= 1.0e-6)
            {
                side = previous_side - tangent * TrailDot(previous_side, tangent);
                if (!has_previous || std::hypot(side.x, side.y, side.z) <= 1.0e-6)
                {
                    const Vector3f reference = std::abs(tangent.x) <= std::abs(tangent.y) && std::abs(tangent.x) <= std::abs(tangent.z) ?
                            Vector3f(1.0f, 0.0f, 0.0f) : std::abs(tangent.y) <= std::abs(tangent.z) ?
                            Vector3f(0.0f, 1.0f, 0.0f) : Vector3f(0.0f, 0.0f, 1.0f);
                    side = TrailCross(reference, tangent);
                }
            }
            side = TrailDirection(Vector3f(0.0f), side, Vector3f(1.0f, 0.0f, 0.0f));
            if (has_previous && TrailDot(previous_side, side) < 0.0f)
                side = -side;
            previous_side = side;
            const f32 length_time = retained_length > 1.0e-8 ?
                    static_cast<f32>(std::clamp((point._distance - retained[0]._distance) / retained_length, 0.0, 1.0)) : 0.0f;
            const f32 age = static_cast<f32>(std::clamp((elapsed - point._time) / description._point_lifetime, 0.0, 1.0));
            const f32 width = std::max(0.0f, EvaluateVfxCurve(description._width_over_length, length_time)) * description._width;
            const Vector4f color = EvaluateVfxGradient(description._color_over_age, age);
            const f64 distance_uv = point._distance / description._uv_distance;
            if (!std::isfinite(width) || !std::isfinite(distance_uv) || std::abs(distance_uv) > std::numeric_limits<f32>::max())
                return false;
            positions[index * 2u] = point._position - side * (0.5f * width);
            positions[index * 2u + 1u] = point._position + side * (0.5f * width);
            if (!FiniteTrailVector(positions[index * 2u]) || !FiniteTrailVector(positions[index * 2u + 1u]) ||
                !std::isfinite(color.x) || !std::isfinite(color.y) || !std::isfinite(color.z) || !std::isfinite(color.w))
                return false;
            uvs[index * 2u] = Vector2f(static_cast<f32>(distance_uv), 0.0f);
            uvs[index * 2u + 1u] = Vector2f(static_cast<f32>(distance_uv), 1.0f);
            colors[index * 2u] = colors[index * 2u + 1u] = color;
            ages[index * 2u] = ages[index * 2u + 1u] = age;
            if (has_previous)
            {
                const u32 left = (index - 1u) * 2u;
                const u32 right = index * 2u;
                indices[index_count++] = left;
                indices[index_count++] = left + 1u;
                indices[index_count++] = right + 1u;
                indices[index_count++] = left;
                indices[index_count++] = right + 1u;
                indices[index_count++] = right;
            }
        }
        geometry._positions = {positions, vertex_count};
        geometry._uvs = {uvs, vertex_count};
        geometry._colors = {colors, vertex_count};
        geometry._normalized_ages = {ages, vertex_count};
        geometry._indices = {indices, index_count};
        return true;
    }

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
            for (auto &renderer: packet._renderers)
                instance.ApplyRendererParameters(emitter._id, renderer);
            packet._material_snapshots.resize(packet._renderers.size());
            packet._texture_snapshots.resize(packet._renderers.size());
            packet._mesh_snapshots.resize(packet._renderers.size());
            packet._trail_points.resize(packet._renderers.size());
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
        Vector<VfxTrailSample> trails;
        instance.CopyTrailSamples(trails);
        for (auto &trail: trails)
        {
            const auto found = emitter_indices.find(trail._emitter_id);
            if (found == emitter_indices.end())
                continue;
            auto &packet = snapshot->_emitters[found->second];
            const auto renderer = std::find_if(packet._renderers.begin(), packet._renderers.end(),
                                               [&](const VfxRendererDesc &value) { return value._id == trail._renderer_id; });
            if (renderer == packet._renderers.end() || renderer->_type != EVfxRendererType::kTrail)
                continue;
            const auto renderer_index = static_cast<size_t>(std::distance(packet._renderers.begin(), renderer));
            packet._trail_points[renderer_index] = std::move(trail._points);
            f32 max_width = 0.0f;
            for (const auto &key: renderer->_trail._width_over_length._keys)
                max_width = std::max(max_width, key._value);
            const f32 radius = 0.5f * renderer->_trail._width * max_width;
            for (const auto &point: packet._trail_points[renderer_index])
            {
                if (!std::isfinite(point._position.x) || !std::isfinite(point._position.y) || !std::isfinite(point._position.z))
                    continue;
                AABB::Encapsulate(packet._bounds, point._position - Vector3f(radius));
                AABB::Encapsulate(packet._bounds, point._position + Vector3f(radius));
            }
        }
        return snapshot;
    }
}// namespace Ailu::Render
