#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Math/Guid.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Platform/Api.h"

#include "generated/AssetDependency.gen.h"

namespace Ailu
{
    AENUM()
    enum class EAssetDependencyType : u8
    {
        // Runtime references resolve through handles. A dependency publish does not invalidate
        // this asset's artifact or force a reload of its runtime snapshot.
        kRuntime,
        // The dependency participates in artifact generation, but does not require a runtime refresh.
        kBuild,
        // The dependency participates in both artifact generation and runtime cache validation.
        kBuildAndRuntime,
    };

    class FArchive;

    ASTRUCT()
    struct AILU_API AssetDependency
    {
        GENERATED_BODY()
        AssetDependency() = default;
        // Old document names are accepted only while reading; reflection and serialization use canonical values.
        void Deserialize(FArchive &archive);
        AssetDependency(Guid guid, EAssetDependencyType type) : _guid(guid), _type(type) {}

    public:
        APROPERTY()
        Guid _guid = Guid::EmptyGuid();

        APROPERTY()
        EAssetDependencyType _type = EAssetDependencyType::kRuntime;
    };

    inline constexpr u32 kSerializedAssetDocumentVersion = 1u;
}
