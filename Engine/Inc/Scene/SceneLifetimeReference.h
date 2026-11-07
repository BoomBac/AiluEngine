#pragma once

namespace Ailu::SceneManagement
{
    class Scene;
    // Owner-thread weak identity, also valid for raw-owned Play clones. Never extends Scene lifetime.
    struct SceneLifetimeReference
    {
        Scene *_scene = nullptr;
    };
}
