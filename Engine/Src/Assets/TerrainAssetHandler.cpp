#include "Assets/AssetHandlers.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/TerrainAssetDocument.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Texture.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainAuthoring.h"
#include "AssetDocumentHelpers.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <Ext/rapidjson/inc/document.h>

namespace Ailu
{
    namespace
    {
        struct TerrainPreparedData final : AssetPreparedData
        {
            TerrainAssetDocument _document;
            TerrainData _data;
            std::shared_ptr<const TerrainRecipe> _recipe;
            String _payload_uri;
        };

        bool TerrainMetadata(const TerrainAssetDocument &document, TerrainData &data, String &error)
        {
            if ((document._schema_version < 1u || document._schema_version > 3u) || document._layers.empty() || document._layers.size() > 4u ||
                (document._schema_version == 3u && !document._recipe_json.empty()))
            {
                error = "Terrain schema/layer count is invalid";
                return false;
            }
            data._size = document._size;
            data._height_resolution = document._height_resolution;
            data._weight_resolution = document._weight_resolution;
            data._import_source = document._import_source;
            data._import_encoding = document._import_encoding;
            data._import_min_height = document._import_min_height;
            data._import_max_height = document._import_max_height;
            for (const auto &layer : document._layers)
            {
                for (const auto *guid : {&layer._guid, &layer._albedo, &layer._normal, &layer._mask})
                {
                    if (!guid->empty() && !Guid(*guid).IsValid())
                    {
                        error = "Terrain layer contains an invalid GUID";
                        return false;
                    }
                }
                data._layers.push_back({Guid(layer._guid), layer._name, Guid(layer._albedo), Guid(layer._normal), Guid(layer._mask),
                                        layer._tile_size, layer._roughness, layer._normal_strength});
            }
            u64 height_count = 0u, weight_bytes = 0u;
            return ValidateTerrainLayout(data, height_count, weight_bytes, &error);
        }

        bool TerrainTextureReferences(const TerrainData &data, const AssetDatabase *database, Vector<AssetDependency> &dependencies, String &error)
        {
            std::set<Guid> unique;
            for (const auto &layer : data._layers)
            {
                for (const auto &guid : {layer._albedo, layer._normal, layer._mask})
                {
                    if (guid.IsEmpty())
                        continue; // An empty channel selects the explicit default material input.
                    const auto target = database ? database->Find(guid) : std::optional<AssetRecord>{};
                    if (!target || target->_type != Render::Texture2D::StaticType() || target->_domain == EAssetDomain::kEditor)
                    {
                        error = "Terrain layer texture requires a registered runtime Texture2D: " + guid.ToString();
                        return false;
                    }
                    if (unique.insert(target->_guid).second)
                        dependencies.emplace_back(target->_guid, EAssetDependencyType::kRuntime);
                }
            }
            return true;
        }

        bool TerrainPayloadPath(const AssetPrepareContext &context, const String &stored, String &uri, Path &path)
        {
            if (!context._record || stored.empty() || PathUtils::IsSystemPath(stored))
                return false;
            String logical = stored;
            if (stored.find("://") == String::npos)
            {
                if (stored.find_first_of("/\\") != String::npos)
                    return false;
                logical = context._record->_uri.substr(0u, context._record->_uri.find_last_of('/') + 1u) + stored;
            }
            if (!AssetStorage::NormalizeUri(logical, uri) || AssetStorage::GetDomain(uri) != context._record->_domain || !uri.ends_with(".alterrain"))
                return false;
            path = context.ResolvePath(uri);
            if (path.empty())
                return false;
            // Check physical containment as well as logical normalization (including directory junctions).
            for (const auto &[scheme, root] : context._mount_roots)
            {
                if (!uri.starts_with(scheme))
                    continue;
                std::error_code error;
                const Path physical_root = std::filesystem::weakly_canonical(root, error);
                if (error)
                    return false;
                const Path physical_path = std::filesystem::weakly_canonical(path, error);
                if (error)
                    return false;
                const Path relative = physical_path.lexically_relative(physical_root);
                return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
            }
            return false;
        }

        bool TerrainRecipePath(const AssetPrepareContext &context, const String &stored, String &uri, Path &path)
        {
            if (!context._record || stored.empty() || PathUtils::IsSystemPath(stored))
                return false;
            String logical = stored;
            if (stored.find("://") == String::npos)
            {
                if (stored.find_first_of("/\\") != String::npos)
                    return false;
                logical = context._record->_uri.substr(0u, context._record->_uri.find_last_of('/') + 1u) + stored;
            }
            if (!AssetStorage::NormalizeUri(logical, uri) || AssetStorage::GetDomain(uri) != context._record->_domain ||
                !uri.ends_with(".alterrainrecipe"))
                return false;
            path = context.ResolvePath(uri);
            if (path.empty())
                return false;
            for (const auto &[scheme, root] : context._mount_roots)
            {
                if (!uri.starts_with(scheme))
                    continue;
                std::error_code error;
                const Path physical_root = std::filesystem::weakly_canonical(root, error);
                if (error)
                    return false;
                const Path physical_path = std::filesystem::weakly_canonical(path, error);
                if (error)
                    return false;
                const Path relative = physical_path.lexically_relative(physical_root);
                return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
            }
            return false;
        }
    }

    const Type *TerrainAssetHandler::AssetType() const
    {
        return TerrainAsset::StaticType();
    }

    Ref<AssetPreparedData> TerrainAssetHandler::Prepare(const AssetPrepareContext &context)
    {
        auto prepared = MakeRef<TerrainPreparedData>();
        constexpr u64 kMaxTerrainMetadataBytes = 64ull * 1024ull * 1024ull;
        std::error_code file_error;
        if (context._document_text.size() > kMaxTerrainMetadataBytes ||
            (context._document_text.empty() && std::filesystem::file_size(context._system_path, file_error) > kMaxTerrainMetadataBytes) || file_error)
        {
            prepared->_error = "Terrain metadata is missing or exceeds 64 MiB";
            return prepared;
        }
        const auto base = IAssetHandler::Prepare(context);
        static_cast<AssetPreparedData &>(*prepared) = *base;
        if (!prepared->_error.empty())
            return prepared;
        rapidjson::Document json;
        json.Parse<rapidjson::kParseValidateEncodingFlag>(prepared->_document_text.data(), prepared->_document_text.size());
        if (json.HasParseError() || !json.IsObject() || !json.HasMember("_layers") || !json["_layers"].IsArray() ||
            json["_layers"].Empty() || json["_layers"].Size() > 4u)
        {
            prepared->_error = "Terrain layer metadata is missing or exceeds four layers";
            return prepared;
        }
        AssetLoadContext document_context;
        document_context._prepared = base;
        if (!AssetDocumentInternal::LoadAssetDocument(document_context, prepared->_document) ||
            !TerrainMetadata(prepared->_document, prepared->_data, prepared->_error))
        {
            if (prepared->_error.empty())
                prepared->_error = "Terrain metadata could not be decoded";
            return prepared;
        }
        Path payload_path;
        const auto &document = prepared->_document;
        u64 height_count = 0u, weight_bytes = 0u;
        if (!ValidateTerrainLayout(prepared->_data, height_count, weight_bytes, &prepared->_error) ||
            document._payload_bytes < kTerrainPayloadHeaderBytes + height_count * sizeof(f32) + weight_bytes ||
            document._payload_bytes > kTerrainMaxPayloadBytes + kTerrainPayloadHeaderBytes ||
            (document._schema_version == 1u && document._payload_bytes != kTerrainPayloadHeaderBytes + height_count * sizeof(f32) + weight_bytes) ||
            !TerrainPayloadPath(context, document._file, prepared->_payload_uri, payload_path))
        {
            prepared->_error = "Terrain payload length/path is invalid";
            return prepared;
        }
        std::ifstream input(payload_path, std::ios::binary | std::ios::ate);
        if (!input || input.tellg() != static_cast<std::streamoff>(document._payload_bytes))
        {
            prepared->_error = "Terrain payload is missing or has an unexpected length";
            return prepared;
        }
        input.seekg(0);
        Vector<u8> bytes(static_cast<size_t>(document._payload_bytes));
        if (!input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())) ||
            TerrainPayloadHash(bytes) != document._payload_hash)
        {
            prepared->_error = "Terrain payload hash/read failed";
            return prepared;
        }
        if (!DeserializeTerrainPayload(bytes, prepared->_data, &prepared->_error))
            return prepared;
        if (document._schema_version < 3u && (document._schema_version == 2u) != !prepared->_data._masks.empty())
        {
            prepared->_error = "Terrain manifest/payload mask version mismatch";
            return prepared;
        }
        if (document._schema_version == 3u)
        {
            if (document._recipe_file.empty())
            {
                if (document._recipe_hash != 0u || document._recipe_bytes != 0u)
                {
                    prepared->_error = "Terrain recipe descriptor is incomplete";
                    return prepared;
                }
            }
            else
            {
                String recipe_uri;
                Path recipe_path;
                if (document._recipe_hash == 0u || document._recipe_bytes < 56u ||
                    document._recipe_bytes > kTerrainMaxPayloadBytes + 36ull * 1024ull * 1024ull + 128u ||
                    !TerrainRecipePath(context, document._recipe_file, recipe_uri, recipe_path))
                {
                    prepared->_error = "Terrain recipe sidecar descriptor is invalid";
                    return prepared;
                }
                std::ifstream recipe_input(recipe_path, std::ios::binary | std::ios::ate);
                if (!recipe_input || recipe_input.tellg() != static_cast<std::streamoff>(document._recipe_bytes))
                {
                    prepared->_error = "Terrain recipe sidecar is missing or has an unexpected length";
                    return prepared;
                }
                recipe_input.seekg(0);
                Vector<u8> recipe_bytes(static_cast<size_t>(document._recipe_bytes));
                TerrainRecipe recipe;
                if (!recipe_input.read(reinterpret_cast<char *>(recipe_bytes.data()), static_cast<std::streamsize>(recipe_bytes.size())) ||
                    TerrainPayloadHash(recipe_bytes) != document._recipe_hash ||
                    !DeserializeTerrainRecipeSidecar(recipe_bytes, recipe, &prepared->_error))
                {
                    if (prepared->_error.empty())
                        prepared->_error = "Terrain recipe sidecar hash/read failed";
                    return prepared;
                }
                if (recipe._baked_content_hash != TerrainContentHash(prepared->_data))
                {
                    prepared->_error = "Terrain recipe baked hash differs from the manifest's baked payload";
                    return prepared;
                }
                prepared->_recipe = std::make_shared<const TerrainRecipe>(std::move(recipe));
                prepared->_prepared_payload_bytes += recipe_bytes.size();
            }
        }
        else if (!document._recipe_json.empty())
        {
            TerrainRecipeV1 legacy_recipe;
            if (!DeserializeTerrainRecipe(document._recipe_json, legacy_recipe, &prepared->_error))
                return prepared;
            prepared->_recipe = std::make_shared<const TerrainRecipe>(UpgradeTerrainRecipe(legacy_recipe));
        }
        prepared->_prepared_payload_bytes += bytes.size();
        prepared->_payload_kind = "terrain-native";
        return prepared;
    }

    AssetLoadResult TerrainAssetHandler::Load(const AssetLoadContext &context)
    {
        const auto prepared = std::dynamic_pointer_cast<const TerrainPreparedData>(context._prepared);
        if (!prepared || !context._record || !context._resource_mgr)
            return {._error = "Terrain prepared data or owner context is unavailable"};
        if (!prepared->_error.empty())
            return {._error = prepared->_error};
        const auto &header = prepared->_document._header;
        if (header._format_version != kSerializedAssetDocumentVersion || Guid(header._guid) != context._record->_guid ||
            FindAssetType(header._asset_type) != TerrainAsset::StaticType() || context._record->_type != TerrainAsset::StaticType())
            return {._error = "Terrain document identity/type does not match Catalog"};
        AssetLoadResult result;
        result._document_guid = context._record->_guid;
        result._document_type = header._asset_type;
        result._name = header._asset_name;
        result._source_reference = prepared->_payload_uri;
        if (!TerrainTextureReferences(prepared->_data, &context._resource_mgr->Database(), result._dependencies, result._error))
            return result;
        auto terrain = MakeRef<TerrainAsset>(result._name);
        if (!terrain->SetData(prepared->_data, &result._error, prepared->_recipe))
            return result;
        result._object = std::move(terrain);
        result._dependency_state = EAssetDependencyState::kComplete;
        return result;
    }

    AssetSaveResult TerrainAssetHandler::Save(const AssetSaveContext &context)
    {
        const auto *terrain = dynamic_cast<const TerrainAsset *>(context._snapshot.get());
        AssetSaveResult result;
        const bool valid = terrain && context._record &&
            (context._metadata_only ? ValidateTerrainMetadata(terrain->GetData(), &result._error)
                                    : ValidateTerrainData(terrain->GetData(), &result._error));
        if (!valid)
        {
            if (result._error.empty())
                result._error = "Terrain snapshot is invalid";
            return result;
        }
        const auto &data = terrain->GetData();
        if (!TerrainTextureReferences(data, context._database, result._dependencies, result._error))
            return result;
        TerrainAssetDocument document;
        document._header._guid = context._record->_guid.ToString();
        document._header._asset_type = AssetTypeName(context._record->_type);
        document._header._asset_name = context._record->_name;
        document._header._dependencies = result._dependencies;
        document._schema_version = 3u;
        document._size = data._size;
        document._height_resolution = data._height_resolution;
        document._weight_resolution = data._weight_resolution;
        document._import_source = data._import_source;
        document._import_encoding = data._import_encoding;
        document._import_min_height = data._import_min_height;
        document._import_max_height = data._import_max_height;
        for (const auto &layer : data._layers)
        {
            document._layers.push_back({layer._guid.ToString(), layer._name, layer._albedo.ToString(), layer._normal.ToString(), layer._mask.ToString(),
                                        layer._tile_size, layer._roughness, layer._normal_strength});
        }
        if (context._metadata_only)
        {
            result._source_reference = context._record->_source_reference.empty() ? context._record->_uri : context._record->_source_reference;
            result._dependency_state = EAssetDependencyState::kComplete;
            result._document = AssetDocumentInternal::SerializeAssetDocument(document);
            if (result._document.empty() || result._document.size() > 64ull * 1024ull * 1024ull)
                result._error = "Terrain metadata serialization failed or exceeds 64 MiB";
            return result;
        }
        Vector<u8> payload;
        if (!SerializeTerrainPayload(data, payload, &result._error))
            return result;
        document._payload_hash = TerrainPayloadHash(payload);
        document._payload_bytes = payload.size();
        const String payload_uri = context._record->_uri + std::format(".{:016x}.alterrain", document._payload_hash);
        document._file = AssetDocumentInternal::MakeStoredExternalAssetPath(payload_uri, context._record->_uri);
        result._source_reference = payload_uri;
        result._dependency_state = EAssetDependencyState::kComplete;
        result._native_sidecars.push_back({payload_uri, std::move(payload)});
        if (terrain->GetRecipe())
        {
            Vector<u8> recipe_bytes;
            if (!SerializeTerrainRecipeSidecar(*terrain->GetRecipe(), recipe_bytes, &result._error))
                return result;
            document._recipe_hash = TerrainPayloadHash(recipe_bytes);
            document._recipe_bytes = recipe_bytes.size();
            const String recipe_uri = context._record->_uri + std::format(".{:016x}.alterrainrecipe", document._recipe_hash);
            document._recipe_file = AssetDocumentInternal::MakeStoredExternalAssetPath(recipe_uri, context._record->_uri);
            result._native_sidecars.push_back({recipe_uri, std::move(recipe_bytes)});
        }
        result._document = AssetDocumentInternal::SerializeAssetDocument(document);
        if (result._document.empty() || result._document.size() > 64ull * 1024ull * 1024ull)
            result._error = "Terrain metadata serialization failed or exceeds 64 MiB";
        return result;
    }
}
