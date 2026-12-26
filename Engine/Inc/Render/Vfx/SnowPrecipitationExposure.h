#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Vector.hpp"
#include "Render/RenderGraph/RenderGraphFwd.h"

namespace Ailu::SceneManagement { class Scene; }

namespace Ailu::Render
{
    class RenderTexture;
    using Math::Vector3f;
    using Math::Vector4f;

    struct SnowExposureMap
    {
        Ref<RenderTexture> _height;
        RDG::RGHandle _height_handle{};
        // World XZ lower corner and world XZ extent. Texture row index increases with world Z.
        Vector4f _bounds{};
        bool _rebuilt = false;
        f64 _signature_cpu_ms = 0;
        u32 _tested_submeshes = 0u, _included_submeshes = 0u;
    };

    // Scene-keyed cache for a vertical precipitation visibility approximation.
    // No dependency on wind, weather time or camera projection. Render graph records on the submission owner.
    class AILU_API SnowPrecipitationExposure final
    {
    public:
        static constexpr u16 kResolution = 256u;
        static constexpr f32 kEmptyHeight = -1.0e20f;

        SnowPrecipitationExposure();
        ~SnowPrecipitationExposure();
        bool Record(RDG::RenderGraph &graph, const SceneManagement::Scene &scene,
                    const Vector3f &world_anchor, f32 extent_m, SnowExposureMap &out);
        void ReleaseScene(u64 scene_id);
        void Reset();

    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}
