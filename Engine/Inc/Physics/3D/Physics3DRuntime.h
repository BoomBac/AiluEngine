#pragma once

#include "Physics/3D/Physics3DTypes.h"
#include <memory>

namespace Ailu
{
    class Physics3DWorld;

    class AILU_API Physics3DRuntime final
    {
    public:
        Physics3DRuntime();
        ~Physics3DRuntime();
        Physics3DRuntime(const Physics3DRuntime &) = delete;
        Physics3DRuntime &operator=(const Physics3DRuntime &) = delete;

        // Owner-thread lifecycle; synchronize Initialize/Shutdown/destruction against all public calls.
        // BeginShutdown/Drain may join a Step on another thread, while the runtime/world objects stay alive.
        Physics3DResult Initialize(const Physics3DRuntimeDesc &desc = {});
        void BeginShutdown();
        void Drain();
        Physics3DResult Shutdown(); // Refuses SDK teardown until all attached worlds have shut down.
        bool IsInitialized() const;
        uint32_t GetWorldCount() const;
        static uint64_t GetLiveSdkAllocationCount();
        static uint64_t GetSdkErrorCount();

    private:
        friend class Physics3DWorld;
        struct Impl;
        std::shared_ptr<Impl> _impl;
    };
}
