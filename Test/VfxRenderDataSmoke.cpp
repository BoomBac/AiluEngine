#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Render/Vfx/VfxRenderData.h"
#include "Render/FrameAllocator.h"
#include <limits>
#include "Vfx/VfxSimulator.h"
#include <cmath>
#include <cstdio>
#include <set>
#include <stdexcept>
using namespace Ailu;
namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    void TestMultipleOutputPackets()
    {
        auto description = MakeRef<VfxEffectDesc>();
        auto &emitter = description->_emitters.front();
        emitter._emission._bursts = {{0.0f, 8u}};
        emitter._initialize._lifetime = {1.0f, 1.0f};
        emitter._initialize._speed = {1.0f, 1.0f};
        VfxRendererDesc mesh;
        mesh._type = EVfxRendererType::kMesh;
        mesh._mesh_guid = Guid("d5d415bf-e429-4690-93be-bcfcad000001");
        mesh._mesh_submesh = 2u;
        mesh._mesh_scale = Vector3f(0.5f, 2.0f, 3.0f);
        mesh._mesh_rotation_degrees = Vector3f(15.0f, 30.0f, 45.0f);
        mesh._mesh_alignment = EVfxMeshAlignment::kVelocity;
        emitter._renderers.push_back(mesh);
        VfxInstance instance(description);
        Require(instance.Play() && instance.Advance(1.0f / 60.0f), "multiple output packet fixture starts");
        const u64 tick = instance.Diagnostics()._tick;
        const u64 spawned = instance.Diagnostics()._spawned;
        VfxEffectDesc render_description = *description;
        const Ref<const Render::VfxCpuRenderSnapshot> first = Render::BuildVfxRenderSnapshot(instance, render_description, 0x200000003ull);
        const Ref<const Render::VfxCpuRenderSnapshot> second_view = Render::BuildVfxRenderSnapshot(instance, render_description, 0x200000003ull);
        Require(instance.Diagnostics()._tick == tick && instance.Diagnostics()._spawned == spawned && instance.Diagnostics()._alive == 8u,
                "building two view packets must not advance simulation or duplicate births");
        Require(first->_emitters.size() == 1u && first->_emitters.front()._renderers.size() == 2u &&
                        first->_emitters.front()._particles.size() == 8u && second_view->_emitters.front()._particles.size() == 8u,
                "one emitter packet owns eight particles shared by two outputs, rather than sixteen simulation records");
        const auto &packet = first->_emitters.front();
        const auto &renderer = packet._renderers[1];
        Require(renderer._type == EVfxRendererType::kMesh && renderer._mesh_guid == mesh._mesh_guid && renderer._mesh_submesh == 2u &&
                        renderer._mesh_scale.y == 2.0f && renderer._mesh_rotation_degrees.z == 45.0f &&
                        renderer._mesh_alignment == EVfxMeshAlignment::kVelocity,
                "mesh output configuration must cross the immutable packet boundary");
        Require(packet._material_snapshots.size() == 2u && packet._texture_snapshots.size() == 2u,
                "resource slots remain aligned with renderer indices");
        render_description._emitters.front()._renderers.clear();
        Require(packet._renderers.size() == 2u, "packet must own renderer descriptions independently from the construction input");
        const f32 first_age = packet._particles.front()._normalized_age;
        const f32 first_position = packet._particles.front()._position.y;
        Require(instance.Advance(1.0f / 60.0f), "multiple output source advances independently of old packets");
        const auto later = Render::BuildVfxRenderSnapshot(instance, *description, packet._entity_identity);
        Require(later->_emitters.front()._tick == tick + 1u && later->_emitters.front()._particles.front()._normalized_age > first_age,
                "new packet observes the next simulation tick");
        instance.StopAndClear();
        Require(packet._tick == tick && packet._particles.size() == 8u && packet._particles.front()._normalized_age == first_age &&
                        packet._particles.front()._position.y == first_position && second_view->_emitters.front()._particles.size() == 8u,
                "both view packet values survive later simulation and StopClear without borrowed particle pointers");
    }

    bool TrailNear(f32 a, f32 b) { return std::isfinite(a) && std::abs(a - b) < 0.0001f; }
    f32 TrailWidth(const Render::VfxTrailGeometry &geometry, u32 point)
    {
        const auto difference = geometry._positions[point * 2u] - geometry._positions[point * 2u + 1u];
        return static_cast<f32>(std::hypot(difference.x, difference.y, difference.z));
    }
    void RequireFiniteTrail(const Render::VfxTrailGeometry &geometry)
    {
        Require(geometry._positions.size() == geometry._uvs.size() && geometry._positions.size() == geometry._colors.size() &&
                        geometry._positions.size() == geometry._normalized_ages.size(), "trail stream lengths agree");
        for (u32 index = 0u; index < geometry._positions.size(); ++index)
        {
            const auto &position = geometry._positions[index];
            const auto &color = geometry._colors[index];
            Require(std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) &&
                            std::isfinite(color.x) && std::isfinite(color.y) && std::isfinite(color.z) && std::isfinite(color.w) &&
                            std::isfinite(geometry._uvs[index].x) && std::isfinite(geometry._uvs[index].y) &&
                            geometry._normalized_ages[index] >= 0.0f && geometry._normalized_ages[index] <= 1.0f,
                    "trail geometry contains only finite streams and bounded ages");
        }
        for (const u32 index: geometry._indices)
            Require(index < geometry._positions.size(), "trail indices stay within owned geometry");
    }
    void TestTrailGeometry()
    {
        Render::FrameAllocator allocator;
        VfxTrailDesc description;
        description._width = 0.2f;
        description._uv_distance = 0.5f;
        description._width_over_length._keys = {{0.0f, 0.5f}, {1.0f, 2.0f}};
        description._color_over_age._keys = {{0.0f, Vector4f(1.0f, 0.0f, 0.0f, 1.0f)}, {1.0f, Vector4f(0.0f, 0.0f, 1.0f, 0.0f)}};
        Vector<VfxTrailPoint> points = {{{0.0f, 0.0f, 2.0f}, 0.0, 10.0, false},
                                       {{0.0f, 1.0f, 2.0f}, 0.25, 11.0, false}, {{0.0f, 2.0f, 2.0f}, 0.5, 12.0, false}};
        Render::VfxTrailGeometry geometry;
        Require(Render::BuildVfxTrailGeometry(points, description, 0.5, Vector3f(0.0f), Vector3f(0.0f, 0.0f, 1.0f), false, allocator, geometry),
                "pure CPU frame allocator builds straight ribbon without GPU initialization");
        Require(geometry._point_count == 3u && geometry._positions.size() == 6u && geometry._indices.size() == 12u,
                "three centerline points generate six vertices and exactly two quads");
        RequireFiniteTrail(geometry);
        Require(TrailNear(TrailWidth(geometry, 0u), 0.1f) && TrailNear(TrailWidth(geometry, 1u), 0.25f) &&
                        TrailNear(TrailWidth(geometry, 2u), 0.4f), "width curve follows retained arclength rather than point age");
        Require(TrailNear(geometry._colors[0].x, 0.5f) && TrailNear(geometry._colors[0].z, 0.5f) && TrailNear(geometry._colors[0].w, 0.5f) &&
                        TrailNear(geometry._colors[4].x, 1.0f) && TrailNear(geometry._colors[4].w, 1.0f),
                "gradient independently follows normalized simulation age");
        Require(TrailNear(geometry._uvs[0].x, 20.0f) && TrailNear(geometry._uvs[2].x, 22.0f) && TrailNear(geometry._uvs[4].x, 24.0f) &&
                        geometry._uvs[0].y == 0.0f && geometry._uvs[1].y == 1.0f, "UV uses absolute world distance and stable cross-width coordinates");
        const auto a = geometry._positions[geometry._indices[1]] - geometry._positions[geometry._indices[0]];
        const auto b = geometry._positions[geometry._indices[2]] - geometry._positions[geometry._indices[0]];
        Require(a.x * b.y - a.y * b.x < 0.0f, "quad winding faces the camera for forward +Z and tangent +Y");
        const auto first_uv = geometry._uvs[2].x;
        Render::VfxTrailGeometry cropped;
        Require(Render::BuildVfxTrailGeometry(std::span<const VfxTrailPoint>(points).subspan(1u), description, 0.5, Vector3f(0.0f),
                                             Vector3f(0.0f, 0.0f, 1.0f), false, allocator, cropped) && cropped._uvs[0].x == first_uv,
                "ring front eviction must preserve absolute texture phase");
        Render::VfxTrailGeometry second_view;
        Require(Render::BuildVfxTrailGeometry(points, description, 0.5, Vector3f(2.0f, 0.0f, 0.0f), Vector3f(0.0f, 0.0f, 1.0f),
                                             true, allocator, second_view), "second perspective view builds independent facing");
        RequireFiniteTrail(second_view);
        Require(second_view._positions.data() != geometry._positions.data() && second_view._positions[0] != geometry._positions[0] &&
                        geometry._uvs[2].x == first_uv && points[0]._distance == 10.0, "second View does not overwrite first geometry or centerline");
        for (const auto &forward: {Vector3f(0.0f, 1.0f, 0.0f), Vector3f(0.0f)})
        {
            Render::VfxTrailGeometry parallel;
            Require(Render::BuildVfxTrailGeometry(points, description, 0.5, Vector3f(0.0f), forward, false, allocator, parallel),
                    "parallel/zero camera basis has a stable alternate side");
            RequireFiniteTrail(parallel);
            Require(TrailNear(TrailWidth(parallel, 1u), 0.25f), "camera degeneracy preserves authored width");
        }
        Vector<VfxTrailPoint> broken = {{{0.0f, 0.0f, 2.0f}, 0.0, 0.0, false}, {{0.0f, 0.0f, 2.0f}, 0.1, 0.0, false},
                                       {{0.0f, 1.0f, 2.0f}, 0.2, 1.0, false},
                                       {{std::numeric_limits<f32>::quiet_NaN(), 2.0f, 2.0f}, 0.3, 2.0, false},
                                       {{0.0f, 3.0f, 2.0f}, 0.4, 3.0, false}, {{0.0f, 4.0f, 2.0f}, 0.5, 4.0, false}};
        Render::VfxTrailGeometry sanitized;
        Require(Render::BuildVfxTrailGeometry(broken, description, 0.5, Vector3f(0.0f), Vector3f(0.0f, 0.0f, 1.0f),
                                             false, allocator, sanitized), "duplicate and invalid-point path sanitizes into separate segments");
        RequireFiniteTrail(sanitized);
        Require(sanitized._point_count == 4u && sanitized._invalid_points == 1u && sanitized._degenerate_segments == 1u &&
                        sanitized._indices.size() == 12u, "duplicates add no quad and invalid point cannot bridge neighboring segments");
        for (size_t index = 6u; index < sanitized._indices.size(); ++index)
            Require(sanitized._indices[index] >= 4u, "second segment indices never connect to first segment");
        broken = {points[0], points[1], points[2], {{1.0f, 3.0f, 2.0f}, 0.5, 13.0, false}};
        broken[2]._break_before = true;
        Require(Render::BuildVfxTrailGeometry(broken, description, 0.5, Vector3f(0.0f), Vector3f(0.0f, 0.0f, 1.0f),
                                             false, allocator, sanitized) && sanitized._indices.size() == 12u,
                "explicit Teleport break has two separate quads rather than a giant connecting quad");
        description._uv_distance = std::numeric_limits<f32>::denorm_min();
        Require(!Render::BuildVfxTrailGeometry(points, description, 0.5, Vector3f(0.0f), Vector3f(0.0f, 0.0f, 1.0f),
                                              false, allocator, sanitized), "UV outside float representable range rejects explicitly");
        description._uv_distance = 1.0f;
        Require(Render::BuildVfxTrailGeometry(points, description, 2.0, Vector3f(0.0f), Vector3f(0.0f, 0.0f, 1.0f),
                                             false, allocator, sanitized) && sanitized._positions.empty() && sanitized._indices.empty(),
                "expired Trail contributes no geometry");
        Require(Render::BuildVfxTrailGeometry({}, description, 0.0, Vector3f(0.0f), Vector3f(0.0f), false, allocator, sanitized) &&
                        sanitized._point_count == 0u && sanitized._indices.empty(), "cleared empty Trail contributes no geometry");
    }
    void TestTrailPacketOwnership()
    {
        auto description = MakeRef<VfxEffectDesc>();
        auto &emitter = description->_emitters.front();
        emitter._space = EVfxSimulationSpace::kWorld;
        emitter._capacity = 1u;
        emitter._duration = 2.0f;
        emitter._emission._rate = 0.0f;
        VfxRendererDesc trail;
        trail._type = EVfxRendererType::kTrail;
        trail._trail._max_points = 8u;
        trail._trail._width = 0.2f;
        trail._trail._min_distance = 0.0f;
        emitter._renderers.push_back(trail);
        VfxInstance instance(description);
        Require(instance.Play(), "zero-particle Trail instance starts");
        for (u32 step = 0u; step < 4u; ++step)
        {
            auto transform = Matrix4x4f::Identity();
            transform[3][0] = static_cast<f32>(step) * 0.25f;
            Require(instance.Advance(1.0f / 60.0f, transform), "owner advances Trail from simulation-time motion");
        }
        const u64 tick = instance.Diagnostics()._tick;
        const Ref<const Render::VfxCpuRenderSnapshot> first = Render::BuildVfxRenderSnapshot(instance, *description, 0x600000007ull);
        const Ref<const Render::VfxCpuRenderSnapshot> second = Render::BuildVfxRenderSnapshot(instance, *description, 0x600000007ull);
        const auto &packet = first->_emitters.front();
        Require(packet._particles.empty() && packet._trail_points.size() == 2u && packet._trail_points[0].empty() &&
                        packet._trail_points[1].size() >= 2u && packet._trail_points[1].size() == second->_emitters.front()._trail_points[1].size(),
                "zero live particles still publish renderer-aligned copied Trail values");
        Require(instance.Diagnostics()._tick == tick && instance.Diagnostics()._spawned == 0u, "two View extractions never advance simulation");
        for (const auto &point: packet._trail_points[1])
            Require(packet._bounds._min.y <= point._position.y - 0.1f && packet._bounds._max.y >= point._position.y + 0.1f,
                    "packet bounds include full Trail curve width");
        const auto count = packet._trail_points[1].size();
        const auto old_point = packet._trail_points[1].back()._position;
        auto transform = Matrix4x4f::Identity();
        transform[3][0] = 1.0f;
        Require(instance.Advance(1.0f / 60.0f, transform), "later Trail source advances");
        instance.StopAndClear();
        const auto cleared = Render::BuildVfxRenderSnapshot(instance, *description, packet._entity_identity);
        Require(cleared->_emitters.front()._trail_points[1].empty() && packet._tick == tick && packet._trail_points[1].size() == count &&
                        packet._trail_points[1].back()._position == old_point && second->_emitters.front()._trail_points[1].size() == count,
                "copied Trail snapshots survive subsequent advance and StopClear with no runtime storage borrow");
    }

    void Run()
    {
        auto description = MakeRef<VfxEffectDesc>();
        auto &emitter = description->_emitters[0];
        emitter._id = Guid("1e50e8a0-bb21-4db2-93bf-d00000000001");
        emitter._emission._bursts = {{0.0f, 32u}};
        emitter._initialize._lifetime = {0.02f, 0.2f};
        emitter._initialize._size_x = {0.25f, 0.25f};
        emitter._initialize._size_y = {0.5f, 0.5f};
        emitter._initialize._speed = {2.0f, 2.0f};
        emitter._renderers[0]._type = EVfxRendererType::kStretchedBillboard;
        VfxInstance instance(description);
        Require(instance.Play() && instance.Advance(1.0f / 60.0f), "render extraction fixture failed to start");
        const auto old_snapshot = Render::BuildVfxRenderSnapshot(instance, *description, 0x100000002ull);
        Require(old_snapshot->_emitters.size() == 1u && old_snapshot->_invalid_particles == 0u, "snapshot emitter identity or valid samples lost");
        const auto &packet = old_snapshot->_emitters[0];
        Require(packet._entity_identity == 0x100000002ull && packet._tick == 1u && packet._particles.size() == 32u,
                "full entity identity, tick and particles must cross the rendering boundary");
        std::set<u64> birth_ids;
        for (const auto &particle: packet._particles)
        {
            Require(birth_ids.insert(particle._stable_id).second, "particle birth identity must be unique inside an emitter");
            Require(particle._normalized_age >= 0.0f && particle._normalized_age <= 1.0f, "normalized age must remain bounded");
            Require(packet._bounds._min.x <= particle._position.x - particle._size.x * 0.5f &&
                            packet._bounds._max.x >= particle._position.x + particle._size.x * 0.5f &&
                            packet._bounds._max.y >= particle._position.y + particle._size.y * 0.5f,
                    "bounds must include billboard extents and stretch");
        }
        for (u32 step = 0u; step < 3u; ++step) Require(instance.Advance(1.0f / 60.0f), "death fixture advance failed");
        const auto next_snapshot = Render::BuildVfxRenderSnapshot(instance, *description, packet._entity_identity);
        Require(!next_snapshot->_emitters.empty() && !next_snapshot->_emitters[0]._particles.empty() && next_snapshot->_emitters[0]._particles.size() < 32u,
                "short-lived particles should be removed before rebuilding a packet");
        for (const auto &particle: next_snapshot->_emitters[0]._particles)
            Require(birth_ids.contains(particle._stable_id), "swap-remove must preserve surviving particle birth identity");
        Require(packet._tick == 1u && packet._particles.size() == 32u, "older render packet must remain immutable after simulation advances");
        Vector<VfxEmitterDiagnostics> diagnostics;
        instance.CopyEmitterDiagnostics(diagnostics);
        Require(diagnostics.size() == 1u && diagnostics[0]._spawned == 32u && diagnostics[0]._spawned == diagnostics[0]._died + diagnostics[0]._alive,
                "per-emitter accounting must match aggregate lifetime accounting");
        Require(diagnostics[0]._allocated_bytes == instance.Diagnostics()._allocated_bytes && diagnostics[0]._peak_alive == 32u,
                "per-emitter reserved payload and peak must match its actual storage");
        instance.StopAndClear();
        const auto empty_snapshot = Render::BuildVfxRenderSnapshot(instance, *description, packet._entity_identity);
        Require(empty_snapshot->_emitters[0]._particles.empty(), "cleared instances must produce no drawable particles");
        Require(packet._particles.size() == 32u, "packet ownership must survive clearing its source instance");
        instance.CopyEmitterDiagnostics(diagnostics);
        Require(diagnostics[0]._spawned == 0u && diagnostics[0]._died == 0u && diagnostics[0]._peak_alive == 0u,
                "restart/clear must reset per-emitter counters while retaining capacity");
        std::printf("VfxRenderDataSmoke PASS gpu_stride=%zu particle_stride=%u\n", sizeof(Render::VfxGpuInstance), instance.Diagnostics()._particle_stride);
    }
}// namespace
int main(int argc, char **argv)
{
    LogMgr::Init();
    Allocator::Init();
    int code = 0;
    try
    {
        const bool trail_only = argc == 2 && StringView(argv[1]) == "--trail-only";
        Require(argc == 1 || trail_only, "usage: VfxRenderDataSmoke [--trail-only]");
        if (trail_only)
        {
            TestTrailGeometry();
            TestTrailPacketOwnership();
            std::printf("VfxRenderDataSmoke PASS suite=trail-only geometry+packet\n");
        }
        else
        {
            Run();
            TestMultipleOutputPackets();
        }
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "VfxRenderDataSmoke FAIL: %s\n", error.what());
        code = 1;
    }
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return code;
}
