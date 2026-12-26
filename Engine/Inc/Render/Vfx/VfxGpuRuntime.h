#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include <span>

namespace Ailu::SceneManagement { class Scene; }
namespace Ailu { struct VfxRendererDesc; }
namespace Ailu::Render
{
    class Texture;
    class Camera;
    struct VfxWorldCellDrawable;
    struct RenderPassContext;
    namespace RDG { class RenderGraph; }
    // Owned by RenderPipeline. Recording occurs on the main submission owner.
    class AILU_API VfxGpuRuntime final
    {
    public:
        VfxGpuRuntime();
        ~VfxGpuRuntime();
        void BeginFrame();
        void PrepareScene(const SceneManagement::Scene &scene, std::span<Camera *const> cameras = {});
        void RecordView(RDG::RenderGraph &graph, RenderPassContext &data);
        bool RecordWorldCellDrawable(RDG::RenderGraph &graph, RenderPassContext &data,
                                    const VfxWorldCellDrawable &drawable, const VfxRendererDesc &renderer,
                                    Ref<const Texture> texture = {}, f32 view_radius = 0.0f);
        void ReleaseSceneGpuVfx(u64 scene_id);
        // Device-owner boundary: abandon generations and native resources. A restored device
        // must explicitly re-enable allocation; old asynchronous callbacks cannot publish.
        void InvalidateDeviceResources();
        void ResumeAfterDeviceRestore();
        struct Diagnostics
        {
            u64 _submitted_dispatches = 0u;
            u64 _submitted_direct_groups = 0u;
            u64 _submitted_indirect_dispatches = 0u;
            u64 _submitted_pixel_candidate_draws = 0u;
            u64 _submitted_indirect_commands = 0u;
            u64 _logical_pool_bytes = 0u;
            u32 _pool_count = 0u;
            u32 _rejected_emitters = 0u;
            u64 _snow_particles = 0u, _snow_logical_bytes = 0u;
            u32 _snow_scene_generates = 0u, _snow_view_draws = 0u, _snow_exposure_rebuilds = 0u;
            f64 _snow_signature_cpu_ms = 0.0;
            u64 _snow_tested_submeshes = 0u, _snow_included_submeshes = 0u;
        };
        Diagnostics GetDiagnostics() const;
        // Test-only opt-in asynchronous readback. No steady-state readback/allocation in production.
        void SetReadbackEnabled(bool enabled);
        // Explicit immutable benchmark choices; default renderer keeps the validated path.
        bool SetBenchmarkThreadgroupSize(u32 threadgroup_size);
        bool SetBenchmarkSparseDispatch(bool enabled);
        bool SetBenchmarkPixelPath(u32 path);
        struct Readback
        {
            Vector<u32> _counts;
            Vector<u32> _alive;
            Vector<u32> _free;
            Vector<u8> _particles;
            Vector<u32> _args;
            Vector<u32> _dispatch_args; // Three dwords only for opt-in sparse compute.
            Vector<u32> _sorted_records; // 4 uint32 lanes (depth bits, serial hi/lo, slot)
            Vector<u32> _mesh_args;
            u64 _epoch = 0u;
        };
        Readback LatestReadback() const;
    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
