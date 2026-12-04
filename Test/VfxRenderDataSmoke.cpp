#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Render/Vfx/VfxRenderData.h"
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
int main()
{
    LogMgr::Init();
    Allocator::Init();
    int code = 0;
    try
    {
        Run();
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
