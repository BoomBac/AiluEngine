#pragma once

#include "Scene/EntityTypes.h"
#include "Framework/Platform/Api.h"
#include "Framework/Core/String.h"
#include "Framework/Core/FnvHash.h"

namespace Ailu
{
    namespace ECS
    {
        using StableComponentTypeId = u64;
        struct ComponentTypeInfo
        {
            ComponentTypeId _runtime_id;
            String _stable_name;
        };

        AILU_API ComponentTypeId RegisterComponentType(StringView stable_name);
        // Reverse lookup: runtime ComponentTypeId -> stable type name.
        AILU_API StringView GetComponentStableName(ComponentTypeId type_id);

        template<typename T>
        ComponentTypeId GetComponentTypeId()
        {
            static const ComponentTypeId kTypeId = RegisterComponentType(T::StaticTypeName());
            return kTypeId;
        }

        constexpr u64 HashString(std::string_view value)
        {
            u64 hash = 14695981039346656037ull;

            for (char ch : value)
            {
                hash = Hash::Fnv1a64Byte(hash, static_cast<u8>(ch));
            }

            return hash;
        }


#define DECLARE_COMPONENT(name, stable_name)                            \
public:                                                                 \
    static ComponentTypeId StaticComponentTypeId()                      \
    {                                                                   \
        return GetComponentTypeId<name>();                              \
    }                                                                   \
                                                                        \
    static constexpr StableComponentTypeId StaticStableTypeId()         \
    {                                                                   \
        return HashString(stable_name);                                 \
    }                                                                   \
                                                                        \
    static constexpr std::string_view StaticTypeName()                  \
    {                                                                   \
        return stable_name;                                             \
    }

    }
}
