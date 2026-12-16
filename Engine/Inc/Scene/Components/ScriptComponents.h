#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Vector.hpp"
#include <utility>
#include "Framework/Core/ReflectionMacros.h"

#include "generated/ScriptComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        using Math::Vector4f;

        AENUM()
        enum class EScriptPropertyType : u8
        {
            kBool,
            kInt,
            kFloat,
            kString,
            kVector2,
            kVector3,
            kVector4,
            kColor,
            kEntity,
            kAsset
        };

        ASTRUCT()
        struct AILU_API ScriptPropertyData
        {
            GENERATED_BODY()

            APROPERTY()
            String _name;
            APROPERTY()
            EScriptPropertyType _type = EScriptPropertyType::kFloat;
            APROPERTY()
            bool _bool_value = false;
            APROPERTY()
            i32 _int_value = 0;
            APROPERTY()
            f32 _float_value = 0.0f;
            APROPERTY()
            String _string_value;
            APROPERTY()
            Vector4f _vector_value = Vector4f::kZero;
            APROPERTY()
            Guid _guid_value = Guid::EmptyGuid();
            String _asset_type;
            // Legacy documents omitted this flag and therefore retain their authored values as overrides.
            APROPERTY()
            bool _is_override = true;
            APROPERTY()
            bool _is_orphan = false;
        };

        struct AILU_API ScriptComponent
        {
            DECLARE_COMPONENT(ScriptComponent, "Ailu.ECS.ScriptComponent")
            Guid _script_asset = Guid::EmptyGuid();
            Vector<ScriptPropertyData> _properties;

            ScriptComponent() = default;
            explicit ScriptComponent(Guid script_asset) : _script_asset(std::move(script_asset)) {}
        };
    }// namespace ECS
}// namespace Ailu
