#pragma once

#include "Assets/AssetCommon.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"

namespace Ailu::AssetDocumentInternal
{
    template<typename TDocument>
    bool DeserializeAssetDocument(JsonArchive &archive, TDocument &document)
    {
        if (!archive.IsLoaded())
            return false;
        const Type *type = document.GetType();
        if (type == nullptr)
            return false;
        try
        {
            if constexpr (Deserializable<TDocument>)
                document.Deserialize(archive);
            else
            {
                for (auto &property : type->GetProperties())
                    property.Deserialize(&document, archive);
            }
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Asset document decode failed: {}", error.what());
            return false;
        }
        return true;
    }

    template<typename TDocument>
    bool LoadAssetDocument(const Path &sys_path, TDocument &document)
    {
        JsonArchive archive;
        archive.Load(sys_path);
        return DeserializeAssetDocument(archive, document);
    }

    template<typename TDocument>
    bool LoadAssetDocument(const AssetLoadContext &context, TDocument &document)
    {
        if (!context._prepared || !context._prepared->_error.empty())
            return false;
        JsonArchive archive;
        if (!archive.LoadFromString(context._prepared->_document_text))
            return false;
        return DeserializeAssetDocument(archive, document);
    }

    template<typename TDocument>
    String SerializeAssetDocument(TDocument &document)
    {
        const Type *type = document.GetType();
        if (type == nullptr)
        {
            return {};
        }
        JsonArchive archive;
        if constexpr (Serializable<TDocument>)
        {
            document.Serialize(archive);
        }
        else
        {
            for (auto &property : type->GetProperties())
            {
                property.Serialize(&document, archive);
            }
        }
        return archive.SaveToString();
    }

    inline String MakeStoredExternalAssetPath(const String &external_asset_path, StringView owner_uri)
    {
        if (external_asset_path.empty() || PathUtils::IsSystemPath(external_asset_path))
        {
            return external_asset_path;
        }
        if (PathUtils::IsLogicalAssetUri(external_asset_path))
        {
            String canonical;
            if (!PathUtils::NormalizeLogicalAssetUri(external_asset_path, canonical))
            {
                return external_asset_path;
            }
            const StringView source_parent(canonical.data(), canonical.find_last_of('/') + 1u);
            const StringView owner_parent = owner_uri.substr(0u, owner_uri.find_last_of('/') + 1u);
            if (source_parent != owner_parent)
            {
                return canonical;
            }
        }
        return PathUtils::GetFileName(external_asset_path, true);
    }
}
