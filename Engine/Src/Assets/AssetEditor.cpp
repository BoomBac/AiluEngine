#include <algorithm>
#include "Framework/Common/StringUtils.h"
#include <set>
#include <cstring>
#include "Framework/Common/Profiler.h"
#include "pch.h"
#include "Assets/AssetEditor.h"
#include "Assets/VolumeTextureImport.h"
#include "AssetSystemImpl.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetReferences.h"
#include "Assets/AssetPersistence.h"
#include "Assets/EmbeddedMaterialIdentity.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Assets/PrefabAsset.h"
#include "Assets/AssetRef.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/FileWatcher.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Parser/GltfParser.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Queue.h"
#include "Objects/JsonArchive.h"
#include "Objects/Object.h"
#include "Objects/Type.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Render/GraphicsContext.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"
#include "Animation/SkeletonAsset.h"
#include "Animation/Clip.h"
#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Input/InputActionAsset.h"
#include "Render/StaticDiffuseProbeData.h"
#include "Audio/AudioClip.h"
#include "Graph/GraphAsset.h"
#include "Vfx/VfxAsset.h"
#include "Terrain/TerrainAsset.h"
#include <fstream>
#include <cwctype>
#include <optional>
#include <unordered_set>
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/memorystream.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/reader.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include "AssetDocumentHelpers.h"
#include "AssetBatchPersistence.h"

namespace Ailu
{
    namespace fs = std::filesystem;
    using namespace Render;
    using AssetDocumentInternal::MakeStoredExternalAssetPath;

    struct AssetEditor::SingleSaveContext
    {
        std::optional<AssetBatchInternal::CryptoProvider> _crypto;
        AssetBatchInternal::FileHashProofCache _hashes;
    };

    namespace
    {
        constexpr StringView kWindowsInvalidFileNameChars = "<>:\"/\\|?*";

        Vector<AssetDependencyOrigin> ExtractDependencyOrigins(const AssetReferenceExtraction &extracted)
        {
            Vector<AssetDependencyOrigin> origins;
            origins.reserve(extracted._references.size());
            for (const auto &reference : extracted._references)
            {
                if (!reference._guid.IsEmpty() || !reference._uri.empty())
                    origins.push_back({reference._guid, reference._uri, reference._dependency_type, reference._origin_field});
            }
            return origins;
        }
		String SanitizeAssetFileName(const String &file_name)
		{
			String sanitized;
			sanitized.reserve(file_name.size());
			for (const unsigned char character: file_name)
			{
				if (character < ' ' || kWindowsInvalidFileNameChars.find(character) != StringView::npos)
					sanitized.push_back('_');
				else
					sanitized.push_back(character);
			}
			while (!sanitized.empty() && (sanitized.back() == ' ' || sanitized.back() == '.'))
				sanitized.pop_back();
			return sanitized.empty() ? "Asset" : sanitized;
		}

		std::optional<EMeshLoader> ResolveMeshLoader(const Path &path)
		{
			const String ext = StringUtils::ToLower(PathUtils::ToUtf8(path.extension()));
			if (ext == ".fbx")
				return EMeshLoader::kFbx;
			if (ext == ".gltf" || ext == ".glb")
				return EMeshLoader::kGltf;
			return std::nullopt;
		}

		void CopyGltfDependencies(const Path &source_gltf_path, const fs::path &copied_gltf_path)
		{
			for (const auto &uri: GltfParser::CollectExternalDependencyUris(source_gltf_path))
			{
				const fs::path source_path = fs::path(source_gltf_path).parent_path() / PathUtils::FromUtf8(uri);
                const fs::path destination_path =
                        (copied_gltf_path.parent_path() / PathUtils::FromUtf8(uri)).lexically_normal();
                if (!destination_path.parent_path().empty())
					FileManager::CreateDirectory(destination_path.parent_path());
				FileManager::CopyFile(source_path, destination_path);
			}
		}

    }
    namespace
    {
        String ResolveAuthoringSource(const AssetStorage &storage, StringView owner_uri, const String &source)
        {
            if (source.empty())
            {
                return {};
            }
            if (PathUtils::IsSystemPath(source))
            {
                const String uri = storage.GetUri(PathUtils::FromUtf8(source));
                return uri.empty() ? source : uri;
            }
            String normalized_source = source;
            std::replace(normalized_source.begin(), normalized_source.end(), '\\', '/');
            const String logical = normalized_source.find('/') != String::npos
                ? normalized_source : String(owner_uri.substr(0u, owner_uri.find_last_of('/') + 1u)) + normalized_source;
            String validated;
            String canonical;
            return AssetStorage::NormalizeUri(logical, validated, AssetStorage::GetDomain(owner_uri)) &&
                   PathUtils::NormalizeLogicalAssetUri(validated, canonical) ? canonical : String{};
        }

        struct AuthoringDocumentMove
        {
            AssetRecord _before;
            AssetRecord _after;
            Path _before_path;
            Path _after_path;
            String _before_bytes;
            String _after_bytes;
            String _source_key;
            String _source_uri;
            bool _written = false;
        };

        class AuthoringSourceSaxHandler final : public rapidjson::BaseReaderHandler<rapidjson::UTF8<>, AuthoringSourceSaxHandler>
        {
        public:
            bool StartObject()
            {
                if (_depth == 0u)
                    _saw_root_object = true;
                ++_depth;
                _expect_source_key = ESourceKey::kNone;
                return true;
            }
            bool EndObject(rapidjson::SizeType)
            {
                if (_depth > 0u)
                    --_depth;
                _expect_source_key = ESourceKey::kNone;
                return true;
            }
            bool StartArray()
            {
                ++_depth;
                _expect_source_key = ESourceKey::kNone;
                return true;
            }
            bool EndArray(rapidjson::SizeType)
            {
                if (_depth > 0u)
                    --_depth;
                _expect_source_key = ESourceKey::kNone;
                return true;
            }
            bool Key(const char *str, rapidjson::SizeType length, bool)
            {
                _expect_source_key = ESourceKey::kNone;
                if (_depth == 1u)
                {
                    const StringView key(str, length);
                    if (key == "_file")
                        _expect_source_key = ESourceKey::kFile;
                    else if (key == "_source_file")
                        _expect_source_key = ESourceKey::kSourceFile;
                }
                return true;
            }
            bool String(const char *str, rapidjson::SizeType length, bool)
            {
                if (_expect_source_key == ESourceKey::kFile && !_has_file)
                {
                    _has_file = true;
                    _file_value.assign(str, length);
                }
                else if (_expect_source_key == ESourceKey::kSourceFile && !_has_source_file)
                {
                    _has_source_file = true;
                    _source_file_value.assign(str, length);
                }
                _expect_source_key = ESourceKey::kNone;
                return true;
            }
            bool Default()
            {
                _expect_source_key = ESourceKey::kNone;
                return true;
            }

            bool _saw_root_object = false;
            bool _has_file = false;
            bool _has_source_file = false;
            Ailu::String _file_value;
            Ailu::String _source_file_value;

        private:
            enum class ESourceKey : u8
            {
                kNone,
                kFile,
                kSourceFile,
            };

            u32 _depth = 0u;
            ESourceKey _expect_source_key = ESourceKey::kNone;
        };

        bool ReadFileBytes(const Path &path, String &out_bytes)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            if (!input)
                return false;
            const std::streamoff size = input.tellg();
            if (size < 0)
                return false;
            out_bytes.resize(static_cast<size_t>(size));
            input.seekg(0, std::ios::beg);
            if (size > 0 && !input.read(out_bytes.data(), size))
                return false;
            return !input.bad();
        }

        bool ReadAuthoringSourceUri(const AssetStorage &storage, const AssetRecord &record, String &reusable_bytes, String &out_source_uri)
        {
            out_source_uri.clear();
            if (!ReadFileBytes(storage.ResolvePath(record._uri), reusable_bytes))
                return false;
            rapidjson::MemoryStream stream(reusable_bytes.data(), reusable_bytes.size());
            rapidjson::Reader reader;
            AuthoringSourceSaxHandler handler;
            const rapidjson::ParseResult parsed = reader.Parse<rapidjson::kParseValidateEncodingFlag>(stream, handler);
            if (parsed.IsError() || !handler._saw_root_object)
                return false;
            const String *source = nullptr;
            if (handler._has_file)
                source = &handler._file_value;
            else if (handler._has_source_file)
                source = &handler._source_file_value;
            if (source == nullptr)
                return true;
            out_source_uri = ResolveAuthoringSource(storage, record._uri, *source);
            return source->empty() || !out_source_uri.empty();
        }

        bool ReadAuthoringDocument(const AssetStorage &storage, const AssetRecord &record, AuthoringDocumentMove &document)
        {
            document._before = record;
            document._after = record;
            document._before_path = storage.ResolvePath(record._uri);
            document._after_path = document._before_path;
            if (!ReadFileBytes(document._before_path, document._before_bytes))
            {
                return false;
            }
            rapidjson::Document json;
            json.Parse<rapidjson::kParseValidateEncodingFlag>(document._before_bytes.data(), document._before_bytes.size());
            if (json.HasParseError() || !json.IsObject())
            {
                return false;
            }
            for (const char *key : {"_file", "_source_file"})
            {
                const auto field = json.FindMember(key);
                if (field != json.MemberEnd() && field->value.IsString())
                {
                    const String source(field->value.GetString(), field->value.GetStringLength());
                    document._source_key = key;
                    document._source_uri = ResolveAuthoringSource(storage, record._uri, source);
                    if (!source.empty() && document._source_uri.empty())
                    {
                        return false;
                    }
                    break;
                }
            }
            return true;
        }

        bool RewriteAuthoringDocument(AuthoringDocumentMove &document, const String &source_uri)
        {
            rapidjson::Document json;
            json.Parse<rapidjson::kParseValidateEncodingFlag>(document._before_bytes.data(), document._before_bytes.size());
            if (json.HasParseError() || !json.IsObject())
            {
                return false;
            }
            bool changed = false;
            if (document._after._name != document._before._name && json.HasMember("_header") && json["_header"].IsObject())
            {
                auto &header = json["_header"];
                if (header.HasMember("_asset_name"))
                {
                    header["_asset_name"].SetString(document._after._name.c_str(), static_cast<rapidjson::SizeType>(document._after._name.size()),
                                                   json.GetAllocator());
                    changed = true;
                }
            }
            if (!document._source_key.empty() && !source_uri.empty())
            {
                auto &field = json[document._source_key.c_str()];
                const String original(field.GetString(), field.GetStringLength());
                const String stored_source = MakeStoredExternalAssetPath(source_uri, document._after._uri);
                if (original != stored_source)
                {
                    field.SetString(stored_source.c_str(), static_cast<rapidjson::SizeType>(stored_source.size()), json.GetAllocator());
                    changed = true;
                }
                document._after._source_reference = source_uri;
            }
            if (changed)
            {
                rapidjson::StringBuffer buffer;
                rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
                json.Accept(writer);
                document._after_bytes.assign(buffer.GetString(), buffer.GetSize());
            }
            return true;
        }
    }

    bool AssetEditor::ResolveWritablePath(StringView input, String &asset_uri, Path &system_path, String &error) const
    {
        asset_uri.clear();
        system_path.clear();
        error.clear();
        if (!_incomplete_batch_id.empty() || !_system._impl->_project_mounted || _system._impl->_read_only || _system._impl->_is_shutting_down)
        {
            error = "A writable mounted project is required";
            return false;
        }
        if (!input.starts_with("project://") || !AssetSystem::TryNormalizeAssetUri(input, asset_uri, EAssetDomain::kProject) ||
            !asset_uri.starts_with("project://") || !AssetSystem::TryResolveAssetUri(asset_uri, system_path, EAssetDomain::kProject))
        {
            error = "Expected a project:// asset document URI";
            return false;
        }
        std::error_code ec;
        system_path = fs::absolute(system_path, ec).lexically_normal();
        if (ec)
        {
            error = "Asset path cannot be resolved";
            return false;
        }
        fs::path cursor = system_path.root_path();
        for (const auto &part : system_path.relative_path())
        {
            const WString text = part.wstring();
            if (text.empty() || text.back() == L'.' || text.back() == L' ' ||
                std::any_of(text.begin(), text.end(), [](wchar_t value)
                    { return value < 32 || WStringView(L"<>:\"|?*").find(value) != WStringView::npos; }))
            {
                error = "Asset path contains an invalid Win32 filename component";
                return false;
            }
            WString base = text.substr(0u, text.find(L'.'));
            while (!base.empty() && base.back() == L' ')
            {
                base.pop_back();
            }
            std::transform(base.begin(), base.end(), base.begin(), [](wchar_t value) { return static_cast<wchar_t>(std::towupper(value)); });
            if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL" ||
                (base.size() == 4u && (base.starts_with(L"COM") || base.starts_with(L"LPT")) &&
                 ((base[3] >= L'1' && base[3] <= L'9') || base[3] == L'\u00b9' || base[3] == L'\u00b2' || base[3] == L'\u00b3')))
            {
                error = "Asset path names a reserved Win32 device";
                return false;
            }
            cursor /= part;
            const DWORD attributes = GetFileAttributesW(cursor.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
            {
                error = "Writable asset paths must not use reparse aliases";
                return false;
            }
        }
        return true;
    }

    bool AssetEditor::SaveDatabase(EAssetDomain domain, const AssetRecord *pending_asset, std::span<const Guid> excluded_guids)
    {
        if (!_incomplete_batch_id.empty())
            return false;
        PersistedIndexState next_index;
        if (!WriteDatabase(domain, pending_asset, excluded_guids, next_index))
            return false;
        InstallPersistedIndex(domain, std::move(next_index));
        return true;
    }

    bool AssetEditor::WriteDatabase(EAssetDomain domain, const AssetRecord *pending_asset, std::span<const Guid> excluded_guids,
                                    PersistedIndexState &next_index)
    {
        CpuDiagnosticScope diagnostic_scope("asset.save_database");
        PROFILE_BLOCK_CPU("asset.save_database");
        const AssetRecord *pending[] = {pending_asset};
        String text;
        return SerializeDatabase(domain, std::span<const AssetRecord *const>(pending, pending_asset ? 1u : 0u), excluded_guids, text, next_index)
            && WriteDatabaseText(domain, text, next_index);
    }

    bool AssetEditor::SerializeDatabase(EAssetDomain domain, std::span<const AssetRecord *const> pending, std::span<const Guid> excluded_guids,
                                        String &text, PersistedIndexState &next_index)
    {
        const auto *mount = _system._impl->_storage.FindMount(domain);
        if (mount == nullptr || _system._impl->_storage.IsReadOnly(domain))
        {
            return false;
        }
        Map<String, const AssetRecord *> pending_by_uri;
        std::set<Guid> pending_guids;
        for (const auto *record : pending)
        {
            if (record == nullptr || record->_domain != domain || record->_sub_asset
                || !pending_by_uri.emplace(record->_uri, record).second || !pending_guids.insert(record->_guid).second)
                return false;
        }
        const PersistedIndexState *previous_index = nullptr;
        const auto previous = _persisted_indices.find(domain);
        if (previous != _persisted_indices.end() && previous->second._valid && previous->second._path == mount->_database_path
            && previous->second._file == FingerprintFile(mount->_database_path))
            previous_index = &previous->second;
        try
        {
            next_index._path = mount->_database_path;
            next_index._valid = true;
        }
        catch (...)
        {
            next_index._valid = false;
        }
        CpuDiagnosticScope serialize_scope("asset.database.serialize");
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.SetFormatOptions(rapidjson::kFormatSingleLineArray);
        writer.StartObject();
        writer.Key("assets");
        writer.StartArray();
        u64 entries_written = 0u;
        const auto write_entry = [&writer, &entries_written, &next_index, previous_index](const Guid &guid, StringView uri, const Type *type)
        {
            ++entries_written;
            writer.StartObject();
            writer.Key("guid");
            const String &guid_str = guid.ToString();
            writer.String(guid_str.c_str(), static_cast<rapidjson::SizeType>(guid_str.size()));
            writer.Key("path");
            writer.String(uri.data(), static_cast<rapidjson::SizeType>(uri.size()));
            writer.Key("type");
            const String type_name = AssetTypeName(type);
            writer.String(type_name.c_str(), static_cast<rapidjson::SizeType>(type_name.size()));
            writer.EndObject();
            // A whole-index write may contain Create-only records; carry forward only previously proven documents.
            if (next_index._valid && previous_index != nullptr)
            {
                try
                {
                    const auto proven = previous_index->_entries.find(guid);
                    if (proven != previous_index->_entries.end() && proven->second._uri == uri && proven->second._type == type)
                        next_index._entries.emplace(guid, proven->second);
                }
                catch (...)
                {
                    next_index._valid = false;
                    next_index._entries.clear();
                }
            }
        };
        auto pending_cursor = pending_by_uri.begin();
        for (const auto &[uri, guid] : _system._impl->_database._uri_to_guid)
        {
            const auto record_it = _system._impl->_database._records.find(guid);
            if (record_it == _system._impl->_database._records.end())
                continue;
            const auto &record = record_it->second;
            if (record._domain != domain || record._sub_asset)
                continue;
            // Deferred owners have no document yet. Include them only in the transaction that writes it.
            if (_new_deferred_assets.contains(record._guid) && !pending_guids.contains(record._guid))
                continue;
            if (pending_guids.contains(record._guid) ||
                std::find(excluded_guids.begin(), excluded_guids.end(), record._guid) != excluded_guids.end())
                continue;
            while (pending_cursor != pending_by_uri.end() && pending_cursor->first < record._uri)
            {
                const auto &item = *pending_cursor++->second;
                write_entry(item._guid, item._uri, item._type);
            }
            write_entry(record._guid, record._uri, record._type);
        }
        while (pending_cursor != pending_by_uri.end())
        {
            const auto &item = *pending_cursor++->second;
            write_entry(item._guid, item._uri, item._type);
        }
        writer.EndArray();
        writer.EndObject();
        serialize_scope.Finish();
        CpuDiagnosticCollector::Count("asset.database.entries_scanned", _system._impl->_database._uri_to_guid.size());
        CpuDiagnosticCollector::Count("asset.database.entries_written", entries_written);
        CpuDiagnosticCollector::Count("asset.database.serialized_bytes", buffer.GetSize());
        CpuDiagnosticCollector::Count("asset.db_entries_serialized", entries_written);
        text.assign(buffer.GetString(), buffer.GetSize());
        return true;
    }

    bool AssetEditor::WriteDatabaseText(EAssetDomain domain, StringView text, PersistedIndexState &next_index)
    {
        const auto *mount = _system._impl->_storage.FindMount(domain);
        if (mount == nullptr || _system._impl->_storage.IsReadOnly(domain))
            return false;
        CpuDiagnosticScope write_scope("asset.database.write", text.size());
        // A failed/rolled-back file transaction must not leave speculative proof behind.
        InvalidatePersistedIndex(domain);
        if (!SaveAssetTextAtomically(text, mount->_database_path))
            return false;
        CpuDiagnosticCollector::Count("asset.db_write_bytes", text.size());
        if (next_index._valid)
        {
            next_index._file = FingerprintFile(mount->_database_path);
            next_index._valid = next_index._file._valid;
        }
        return true;
    }
    bool AssetEditor::MovePath(StringView source_uri, StringView target_uri, bool directory)
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying)
            return false;
        String old_uri;
        String new_uri;
        String error;
        Path old_path;
        Path new_path;
        if (!ResolveWritablePath(source_uri, old_uri, old_path, error) || !ResolveWritablePath(target_uri, new_uri, new_path, error))
        {
            LOG_WARNING("Asset move rejected: {}", error);
            return false;
        }
        if (old_uri == new_uri)
        {
            return true;
        }
        while (old_uri.ends_with('/'))
        {
            old_uri.pop_back();
        }
        while (new_uri.ends_with('/'))
        {
            new_uri.pop_back();
        }
        const String old_prefix = old_uri + "/";
        const String new_prefix = new_uri + "/";
        std::error_code fs_error;
        if (old_uri == "project:" || new_uri == "project:" || new_uri.starts_with(old_prefix) ||
            (directory ? !fs::is_directory(old_path, fs_error) : !fs::is_regular_file(old_path, fs_error)) || fs_error ||
            fs::exists(new_path, fs_error) || fs_error || !fs::is_directory(new_path.parent_path(), fs_error) || fs_error)
        {
            return false;
        }
        Vector<AuthoringDocumentMove> documents;
        Vector<Guid> moved_guids;
        for (const auto &record : _system._impl->_database.Query(AssetQuery{EAssetDomain::kProject}))
        {
            if (record._sub_asset)
            {
                continue;
            }
            AuthoringDocumentMove document;
            if (!ReadAuthoringDocument(_system._impl->_storage, record, document))
            {
                LOG_WARNING("Asset move cannot validate source references in {}", record._uri);
                return false;
            }
            const bool moving = directory ? record._uri.starts_with(old_prefix) : record._uri == old_uri;
            if (moving)
            {
                document._after._uri = directory ? new_prefix + record._uri.substr(old_prefix.size()) : new_uri;
                document._after_path = _system._impl->_storage.ResolvePath(document._after._uri);
                if (!directory && PathUtils::GetFileName(record._uri, true) != PathUtils::GetFileName(new_uri, true))
                {
                    document._after._name = PathUtils::GetFileName(new_uri);
                }
                if (_system._impl->_database.Find(document._after._uri).has_value())
                {
                    return false;
                }
                moved_guids.push_back(record._guid);
            }
            documents.push_back(std::move(document));
        }
        if (!directory && moved_guids.size() != 1u)
        {
            return false;
        }
        Path old_sidecar;
        Path new_sidecar;
        if (!directory)
        {
            const String sidecar_uri = old_uri + ".almesh";
            const auto owner = std::find_if(documents.begin(), documents.end(), [&](const auto &doc) { return doc._before._uri == old_uri; });
            const bool shared = std::any_of(documents.begin(), documents.end(), [&](const auto &doc)
            {
                return doc._before._uri != old_uri && doc._source_uri == sidecar_uri;
            });
            if (owner != documents.end() && owner->_source_uri == sidecar_uri && !shared)
            {
                String checked;
                if (!ResolveWritablePath(sidecar_uri, checked, old_sidecar, error) ||
                    !ResolveWritablePath(new_uri + ".almesh", checked, new_sidecar, error) ||
                    !fs::is_regular_file(old_sidecar, fs_error) || fs_error || fs::exists(new_sidecar, fs_error) || fs_error)
                {
                    return false;
                }
            }
        }
        for (auto &document : documents)
        {
            const bool moving = document._before._uri != document._after._uri;
            String source = document._source_uri;
            if (directory && source.starts_with(old_prefix))
            {
                source = new_prefix + source.substr(old_prefix.size());
            }
            else if (!old_sidecar.empty() && source == old_uri + ".almesh")
            {
                source = new_uri + ".almesh";
            }
            if ((moving || source != document._source_uri) && !RewriteAuthoringDocument(document, source))
            {
                return false;
            }
        }
        fs::rename(old_path, new_path, fs_error);
        if (fs_error)
        {
            LOG_WARNING("Asset move failed: {}", fs_error.message());
            return false;
        }
        bool sidecar_moved = false;
        if (!old_sidecar.empty())
        {
            fs::rename(old_sidecar, new_sidecar, fs_error);
            sidecar_moved = !fs_error;
        }
        bool committed = old_sidecar.empty() || sidecar_moved;
        Vector<AssetRecord> updated;
        for (auto &document : documents)
        {
            if (!committed)
            {
                break;
            }
            if (!document._after_bytes.empty())
            {
                committed = SaveAssetTextAtomically(document._after_bytes, document._after_path);
                document._written = committed;
            }
            if (committed && (document._before._uri != document._after._uri || !document._after_bytes.empty()))
            {
                const auto result = _system._impl->_database.Update(document._after);
                committed = result._success;
                if (committed)
                {
                    updated.push_back(document._before);
                }
            }
        }
        committed = committed && SaveDatabase(EAssetDomain::kProject);
        if (!committed)
        {
            bool restored = true;
            for (const auto &record : updated)
            {
                restored = _system._impl->_database.Update(record)._success && restored;
            }
            for (const auto &document : documents)
            {
                if (document._written)
                {
                    restored = SaveAssetTextAtomically(document._before_bytes, document._after_path) && restored;
                }
            }
            if (sidecar_moved)
            {
                fs::rename(new_sidecar, old_sidecar, fs_error);
                restored = !fs_error && restored;
            }
            fs::rename(new_path, old_path, fs_error);
            restored = !fs_error && restored;
            LOG_ERROR("Asset move failed; rollback {}. source={} target={}", restored ? "completed" : "INCOMPLETE", old_uri, new_uri);
            return false;
        }
        for (const auto &document : documents)
        {
            if (document._source_uri != document._after._source_reference && !document._after._source_reference.empty() &&
                _system._impl->_asset_registry.FindHandle(document._after._guid).Resolve())
                _system.ReloadAsset(document._after._guid);
        }
        return true;
    }

    bool AssetEditor::DeletePath(StringView source_uri, bool directory)
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying)
            return false;
        String uri;
        String error;
        Path path;
        if (!ResolveWritablePath(source_uri, uri, path, error))
        {
            LOG_WARNING("Asset delete rejected: {}", error);
            return false;
        }
        String canonical;
        if (!PathUtils::NormalizeLogicalAssetUri(uri, canonical) || canonical == "project://")
        {
            return false;
        }
        uri = std::move(canonical);
        while (uri.ends_with('/'))
        {
            uri.pop_back();
        }
        if (!directory)
        {
            const auto record = _system._impl->_database.Find(uri);
            return record && !record->_sub_asset && Delete(std::span(&record->_guid, 1u));
        }

        const String prefix = uri + "/";
        Vector<Guid> removed_guids;
        String reusable_bytes;
        String source_ref_uri;
        for (const auto &record : _system._impl->_database.Query(AssetQuery{EAssetDomain::kProject}))
        {
            if (record._sub_asset)
                continue;
            if (record._uri.starts_with(prefix))
            {
                removed_guids.push_back(record._guid);
                continue;
            }
            if (!ReadAuthoringSourceUri(_system._impl->_storage, record, reusable_bytes, source_ref_uri))
            {
                LOG_WARNING("Asset delete cannot validate source references in {}", record._uri);
                return false;
            }
            if (source_ref_uri.starts_with(prefix))
            {
                LOG_WARNING("Asset delete refused: {} still references source {}", record._uri, source_ref_uri);
                return false;
            }
        }

        std::error_code fs_error;
        const bool exists = fs::exists(path, fs_error);
        if (fs_error || (exists && !fs::is_directory(path, fs_error)) || fs_error)
        {
            return false;
        }
        Path staged = path;
        staged += Path(".deleted-" + Guid::Generate().ToString());
        bool staged_document = false;
        if (exists)
        {
            fs::rename(path, staged, fs_error);
            if (fs_error)
            {
                return false;
            }
            staged_document = true;
        }
        const bool saved = SaveDatabase(EAssetDomain::kProject, nullptr, removed_guids);
        if (!saved)
        {
            bool restored = true;
            if (staged_document)
            {
                fs::rename(staged, path, fs_error);
                restored = !fs_error;
            }
            LOG_ERROR("Asset delete failed; rollback {}. source={}", restored ? "completed" : "INCOMPLETE", uri);
            return false;
        }
        if (!removed_guids.empty())
        {
            _system.UnregisterBatch(removed_guids, true);
            for (const Guid &guid : removed_guids)
                _import_settings.erase(guid);
            if (_system._impl->_storage.Cache() == nullptr || !_system._impl->_storage.Cache()->RemoveArtifacts(removed_guids))
            {
                for (const Guid &guid : removed_guids)
                    _system._impl->_pending_artifact_cleanup_guids.push(guid);
            }
        }
        if (staged_document)
        {
            fs::remove_all(staged, fs_error);
            if (fs_error)
            {
                LOG_ERROR("Asset delete committed; staged file cleanup failed at {}: {}", PathUtils::ToUtf8(staged), fs_error.message());
            }
        }
        return true;
    }

    bool AssetEditor::Delete(std::span<const Guid> guids)
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying || guids.empty())
            return false;

        struct DeleteTarget
        {
            AssetRecord _record;
            String _uri;
            Path _path;
            Path _staged_path;
            Path _sidecar_path;
            Path _staged_sidecar_path;
            String _source_uri;
            bool _exists = false;
            bool _staged_document = false;
            bool _staged_sidecar = false;
        };

        Vector<DeleteTarget> targets;
        targets.reserve(guids.size());
        std::unordered_set<Guid, GuidHasher> seen_guids;
        seen_guids.reserve(guids.size());
        String reusable_bytes;
        bool needs_sidecar_share_check = false;

        for (const Guid &guid : guids)
        {
            const auto record = _system._impl->_database.Find(guid);
            if (!record || record->_sub_asset || !seen_guids.insert(record->_guid).second)
                continue;

            String uri;
            String error;
            Path path;
            if (!ResolveWritablePath(record->_uri, uri, path, error))
            {
                LOG_WARNING("Asset delete rejected: {}", error);
                if (guids.size() == 1u)
                    return false;
                continue;
            }
            String canonical;
            if (!PathUtils::NormalizeLogicalAssetUri(uri, canonical) || canonical == "project://")
            {
                if (guids.size() == 1u)
                    return false;
                continue;
            }
            uri = std::move(canonical);
            while (uri.ends_with('/'))
                uri.pop_back();

            std::error_code fs_error;
            const bool exists = fs::exists(path, fs_error);
            if (fs_error || (exists && !fs::is_regular_file(path, fs_error)) || fs_error)
            {
                if (guids.size() == 1u)
                    return false;
                continue;
            }

            DeleteTarget target;
            target._record = *record;
            target._uri = std::move(uri);
            target._path = std::move(path);
            target._exists = exists;
            if (exists)
            {
                if (!ReadAuthoringSourceUri(_system._impl->_storage, target._record, reusable_bytes, target._source_uri))
                    target._source_uri.clear();
                if (target._source_uri == target._uri + ".almesh")
                    needs_sidecar_share_check = true;
            }
            targets.push_back(std::move(target));
        }

        if (targets.empty())
            return false;

        if (needs_sidecar_share_check)
        {
            std::unordered_set<String> removing_uris;
            std::unordered_set<String> candidate_sidecars;
            removing_uris.reserve(targets.size());
            for (const auto &target : targets)
            {
                removing_uris.insert(target._uri);
                if (target._source_uri == target._uri + ".almesh")
                    candidate_sidecars.insert(target._source_uri);
            }

            std::unordered_set<String> shared_sidecars;
            String other_source_uri;
            for (const auto &record : _system._impl->_database.Query(AssetQuery{EAssetDomain::kProject}))
            {
                if (record._sub_asset || removing_uris.contains(record._uri))
                    continue;
                if (ReadAuthoringSourceUri(_system._impl->_storage, record, reusable_bytes, other_source_uri) &&
                    candidate_sidecars.contains(other_source_uri))
                {
                    shared_sidecars.insert(other_source_uri);
                    if (shared_sidecars.size() == candidate_sidecars.size())
                        break;
                }
            }

            std::unordered_set<String> claimed_sidecars;
            for (auto &target : targets)
            {
                if (target._source_uri != target._uri + ".almesh" || shared_sidecars.contains(target._source_uri) ||
                    !claimed_sidecars.insert(target._source_uri).second)
                    continue;
                String checked;
                String error;
                if (!ResolveWritablePath(target._source_uri, checked, target._sidecar_path, error))
                {
                    if (targets.size() == 1u)
                        return false;
                    target._sidecar_path.clear();
                }
            }
        }

        Vector<DeleteTarget> staged_targets;
        staged_targets.reserve(targets.size());
        Vector<Guid> removed_guids;
        removed_guids.reserve(targets.size());
        const String delete_suffix = ".deleted-" + Guid::Generate().ToString();

        for (auto &target : targets)
        {
            std::error_code fs_error;
            if (target._exists)
            {
                target._staged_path = target._path;
                target._staged_path += Path(delete_suffix);
                fs::rename(target._path, target._staged_path, fs_error);
                if (fs_error)
                {
                    if (targets.size() == 1u)
                        return false;
                    continue;
                }
                target._staged_document = true;
            }
            if (!target._sidecar_path.empty() && fs::exists(target._sidecar_path, fs_error) && !fs_error)
            {
                target._staged_sidecar_path = target._sidecar_path;
                target._staged_sidecar_path += Path(delete_suffix);
                fs::rename(target._sidecar_path, target._staged_sidecar_path, fs_error);
                if (fs_error)
                {
                    if (target._staged_document)
                    {
                        std::error_code ignored;
                        fs::rename(target._staged_path, target._path, ignored);
                    }
                    if (targets.size() == 1u)
                        return false;
                    continue;
                }
                target._staged_sidecar = true;
            }
            removed_guids.push_back(target._record._guid);
            staged_targets.push_back(std::move(target));
        }

        if (removed_guids.empty())
            return false;

        if (!SaveDatabase(EAssetDomain::kProject, nullptr, removed_guids))
        {
            bool restored = true;
            for (const auto &target : staged_targets)
            {
                std::error_code fs_error;
                if (target._staged_sidecar)
                {
                    fs::rename(target._staged_sidecar_path, target._sidecar_path, fs_error);
                    restored = !fs_error && restored;
                }
                if (target._staged_document)
                {
                    fs::rename(target._staged_path, target._path, fs_error);
                    restored = !fs_error && restored;
                }
            }
            LOG_ERROR("Asset delete failed; rollback {}. count={}", restored ? "completed" : "INCOMPLETE", removed_guids.size());
            return false;
        }

        _system.UnregisterBatch(removed_guids, true);
        for (const Guid &guid : removed_guids)
            _import_settings.erase(guid);
        if (_system._impl->_storage.Cache() == nullptr || !_system._impl->_storage.Cache()->RemoveArtifacts(removed_guids))
        {
            for (const Guid &guid : removed_guids)
                _system._impl->_pending_artifact_cleanup_guids.push(guid);
        }

        for (const auto &target : staged_targets)
        {
            std::error_code fs_error;
            if (target._staged_sidecar)
            {
                fs::remove(target._staged_sidecar_path, fs_error);
                if (fs_error)
                {
                    LOG_ERROR("Asset delete committed; staged sidecar cleanup failed at {}: {}",
                              PathUtils::ToUtf8(target._staged_sidecar_path), fs_error.message());
                }
            }
            if (target._staged_document)
            {
                fs::remove(target._staged_path, fs_error);
                if (fs_error)
                {
                    LOG_ERROR("Asset delete committed; staged file cleanup failed at {}: {}",
                              PathUtils::ToUtf8(target._staged_path), fs_error.message());
                }
            }
        }
        return true;
    }


    namespace
    {
        AssetOperationResult AuthoringFailure(String code, String message)
        {
            return {._code = std::move(code), ._message = std::move(message)};
        }

    }

    // Exact rollback for the document, its durable mesh source and the project index of one save operation.
    struct AssetEditor::SaveFiles
    {
        struct File
        {
            Path _path;
            Path _backup_path;
            bool _existed = false;
            bool _changed = false;
            u32 _item = 0u;
        };
        Vector<File> _files;
        bool _committed = false;
        bool _retain_backups = false;
        String _batch_id;
        u32 _current_item = 0u;
        bool Remember(const Path &path)
        {
            CpuDiagnosticScope diagnostic_scope("asset.backup.remember");
            PROFILE_BLOCK_CPU("asset.backup.remember");
            for (const auto &existing : _files)
            {
                if (existing._path == path)
                    return true;
            }
            std::error_code error;
            File file;
            file._path = path;
            file._item = _current_item;
            file._existed = fs::exists(path, error);
            if (error)
                return false;
            if (file._existed)
            {
                file._backup_path = path;
                if (_batch_id.empty())
                    file._backup_path += Path(".save-backup-" + Guid::Generate().ToString());
                else
                    file._backup_path = AssetBatchInternal::Journal::BackupPath(path, _batch_id, _files.size());
            }
            _files.push_back(std::move(file));
            auto &stored = _files.back();
            if (stored._existed)
            {
                if (!CopyFileW(stored._path.c_str(), stored._backup_path.c_str(), TRUE))
                {
                    DeleteFileW(stored._backup_path.c_str());
                    _files.pop_back();
                    return false;
                }
                SetFileAttributesW(stored._backup_path.c_str(), FILE_ATTRIBUTE_NORMAL);
                CpuDiagnosticCollector::Count("asset.backup.files");
                if (CpuDiagnosticCollector::Current())
                {
                    const auto bytes = fs::file_size(stored._path, error);
                    if (!error)
                        CpuDiagnosticCollector::Count("asset.backup.bytes", bytes);
                }
            }
            return true;
        }
        void MarkWritten(const Path &path) noexcept
        {
            for (auto &file : _files)
            {
                if (file._path == path)
                {
                    file._changed = true;
                    return;
                }
            }
        }
        ~SaveFiles()
        {
            if (_retain_backups)
                return;
            CpuDiagnosticScope diagnostic_scope("asset.backup.cleanup_or_rollback");
            for (const auto &file : _files)
            {
                bool restored = true;
                if (!_committed && file._changed)
                {
                    restored = file._existed ? MoveFileExW(file._backup_path.c_str(), file._path.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE : DeleteFileW(file._path.c_str()) != FALSE;
                }
                if (!file._backup_path.empty() && restored)
                    DeleteFileW(file._backup_path.c_str());
                if (!restored)
                {
                    // Keep the exact backup for recovery if the operating system rejects restoration.
                    try
                    {
                        LOG_ERROR("Asset save rollback failed at {}; backup retained", PathUtils::ToUtf8(file._path));
                    }
                    catch (...) {}
                }
            }
        }
    };

    AssetEditor::AssetEditor(AssetSystem &system) : _system(system) {}

    AssetEditor::PersistedFileFingerprint AssetEditor::FingerprintFile(const Path &path) noexcept
    {
        const HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return {};
        BY_HANDLE_FILE_INFORMATION information{};
        const bool valid = GetFileInformationByHandle(file, &information) != FALSE
            && (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u;
        CloseHandle(file);
        if (!valid)
            return {};
        return {(static_cast<u64>(information.nFileSizeHigh) << 32u) | information.nFileSizeLow,
                (static_cast<u64>(information.ftLastWriteTime.dwHighDateTime) << 32u) | information.ftLastWriteTime.dwLowDateTime,
                (static_cast<u64>(information.nFileIndexHigh) << 32u) | information.nFileIndexLow, information.dwVolumeSerialNumber, true};
    }

    void AssetEditor::InvalidatePersistedIndex(EAssetDomain domain) noexcept
    {
        const auto found = _persisted_indices.find(domain);
        if (found != _persisted_indices.end())
        {
            found->second._valid = false;
            found->second._file = {};
            found->second._entries.clear();
        }
    }

    void AssetEditor::BeginPersistedIndexLoad(const AssetMount &mount) noexcept
    {
        InvalidatePersistedIndex(mount._domain);
        try
        {
            auto &index = _persisted_indices[mount._domain];
            index._path = mount._database_path;
            index._file = FingerprintFile(index._path);
        }
        catch (...)
        {
            InvalidatePersistedIndex(mount._domain);
        }
    }

    void AssetEditor::RememberLoadedIndexEntry(const AssetRecord &record, const PersistedFileFingerprint &before,
                                               bool document_identity_verified) noexcept
    {
        try
        {
            const auto found = _persisted_indices.find(record._domain);
            if (found == _persisted_indices.end() || !found->second._file._valid || record._sub_asset)
                return;
            const Path path = _system._impl->_storage.ResolvePath(record._uri);
            if (!before._valid)
                return;
            if (!document_identity_verified)
            {
                AssetDocumentHeader header;
                if (!LoadAssetDocumentHeader(path.wstring(), header) || header._format_version != kSerializedAssetDocumentVersion
                    || header._guid != record._guid.ToString() || FindAssetType(header._asset_type) != record._type)
                    return;
            }
            if (before == FingerprintFile(path))
                found->second._entries.insert_or_assign(record._guid, PersistedIndexEntry{record._uri, record._type, before});
        }
        catch (...)
        {
            // Proof is an optional optimization; it cannot turn successful metadata loading into a business failure.
            InvalidatePersistedIndex(record._domain);
        }
    }

    void AssetEditor::FinishPersistedIndexLoad(EAssetDomain domain) noexcept
    {
        const auto found = _persisted_indices.find(domain);
        if (found != _persisted_indices.end())
        {
            auto &index = found->second;
            index._valid = index._file._valid && index._file == FingerprintFile(index._path);
            if (!index._valid)
                index._entries.clear();
        }
    }

    bool AssetEditor::HasPersistedIndexEntry(const AssetRecord &record, const Path &document_path) noexcept
    {
        try
        {
            const auto found = _persisted_indices.find(record._domain);
            if (found == _persisted_indices.end() || !found->second._valid || record._sub_asset)
                return false;
            auto &index = found->second;
            if (index._file != FingerprintFile(index._path))
            {
                InvalidatePersistedIndex(record._domain);
                return false;
            }
            const auto entry = index._entries.find(record._guid);
            if (entry == index._entries.end() || entry->second._uri != record._uri || entry->second._type != record._type)
                return false;
            if (!entry->second._document._valid || entry->second._document != FingerprintFile(document_path))
            {
                index._entries.erase(entry);
                return false;
            }
            return true;
        }
        catch (...)
        {
            InvalidatePersistedIndex(record._domain);
            return false;
        }
    }

    bool AssetEditor::CanReuseSavedAsset(const Guid &guid, const String &uri, const Type *type, u64 expected_revision, String *current_document)
    {
        _system.RequireOwner();
        if (current_document)
            current_document->clear();
        try
        {
            const auto record = _system._impl->_database.Find(guid);
            if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying || _system._impl->_is_shutting_down
                || !record || record->_domain != EAssetDomain::kProject || record->_sub_asset || record->_uri != uri || record->_type != type
                || !_system._impl->_storage.FindMount(EAssetDomain::kProject))
                return false;
            const auto edit = _system._impl->_database.GetEditState(guid);
            const auto handle = _system._impl->_asset_registry.FindHandle(guid);
            const auto state = handle.ReadState();
            const auto snapshot = handle.ResolveMutableSnapshot();
            if (!edit || edit->IsDirty() || state._revision != expected_revision || state._state != EAssetLoadState::kReady
                || state._last_update_failed || !snapshot || snapshot->GetType() != type
                || !HasPersistedIndexEntry(*record, _system._impl->_storage.ResolvePath(uri)))
                return false;
            if (current_document)
            {
                // These handlers only inspect CPU properties and FinishAssetSave serializes JSON into the result; no file writes or readback.
                if (type != Material::StaticType() && type != Texture2D::StaticType())
                    return false;
                auto *handler = _system.FindAssetHandler(type);
                if (!handler)
                    return false;
                AssetSaveContext context;
                context._record = &*record;
                context._snapshot = snapshot;
                context._storage = &_system._impl->_storage;
                context._database = &_system._impl->_database;
                context._registry = &_system._impl->_asset_registry;
                context._import_setting = GetImportSetting(guid);
                context._system_path = _system._impl->_storage.ResolvePath(uri);
                context._metadata_only = true;
                const auto description = handler->Save(context);
                if (!description)
                    return false;
                *current_document = description._document;
            }
            return true;
        }
        catch (...)
        {
            if (current_document)
                current_document->clear();
            return false;
        }
    }

    void AssetEditor::RememberPersistedDocument(const AssetRecord &record, PersistedIndexState &index) noexcept
    {
        try
        {
            if (!index._valid || record._sub_asset)
                return;
            if (index._file != FingerprintFile(index._path))
            {
                index._valid = false;
                index._entries.clear();
                return;
            }
            const Path path = _system._impl->_storage.ResolvePath(record._uri);
            const auto document = FingerprintFile(path);
            AssetDocumentHeader header;
            if (!document._valid || !LoadAssetDocumentHeader(path.wstring(), header)
                || header._format_version != kSerializedAssetDocumentVersion || header._guid != record._guid.ToString()
                || FindAssetType(header._asset_type) != record._type || document != FingerprintFile(path))
            {
                index._valid = false;
                index._entries.clear();
                return;
            }
            index._entries.insert_or_assign(record._guid, PersistedIndexEntry{record._uri, record._type, document});
        }
        catch (...)
        {
            index._valid = false;
            index._entries.clear();
        }
    }

    void AssetEditor::InstallPersistedIndex(EAssetDomain domain, PersistedIndexState &&index) noexcept
    {
        try
        {
            _persisted_indices.insert_or_assign(domain, std::move(index));
        }
        catch (...)
        {
            InvalidatePersistedIndex(domain);
        }
    }

    bool AssetEditor::PrepareChildren(const AssetRecord &record, AssetLoadResult &candidate, bool create_missing)
    {
        if (auto *mesh = dynamic_cast<Mesh *>(candidate._object.get()))
        {
            String error;
            if (create_missing && candidate._object != _system.GetHandle<Object>(record._guid).ResolveMutableSnapshot() &&
                !ResolveEmbeddedMaterialIdentitiesForDocument(*mesh, _system._impl->_storage.ResolvePath(record._uri), error))
                return false;
            candidate._sub_assets = _system.BuildEmbeddedMaterialCandidates(record, std::dynamic_pointer_cast<Mesh>(candidate._object));
        }
        else if (auto *atlas = dynamic_cast<SpriteAtlas *>(candidate._object.get()))
        {
            Vector<SubAssetLoadResult> children;
            std::set<ObjectId> sprite_ids;
            for (size_t index = 0u; index < atlas->Sprites().size(); ++index)
            {
                const auto &sprite = atlas->Sprites()[index];
                if (!sprite || !sprite_ids.insert(sprite->ID()).second)
                    return false;
                SubAssetLoadResult child;
                child._object = sprite;
                child._name = sprite->Name();
                const auto prepared = std::find_if(candidate._sub_assets.begin(), candidate._sub_assets.end(), [&sprite](const auto &value)
                {
                    return value._object == sprite;
                });
                if (prepared != candidate._sub_assets.end())
                    child = *prepared;
                else
                {
                    const auto identity = _system._impl->_asset_registry.FindCurrent(sprite->ID());
                    const auto previous = _system._impl->_database.Find(identity._guid);
                    if (previous && previous->_sub_asset && previous->_sub_asset->_owner_guid == record._guid)
                    {
                        child._guid = previous->_guid;
                        child._local_id = previous->_sub_asset->_local_id;
                    }
                }
                if (child._guid.IsEmpty())
                {
                    if (!create_missing)
                        return false;
                    do
                    {
                        child._guid = Guid::Generate();
                    }
                    while (_system._impl->_database.Find(child._guid));
                    child._local_id = child._guid.ToString();
                }
                children.push_back(std::move(child));
            }
            candidate._sub_assets = std::move(children);
        }
        std::set<Guid> guids;
        std::set<String> local_ids;
        for (const auto &child : candidate._sub_assets)
        {
            if (!child._object || child._guid.IsEmpty() || child._local_id.empty() || child._guid == record._guid ||
                !guids.insert(child._guid).second || !local_ids.insert(child._local_id).second)
                return false;
            const auto existing = _system._impl->_database.Find(child._guid);
            if (existing && (!existing->_sub_asset || existing->_sub_asset->_owner_guid != record._guid ||
                existing->_sub_asset->_local_id != child._local_id || existing->_type != child._object->GetType()))
                return false;
        }
        return true;
    }

    bool AssetEditor::DescribeCandidate(const AssetRecord &record, AssetLoadResult &candidate, String &error) const
    {
        auto *handler = _system.FindAssetHandler(record._type);
        if (!handler)
        {
            error = "No handler is registered for the candidate type";
            return false;
        }
        AssetSaveContext context;
        context._record = &record;
        context._snapshot = candidate._object;
        context._storage = &_system._impl->_storage;
        context._database = &_system._impl->_database;
        context._registry = &_system._impl->_asset_registry;
        context._sub_assets = candidate._sub_assets;
        context._import_setting = candidate._import_setting ? candidate._import_setting.get() : GetImportSetting(record._guid);
        context._system_path = _system._impl->_storage.ResolvePath(record._uri);
        context._metadata_only = true;
        const auto description = handler->Save(context);
        if (!description)
        {
            error = description._error;
            return false;
        }
        if (const auto scene_document = std::dynamic_pointer_cast<SceneAssetDocument>(candidate._object))
        {
            auto published = candidate._object == _system.GetHandle<Object>(record._guid).ResolveMutableSnapshot()
                ? MakeRef<SceneAssetDocument>(*scene_document) : scene_document;
            published->_header._guid = record._guid.ToString();
            if (FindAssetType(published->_header._asset_type) != SceneAssetDocument::StaticType())
            {
                published->_header._asset_type = AssetTypeName(record._type);
            }
            published->_header._asset_name = record._name;
            published->_header._dependencies = description._dependencies;
            candidate._object = std::move(published);
        }
        const String type_name = AssetTypeName(record._type);
        const auto extracted = ExtractAssetDocumentReferences(type_name, description._document);
        candidate._residency = _system.PrepareVersionResidency(record._guid, type_name, extracted, error);
        if (!candidate._residency)
            return false;
        candidate._dependencies = description._dependencies;
        candidate._dependency_origins = ExtractDependencyOrigins(extracted);
        candidate._dependency_state = description._dependency_state;
        candidate._source_reference = description._mesh_sidecar ? record._uri + ".almesh" : description._source_reference;
        return true;
    }

    AssetOperationResult AssetEditor::Create(const String &uri, Ref<Object> object, bool overwrite, StringView source_reference)
    {
        return CreateImpl(uri, std::move(object), overwrite, source_reference, false);
    }

    AssetOperationResult AssetEditor::CreateDeferred(const AssetCreateRequest &request, std::span<const AssetDependency> dependencies)
    {
        _system.RequireOwner();
        if (!request._external_source_path.empty() && request._expected_source_hash.empty() && !request._allow_unverified_external_source)
            return AuthoringFailure("asset_source_unproven", "Deferred external sources require an expected SHA-256");
        if (request._external_source_path.empty() && !request._expected_source_hash.empty())
            return AuthoringFailure("asset_source_unproven", "Expected source hash requires an external source");
        if (!request._object || (request._object->GetType() != Mesh::StaticType()
            && request._object->GetType() != Material::StaticType() && request._object->GetType() != Texture2D::StaticType()))
            return AuthoringFailure("asset_type_unsupported", "Deferred creation supports Mesh, Material and Texture2D only");

        // Meshes with embedded materials require child identities and cannot use this path.
        if (const auto mesh = std::dynamic_pointer_cast<Mesh>(request._object))
        {
            for (const auto &material : mesh->GetCacheMaterials())
                if (material._asset_guid.IsEmpty())
                    return AuthoringFailure("asset_children_unsupported", "Deferred meshes cannot contain embedded materials");
        }

        AssetRecord record;
        AssetLoadResult candidate;
        const auto preparation = PrepareCreate(request._uri, request._object, request._overwrite, request._source_reference,
                                               request._import_setting, record, candidate, false);
        if (!preparation)
            return preparation;
        if (!_system._impl->_database.Children(record._guid).empty())
            return AuthoringFailure("asset_children_unsupported", "Deferred creation cannot replace an owner with child assets");
        const auto revision = _system._impl->_asset_registry.FindHandle(record._guid).GetRevision();
        if (request._expected_snapshot_revision && *request._expected_snapshot_revision != revision)
            return AuthoringFailure("asset_stale_revision", "Asset changed before deferred publication");

        AssetReferenceExtraction extracted;
        std::set<Guid> seen;
        for (const auto &dependency : dependencies)
        {
            if (dependency._guid.IsEmpty() || dependency._guid == record._guid)
                return AuthoringFailure("asset_dependency_invalid", "Deferred dependencies must identify another asset");
            if (!seen.insert(dependency._guid).second)
                continue;
            AssetReference reference;
            reference._guid = dependency._guid;
            reference._dependency_type = dependency._type;
            reference._kind = dependency._type == EAssetDependencyType::kBuild
                ? EAssetReferenceKind::kBuildInput : EAssetReferenceKind::kRuntimeRequired;
            reference._origin_field = "deferred";
            extracted._references.push_back(std::move(reference));
            candidate._dependencies.push_back(dependency);
        }
        String error;
        candidate._residency = _system.PrepareVersionResidency(record._guid, AssetTypeName(record._type), extracted, error);
        if (!candidate._residency)
            return AuthoringFailure("asset_candidate_invalid", std::move(error));
        candidate._dependency_origins = ExtractDependencyOrigins(extracted);
        candidate._dependency_state = EAssetDependencyState::kComplete;

        auto edit_state = EditState(record._guid);
        edit_state.MarkModified();
        const bool new_owner = !_system._impl->_database.Find(record._guid).has_value();
        const bool inserted_deferred = _deferred_assets.insert(record._guid).second;
        const bool inserted_new = new_owner && _new_deferred_assets.insert(record._guid).second;
        Vector<AssetPublishedEvent> events;
        const auto result = _system.CommitCandidate(record, std::move(candidate), EAssetUpdateReason::kArtifactChanged, 0u, revision, &events);
        if (!result)
        {
            if (inserted_deferred)
                _deferred_assets.erase(record._guid);
            if (inserted_new)
                _new_deferred_assets.erase(record._guid);
            return result;
        }
        _system._impl->_database._edit_states.at(record._guid) = edit_state;
        if (request._external_source_path.empty())
            _deferred_sources.erase(record._guid);
        else
            _deferred_sources.insert_or_assign(record._guid, DeferredSource{request._external_source_path, request._expected_source_hash});
        _system.RefreshDirtyResidency(record._guid);
        _system.NotifyPublishedGroup(events);
        return result;
    }

    bool AssetEditor::DiscardDeferred(const Guid &guid, u64 expected_revision)
    {
        _system.RequireOwner();
        if (!_new_deferred_assets.contains(guid) || !_deferred_assets.contains(guid) || _system._impl->_is_committing
            || _system._impl->_is_notifying || _system._impl->_is_shutting_down || !_incomplete_batch_id.empty())
            return false;
        const auto record = _system._impl->_database.Find(guid);
        const auto handle = _system._impl->_asset_registry.FindHandle(guid);
        if (!record || record->_sub_asset || handle.GetRevision() != expected_revision
            || !_system._impl->_database.Children(guid).empty())
            return false;
        const auto residency = _system._impl->_asset_registry.QueryResidency(handle);
        const auto dirty_pins = residency._counts[static_cast<size_t>(EAssetPinReason::kEditorDirty)];
        if (!residency._active || residency._pin_count != dirty_pins)
            return false;
        // Unregister can otherwise queue itself behind a render boundary. Reject here so a failed discard never runs later.
        if (Render::g_pGfxContext && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Discard deferred asset"))
            return false;
        _system.Unregister(guid, true);
        if (_system._impl->_database.Find(guid))
            return false;
        _deferred_assets.erase(guid);
        _new_deferred_assets.erase(guid);
        _deferred_sources.erase(guid);
        return true;
    }

    AssetOperationResult AssetEditor::CreateAndSave(const String &uri, Ref<Object> object, bool overwrite, StringView source_reference,
                                                   const ImportSetting *setting)
    {
        return CreateImpl(uri, std::move(object), overwrite, source_reference, true, setting);
    }

    void AssetEditor::PrepareImmutableSource(const AssetCreateRequest &request, AssetRecord &record, PreparedSource &prepared_source,
                                             const AssetBatchInternal::CryptoProvider &crypto, AssetBatchInternal::FileHashProofCache &hashes)
    {
        using namespace AssetBatchInternal;
        CpuDiagnosticScope diagnostic_scope("asset.prepare_immutable_source");
        if (request._external_source_path.empty() && !request._expected_source_hash.empty())
            throw std::runtime_error("Expected source hash requires an external source");
        const auto deferred = _deferred_sources.find(record._guid);
        if (deferred != _deferred_sources.end() && deferred->second._expected_hash.empty())
            throw std::runtime_error("Deferred external source is unverified; publish a verified original before saving");
        if (deferred != _deferred_sources.end() && request._external_source_path != deferred->second._external_path)
            throw std::runtime_error("Deferred external source differs from the registered source");
        String error;
        if (!request._external_source_path.empty())
        {
            String seed;
            Path ignored;
            if (!ResolveWritablePath(request._source_reference, seed, ignored, error))
                throw std::runtime_error("Batch source_reference must be a project URI");
            const auto before = FingerprintFile(request._external_source_path);
            ContentIdentity source;
            if (!before._valid || !IdentifyFile(crypto, hashes, request._external_source_path, source)
                || !source._exists
                || before != FingerprintFile(request._external_source_path))
                throw std::runtime_error("Batch external source changed while hashing");
            if (!request._expected_source_hash.empty() && source._hash != request._expected_source_hash)
                throw std::runtime_error("External source hash changed before save");
            if (deferred != _deferred_sources.end() && source._hash != deferred->second._expected_hash)
                throw std::runtime_error("Deferred external source changed before save");
            const size_t slash = seed.find_last_of('/');
            const size_t dot = seed.find_last_of('.');
            const bool extension = dot != String::npos && dot > slash;
            const String stem = seed.substr(slash + 1u, extension ? dot - slash - 1u : String::npos);
            String role;
            for (const unsigned char character : stem)
            {
                if ((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || character == '_' || character == '-')
                    role.push_back(static_cast<char>(character));
                if (role.size() == 8u)
                    break;
            }
            if (role.empty())
                role = "source";
            const String source_uri = seed.substr(0u, slash + 1u) + role + "_" + source._hash.substr(0u, 32u) + "_"
                + std::to_string(source._size) + (extension ? seed.substr(dot) : String{});
            if (!ResolveWritablePath(source_uri, record._source_reference, prepared_source._owned_path, error))
                throw std::runtime_error("Batch immutable source path is invalid");
            prepared_source._external_path = request._external_source_path;
            prepared_source._hash = source._hash;
            prepared_source._size = source._size;
            ContentIdentity existing_source;
            if (!IdentifyFile(crypto, hashes, prepared_source._owned_path, existing_source) || (existing_source._exists
                && (existing_source != source || !EqualFiles(request._external_source_path, prepared_source._owned_path))))
                throw std::runtime_error("Immutable source hash collision or conflicting bytes");
        }
        else if (!record._source_reference.empty())
        {
            prepared_source._owned_path = _system._impl->_storage.ResolvePath(record._source_reference);
            const auto before = FingerprintFile(prepared_source._owned_path);
            ContentIdentity source;
            if (!before._valid || !IdentifyFile(crypto, hashes, prepared_source._owned_path, source) || !source._exists
                || before != FingerprintFile(prepared_source._owned_path))
                throw std::runtime_error("Batch existing source is missing or changed while verifying");
            prepared_source._hash = source._hash;
            prepared_source._size = source._size;
        }
        else if (request._object && request._object->GetType() == Texture2D::StaticType())
            throw std::runtime_error("Batch Texture requires a durable source");
    }

    void AssetEditor::CopyImmutableSource(const PreparedSource &prepared_source, const AssetBatchInternal::CryptoProvider &crypto,
                                          AssetBatchInternal::FileHashProofCache &hashes, bool batch_diagnostics)
    {
        using namespace AssetBatchInternal;
        if (!prepared_source._external_path.empty())
        {
            CpuDiagnosticScope copy_scope("asset.copy_external_source", prepared_source._size);
            const auto before = FingerprintFile(prepared_source._external_path);
            ContentIdentity source, target;
            if (!before._valid || !IdentifyFile(crypto, hashes, prepared_source._external_path, source)
                || source._hash != prepared_source._hash
                || source._size != prepared_source._size || !IdentifyFile(crypto, hashes, prepared_source._owned_path, target))
                throw std::runtime_error("Batch source changed before copy");
            if (target._exists)
            {
                if (target != source || !EqualFiles(prepared_source._external_path, prepared_source._owned_path))
                    throw std::runtime_error("Immutable source hash collision or conflicting bytes");
            }
            else
            {
                std::error_code ec;
                fs::create_directories(prepared_source._owned_path.parent_path(), ec);
                if (ec || !CopyAtomically(prepared_source._external_path, prepared_source._owned_path, false))
                    throw std::runtime_error("Batch source copy failed");
                CpuDiagnosticCollector::Count("asset.source_copy_files");
                CpuDiagnosticCollector::Count(batch_diagnostics ? "asset.batch.source_copy_files" : "asset.single_source.copy_files");
                CpuDiagnosticCollector::Count("asset.source_copy_bytes", prepared_source._size);
                CpuDiagnosticCollector::Count(batch_diagnostics ? "asset.batch.source_copy_bytes" : "asset.single_source.copy_bytes",
                                              prepared_source._size);
            }
            // Batch validation consumes this proof again; ordinary singles have no later source-proof consumer.
            if (before != FingerprintFile(prepared_source._external_path)
                || !IdentifyFile(crypto, hashes, prepared_source._owned_path, target, batch_diagnostics) || target != source)
                throw std::runtime_error("Batch source changed during copy");
        }
    }

    void AssetEditor::AcknowledgeImmutableSource(const PreparedSource &source) noexcept
    {
        try
        {
            if (!source._external_path.empty() && !source._owned_path.empty())
            {
                if (auto *watcher = AssetSystem::GetFileWatchService())
                    watcher->AcknowledgeWrite(source._owned_path);
            }
        }
        catch (...) {}
    }

    AssetOperationResult AssetEditor::CreateAndSave(const AssetCreateRequest &request)
    {
        SingleSaveContext context;
        return CreateAndSaveSingle(request, context);
    }

    AssetBatchSaveResult AssetEditor::CreateAndSaveSequential(std::span<const AssetCreateRequest> requests)
    {
        _system.RequireOwner();
        CpuDiagnosticScope diagnostic_scope("asset.sequential.save");
        AssetBatchSaveResult result;
        if (requests.empty() || requests.size() > 32u)
        {
            result._code = "sequential_limit";
            result._message = "Sequential saves require one through 32 ordinary single transactions";
            return result;
        }
        result._items.resize(requests.size());
        SingleSaveContext context;
        for (size_t index = 0u; index < requests.size(); ++index)
        {
            auto single = CreateAndSaveSingle(requests[index], context);
            const bool success = static_cast<bool>(single);
            if (success)
                ++result._committed_count;
            else
            {
                result._incomplete = single._code == "asset_recovery_required";
                result._code = single._code;
                result._message = single._message;
            }
            result._items[index] = std::move(single);
            if (!success)
                break;
        }
        return result;
    }

    AssetOperationResult AssetEditor::CreateAndSaveSingle(const AssetCreateRequest &request, SingleSaveContext &context)
    {
        _system.RequireOwner();
        CpuDiagnosticScope diagnostic_scope("asset.single_source.save");
        // Notifications can change source bytes between items. Only volume/directory qualifications survive a single transaction.
        context._hashes.ClearFileProofs();
        try
        {
            String recovery_error;
            if (!RecoverPendingBatch(EAssetDomain::kProject, recovery_error))
                return AuthoringFailure("asset_recovery_required", std::move(recovery_error));
            AssetRecord record;
            AssetLoadResult candidate;
            const auto creation = PrepareCreate(request._uri, request._object, request._overwrite, request._source_reference,
                                                  request._import_setting, record, candidate);
            if (!creation)
                return creation;
            const u64 expected = request._expected_snapshot_revision.value_or(_system._impl->_asset_registry.FindHandle(record._guid).GetRevision());
            if (_system._impl->_asset_registry.FindHandle(record._guid).GetRevision() != expected)
                return AuthoringFailure("asset_stale_revision", "Asset changed before single-source preparation");
            PreparedSource source;
            if (!request._external_source_path.empty() || !request._expected_source_hash.empty() || _deferred_sources.contains(record._guid)
                || !record._source_reference.empty() || record._type == Texture2D::StaticType())
            {
                if (!context._crypto)
                    context._crypto.emplace();
                PrepareImmutableSource(request, record, source, *context._crypto, context._hashes);
                candidate._source_reference = record._source_reference;
                // Sources are immutable and complete before the original single-save file transaction begins.
                // A later failure may retain an unreferenced source; existing shared sources are never replaced or removed.
                CopyImmutableSource(source, *context._crypto, context._hashes, false);
            }
            {
                CpuDiagnosticScope candidate_scope("asset.single_source.candidate");
                if (!SaveCandidate(record, std::move(candidate), expected, true))
                    return AuthoringFailure("asset_save_failed", "Could not save and publish candidate");
            }
            AcknowledgeImmutableSource(source);
            return {._success = true, ._guid = record._guid};
        }
        catch (const std::exception &exception)
        {
            return AuthoringFailure("asset_save_failed", exception.what());
        }
    }

    AssetOperationResult AssetEditor::PrepareCreate(const String &input, Ref<Object> object, bool overwrite, StringView source_reference,
                                                     const ImportSetting *setting, AssetRecord &record, AssetLoadResult &candidate,
                                                     bool prepare_children)
    {
        _system.RequireOwner();
        String uri, error;
        Path path;
        if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying || !ResolveWritablePath(input, uri, path, error))
            return AuthoringFailure("asset_path_invalid", error);
        if (!object || !_system.FindAssetHandler(object->GetType()))
            return AuthoringFailure("asset_type_unsupported", "A supported typed candidate is required");
        const auto existing = _system._impl->_database.Find(uri);
        if (existing && (!overwrite || existing->_type != object->GetType()))
            return AuthoringFailure("asset_path_conflict", "An asset already owns the requested URI");
        std::error_code fs_error;
        if (!existing && (fs::exists(path, fs_error) || fs_error))
            return AuthoringFailure("asset_file_exists", "Register the existing document to preserve its stable GUID");
        record = existing.value_or(AssetRecord{});
        if (!existing)
        {
            do
            {
                record._guid = Guid::Generate();
            }
            while (_system._impl->_database.Find(record._guid));
        }
        record._uri = uri;
        record._type = object->GetType();
        record._domain = EAssetDomain::kProject;
        record._name = PathUtils::GetFileName(uri);
        record._source_reference = String(source_reference);
        candidate._object = std::dynamic_pointer_cast<SceneAssetDocument>(object)
            ? MakeRef<SceneAssetDocument>(*std::static_pointer_cast<SceneAssetDocument>(object)) : std::move(object);
        candidate._document_guid = record._guid;
        candidate._document_type = AssetTypeName(record._type);
        candidate._name = record._name;
        candidate._source_reference = record._source_reference;
        if (const auto *typed = dynamic_cast<const TextureImportSetting *>(setting))
            candidate._import_setting = MakeRef<TextureImportSetting>(*typed);
        else if (const auto *typed = dynamic_cast<const MeshImportSetting *>(setting))
            candidate._import_setting = MakeRef<MeshImportSetting>(*typed);
        else if (const auto *typed = dynamic_cast<const ShaderImportSetting *>(setting))
            candidate._import_setting = MakeRef<ShaderImportSetting>(*typed);
        else if (setting)
            candidate._import_setting = MakeRef<ImportSetting>(*setting);
        if (prepare_children && !PrepareChildren(record, candidate, true))
            return AuthoringFailure("asset_child_identity_invalid", "Subasset candidate validation failed");
        return {._success = true, ._guid = record._guid};
    }

    AssetOperationResult AssetEditor::CreateImpl(const String &input, Ref<Object> object, bool overwrite, StringView source_reference,
                                                 bool save, const ImportSetting *setting)
    {
        AssetRecord record;
        AssetLoadResult candidate;
        const auto preparation = PrepareCreate(input, std::move(object), overwrite, source_reference, setting, record, candidate);
        if (!preparation)
            return preparation;
        if (save)
        {
            const auto source = _deferred_sources.find(record._guid);
            if (source != _deferred_sources.end())
            {
                AssetCreateRequest request;
                request._uri = record._uri;
                request._object = candidate._object;
                request._overwrite = true;
                request._source_reference = record._source_reference;
                if (request._source_reference.empty())
                {
                    const auto previous = _system._impl->_database.Find(record._guid);
                    if (previous)
                        request._source_reference = previous->_source_reference;
                }
                request._external_source_path = source->second._external_path;
                request._expected_source_hash = source->second._expected_hash;
                request._import_setting = setting ? setting : GetImportSetting(record._guid);
                request._expected_snapshot_revision = _system._impl->_asset_registry.FindHandle(record._guid).GetRevision();
                return CreateAndSave(request);
            }
        }
        String error;
        const auto expected = _system._impl->_asset_registry.FindHandle(record._guid).GetRevision();
        if (save)
        {
            if (!SaveCandidate(record, std::move(candidate), expected, true))
                return AuthoringFailure("asset_save_failed", "Could not save and publish candidate");
            return {._success = true, ._guid = record._guid};
        }
        if (!DescribeCandidate(record, candidate, error))
            return AuthoringFailure("asset_candidate_invalid", error);
        auto edit_state = EditState(record._guid);
        edit_state.MarkModified();
        Vector<AssetPublishedEvent> events;
        auto result = _system.CommitCandidate(record, std::move(candidate), EAssetUpdateReason::kArtifactChanged, 0u, expected, &events);
        if (result)
        {
            _system._impl->_database._edit_states.at(record._guid) = edit_state;
            _system.RefreshDirtyResidency(record._guid);
            _system.NotifyPublishedGroup(events);
        }
        return result;
    }

    AssetOperationResult AssetEditor::RegisterDocument(const String &input, const Type *expected_type)
    {
        _system.RequireOwner();
        String uri, error;
        Path path;
        if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying || !ResolveWritablePath(input, uri, path, error))
            return AuthoringFailure("asset_path_invalid", error);
        AssetRecord record;
        if (!_system.ReadDocumentRecord(uri, record, error) || (expected_type && !_system.IsTypeCompatible(expected_type, record._type)))
            return AuthoringFailure("asset_header_invalid", error);
        const auto existing = _system._impl->_database.Find(uri);
        const auto by_guid = _system._impl->_database.Find(record._guid);
        if ((existing && (existing->_guid != record._guid || existing->_type != record._type)) ||
            (by_guid && (by_guid->_uri != uri || by_guid->_type != record._type)))
            return AuthoringFailure("asset_identity_conflict", "Document identity conflicts with the registered catalog");
        if (existing)
            return {._success = true, ._reused = true, ._guid = record._guid};
        AssetOperationResult success{._success = true, ._guid = record._guid};
        const auto *mount = _system._impl->_storage.FindMount(record._domain);
        PersistedIndexState next_index;
        SaveFiles files;
        if (!mount || !files.Remember(mount->_database_path))
            return AuthoringFailure("asset_database_save_failed", "Could not persist metadata registration");
        const auto previous_index_file = FingerprintFile(mount->_database_path);
        if (previous_index_file._valid)
            CpuDiagnosticCollector::Count("asset.db_backup_bytes", previous_index_file._size);
        if (!WriteDatabase(record._domain, &record, {}, next_index))
            return AuthoringFailure("asset_database_save_failed", "Could not persist metadata registration");
        files.MarkWritten(mount->_database_path);
        if (!_system.IndexSubAssets(record, path, true))
            return AuthoringFailure("asset_child_identity_invalid", "Document metadata or child identities conflict with the catalog");
        files._committed = true;
        RememberPersistedDocument(record, next_index);
        InstallPersistedIndex(record._domain, std::move(next_index));
        return success;
    }

    bool AssetEditor::PrepareSave(AssetRecord record, AssetLoadResult candidate, u64 expected_snapshot_revision,
                                  bool mark_modified, PreparedSave &prepared)
    {
        String uri, error;
        Path path;
        if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying || !candidate
            || !ResolveWritablePath(record._uri, uri, path, error))
            return false;
        const auto handle = _system._impl->_asset_registry.FindHandle(record._guid);
        if (handle.GetRevision() != expected_snapshot_revision || !PrepareChildren(record, candidate, false))
            return false;
        auto *handler = _system.FindAssetHandler(record._type);
        if (!handler)
            return false;
        AssetSaveContext context;
        context._record = &record;
        context._snapshot = candidate._object;
        context._database = &_system._impl->_database;
        context._registry = &_system._impl->_asset_registry;
        context._storage = &_system._impl->_storage;
        context._system_path = path;
        context._sub_assets = candidate._sub_assets;
        context._import_setting = candidate._import_setting ? candidate._import_setting.get() : GetImportSetting(record._guid);
        CpuDiagnosticScope handler_scope("asset.handler_save");
        auto saved = handler->Save(context);
        handler_scope.Finish();
        if (!saved)
            return false;
        if (const auto scene_document = std::dynamic_pointer_cast<SceneAssetDocument>(candidate._object))
        {
            auto published = candidate._object == _system.GetHandle<Object>(record._guid).ResolveMutableSnapshot()
                ? MakeRef<SceneAssetDocument>(*scene_document) : scene_document;
            published->_header._guid = record._guid.ToString();
            if (FindAssetType(published->_header._asset_type) != SceneAssetDocument::StaticType())
            {
                published->_header._asset_type = AssetTypeName(record._type);
            }
            published->_header._asset_name = record._name;
            published->_header._dependencies = saved._dependencies;
            candidate._object = std::move(published);
        }
        String residency_error;
        const String type_name = AssetTypeName(record._type);
        CpuDiagnosticScope references_scope("asset.extract_references", saved._document.size());
        const auto extracted = ExtractAssetDocumentReferences(type_name, saved._document);
        references_scope.Finish();
        for (const auto &reference : extracted._references)
        {
            // Scene header dependencies can describe an earlier save. Check its actual component fields.
            if (record._type == SceneAssetDocument::StaticType() && reference._origin_field == "Header.Dependencies")
                continue;
            if (reference._kind == EAssetReferenceKind::kRuntimeRequired && reference._guid != record._guid && IsDeferred(reference._guid))
            {
                LOG_ERROR("Cannot save asset {} because {} references a deferred asset. Save dependencies first.",
                          record._uri, reference._origin_field);
                return false;
            }
        }
        CpuDiagnosticScope residency_scope("asset.prepare_residency");
        candidate._residency = _system.PrepareVersionResidency(record._guid, type_name, extracted, residency_error);
        residency_scope.Finish();
        if (!candidate._residency)
            return false;
        candidate._residency = _system.SpecializeVersionResidency(candidate._object, candidate._residency);
        candidate._dependencies = saved._dependencies;
        candidate._dependency_origins = ExtractDependencyOrigins(extracted);
        for (auto &origin : candidate._dependency_origins)
        {
            if (origin._guid.IsEmpty() && !origin._uri.empty())
            {
                const auto target = _system._impl->_database.Find(origin._uri);
                if (target)
                    origin._guid = target->_guid;
            }
            if (!origin._guid.IsEmpty())
            {
                const Guid canonical = _system._impl->_database.CanonicalGuid(origin._guid);
                if (!canonical.IsEmpty())
                    origin._guid = canonical;
            }
        }
        candidate._dependency_state = saved._dependency_state;
        candidate._source_reference = saved._mesh_sidecar ? uri + ".almesh" : saved._source_reference;
        record._dependencies = saved._dependencies;
        record._dependency_origins = candidate._dependency_origins;
        record._dependency_state = saved._dependency_state;
        record._source_reference = candidate._source_reference;
        const auto *mount = _system._impl->_storage.FindMount(record._domain);
        if (!mount)
            return false;
        auto saved_state = EditState(record._guid);
        if (mark_modified)
            saved_state.MarkModified();
        saved_state.MarkSaved(saved_state._revision);
        prepared._needs_index_write = !HasPersistedIndexEntry(record, path);
        prepared._record = std::move(record);
        prepared._candidate = std::move(candidate);
        prepared._saved = std::move(saved);
        prepared._saved_state = saved_state;
        prepared._path = std::move(path);
        prepared._expected_snapshot_revision = expected_snapshot_revision;
        return true;
    }

    bool AssetEditor::PersistPreparedSave(PreparedSave &prepared, SaveFiles &files)
    {
        auto &record = prepared._record;
        auto &saved = prepared._saved;
        auto &path = prepared._path;
        auto &native_paths = prepared._native_paths;
        const auto *mount = _system._impl->_storage.FindMount(record._domain);
        if (mount == nullptr)
            return false;
        if (!files.Remember(path))
            return false;
        const Path sidecar = PathUtils::FromUtf8(PathUtils::ToUtf8(path) + ".almesh");
        if (saved._mesh_sidecar && !files.Remember(sidecar))
            return false;
        std::error_code fs_error;
        fs::create_directories(path.parent_path(), fs_error);
        if (fs_error)
            return false;
        if (saved._mesh_sidecar)
        {
            const auto &bytes = *saved._mesh_sidecar;
            CpuDiagnosticScope sidecar_scope("asset.write_mesh_sidecar", bytes.size());
            if (!SaveAssetTextAtomically(StringView(reinterpret_cast<const char *>(bytes.data()), bytes.size()), sidecar))
                return false;
            files.MarkWritten(sidecar);
        }
        for (const auto &native : saved._native_sidecars)
        {
            String checked_uri, native_error;
            Path native_path;
            if (native._bytes.empty() || !ResolveWritablePath(native._uri, checked_uri, native_path, native_error) ||
                checked_uri != native._uri || native_path == path || native_path == mount->_database_path ||
                std::find(native_paths.begin(), native_paths.end(), native_path) != native_paths.end())
                return false;
            native_paths.push_back(native_path);
            const bool existed = fs::exists(native_path, fs_error);
            if (fs_error)
                return false;
            if (existed)
            {
                // Existing immutable sources are never replaced, including in a failed save/rollback.
                std::ifstream input(native_path, std::ios::binary | std::ios::ate);
                if (!input || input.tellg() != static_cast<std::streamoff>(native._bytes.size()))
                    return false;
                input.seekg(0);
                Vector<u8> existing(native._bytes.size());
                if (!input.read(reinterpret_cast<char *>(existing.data()), static_cast<std::streamsize>(existing.size())) || existing != native._bytes)
                    return false;
            }
            else
            {
                CpuDiagnosticScope native_scope("asset.write_native_sidecar", native._bytes.size());
                fs::create_directories(native_path.parent_path(), fs_error);
                if (fs_error || !files.Remember(native_path) ||
                    !SaveAssetTextAtomically(StringView(reinterpret_cast<const char *>(native._bytes.data()), native._bytes.size()), native_path))
                    return false;
                files.MarkWritten(native_path);
            }
        }
        CpuDiagnosticScope document_scope("asset.write_document", saved._document.size());
        if (!SaveAssetTextAtomically(saved._document, path))
            return false;
        document_scope.Finish();
        files.MarkWritten(path);
        return true;
    }

    bool AssetEditor::PublishPreparedSave(PreparedSave &prepared, Vector<AssetPublishedEvent> &events, AssetEditPublication *publication)
    {
        auto &record = prepared._record;
        auto &candidate = prepared._candidate;
        const auto &saved_state = prepared._saved_state;
        const u64 expected_snapshot_revision = prepared._expected_snapshot_revision;
        const auto handle = _system._impl->_asset_registry.FindHandle(record._guid);
        if (candidate._object != handle.ResolveMutableSnapshot())
        {
            const auto result = _system.CommitCandidate(record, std::move(candidate), EAssetUpdateReason::kArtifactChanged,
                                                         0u, expected_snapshot_revision, &events);
            if (!result)
                return false;
        }
        else
        {
            // Only the owner metadata changes when saving an already published concrete snapshot.
            auto &database = _system._impl->_database;
            const auto valid = database.Validate(record, true);
            if (!valid)
                return false;
            decltype(database._records) next_record, previous_record;
            decltype(database._dependents) next_dependents, previous_dependents;
            const auto &previous = database._records.at(record._guid);
            std::set<Guid> dependent_keys;
            for (const auto &dependency : previous._dependencies)
                dependent_keys.insert(dependency._guid);
            for (const auto &dependency : record._dependencies)
                dependent_keys.insert(dependency._guid);
            for (const auto &key : dependent_keys)
            {
                if (const auto found = database._dependents.find(key); found != database._dependents.end())
                    next_dependents.emplace(key, found->second);
            }
            for (const auto &dependency : previous._dependencies)
                next_dependents[dependency._guid].erase(record._guid);
            for (const auto &dependency : record._dependencies)
                next_dependents[dependency._guid][record._guid] = dependency._type;
            std::erase_if(next_dependents, [](const auto &entry) { return entry.second.empty(); });
            next_record.emplace(record._guid, record);
            previous_record.insert(database._records.extract(record._guid));
            database._records.insert(next_record.extract(record._guid));
            for (const auto &key : dependent_keys)
            {
                auto node = database._dependents.extract(key);
                if (!node.empty())
                    previous_dependents.insert(std::move(node));
                node = next_dependents.extract(key);
                if (!node.empty())
                    database._dependents.insert(std::move(node));
            }
            try
            {
                _system._impl->_asset_registry.SetDependencies(handle, record._dependencies);
            }
            catch (...)
            {
                database._records.erase(record._guid);
                database._records.insert(previous_record.extract(record._guid));
                for (const auto &key : dependent_keys)
                {
                    database._dependents.erase(key);
                    auto node = previous_dependents.extract(key);
                    if (!node.empty())
                        database._dependents.insert(std::move(node));
                }
                throw;
            }
        }
        if (candidate._object) // The current-object save branch did not move its candidate into CommitCandidate.
            _system.InstallVersionResidency(candidate);
        // The entry already exists; this scalar assignment cannot allocate after Registry publication.
        _system._impl->_database._edit_states.at(record._guid) = saved_state;
        _system.RefreshDirtyResidency(record._guid);
        if (publication)
            *publication = {saved_state._revision, events.empty() ? expected_snapshot_revision : events.front()._new_revision};
        return true;
    }

    void AssetEditor::AcknowledgePreparedSave(const PreparedSave &prepared) noexcept
    {
        const auto &path = prepared._path;
        const auto &saved = prepared._saved;
        const auto &native_paths = prepared._native_paths;
        try
        {
            const Path sidecar = PathUtils::FromUtf8(PathUtils::ToUtf8(path) + ".almesh");
            if (auto *watcher = AssetSystem::GetFileWatchService())
            {
                watcher->AcknowledgeWrite(path);
                if (saved._mesh_sidecar)
                    watcher->AcknowledgeWrite(sidecar);
                for (const auto &native_path : native_paths)
                    watcher->AcknowledgeWrite(native_path);
            }
        }
        catch (...)
        {
            // A later watcher poll may reload the committed bytes; durability and current publication remain successful.
        }
        AcknowledgeImmutableSource(prepared._source);
    }

    bool AssetEditor::SaveCandidate(AssetRecord record, AssetLoadResult candidate, u64 expected_snapshot_revision, bool mark_modified,
                                    Vector<AssetPublishedEvent> *deferred_events, AssetEditPublication *publication)
    {
        CpuDiagnosticResourceScope resource_scope(record._uri);
        CpuDiagnosticScope diagnostic_scope("asset.save_candidate");
        PROFILE_BLOCK_CPU("asset.save_candidate");
        PreparedSave prepared;
        if (!PrepareSave(std::move(record), std::move(candidate), expected_snapshot_revision, mark_modified, prepared))
            return false;
        SaveFiles files;
        if (!PersistPreparedSave(prepared, files))
            return false;
        auto &saved_record = prepared._record;
        const auto *mount = _system._impl->_storage.FindMount(saved_record._domain);
        bool needs_index_write = prepared._needs_index_write;
        if (!needs_index_write)
        {
            const auto proven = _persisted_indices.find(saved_record._domain);
            needs_index_write = proven == _persisted_indices.end() || !proven->second._valid
                || proven->second._file != FingerprintFile(mount->_database_path);
        }
        CpuDiagnosticCollector::Count(needs_index_write ? "asset.index_write_required" : "asset.index_write_skipped");
        PersistedIndexState next_index;
        if (needs_index_write)
        {
            if (!files.Remember(mount->_database_path))
                return false;
            const auto previous_index_file = FingerprintFile(mount->_database_path);
            if (previous_index_file._valid)
                CpuDiagnosticCollector::Count("asset.db_backup_bytes", previous_index_file._size);
            if (!WriteDatabase(saved_record._domain, &saved_record, {}, next_index))
                return false;
            files.MarkWritten(mount->_database_path);
        }
        Vector<AssetPublishedEvent> events;
        if (!PublishPreparedSave(prepared, events, publication))
            return false;
        files._committed = true;
        _deferred_assets.erase(saved_record._guid);
        _new_deferred_assets.erase(saved_record._guid);
        _deferred_sources.erase(saved_record._guid);
        if (needs_index_write)
        {
            RememberPersistedDocument(saved_record, next_index);
            InstallPersistedIndex(saved_record._domain, std::move(next_index));
        }
        else
        {
            const auto proven = _persisted_indices.find(saved_record._domain);
            if (proven != _persisted_indices.end())
                RememberPersistedDocument(saved_record, proven->second);
        }
        AcknowledgePreparedSave(prepared);
        if (deferred_events)
            *deferred_events = std::move(events);
        else
            _system.NotifyPublishedGroup(events);
        return true;
    }

    AssetBatchSaveResult AssetEditor::CreateAndSaveBatch(std::span<const AssetCreateRequest> requests, AssetBatchSaveOptions options)
    {
        using namespace AssetBatchInternal;
        _system.RequireOwner();
        CpuDiagnosticScope batch_scope("asset.batch.save");
        PROFILE_BLOCK_CPU("asset.batch.save");
        AssetBatchSaveResult result;
        if (requests.size() > 128u)
        {
            result._code = "batch_limit";
            return result;
        }
        result._items.resize(requests.size());
        result._code.reserve(128u);
        result._message.reserve(1024u);
        for (auto &item : result._items)
        {
            item._code = "batch_not_committed";
            item._message.reserve(256u);
        }
        if (requests.empty() || options._max_items == 0u || options._max_items > 128u || requests.size() > options._max_items
            || options._max_prepared_bytes == 0u || options._max_prepared_bytes > 256u * 1024u * 1024u)
        {
            result._code = "batch_limit";
            return result;
        }
        String error;
        if (_system._impl->_is_committing || _system._impl->_is_notifying || !RecoverPendingBatch(EAssetDomain::kProject, error))
        {
            result._code = "batch_recovery_required";
            result._message = error;
            result._incomplete = !_incomplete_batch_id.empty();
            return result;
        }
        const auto *mount = _system._impl->_storage.FindMount(EAssetDomain::kProject);
        if (mount == nullptr || _system._impl->_storage.IsReadOnly(EAssetDomain::kProject))
        {
            result._code = "batch_project_not_writable";
            return result;
        }
        Vector<PreparedSave> prepared;
        Vector<const AssetRecord *> pending;
        Vector<AssetPublishedEvent> events;
        Vector<Vector<AssetPublishedEvent>> prepared_events;
        SaveFiles files;
        Journal journal;
        bool journal_started = false;
        const auto finish = [&]() -> AssetBatchSaveResult
        {
            // Events describe the actual published prefix once, even when cleanup/recovery is incomplete.
            if (!events.empty())
                _system.NotifyPublishedGroup(events);
            return std::move(result);
        };
        try
        {
            prepared.resize(requests.size());
            pending.reserve(requests.size());
            _incomplete_batch_id.reserve(36u);
            journal._database_path = fs::absolute(mount->_database_path).lexically_normal();
            journal._asset_root = fs::absolute(mount->_asset_root).lexically_normal();
            journal._path = Journal::Location(journal._database_path);
            journal._id = Guid::Generate().ToString();
            journal._item_count = static_cast<u32>(requests.size());
            files._batch_id = journal._id;
            std::set<Guid> guids;
            u64 prepared_bytes = 0u;
            size_t event_capacity = 0u;
            {
                CpuDiagnosticScope prepare_scope("asset.batch.prepare");
                for (size_t index = 0u; index < requests.size(); ++index)
                {
                    const auto &request = requests[index];
                    auto &item = prepared[index];
                    const Type *type = request._object ? request._object->GetType() : nullptr;
                    if (type != Texture2D::StaticType() && type != Material::StaticType() && type != Mesh::StaticType())
                    {
                        result._code = "batch_type_unsupported";
                        return finish();
                    }
                    AssetRecord record;
                    AssetLoadResult candidate;
                    auto creation = PrepareCreate(request._uri, request._object, request._overwrite, request._source_reference,
                                                   request._import_setting, record, candidate);
                    if (!creation)
                    {
                        result._code = creation._code;
                        result._items[index] = std::move(creation);
                        return finish();
                    }
                    if (!candidate._sub_assets.empty())
                    {
                        result._code = "batch_unsupported";
                        return finish();
                    }
                    PrepareImmutableSource(request, record, item._source, journal._crypto, journal._hashes);
                    candidate._source_reference = record._source_reference;
                    prepared_bytes += item._source._size;
                    const auto handle = _system._impl->_asset_registry.FindHandle(record._guid);
                    const u64 expected = request._expected_snapshot_revision.value_or(handle.GetRevision());
                    if (!guids.insert(record._guid).second || !PrepareSave(std::move(record), std::move(candidate), expected, true, item))
                        throw std::runtime_error("Batch candidate preparation failed");
                    result._items[index]._guid = item._record._guid;
                    pending.push_back(&item._record);
                    prepared_bytes += item._saved._document.size();
                    if (item._saved._mesh_sidecar)
                        prepared_bytes += item._saved._mesh_sidecar->size();
                    for (const auto &native : item._saved._native_sidecars)
                        prepared_bytes += native._bytes.size();
                    event_capacity += item._candidate._sub_assets.size() + 1u;
                    if (prepared_bytes > options._max_prepared_bytes && !(requests.size() == 1u && options._allow_oversize_single))
                    {
                        result._code = "batch_limit";
                        return finish();
                    }
                }
                CpuDiagnosticCollector::Count("asset.batch.items_prepared", prepared.size());
                for (const auto &item : prepared)
                {
                    for (const auto &dependency : item._record._dependencies)
                    {
                        const bool own_child = std::any_of(item._candidate._sub_assets.begin(), item._candidate._sub_assets.end(),
                            [&](const auto &child) { return child._guid == dependency._guid; });
                        if (own_child)
                            continue;
                        const auto record = _system._impl->_database.Find(dependency._guid);
                        const auto owner = record && record->_sub_asset ? _system._impl->_database.Find(record->_sub_asset->_owner_guid) : record;
                        if (!owner || guids.contains(owner->_guid) || !_system._impl->_asset_registry.FindHandle(dependency._guid).Resolve()
                            || !HasPersistedIndexEntry(*owner, _system._impl->_storage.ResolvePath(owner->_uri)))
                            throw std::runtime_error("Batch dependencies must already be durable and published outside this batch");
                    }
                }
            }
            events.reserve(event_capacity);
            prepared_events.resize(prepared.size());
            for (size_t index = 0u; index < prepared.size(); ++index)
                prepared_events[index].reserve(prepared[index]._candidate._sub_assets.size() + 1u);
            String database_text;
            PersistedIndexState next_index;
            const bool needs_index_write = std::any_of(prepared.begin(), prepared.end(), [&](auto &item)
            {
                item._needs_index_write = item._needs_index_write || !HasPersistedIndexEntry(item._record, item._path);
                return item._needs_index_write;
            });
            if (needs_index_write && !SerializeDatabase(EAssetDomain::kProject, pending, {}, database_text, next_index))
                throw std::runtime_error("Batch index preparation failed");
            prepared_bytes += database_text.size();
            CpuDiagnosticCollector::Count("asset.batch.prepared_bytes", prepared_bytes);
            if (prepared_bytes > options._max_prepared_bytes)
            {
                if (!(requests.size() == 1u && options._allow_oversize_single))
                {
                    result._code = "batch_limit";
                    return finish();
                }
                CpuDiagnosticCollector::Count("asset.batch.oversize_single");
            }
            CpuDiagnosticScope file_prepare_scope("asset.batch.file_prepare");
            std::map<WString, std::pair<bool, ContentIdentity>> target_indices;
            target_indices.emplace(Journal::PathKey(journal._path), std::make_pair(false, ContentIdentity{}));
            const auto add_file = [&](const Path &path, const ContentIdentity &content, u32 item, bool immutable)
            {
                CpuDiagnosticScope item_scope("asset.batch.file_prepare_item", content._size);
                if (!journal.SafePath(path) || path == journal._path || journal._files.size() >= 1024u)
                    throw std::runtime_error("Batch file path is unsafe or exceeds the file limit (8.3 aliases are unsupported)");
                const auto duplicate = target_indices.find(Journal::PathKey(path));
                if (duplicate != target_indices.end())
                {
                    if (immutable && duplicate->second.first && duplicate->second.second == content)
                        return;
                    throw std::runtime_error("Batch document, index, sidecar or source paths conflict");
                }
                ContentIdentity old;
                if (!IdentifyFile(journal._crypto, journal._hashes, path, old))
                    throw std::runtime_error("Cannot identify a batch target");
                target_indices.emplace(Journal::PathKey(path), std::make_pair(immutable, content));
                if (immutable && old._exists)
                {
                    if (old != content)
                        throw std::runtime_error("Immutable source content conflict");
                    return;
                }
                files._current_item = item;
                const Path backup_path = Journal::BackupPath(path, journal._id, files._files.size());
                if (old._exists && target_indices.contains(Journal::PathKey(backup_path)))
                    throw std::runtime_error("Batch backup and target paths conflict");
                if (!files.Remember(path))
                    throw std::runtime_error("Batch file backup failed");
                const auto &saved_file = files._files.back();
                ContentIdentity backup;
                if (old._exists && (!IdentifyFile(journal._crypto, journal._hashes, saved_file._backup_path, backup) || backup != old))
                    throw std::runtime_error("Batch backup validation failed");
                if (old._exists)
                {
                    target_indices.emplace(Journal::PathKey(saved_file._backup_path), std::make_pair(false, backup));
                    if (item == UINT32_MAX)
                        CpuDiagnosticCollector::Count("asset.db_backup_bytes", old._size);
                }
                journal._files.push_back({path, saved_file._backup_path, item, std::move(old), content, {}});
            };
            for (size_t index = 0u; index < prepared.size(); ++index)
            {
                const auto &item = prepared[index];
                ContentIdentity content;
                if (!IdentifyBytes(journal._crypto, item._saved._document.data(), item._saved._document.size(), content))
                    throw std::runtime_error("Batch document hashing failed");
                add_file(item._path, content, static_cast<u32>(index), false);
                if (item._saved._mesh_sidecar)
                {
                    const auto &bytes = *item._saved._mesh_sidecar;
                    if (!IdentifyBytes(journal._crypto, bytes.data(), bytes.size(), content))
                        throw std::runtime_error("Batch mesh source hashing failed");
                    add_file(PathUtils::FromUtf8(PathUtils::ToUtf8(item._path) + ".almesh"), content, static_cast<u32>(index), false);
                }
                for (const auto &native : item._saved._native_sidecars)
                {
                    String uri;
                    Path path;
                    if (!ResolveWritablePath(native._uri, uri, path, error)
                        || !IdentifyBytes(journal._crypto, native._bytes.data(), native._bytes.size(), content))
                        throw std::runtime_error("Batch native source preparation failed");
                    add_file(path, content, static_cast<u32>(index), true);
                }
                if (!item._source._external_path.empty())
                    add_file(item._source._owned_path, {item._source._size, item._source._hash, true}, static_cast<u32>(index), true);
            }
            ContentIdentity database_content;
            if (needs_index_write ? !IdentifyBytes(journal._crypto, database_text.data(), database_text.size(), database_content)
                                  : !IdentifyFile(journal._crypto, journal._hashes, journal._database_path, database_content) || !database_content._exists)
                throw std::runtime_error("Batch index hashing failed");
            if (needs_index_write)
                add_file(journal._database_path, database_content, UINT32_MAX, false);
            else
            {
                if (journal._files.size() >= 1024u || target_indices.contains(Journal::PathKey(journal._database_path)))
                    throw std::runtime_error("Batch index observation conflicts with another target");
                journal._files.push_back({journal._database_path, {}, UINT32_MAX, database_content, database_content, {}, true});
            }
            file_prepare_scope.Finish();
            {
                CpuDiagnosticScope initial_journal_scope("asset.batch.journal_initial");
                if (!journal.Verify(error) || !journal.Save())
                    throw std::runtime_error("Batch initial journal could not be made durable");
            }
            journal_started = true;
            files._retain_backups = true;
            {
                CpuDiagnosticScope persist_scope("asset.batch.persist", prepared_bytes);
                for (auto &item : prepared)
                {
                    CopyImmutableSource(item._source, journal._crypto, journal._hashes, true);
                    if (!PersistPreparedSave(item, files))
                        throw std::runtime_error("Batch document persistence failed");
                }
                // Documents/sidecars retain the single-save flush/close/atomic-replace path in SaveAssetTextAtomically.
                // Backups use synchronous CopyFileW; source, journal and index writes use closed files and atomic replacement as well.
                // These process-interruption recovery boundaries do not claim power-loss atomicity or add per-file physical flushes.
                if (!journal.Verify(error))
                    throw std::runtime_error("Batch target verification failed before index commit");
                { CpuDiagnosticScope checkpoint("asset.batch.pre_index"); }
                if (needs_index_write)
                {
                    CpuDiagnosticScope index_scope("asset.save_database");
                    if (!WriteDatabaseText(EAssetDomain::kProject, database_text, next_index))
                        throw std::runtime_error("Batch index persistence failed");
                }
                { CpuDiagnosticScope checkpoint("asset.batch.post_index"); }
            }
            for (const auto &file : journal._files)
            {
                ContentIdentity current;
                if (!IdentifyFile(journal._crypto, journal._hashes, file._path, current) || current != file._new)
                    throw std::runtime_error("Batch durable target changed before publication");
            }
            for (const auto &item : prepared)
            {
                if (!item._source._owned_path.empty())
                {
                    ContentIdentity current;
                    if (!IdentifyFile(journal._crypto, journal._hashes, item._source._owned_path, current)
                        || current != ContentIdentity{item._source._size, item._source._hash, true})
                        throw std::runtime_error("Batch immutable source changed before publication");
                }
                CpuDiagnosticCollector::Count(item._needs_index_write ? "asset.index_write_required" : "asset.index_write_skipped");
            }
            {
                CpuDiagnosticScope publish_scope("asset.batch.publish");
                for (size_t index = 0u; index < prepared.size(); ++index)
                {
                    auto &item_events = prepared_events[index];
                    if (!PublishPreparedSave(prepared[index], item_events))
                        throw std::runtime_error("Batch owner publication failed");
                    ++result._committed_count;
                    result._items[index]._success = true;
                    result._items[index]._code.clear();
                    events.insert(events.end(), std::make_move_iterator(item_events.begin()), std::make_move_iterator(item_events.end()));
                    journal._published_count = result._committed_count;
                }
            }
            journal._committed = true;
            if (!journal.Save())
                throw std::runtime_error("Batch final commit marker failed");
            for (const auto &item : prepared)
            {
                _deferred_assets.erase(item._record._guid);
                _new_deferred_assets.erase(item._record._guid);
                _deferred_sources.erase(item._record._guid);
                if (needs_index_write)
                    RememberPersistedDocument(item._record, next_index);
                else
                {
                    const auto proven = _persisted_indices.find(EAssetDomain::kProject);
                    if (proven != _persisted_indices.end())
                        RememberPersistedDocument(item._record, proven->second);
                }
                AcknowledgePreparedSave(item);
            }
            if (needs_index_write)
                InstallPersistedIndex(EAssetDomain::kProject, std::move(next_index));
            {
                CpuDiagnosticScope cleanup_scope("asset.batch.cleanup");
                if (!journal.Cleanup(error))
                    throw std::runtime_error("Committed batch cleanup is incomplete");
            }
            result._code.clear();
            CpuDiagnosticCollector::Count("asset.batch.committed_items", result._committed_count);
            return finish();
        }
        catch (const std::exception &exception)
        {
            result._code = "batch_failed";
            result._message.assign(exception.what(), std::min<size_t>(std::strlen(exception.what()), 1023u));
        }
        catch (...)
        {
            result._code = "batch_failed";
            result._message = "Unknown batch failure";
        }
        if (!journal_started && !journal._path.empty() && GetFileAttributesW(journal._path.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            journal_started = true;
            files._retain_backups = true;
        }
        if (journal_started)
        {
            _incomplete_batch_id = journal._id;
            _incomplete_batch_prefix = result._committed_count;
            try
            {
                result._incomplete = !RecoverPendingBatch(EAssetDomain::kProject, error);
            }
            catch (...)
            {
                result._incomplete = true;
            }
            if (result._incomplete)
                result._code = "batch_recovery_incomplete";
            else
            {
                for (u32 index = 0u; index < result._committed_count; ++index)
                    AcknowledgePreparedSave(prepared[index]);
            }
            CpuDiagnosticCollector::Count("asset.batch.rollback_attempts");
        }
        CpuDiagnosticCollector::Count("asset.batch.committed_items", result._committed_count);
        return finish();
    }

    bool AssetEditor::RecoverPendingBatch(EAssetDomain domain, String &error)
    {
        using namespace AssetBatchInternal;
        _system.RequireOwner();
        error.clear();
        if (_system._impl->_is_committing || _system._impl->_is_notifying)
        {
            error = "Asset batch recovery requires an owner stable point";
            return false;
        }
        const auto *mount = _system._impl->_storage.FindMount(domain);
        if (mount == nullptr)
            return _incomplete_batch_id.empty();
        const Path journal_path = Journal::Location(fs::absolute(mount->_database_path).lexically_normal());
        const DWORD attributes = GetFileAttributesW(journal_path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            const DWORD failure = GetLastError();
            if ((failure == ERROR_FILE_NOT_FOUND || failure == ERROR_PATH_NOT_FOUND) && _incomplete_batch_id.empty())
                return true;
            error = "Pending batch journal is missing or inaccessible";
            return false;
        }
        try
        {
            CpuDiagnosticScope recovery_scope("asset.batch.recovery");
            Journal journal;
            if (!journal.Load(mount->_database_path, mount->_asset_root, error) || !journal.Verify(error))
            {
                if (_incomplete_batch_id.empty())
                    _incomplete_batch_id = "untrusted";
                error = "Invalid or externally changed batch recovery data: " + error;
                return false;
            }
            const bool live_prefix = _incomplete_batch_id == journal._id && _incomplete_batch_prefix != 0u;
            if (!live_prefix)
            {
                _incomplete_batch_id = journal._id;
                _incomplete_batch_prefix = 0u;
            }
            InvalidatePersistedIndex(domain);
            if (!journal._committed)
            {
                const u32 prefix = live_prefix ? _incomplete_batch_prefix : 0u;
                if (!journal.Restore(prefix, !live_prefix, error))
                    return false;
                auto &database = *std::find_if(journal._files.begin(), journal._files.end(),
                    [](const auto &file) { return file._item == UINT32_MAX; });
                if (live_prefix && !database._read_only)
                {
                    String text;
                    PersistedIndexState index;
                    if (!SerializeDatabase(domain, {}, {}, text, index))
                        return false;
                    if (!IdentifyBytes(journal._crypto, text.data(), text.size(), database._transition) || !journal.Save())
                        return false;
                    {
                        CpuDiagnosticScope index_scope("asset.save_database");
                        if (!WriteDatabaseText(domain, text, index))
                            return false;
                    }
                    database._new = std::move(database._transition);
                    database._transition = {};
                    journal._published_count = prefix;
                    journal._committed = true;
                    if (!journal.Save())
                        return false;
                    InstallPersistedIndex(domain, std::move(index));
                }
                else if (live_prefix)
                {
                    journal._published_count = prefix;
                    journal._committed = true;
                    if (!journal.Save())
                        return false;
                }
            }
            {
                CpuDiagnosticScope cleanup_scope("asset.batch.cleanup");
                if (!journal.Cleanup(error))
                    return false;
            }
            _incomplete_batch_id.clear();
            _incomplete_batch_prefix = 0u;
            CpuDiagnosticCollector::Count("asset.batch.recovery_completed");
            return true;
        }
        catch (const std::exception &exception)
        {
            error = exception.what();
            if (_incomplete_batch_id.empty())
                _incomplete_batch_id = "untrusted";
            return false;
        }
    }

    bool AssetEditor::Save(const Guid &guid)
    {
        _system.RequireOwner();
        auto record = _system._impl->_database.Find(guid);
        if (!_incomplete_batch_id.empty() || _system._impl->_is_committing || _system._impl->_is_notifying || !record || record->_sub_asset
            || _system._impl->_storage.IsReadOnly(record->_domain) ||
            (record->_type == SceneAssetDocument::StaticType() && EditState(record->_guid).IsDirty()))
            return false; // Runtime edits require an explicit capture; the published document may be the last saved version.
        if (const auto source = _deferred_sources.find(guid); source != _deferred_sources.end())
        {
            AssetCreateRequest request;
            request._uri = record->_uri;
            request._object = _system.GetHandle<Object>(guid).ResolveMutableSnapshot();
            if (!request._object)
                return false;
            request._overwrite = true;
            request._source_reference = record->_source_reference;
            request._external_source_path = source->second._external_path;
            request._expected_source_hash = source->second._expected_hash;
            request._import_setting = GetImportSetting(guid);
            request._expected_snapshot_revision = _system._impl->_asset_registry.FindHandle(guid).GetRevision();
            return static_cast<bool>(CreateAndSave(request));
        }
        AssetLoadResult candidate;
        candidate._object = _system.GetHandle<Object>(guid).ResolveMutableSnapshot();
        if (!candidate._object)
        {
            // A clean Catalog entry may outlive its evicted current. Never reload over unsaved authoring state.
            if (EditState(guid).IsDirty())
                return false;
            candidate._object = _system.LoadSnapshot<Object>(guid);
            record = _system._impl->_database.Find(guid); // Owner load/publication callbacks may unregister or replace the entry.
            if (!record || !candidate._object || candidate._object != _system.GetHandle<Object>(guid).ResolveMutableSnapshot())
                return false;
        }
        candidate._document_guid = record->_guid;
        candidate._document_type = AssetTypeName(record->_type);
        candidate._name = record->_name;
        candidate._source_reference = record->_source_reference;
        if (!PrepareChildren(*record, candidate, false))
            return false;
        return SaveCandidate(*record, std::move(candidate), _system._impl->_asset_registry.FindHandle(record->_guid).GetRevision(), false);
    }

    bool AssetEditor::SaveSceneDocument(const Guid &guid, Ref<SceneAssetDocument> document, u64 expected_edit_revision,
                                           u64 expected_snapshot_revision, AssetEditPublication *publication)
    {
        _system.RequireOwner();
        const auto record = _system._impl->_database.Find(guid);
        const auto handle = _system._impl->_asset_registry.FindHandle(guid);
        if (!_incomplete_batch_id.empty() || !record || record->_sub_asset || record->_type != SceneAssetDocument::StaticType() || !document ||
            (!document->_header._guid.empty() && Guid(document->_header._guid) != guid) ||
            (!document->_header._asset_type.empty() && FindAssetType(document->_header._asset_type) != SceneAssetDocument::StaticType()) ||
            _system._impl->_is_committing || _system._impl->_is_notifying || _system._impl->_is_shutting_down || _system._impl->_storage.IsReadOnly(record->_domain) ||
            EditState(guid)._revision != expected_edit_revision || handle.GetRevision() != expected_snapshot_revision ||
            document == handle.ResolveMutableSnapshot())
        {
            return false;
        }
        AssetLoadResult candidate;
        candidate._object = MakeRef<SceneAssetDocument>(*document);
        candidate._document_guid = record->_guid;
        candidate._document_type = AssetTypeName(record->_type);
        candidate._name = record->_name;
        candidate._source_reference = record->_source_reference;
        return SaveCandidate(*record, std::move(candidate), expected_snapshot_revision, true, nullptr, publication);
    }

    Ref<Object> AssetEditor::CloneEditable(const Ref<Object> &object) const
    {
        if (!object)
            return nullptr;
        if (const auto material = std::dynamic_pointer_cast<Material>(object))
            return material->CreateInstance();
        if (const auto widget = std::dynamic_pointer_cast<WidgetAsset>(object))
        {
            auto clone = MakeRef<WidgetAsset>(widget->Name());
            clone->SetDesignSize(widget->DesignSize());
            clone->SetRoot(CloneUIElementTree(widget->RootRef()));
            return clone;
        }
        if (const auto atlas = std::dynamic_pointer_cast<SpriteAtlas>(object))
        {
            std::set<ObjectId> sprite_ids;
            for (const auto &sprite : atlas->Sprites())
            {
                if (!sprite || !sprite_ids.insert(sprite->ID()).second)
                    return nullptr;
            }
            auto clone = MakeRef<SpriteAtlas>(atlas->Name());
            clone->SetTexture(atlas->TextureRef().GetGuid(), atlas->Texture());
            for (const auto &sprite : atlas->Sprites())
                clone->Sprites().push_back(sprite ? MakeRef<Sprite>(*sprite) : nullptr);
            return clone;
        }
        if (const auto sprite = std::dynamic_pointer_cast<Sprite>(object))
            return MakeRef<Sprite>(*sprite);
        if (const auto script = std::dynamic_pointer_cast<ScriptAsset>(object))
            return MakeRef<ScriptAsset>(*script);
        if (const auto graph = std::dynamic_pointer_cast<GraphAsset>(object))
            return MakeRef<GraphAsset>(*graph);
        if (const auto prefab = std::dynamic_pointer_cast<PrefabAssetDocument>(object))
            return MakeRef<PrefabAssetDocument>(*prefab);
        if (const auto vfx = std::dynamic_pointer_cast<VfxAsset>(object))
            return MakeRef<VfxAsset>(*vfx);
        if (const auto terrain = std::dynamic_pointer_cast<TerrainAsset>(object))
            return MakeRef<TerrainAsset>(*terrain);
        if (const auto clip = std::dynamic_pointer_cast<AnimationClip>(object))
        {
            auto clone = MakeRef<AnimationClip>();
            clone->CopyFrom(*clip);
            return clone;
        }
        if (const auto audio = std::dynamic_pointer_cast<AudioClip>(object))
            return MakeRef<AudioClip>(*audio);
        if (const auto skeleton = std::dynamic_pointer_cast<SkeletonAsset>(object))
            return MakeRef<SkeletonAsset>(*skeleton);
        if (const auto controller = std::dynamic_pointer_cast<AnimationControllerAsset>(object))
            return MakeRef<AnimationControllerAsset>(*controller);
        if (const auto blend = std::dynamic_pointer_cast<BlendSpaceAsset>(object))
            return MakeRef<BlendSpaceAsset>(*blend);
        if (const auto input = std::dynamic_pointer_cast<InputActionAsset>(object))
            return MakeRef<InputActionAsset>(*input);
        if (const auto probes = std::dynamic_pointer_cast<StaticDiffuseProbeData>(object))
            return MakeRef<StaticDiffuseProbeData>(*probes);
        if (const auto scene = std::dynamic_pointer_cast<SceneAssetDocument>(object))
            return MakeRef<SceneAssetDocument>(*scene);
        // GPU/import-setting editors retain their explicit domain workflow.
        return nullptr;
    }

    bool AssetEditor::CanEdit(const Guid &guid) const
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty())
            return false;
        const auto record = _system._impl->_database.Find(guid);
        return record && !record->_sub_asset && !_system._impl->_storage.IsReadOnly(record->_domain);
    }

    Ref<AssetEditSession> AssetEditor::BeginEdit(const Guid &guid)
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty())
            return nullptr;
        const auto record = _system._impl->_database.Find(guid);
        if (!record || record->_sub_asset || _system._impl->_storage.IsReadOnly(record->_domain))
            return nullptr;
        auto snapshot = _system.LoadSnapshot<Object>(record->_uri, nullptr);
        auto working = CloneEditable(snapshot);
        if (!snapshot)
            return nullptr;
        auto session = MakeRef<AssetEditSession>();
        session->_guid = record->_guid;
        session->_residency_pin = _system.PinAsset(record->_guid, EAssetPinReason::kEditSession);
        session->_snapshot = snapshot;
        session->_working = working;
        session->_edit_revision = EditState(record->_guid)._revision;
        const auto state = _system._impl->_asset_registry.FindHandle(record->_guid).ReadState();
        session->_snapshot_revision = state._revision;
        session->_slot_generation = state._slot_generation;
        if (!working)
            return session;
        AssetLoadResult candidate;
        candidate._object = snapshot;
        if (!PrepareChildren(*record, candidate, false))
            return nullptr;
        session->_sub_assets = std::move(candidate._sub_assets);
        if (const auto atlas = std::dynamic_pointer_cast<SpriteAtlas>(working))
        {
            const auto original = std::dynamic_pointer_cast<SpriteAtlas>(snapshot);
            for (auto &child : session->_sub_assets)
            {
                for (size_t index = 0u; index < original->Sprites().size(); ++index)
                {
                    if (child._object == original->Sprites()[index])
                    {
                        child._object = atlas->Sprites()[index];
                        break;
                    }
                }
            }
        }
        return session;
    }

    bool AssetEditor::DiscardChanges(const AssetEditSession &session, String &error)
    {
        if (!_incomplete_batch_id.empty())
        {
            error = "Asset batch recovery must complete before discarding edits";
            return false;
        }
        _system.RequireOwner();
        const auto ticket = _system._impl->_loader->RequestDiscard(session);
        auto status = _system._impl->_loader->Query(ticket);
        if (!status.IsTerminal())
            status = _system._impl->_loader->Wait(ticket);
        _system._impl->_loader->Release(ticket);
        error = status._error;
        return status._state == EAssetRequestState::kReady;
    }

    bool AssetEditor::PublishEditedAsset(const Guid &guid, Ref<Object> object, u64 expected_revision, u64 expected_snapshot_revision,
                                         String &error, const Vector<AssetDependency> &dependencies, AssetEditPublication *publication)
    {
        _system.RequireOwner();
        error.clear();
        const auto record = _system._impl->_database.Find(guid);
        const auto handle = _system._impl->_asset_registry.FindHandle(guid);
        if (!_incomplete_batch_id.empty() || !record || record->_sub_asset || _system._impl->_is_committing || _system._impl->_is_notifying ||
            _system._impl->_storage.IsReadOnly(record->_domain) || !object || object->GetType() != record->_type ||
            object == handle.ResolveMutableSnapshot() || EditState(guid)._revision != expected_revision || handle.GetRevision() != expected_snapshot_revision)
        {
            error = "Asset editing or published snapshot revision has changed, or candidate is not writable and independent";
            return false;
        }
        AssetLoadResult candidate;
        candidate._object = std::move(object);
        candidate._document_guid = record->_guid;
        candidate._document_type = AssetTypeName(record->_type);
        candidate._name = record->_name;
        candidate._source_reference = record->_source_reference;
        candidate._dependencies = dependencies;
        candidate._dependency_state = EAssetDependencyState::kComplete;
        if (!PrepareChildren(*record, candidate, false))
        {
            error = "Candidate child identities are incomplete";
            return false;
        }
        if (!DescribeCandidate(*record, candidate, error))
            return false;
        candidate._dependencies.insert(candidate._dependencies.end(), dependencies.begin(), dependencies.end());
        auto edit_state = EditState(guid);
        edit_state.MarkModified();
        Vector<AssetPublishedEvent> events;
        const auto result = _system.CommitCandidate(*record, std::move(candidate), EAssetUpdateReason::kArtifactChanged,
                                                     0u, expected_snapshot_revision, &events);
        if (!result)
        {
            error = result._message;
            return false;
        }
        _system._impl->_database._edit_states.at(guid) = edit_state;
        _system.RefreshDirtyResidency(guid);
        if (publication)
            *publication = {edit_state._revision, events.front()._new_revision};
        _system.NotifyPublishedGroup(events);
        return true;
    }

    namespace
    {
        struct AssetSessionPublicationScope
        {
            AssetEditSession &_session;
            explicit AssetSessionPublicationScope(AssetEditSession &session) : _session(session) { _session._publishing = true; }
            ~AssetSessionPublicationScope() { _session._publishing = false; }
        };

        void RebindAtlasChildren(const Ref<Object> &published, const Ref<Object> &working, Vector<SubAssetLoadResult> &children)
        {
            const auto previous = std::dynamic_pointer_cast<SpriteAtlas>(published);
            const auto next = std::dynamic_pointer_cast<SpriteAtlas>(working);
            if (!previous || !next)
                return;
            for (auto &child : children)
            {
                for (size_t index = 0u; index < previous->Sprites().size(); ++index)
                {
                    if (child._object == previous->Sprites()[index])
                    {
                        child._object = next->Sprites()[index];
                        break;
                    }
                }
            }
        }
    }

    bool AssetEditor::PublishEdit(AssetEditSession &session, String &error)
    {
        _system.RequireOwner();
        error.clear();
        const auto record = _system._impl->_database.Find(session._guid);
        const auto handle = _system._impl->_asset_registry.FindHandle(session._guid);
        if (!_incomplete_batch_id.empty() || !record || session._publishing || _system._impl->_is_committing || _system._impl->_is_notifying ||
            _system._impl->_storage.IsReadOnly(record->_domain) || handle._slot_generation != session._slot_generation ||
            EditState(session._guid)._revision != session._edit_revision || handle.GetRevision() != session._snapshot_revision ||
            !session._working || session._working->GetType() != record->_type || session._working == handle.ResolveMutableSnapshot())
        {
            error = "The editing session identity or revision is stale, publishing, or not independently writable";
            return false;
        }
        auto published = CloneEditable(session._working);
        if (!published)
        {
            error = "The editing payload cannot be cloned independently";
            return false;
        }
        AssetLoadResult candidate;
        candidate._object = published;
        candidate._document_guid = record->_guid;
        candidate._document_type = AssetTypeName(record->_type);
        candidate._name = record->_name;
        candidate._source_reference = record->_source_reference;
        candidate._sub_assets = session._sub_assets;
        RebindAtlasChildren(session._working, published, candidate._sub_assets);
        candidate._dependencies = record->_dependencies;
        candidate._dependency_state = EAssetDependencyState::kUnknown;
        if (!PrepareChildren(*record, candidate, true))
        {
            error = "The editing payload has conflicting child identities";
            return false;
        }
        if (!DescribeCandidate(*record, candidate, error))
            return false;
        auto children = candidate._sub_assets;
        auto edit_state = EditState(session._guid);
        edit_state.MarkModified();
        Vector<AssetPublishedEvent> events;
        AssetSessionPublicationScope scope(session);
        const auto result = _system.CommitCandidate(*record, std::move(candidate), EAssetUpdateReason::kArtifactChanged,
                                                     0u, session._snapshot_revision, &events);
        if (!result)
        {
            session._publishing = false;
            error = result._message;
            return false;
        }
        session._snapshot = published;
        _system._impl->_database._edit_states.at(session._guid) = edit_state;
        _system.RefreshDirtyResidency(session._guid);
        session._edit_revision = edit_state._revision;
        session._snapshot_revision = events.front()._new_revision;
        RebindAtlasChildren(published, session._working, children);
        session._sub_assets = std::move(children);
        _system.NotifyPublishedGroup(events);
        session._publishing = false;
        return true;
    }

    bool AssetEditor::Save(AssetEditSession &session)
    {
        _system.RequireOwner();
        const auto record = _system._impl->_database.Find(session._guid);
        const auto handle = _system._impl->_asset_registry.FindHandle(session._guid);
        if (!record || session._publishing || handle._slot_generation != session._slot_generation ||
            EditState(session._guid)._revision != session._edit_revision || handle.GetRevision() != session._snapshot_revision ||
            !session._working || session._working->GetType() != record->_type || session._working == handle.ResolveMutableSnapshot())
            return false;
        auto published = CloneEditable(session._working);
        if (!published)
            return false;
        AssetLoadResult candidate;
        candidate._object = published;
        candidate._document_guid = record->_guid;
        candidate._document_type = AssetTypeName(record->_type);
        candidate._name = record->_name;
        candidate._source_reference = record->_source_reference;
        candidate._sub_assets = session._sub_assets;
        RebindAtlasChildren(session._working, published, candidate._sub_assets);
        if (!PrepareChildren(*record, candidate, true))
            return false;
        auto children = candidate._sub_assets;
        Vector<AssetPublishedEvent> events;
        AssetSessionPublicationScope scope(session);
        AssetEditPublication publication;
        const bool success = SaveCandidate(*record, std::move(candidate), session._snapshot_revision, true, &events, &publication);
        if (success)
        {
            session._snapshot = published;
            session._edit_revision = publication._revision;
            session._snapshot_revision = publication._snapshot_revision;
            RebindAtlasChildren(published, session._working, children);
            session._sub_assets = std::move(children);
            _system.NotifyPublishedGroup(events);
        }
        session._publishing = false;
        return success;
    }

    u64 AssetEditor::MarkModified(const Guid &guid)
    {
        auto state = EditState(guid);
        const auto revision = state.MarkModified();
        _system._impl->_database.SetEditState(guid, state);
        _system.RefreshDirtyResidency(guid);
        return revision;
    }

    void AssetEditor::RestoreRevision(const Guid &guid, u64 revision)
    {
        auto state = EditState(guid);
        state.RestoreRevision(revision);
        _system._impl->_database.SetEditState(guid, state);
        _system.RefreshDirtyResidency(guid);
    }

    AssetEditState AssetEditor::EditState(const Guid &guid) const
    {
        return _system._impl->_database.GetEditState(guid).value_or(AssetEditState{});
    }

    const ImportSetting *AssetEditor::GetImportSetting(const Guid &guid) const
    {
        _system.RequireOwner();
        const auto it = _import_settings.find(guid);
        return it == _import_settings.end() ? nullptr : std::visit([](const auto &value) -> const ImportSetting * { return &value; }, it->second);
    }

    const ImportSetting *AssetEditor::GetImportSetting(StringView uri) const
    {
        const auto record = _system._impl->_database.Find(AssetSystem::NormalizeAssetPath(String(uri)));
        return record ? GetImportSetting(record->_guid) : nullptr;
    }

    void AssetEditor::SetImportSetting(const Guid &guid, const ImportSetting &setting)
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty())
            return;
        if (const auto *typed = dynamic_cast<const TextureImportSetting *>(&setting))
            _import_settings.insert_or_assign(guid, *typed);
        else if (const auto *typed = dynamic_cast<const MeshImportSetting *>(&setting))
            _import_settings.insert_or_assign(guid, *typed);
        else if (const auto *typed = dynamic_cast<const ShaderImportSetting *>(&setting))
            _import_settings.insert_or_assign(guid, *typed);
        else
            _import_settings.insert_or_assign(guid, setting);
    }

    void AssetEditor::SetImportSetting(StringView uri, const ImportSetting &setting)
    {
        const auto record = _system._impl->_database.Find(AssetSystem::NormalizeAssetPath(String(uri)));
        if (record)
            SetImportSetting(record->_guid, setting);
    }

    bool AssetEditor::SaveAllUnsaved()
    {
        bool success = true;
        for (const auto &record : _system._impl->_database.Query())
        {
            if (!record._sub_asset && EditState(record._guid).IsDirty())
                success = Save(record._guid) && success;
        }
        return success;
    }

    void AssetEditor::SaveAllDirty() { SaveAllUnsaved(); }
    bool AssetEditor::Delete(const Guid &guid)
    {
        return Delete(std::span(&guid, 1u));
    }
    bool AssetEditor::DeleteDirectory(StringView uri) { return DeletePath(uri, true); }
    bool AssetEditor::Move(const Guid &guid, const String &uri)
    {
        const auto record = _system._impl->_database.Find(guid);
        return record && !record->_sub_asset && MovePath(record->_uri, uri, false);
    }
    bool AssetEditor::MoveDirectory(StringView source, StringView target) { return MovePath(source, target, true); }
    bool AssetEditor::Rename(const Guid &guid, const String &name)
    {
        const auto record = _system._impl->_database.Find(guid);
        if (!record || name.empty() || name == "." || name == ".." || name.find_first_of("\\/:*?\"<>|") != String::npos)
            return false;
        const auto filename = PathUtils::FromUtf8(record->_uri.substr(record->_uri.find_last_of('/') + 1u));
        return Move(guid, record->_uri.substr(0u, record->_uri.find_last_of('/') + 1u) + name + PathUtils::ToUtf8(filename.extension()));
    }

    bool AssetEditor::Reimport(const Guid &guid)
    {
        if (!_incomplete_batch_id.empty())
            return false;
        return _system.Reload(guid, EAssetUpdateReason::kManualReimport, true);
    }

    Ref<void> AssetEditor::Import(const Path &source, const Path &target, const ImportSetting &setting)
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty() || _system._impl->_is_notifying || _system._impl->_is_committing || _system._impl->_is_shutting_down)
            return nullptr;
        String target_uri, error;
        Path checked_target;
        if (!ResolveWritablePath(_system._impl->_storage.GetUri(target), target_uri, checked_target, error))
            return nullptr;
        return ImportImpl(source, checked_target, setting);
    }

    void AssetEditor::ImportAsync(const Path &source, const Path &target, const ImportSetting &setting, std::function<void(Ref<void>)> callback)
    {
        _system.RequireOwner();
        if (!_incomplete_batch_id.empty() || _system._impl->_is_shutting_down)
            return;
        ImportSettingValue copied = setting;
        if (const auto *typed = dynamic_cast<const TextureImportSetting *>(&setting))
            copied = *typed;
        else if (const auto *typed = dynamic_cast<const MeshImportSetting *>(&setting))
            copied = *typed;
        else if (const auto *typed = dynamic_cast<const ShaderImportSetting *>(&setting))
            copied = *typed;
        _system._impl->_sync_tasks.push([this, source, target, copied = std::move(copied), callback = std::move(callback)]()
        {
            if (_system._impl->_is_shutting_down)
                return;
            auto result = std::visit([&](const auto &value) { return Import(source, target, value); }, copied);
            if (callback)
                callback(std::move(result));
        });
    }
    Ref<void> AssetEditor::ImportImpl(const Path &sys_path, const Path &target_dir,
                                              const ImportSetting &setting)
    {
		const ImportSetting *resolved_setting = &setting;
		fs::path p(sys_path), dir(target_dir);
		if (!FileManager::Exist(sys_path))
		{
			LOG_ERROR("Path {} not exist on the disk!", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		if (!fs::exists(dir) || !fs::is_directory(dir))
		{
            LOG_ERROR("Target dir {} is's a directory or is not exist,please provide a valid path!",
                      PathUtils::ToUtf8(target_dir));
            return nullptr;
		}
		auto ext = p.extension().string();
        const auto volume_extension = StringUtils::ToLower(ext);
        if (TextureImportSetting::IsHdrSourceExtension(ext) || TextureImportSetting::IsIesSourceExtension(ext))
            ext = volume_extension;
        auto inferred_texture_setting = TextureImportSetting::DefaultForSourceExtension(ext);
        const bool is_ies = TextureImportSetting::IsIesSourceExtension(ext);
        if (is_ies)
        {
            inferred_texture_setting._is_copy = setting._is_copy;
            inferred_texture_setting._name_id = setting._name_id;
            inferred_texture_setting._is_reimport = setting._is_reimport;
            resolved_setting = &inferred_texture_setting;
        }
        if (volume_extension == ".vdb" || volume_extension == ".ailuvolume")
        {
            // Fail before touching either catalog or project files on conversion, validation or URI errors.
            const auto destination_uri = _system.GetAssetUri(dir / (p.stem().wstring() + L".alasset"));
            const auto payload_seed = _system.GetAssetUri(dir / (p.stem().wstring() + L".ailuvolume"));
            String normalized, error;
            Path destination;
            std::error_code ec;
            if (!ResolveWritablePath(destination_uri, normalized, destination, error) || _system._impl->_database.Find(normalized) ||
                fs::exists(destination, ec) || ec)
            {
                LOG_ERROR("Volume texture destination already exists or is invalid: {}", destination_uri);
                return nullptr;
            }

            struct ImportStaging
            {
                Path _directory;
                ~ImportStaging()
                {
                    if (!_directory.empty())
                    {
                        std::error_code ignored;
                        fs::remove(_directory / "converted.ailuvolume", ignored);
                        fs::remove(_directory, ignored);
                    }
                }
            } staging;
            const Path scratch = fs::temp_directory_path(ec);
            if (ec)
                return nullptr;
            const Path candidate = scratch / ("ailu-volume-" + Guid::Generate().ToString());
            if (!fs::create_directory(candidate, ec) || ec)
            {
                LOG_ERROR("Could not reserve a temporary directory for the volume import");
                return nullptr;
            }
            staging._directory = candidate;
            const Path payload = candidate / "converted.ailuvolume";
            if (volume_extension == ".vdb")
            {
                if (!ConvertVdbVolumeTexture(fs::absolute(p), payload, error))
                {
                    LOG_ERROR("Volume texture import rejected {}: {}", PathUtils::ToUtf8(p), error);
                    return nullptr;
                }
            }

            VolumeTextureFile::Metadata metadata;
            std::vector<u16> pixels;
            if (!VolumeTextureFile::Read(volume_extension == ".vdb" ? payload : p, metadata, &pixels, error))
            {
                LOG_ERROR("Volume texture import rejected {}: {}", PathUtils::ToUtf8(p), error);
                return nullptr;
            }
            // A native external source might change after validation. Persist the bytes actually used for upload.
            if (volume_extension != ".vdb" && !VolumeTextureFile::Write(payload, metadata, pixels))
            {
                LOG_ERROR("Could not stage the validated native volume");
                return nullptr;
            }
            auto texture = CreateVolumeTexture(metadata, pixels);
            if (!texture)
                return nullptr;
            texture->Name(PathUtils::ToUtf8(p.stem()));
            texture->Apply();
            const auto saved = CreateAndSave(AssetCreateRequest{
                ._uri = normalized, ._object = texture, ._source_reference = payload_seed, ._external_source_path = payload});
            if (!saved)
            {
                LOG_ERROR("Volume texture import could not publish {}: {}", normalized, saved._message);
                return nullptr;
            }
            return texture;
        }
        if (ext.empty() || (!AssetSystem::kHDRImageExt.contains(ext) && !AssetSystem::kLDRImageExt.contains(ext) && !is_ies &&
                            !AssetSystem::kMeshExt.contains(ext) && !AssetSystem::kAudioExt.contains(ext)))
		{
			LOG_ERROR("Path {} is not a supported file!", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		auto res_copy_path = dir / p.filename();
        if (AssetSystem::kHDRImageExt.contains(ext) || AssetSystem::kLDRImageExt.contains(ext) || is_ies || AssetSystem::kAudioExt.contains(ext))
        {
            const String destination_uri = _system.GetAssetUri(dir / Path(p.stem().wstring() + L".alasset"));
            String normalized, error;
            Path destination;
            std::error_code destination_error;
            if (!ResolveWritablePath(destination_uri, normalized, destination, error) || _system._impl->_database.Find(normalized).has_value() ||
                fs::exists(destination, destination_error) || destination_error)
            {
                LOG_ERROR("Import destination is unavailable or already owned: {} [{}]", destination_uri, error);
                return nullptr;
            }
        }
		if (resolved_setting->_is_copy)
		{
			FileManager::CopyFile(sys_path, res_copy_path);
			const String lower_ext = StringUtils::ToLower(ext);
			if (lower_ext == ".gltf" || lower_ext == ".glb")
				CopyGltfDependencies(sys_path, res_copy_path);
		}
		String external_asset_path = _system.GetAssetUri(res_copy_path);
		TimeMgr time_mgr;
		Ref<void> ret_res = nullptr;
		Queue<std::tuple<String, Ref<Object>>> loaded_objects;
		Vector<Ref<AnimationClip>> imported_clips;
		std::unordered_set<String> queued_asset_paths;
		// 网格导入时建立的材质对象 -> 资产 guid，以及每个网格按 submesh 顺序的材质槽
		Map<const Material *, Guid> material_asset_guids;
		Map<Mesh *, Vector<Ref<Material>>> mesh_slot_materials;
		std::unordered_map<u64, Ref<Material>> imported_materials_by_source_id;
		std::unordered_set<String> material_asset_names;
		auto queue_asset = [&](const String &asset_path, Ref<Object> object)
		{
			if (object == nullptr || !queued_asset_paths.emplace(asset_path).second)
				return;
			loaded_objects.push(std::make_tuple(asset_path, std::move(object)));
		};
		time_mgr.Mark();
		String created_asset_dir = (_system.GetAssetUri(target_dir) + "/");
		if (_system._impl->_database.Find(external_asset_path).has_value())
		{
			LOG_WARNING("Asset with path {} already exist in database,skip import!", external_asset_path);
			return nullptr;
		}
		if (auto mesh_loader = ResolveMeshLoader(sys_path); mesh_loader.has_value())
		{
			auto mesh_import_setting = dynamic_cast<const MeshImportSetting *>(resolved_setting);
            mesh_import_setting = mesh_import_setting ? mesh_import_setting : &MeshImportSetting::Default();
            List<Ref<AnimationClip>> clips;
            const Path mesh_source_path = *mesh_loader == EMeshLoader::kGltf ? sys_path : res_copy_path;
			Ref<SkeletonAsset> skeleton_asset;
			auto mesh_list = std::move(_system.LoadExternalMesh(mesh_source_path, *mesh_import_setting, clips, &skeleton_asset));
            if (skeleton_asset != nullptr && (mesh_import_setting->ShouldImportSkeleton() || !clips.empty()) &&
                mesh_import_setting->_skeleton.IsEmpty())
            {
                const String skeleton_asset_path = created_asset_dir +
				std::format("{}_Skeleton.alasset", PathUtils::ToUtf8(sys_path.stem()));
				queue_asset(skeleton_asset_path, skeleton_asset);
            }
            for (auto &mesh: mesh_list)
			{
				String imported_asset_path = created_asset_dir;
				imported_asset_path.append(std::format("{}.alasset",
					SanitizeAssetFileName(mesh->Name().c_str())));
				queue_asset(imported_asset_path, mesh);
				if (mesh_import_setting->ShouldImportMaterial())
				{
					Vector<Ref<Material>> slot_materials;
					slot_materials.reserve(mesh->GetCacheMaterials().size());
					for (auto it = mesh->GetCacheMaterials().begin(); it != mesh->GetCacheMaterials().end(); it++)
					{
						if (it->_source_id != 0u)
						{
							if (auto existing = imported_materials_by_source_id.find(it->_source_id);
								existing != imported_materials_by_source_id.end())
							{
								slot_materials.emplace_back(existing->second);
								continue;
							}
						}
						String material_asset_name = "MAT_" + it->_name;
						if (!material_asset_names.emplace(material_asset_name).second)
						{
							material_asset_name = it->_source_id != 0u ?
								std::format("{}_{}", material_asset_name, it->_source_id) :
								std::format("{}_{}_{}", material_asset_name, mesh->Name(), it->_slot);
							while (!material_asset_names.emplace(material_asset_name).second)
								material_asset_name.append("_1");
						}
						auto mat = Material::CreateStandard(material_asset_name);
						if (!it->_textures[0].empty())
						{
							auto albedo = Import(PathUtils::FromUtf8(it->_textures[0]), target_dir);
							if (albedo != nullptr)
								mat->SetTexture(StandardMaterialProperty::kAlbedo._tex_name, std::static_pointer_cast<Texture>(albedo).get());
						}
						if (!it->_textures[1].empty())
						{
							auto normal_setting = TextureImportSetting::Default();
							normal_setting._is_srgb = false;
                            auto normal =
                                    Import(PathUtils::FromUtf8(it->_textures[1]), target_dir, normal_setting);
                            if (normal != nullptr)
								mat->SetTexture(StandardMaterialProperty::kNormal._tex_name, std::static_pointer_cast<Texture>(normal).get());
						}
						if (!it->_textures[2].empty())
						{
							auto emissive = Import(PathUtils::FromUtf8(it->_textures[2]), target_dir);
							if (emissive != nullptr)
								mat->SetTexture(StandardMaterialProperty::kEmission._tex_name, std::static_pointer_cast<Texture>(emissive).get());
						}
						mat->SetVector(StandardMaterialProperty::kAlbedo._value_name, it->_diffuse);
						mat->SetFloat(StandardMaterialProperty::kRoughness._value_name, it->_roughness);
						mat->SetVector(StandardMaterialProperty::kEmission._value_name, it->_emissive);
						imported_asset_path = created_asset_dir;
						imported_asset_path.append(std::format("{}.alasset",
							SanitizeAssetFileName(mat->Name().c_str())));
						if (it->_source_id != 0u)
							imported_materials_by_source_id.emplace(it->_source_id, mat);
						slot_materials.emplace_back(mat);
						queue_asset(imported_asset_path, mat);
					}
					mesh_slot_materials.emplace(mesh.get(), std::move(slot_materials));
				}

			}
			for (auto &clip: clips)
			{
				imported_clips.emplace_back(clip);
				String imported_asset_path = created_asset_dir;
				imported_asset_path.append(std::format("{}.alasset",
					SanitizeAssetFileName(clip->Name().c_str())));
				queue_asset(imported_asset_path, clip);
			}
		}
        else if (AssetSystem::kHDRImageExt.contains(ext) || AssetSystem::kLDRImageExt.contains(ext) || is_ies)
        {
            auto tex_import_setting = dynamic_cast<const TextureImportSetting *>(resolved_setting);
            tex_import_setting = tex_import_setting ? tex_import_setting : &inferred_texture_setting;
            auto tex = _system.LoadExternalTexture(res_copy_path, *tex_import_setting);
            if (tex == nullptr)
            {
                LOG_ERROR("Failed to import texture {}", external_asset_path);
            }
            else
            {
                tex->Name(PathUtils::ToUtf8(p.stem()));
                String imported_asset_path = created_asset_dir;
                imported_asset_path.append(std::format("{}.alasset", tex->Name().c_str()));
				queue_asset(imported_asset_path, tex);
            }
		}
		else if (AssetSystem::kAudioExt.contains(ext))
		{
            auto clip = MakeRef<AudioClip>();
            clip->Name(PathUtils::ToUtf8(p.stem()));
			clip->_runtime_path = PathUtils::ToUtf8(AssetSystem::GetResSysPath(external_asset_path));
			clip->_load_mode = EAudioLoadMode::kMemory;
			String imported_asset_path = created_asset_dir;
			imported_asset_path.append(std::format("{}.alasset", clip->Name().c_str()));
			queue_asset(imported_asset_path, clip);
		}
		else
		{
		}
        struct ImportOutput
        {
            AssetRecord _record;
            Ref<Object> _object;
            bool _existed = false;
        };
        Vector<ImportOutput> outputs;
        Guid imported_skeleton_guid;
        Ref<SkeletonAsset> imported_skeleton_asset;
        while (!loaded_objects.empty())
        {
            auto [path, object] = std::move(loaded_objects.front());
            loaded_objects.pop();
            String normalized, error;
            Path document_path;
            if (!ResolveWritablePath(path, normalized, document_path, error))
                return nullptr;
            const auto existing = _system._impl->_database.Find(normalized);
            std::error_code fs_error;
            if ((existing && existing->_type != object->GetType()) || (!existing && (fs::exists(document_path, fs_error) || fs_error)))
                return nullptr;
            ImportOutput output;
            output._existed = existing.has_value();
            output._record = existing.value_or(AssetRecord{});
            if (!existing)
            {
                do
                {
                    output._record._guid = Guid::Generate();
                }
                while (_system._impl->_database.Find(output._record._guid) || std::any_of(outputs.begin(), outputs.end(), [&](const auto &previous)
                {
                    return previous._record._guid == output._record._guid;
                }));
            }
            output._record._uri = normalized;
            output._record._name = PathUtils::GetFileName(normalized);
            output._record._type = object->GetType();
            output._record._domain = EAssetDomain::kProject;
            output._record._source_reference = MakeStoredExternalAssetPath(external_asset_path, normalized);
            output._object = std::move(object);
            if (const auto material = std::dynamic_pointer_cast<Material>(output._object))
                material_asset_guids.emplace(material.get(), output._record._guid);
            if (const auto skeleton = std::dynamic_pointer_cast<SkeletonAsset>(output._object))
            {
                imported_skeleton_guid = output._record._guid;
                imported_skeleton_asset = skeleton;
            }
            outputs.push_back(std::move(output));
        }
        for (auto &[mesh, materials] : mesh_slot_materials)
        {
            for (u16 index = 0u; index < materials.size(); ++index)
            {
                if (const auto found = material_asset_guids.find(materials[index].get()); found != material_asset_guids.end())
                    mesh->SetCacheMaterialAssetGuid(index, found->second);
            }
        }
        if (!imported_skeleton_guid.IsEmpty())
        {
            for (const auto &output : outputs)
            {
                if (const auto mesh = std::dynamic_pointer_cast<SkeletonMesh>(output._object))
                    mesh->SetSkeletonAsset(imported_skeleton_guid, imported_skeleton_asset);
            }
            for (const auto &clip : imported_clips)
                clip->SkeletonGuid(imported_skeleton_guid);
        }
        // Material GUIDs are assigned above, but the corresponding assets must be published before a Mesh
        // can validate its persistent material references. Preserve the original import return object.
        if (!outputs.empty())
            ret_res = outputs.front()._object;
        const auto dependency_order = [](const ImportOutput &output)
        {
            if (std::dynamic_pointer_cast<AnimationClip>(output._object))
                return 2;
            if (std::dynamic_pointer_cast<Mesh>(output._object) || std::dynamic_pointer_cast<SkeletonMesh>(output._object))
                return 1;
            return 0;
        };
        std::stable_sort(outputs.begin(), outputs.end(), [&](const ImportOutput &left, const ImportOutput &right)
        {
            return dependency_order(left) < dependency_order(right);
        });
        Vector<Guid> committed_new_outputs;
        for (const auto &output : outputs)
        {
            if (std::dynamic_pointer_cast<Mesh>(output._object))
            {
                const auto *typed = dynamic_cast<const MeshImportSetting *>(resolved_setting);
                SetImportSetting(output._record._guid, typed ? *typed : MeshImportSetting::Default());
            }
            else if (std::dynamic_pointer_cast<Texture>(output._object))
            {
                const auto *typed = dynamic_cast<const TextureImportSetting *>(resolved_setting);
                SetImportSetting(output._record._guid, typed ? *typed : inferred_texture_setting);
            }
            AssetLoadResult candidate;
            candidate._object = output._object;
            candidate._document_guid = output._record._guid;
            candidate._document_type = AssetTypeName(output._record._type);
            candidate._name = output._record._name;
            candidate._source_reference = output._record._source_reference;
            const bool prepared = PrepareChildren(output._record, candidate, true);
            const auto expected = _system._impl->_asset_registry.FindHandle(output._record._guid).GetRevision();
            if (!prepared || !SaveCandidate(output._record, std::move(candidate), expected, true))
            {
                _import_settings.erase(output._record._guid);
                for (auto guid = committed_new_outputs.rbegin(); guid != committed_new_outputs.rend(); ++guid)
                    Delete(*guid);
                LOG_ERROR("Import save failed; existing overwritten outputs and external sources are not an atomic batch");
                return nullptr;
            }
            if (!output._existed)
                committed_new_outputs.push_back(output._record._guid);
        }

		return ret_res;
	}

}
