#include "Assets/AssetRef.h"
#include "./RenderFeature.h"
#include "Framework/Core/Containers/Array.h"
#include "Render/CoreType.h"
#include "generated/GpuTerrain.gen.h"
namespace Ailu::Render
{
    class TerrainPass;
    class Camera;
    class GPUBuffer;
    ACLASS()
    class GpuTerrain : public RenderFeature
    {
        GENERATED_BODY()
    public:
        GpuTerrain();
        ~GpuTerrain();
        bool SupportsView(const ResolvedRenderViewConfig &view_config) const override;
        APROPERTY(Range(1000.0f, 10240.0f))
        f32 _world_size = 10240.0f;
        APROPERTY(Range(0.0f,5000.0f))
        f32 _max_height = 1000.0f;
        APROPERTY()
        bool _debug = false;
        APROPERTY()
        bool _enable_cull = false;
    };
}
