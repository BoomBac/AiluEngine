#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/RenderGraph/RenderGraphFwd.h"
#include <array>

namespace Ailu::Render
{
    class GPUBuffer;

    // Opt-in prototype; CPU world coordinates and accumulated advection are double, cell IDs are signed64.
    // Only relative cell offsets are converted to floats for the GPU. The renderer's existing float
    // camera matrices still define the practical draw precision; no global origin-rebase system is added.
    struct VfxWorldCellClock
    {
        static constexpr f64 kFixedStep = 1.0 / 60.0;
        static constexpr u32 kFlutterPeriodTicks = 512u;
        u64 _tick = 0;
        std::array<f64,3> _wind_translation{};
        std::array<f64,3> _wind_velocity{};
        AILU_API bool AdvanceTicks(u64 ticks, const std::array<f64,3> &wind_mps);
    };

    struct VfxWorldCellDesc
    {
        static constexpr u32 kMaxCells = 4096u;
        static constexpr u32 kMaxParticles = 65536u;
        u64 _seed = 1u;
        f64 _cell_size_m = 2.0;
        u32 _slots_per_cell = 8;
        f32 _fall_speed_mps = 1.0f;
        f32 _flutter_amplitude_m = 0.05f;
        f32 _base_size_m = 0.025f;
        Vector4f _color = Vector4f(1.0f,1.0f,1.0f,0.8f);
    };

    struct VfxWorldCellView
    {
        std::array<f64,3> _world_position{};
        f64 _inner_radius_m = 4.0;
        f64 _outer_radius_m = 6.0;
        // Optional conservative camera-relative frustum planes dot(n,world-camera)+d>=0.
        // Empty means radius-only selection; callers may supply six non-normalized planes.
        Vector<std::array<f64,4>> _frustum_planes;
    };

    // Exact compute input ABI (48 bytes). Split IDs retain all bits of signed cell coordinates.
    struct alignas(16) VfxWorldCellGpuCell
    {
        f32 _origin[3]{}, _padding0 = 0;
        u32 _id_lo[3]{}, _padding1 = 0;
        u32 _id_hi[3]{}, _padding2 = 0;
    };
    static_assert(sizeof(VfxWorldCellGpuCell) == 48u && alignof(VfxWorldCellGpuCell) == 16u);

    struct VfxWorldCellSelection
    {
        std::array<f64,3> _anchor{};
        Vector3f _camera_relative = Vector3f(0.0f);
        Vector<VfxWorldCellGpuCell> _cells;
        u32 _particle_count = 0;
    };

    AILU_API bool VfxWorldCellFloor(f64 coordinate, f64 cell_size, i64 &cell_id);
    AILU_API bool BuildVfxWorldCellSelection(const VfxWorldCellDesc &desc, const VfxWorldCellClock &clock,
                                            const VfxWorldCellView &view, VfxWorldCellSelection &out, String &error);

    struct VfxWorldCellDrawable
    {
        Ref<GPUBuffer> _state, _visible, _args;
        RDG::RGHandle _state_handle{}, _visible_handle{}, _args_handle{};
        Matrix4x4f _anchor_transform = Matrix4x4f::Identity();
        VfxWorldCellSelection _selection;
        u32 _count = 0;
    };

    // No persistent particle state. Each call outputs one transient view-local drawable in the
    // existing VFX ABI; the native owners are retained by RDG/command submission until its fence.
    class AILU_API VfxWorldCellProducer final
    {
    public:
        VfxWorldCellProducer();
        ~VfxWorldCellProducer();
        bool Record(RDG::RenderGraph &graph, const VfxWorldCellDesc &desc, const VfxWorldCellClock &clock,
                    const VfxWorldCellView &view, VfxWorldCellDrawable &out, String &error);
    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
