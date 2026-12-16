#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Platform/Api.h"
#include <atomic>
#include <mutex>

namespace Ailu
{
    class AssetRegistry;
    struct AssetHandleBase;

    // Standard allocation is required: escaped handles may outlive the engine allocator and registry.
    struct AILU_API AssetRegistryLifetime final
    {
        [[nodiscard]] u64 PublicationEpoch() const noexcept { return _publication_epoch.load(std::memory_order_acquire); }
    private:
        mutable std::mutex _read_gate;
        AssetRegistry *_owner = nullptr;
        std::atomic<u64> _publication_epoch{0u};
        friend class AssetRegistry;
        friend struct AssetHandleBase;
    };

}
