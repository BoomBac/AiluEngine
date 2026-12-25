#pragma once

#include "Vfx/VfxGpuTickPlan.h"

namespace Ailu::Render
{
    class Material;
    class Texture2D;
    class Mesh;
    struct VfxGpuEmitterPacket
    {
        VfxGpuEmitterPlan _plan;
        Ref<VfxGpuTelemetryMailbox> _telemetry;
        Vector<Ref<const Material>> _material_snapshots;
        Vector<Ref<const Texture2D>> _texture_snapshots;
        Vector<Ref<const Mesh>> _mesh_snapshots;
    };
}
