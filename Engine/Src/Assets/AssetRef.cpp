#include "Assets/AssetRef.h"

namespace Ailu
{
    namespace
    {
        std::mutex s_handle_resolver_mutex;
        AssetReferenceRuntime::HandleResolver s_handle_resolver;
    }

    void AssetReferenceRuntime::SetHandleResolver(HandleResolver resolver)
    {
        HandleResolver retired;
        {
            std::lock_guard<std::mutex> lock(s_handle_resolver_mutex);
            retired = std::move(s_handle_resolver);
            s_handle_resolver = std::move(resolver);
        }
    }

    AssetHandleBase AssetReferenceRuntime::ResolveHandle(const Guid &guid)
    {
        if (guid.IsEmpty())
        {
            return {};
        }

        // Reset waits for this complete lookup before the facade owner can be destroyed.
        // The resolver performs only identity lookup; lock order is resolver mutex then registry read gate.
        std::lock_guard<std::mutex> lock(s_handle_resolver_mutex);
        return s_handle_resolver ? s_handle_resolver(guid) : AssetHandleBase{};
    }
}
