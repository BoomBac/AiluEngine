#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Math/Guid.h"

#include "generated/ScriptAssetValue.gen.h"

namespace Ailu
{
    class Type;

    ASTRUCT(Script)
    struct AILU_API ScriptAssetValue
    {
        GENERATED_BODY()
        Guid _guid = Guid::EmptyGuid();
        String _asset_type;

        AFUNCTION(Script)
        static ScriptAssetValue Sprite();
        AFUNCTION(Script)
        static ScriptAssetValue Texture2D();
        AFUNCTION(Script)
        static ScriptAssetValue Material();
        AFUNCTION(Script)
        static ScriptAssetValue Mesh();
        AFUNCTION(Script)
        static ScriptAssetValue SkeletonMesh();
        AFUNCTION(Script)
        static ScriptAssetValue AnimationClip();
        AFUNCTION(Script)
        static ScriptAssetValue AudioClip();
        AFUNCTION(Script)
        static ScriptAssetValue Script();
        AFUNCTION(Script)
        static ScriptAssetValue Prefab();
        AFUNCTION(Script)
        static ScriptAssetValue Widget();
        AFUNCTION(Script)
        static ScriptAssetValue InputAction();
        AFUNCTION(Script)
        static ScriptAssetValue VfxAsset();

        // Resolves registered URI/GUID metadata only; constructing a reference never loads a resource.
        static ScriptAssetValue FromReference(const String &asset_type, const String &reference);
        static const Type *ResolveType(const String &asset_type);
        static bool IsTypeCompatible(const String &asset_type, const Type *actual_type);

        AFUNCTION(ScriptProperty)
        bool IsValid() const;
    };
}
