#pragma once
#ifndef __SCRIPT_ASSET_H__
#define __SCRIPT_ASSET_H__

#include "Objects/Object.h"
#include "Assets/AssetCommon.h"
#include "generated/ScriptAsset.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API ScriptAsset : public Object
    {
        GENERATED_BODY()

    public:
        ScriptAsset() = default;
        explicit ScriptAsset(String source_file) : _source_file(std::move(source_file)) {}

        const String &SourceFile() const { return _source_file; }
        void SourceFile(String source_file) { _source_file = std::move(source_file); }

        const Vector<AssetDependency> &ResourceDependencies() const { return _resource_dependencies; }
        bool HasDynamicResources() const { return _has_dynamic_resources; }

    private:
        friend class ScriptAssetHandler;
        String _source_file;
        // Derived from source declarations; Header.Dependencies is only its persisted projection.
        Vector<AssetDependency> _resource_dependencies;
        bool _has_dynamic_resources = false;
    };
}

#endif
