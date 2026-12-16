#pragma once

#include "Framework/Platform/Api.h"
#include "Framework/Core/Types.h"
#include "Framework/Common/NonCopyable.h"

namespace Ailu
{
    class PropertyInfo;

    class AILU_API PropertyObserverHandle : public NonCopyable
    {
    public:
        PropertyObserverHandle();
        PropertyObserverHandle(PropertyInfo *prop, void *instance, u64 id);
        ~PropertyObserverHandle();
        PropertyObserverHandle(PropertyObserverHandle &&other) noexcept;

    private:
        PropertyInfo *_prop;
        void *_inst;
        u64 _id;
    };
}
