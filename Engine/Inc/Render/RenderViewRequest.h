#pragma once
#include "Render/Camera.h"
#include "Render/RenderingData.h"
#include <functional>

namespace Ailu::Render
{
    class RenderTexture;

    // Camera is an owned value snapshot. Output retains the wrapper until commands have been recorded;
    // the RHI command packets retain native resources through submission/fence completion.
    struct RenderViewRequest
    {
        Ref<Camera> _camera;
        Ref<RenderTexture> _output;
        RenderRequest _settings{};
        ObjectId _scene_identity = kInvalidObjectId;
        u64 _source_camera_id = 0u;
        u64 _view_id = 0u;
        u64 _sequence = 0u;
        u32 _array_slice = 0u;
        bool _is_cubemap = false;
    };

    using CaptureGraphCompletion = std::function<void(RDG::RenderGraph &, RDG::RGHandle, RenderPassContext &)>;

    struct CaptureJob
    {
        Ref<Camera> _camera;
        Ref<RenderTexture> _output;
        RenderRequest _settings{};
        ObjectId _scene_identity = kInvalidObjectId;
        u64 _sequence = 0u;
        std::function<bool()> _is_current;
        CaptureGraphCompletion _record_completion;
        std::function<void(bool)> _on_recorded;
        // Independent previews retain their Scene through graph recording; ordinary captures stay bound to the active Scene.
        Ref<const SceneManagement::Scene> _scene_owner;
    };

    AILU_API RenderViewRequest MakeRenderViewRequest(const SceneManagement::Scene &scene, const Camera &camera,
                                                    const RenderRequest &settings = MakeCameraRenderRequest());
}
