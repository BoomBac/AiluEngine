#pragma once

#include "Framework/Common/HeapAllocator.h"
#include <memory>
#include <utility>

namespace Ailu
{
    template<typename T>
    using Scope = std::unique_ptr<T>;

    template<typename T>
    using Ref = std::shared_ptr<T>;

    template<typename T>
    using Weak = std::weak_ptr<T>;

    template<typename T, typename... args>
    Scope<T> MakeScope(args &&...values)
    {
        return std::make_unique<T>(std::forward<args>(values)...);
    }

    template<typename T, typename... args>
    Ref<T> MakeRef(args &&...values)
    {
        return std::make_shared<T>(std::forward<args>(values)...);
    }
    // Both the object and rebound shared control block use Tag; weak owners must expire before Allocator shutdown.
    template<typename T, EMemoryTag Tag = EMemoryTag::kDefault, typename... Args>
    Ref<T> MakeTaggedRef(Args &&...args)
    {
        return std::allocate_shared<T>(HeapAllocator<T, Tag>{}, std::forward<Args>(args)...);
    }
}