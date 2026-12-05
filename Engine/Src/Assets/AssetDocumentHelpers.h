#pragma once

#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Objects/JsonArchive.h"

namespace Ailu::AssetDocumentInternal
{
    template<typename TDocument>
    bool LoadAssetDocument(const Path &sys_path, TDocument &document)
    {
        JsonArchive ar;
        ar.Load(sys_path);
        if (!ar.IsLoaded())
            return false;
        const Type *type = document.GetType();
        if (type == nullptr)
        {
            LOG_ERROR("Load asset document from {} failed, document type is nullptr", PathUtils::ToUtf8(sys_path));
            return false;
        }
        try
        {
            if constexpr (Deserializable<TDocument>)
            {
                // 文档类自定义 Deserialize 优先（例如 SceneAssetDocument 需守卫缺失的场景格式版本字段）。
                document.Deserialize(ar);
            }
            else
            {
                for (auto &prop : type->GetProperties())
                {
                    prop.Deserialize(&document, ar);
                }
            }
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Load asset document {} failed: {}", PathUtils::ToUtf8(sys_path), error.what());
            return false;
        }
        return true;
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
