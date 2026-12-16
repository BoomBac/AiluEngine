#include "Assets/AssetRef.h"
#include <mutex>

namespace Ailu
{
    namespace
    {
        std::mutex s_resolver_mutex;
        AssetReferenceRuntime::HandleResolver s_handle_resolver;
        AssetReferenceRuntime::BindingResolver s_binding_resolver;
    }
    void AssetReferenceRuntime::SetHandleResolver(HandleResolver resolver)
    {
        HandleResolver retired;
        {
            std::lock_guard lock(s_resolver_mutex);
            retired = std::move(s_handle_resolver);
            s_handle_resolver = std::move(resolver);
        }
    }
    AssetHandleBase AssetReferenceRuntime::ResolveHandle(const Guid &guid)
    {
        if (guid.IsEmpty())
            return {};
        std::lock_guard lock(s_resolver_mutex);
        return s_handle_resolver ? s_handle_resolver(guid) : AssetHandleBase{};
    }
    void AssetReferenceRuntime::SetBindingResolver(BindingResolver resolver)
    {
        BindingResolver retired;
        {
            std::lock_guard lock(s_resolver_mutex);
            retired = std::move(s_binding_resolver);
            s_binding_resolver = std::move(resolver);
        }
    }
    AssetReferenceBinding AssetReferenceRuntime::ResolveBinding(const Guid &guid, EAssetPinReason reason)
    {
        if (guid.IsEmpty())
            return {};
        // Owner creation is enforced by the facade/Registry. Reset waits for the lookup before facade destruction.
        // Existing pin copies/releases never take this mutex or call back into an engine owner.
        std::lock_guard lock(s_resolver_mutex);
        return s_binding_resolver ? s_binding_resolver(guid, reason) : AssetReferenceBinding{};
    }
}
