#include "pch.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetDocument.h"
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
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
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
#include <unordered_set>
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/memorystream.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/reader.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include "AssetDocumentHelpers.h"

namespace Ailu
{
    namespace fs = std::filesystem;
    using namespace Render;
    using AssetDocumentInternal::MakeStoredExternalAssetPath;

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
			if (ext == ".gltf")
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
        if (!_system._project_mounted || _system._read_only || _system._is_shutting_down)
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
        const auto *mount = _system._storage.FindMount(domain);
        if (mount == nullptr || _system._storage.IsReadOnly(domain))
        {
            return false;
        }
        if (pending_asset != nullptr && (pending_asset->_domain != domain || pending_asset->_sub_asset))
        {
            return false;
        }
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.SetFormatOptions(rapidjson::kFormatSingleLineArray);
        writer.StartObject();
        writer.Key("assets");
        writer.StartArray();
        const auto write_entry = [&writer](const Guid &guid, StringView uri, const Type *type)
        {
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
        };
        bool pending_written = pending_asset == nullptr;
        for (const auto &[uri, guid] : _system._database._uri_to_guid)
        {
            const auto record_it = _system._database._records.find(guid);
            if (record_it == _system._database._records.end())
                continue;
            const auto &record = record_it->second;
            if (record._domain != domain || record._sub_asset)
                continue;
            if ((pending_asset != nullptr && record._guid == pending_asset->_guid) ||
                std::find(excluded_guids.begin(), excluded_guids.end(), record._guid) != excluded_guids.end())
                continue;
            if (!pending_written && pending_asset->_uri < record._uri)
            {
                write_entry(pending_asset->_guid, pending_asset->_uri, pending_asset->_type);
                pending_written = true;
            }
            write_entry(record._guid, record._uri, record._type);
        }
        if (!pending_written)
            write_entry(pending_asset->_guid, pending_asset->_uri, pending_asset->_type);
        writer.EndArray();
        writer.EndObject();
        return SaveAssetTextAtomically(StringView(buffer.GetString(), buffer.GetSize()), mount->_database_path);
    }
    bool AssetEditor::MovePath(StringView source_uri, StringView target_uri, bool directory)
    {
        _system.RequireOwner();
        if (_system._is_committing || _system._is_notifying)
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
        for (const auto &record : _system._database.Query(AssetQuery{EAssetDomain::kProject}))
        {
            if (record._sub_asset)
            {
                continue;
            }
            AuthoringDocumentMove document;
            if (!ReadAuthoringDocument(_system._storage, record, document))
            {
                LOG_WARNING("Asset move cannot validate source references in {}", record._uri);
                return false;
            }
            const bool moving = directory ? record._uri.starts_with(old_prefix) : record._uri == old_uri;
            if (moving)
            {
                document._after._uri = directory ? new_prefix + record._uri.substr(old_prefix.size()) : new_uri;
                document._after_path = _system._storage.ResolvePath(document._after._uri);
                if (!directory && PathUtils::GetFileName(record._uri, true) != PathUtils::GetFileName(new_uri, true))
                {
                    document._after._name = PathUtils::GetFileName(new_uri);
                }
                if (_system._database.Find(document._after._uri).has_value())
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
                const auto result = _system._database.Update(document._after);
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
                restored = _system._database.Update(record)._success && restored;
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
                _system._asset_registry.FindHandle(document._after._guid).Resolve())
                _system.ReloadAsset(document._after._guid);
        }
        return true;
    }

    bool AssetEditor::DeletePath(StringView source_uri, bool directory)
    {
        _system.RequireOwner();
        if (_system._is_committing || _system._is_notifying)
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
            const auto record = _system._database.Find(uri);
            return record && !record->_sub_asset && Delete(std::span(&record->_guid, 1u));
        }

        const String prefix = uri + "/";
        Vector<Guid> removed_guids;
        String reusable_bytes;
        String source_ref_uri;
        for (const auto &record : _system._database.Query(AssetQuery{EAssetDomain::kProject}))
        {
            if (record._sub_asset)
                continue;
            if (record._uri.starts_with(prefix))
            {
                removed_guids.push_back(record._guid);
                continue;
            }
            if (!ReadAuthoringSourceUri(_system._storage, record, reusable_bytes, source_ref_uri))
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
            if (_system._storage.Cache() == nullptr || !_system._storage.Cache()->RemoveArtifacts(removed_guids))
            {
                for (const Guid &guid : removed_guids)
                    _system._pending_artifact_cleanup_guids.push(guid);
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
        if (_system._is_committing || _system._is_notifying || guids.empty())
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
            const auto record = _system._database.Find(guid);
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
                if (!ReadAuthoringSourceUri(_system._storage, target._record, reusable_bytes, target._source_uri))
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
            for (const auto &record : _system._database.Query(AssetQuery{EAssetDomain::kProject}))
            {
                if (record._sub_asset || removing_uris.contains(record._uri))
                    continue;
                if (ReadAuthoringSourceUri(_system._storage, record, reusable_bytes, other_source_uri) &&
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
        if (_system._storage.Cache() == nullptr || !_system._storage.Cache()->RemoveArtifacts(removed_guids))
        {
            for (const Guid &guid : removed_guids)
                _system._pending_artifact_cleanup_guids.push(guid);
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

        // Exact rollback for the document, its durable mesh source and the project index of one save operation.
        struct AssetSaveFiles
        {
            struct File
            {
                Path _path;
                Path _backup_path;
                bool _existed = false;
                bool _changed = false;
            };
            Vector<File> _files;
            bool _committed = false;
            bool Remember(const Path &path)
            {
                std::error_code error;
                File file;
                file._path = path;
                file._existed = fs::exists(path, error);
                if (error)
                    return false;
                if (file._existed)
                {
                    file._backup_path = path;
                    file._backup_path += Path(".save-backup-" + Guid::Generate().ToString());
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
            ~AssetSaveFiles()
            {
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
    }

    AssetEditor::AssetEditor(AssetSystem &system) : _system(system) {}

    bool AssetEditor::PrepareChildren(const AssetRecord &record, AssetLoadResult &candidate, bool create_missing)
    {
        if (auto *mesh = dynamic_cast<Mesh *>(candidate._object.get()))
        {
            String error;
            if (create_missing && candidate._object != _system.GetHandle<Object>(record._guid).ResolveMutableSnapshot() &&
                !ResolveEmbeddedMaterialIdentitiesForDocument(*mesh, _system._storage.ResolvePath(record._uri), error))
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
                    const auto identity = _system._asset_registry.FindCurrent(sprite->ID());
                    const auto previous = _system._database.Find(identity._guid);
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
                    while (_system._database.Find(child._guid));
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
            const auto existing = _system._database.Find(child._guid);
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
        context._storage = &_system._storage;
        context._database = &_system._database;
        context._registry = &_system._asset_registry;
        context._sub_assets = candidate._sub_assets;
        context._import_setting = candidate._import_setting ? candidate._import_setting.get() : GetImportSetting(record._guid);
        context._system_path = _system._storage.ResolvePath(record._uri);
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

    AssetOperationResult AssetEditor::CreateAndSave(const String &uri, Ref<Object> object, bool overwrite, StringView source_reference,
                                                   const ImportSetting *setting)
    {
        return CreateImpl(uri, std::move(object), overwrite, source_reference, true, setting);
    }

    AssetOperationResult AssetEditor::CreateImpl(const String &input, Ref<Object> object, bool overwrite, StringView source_reference, bool save,
                                                const ImportSetting *setting)
    {
        _system.RequireOwner();
        String uri, error;
        Path path;
        if (_system._is_committing || _system._is_notifying || !ResolveWritablePath(input, uri, path, error))
            return AuthoringFailure("asset_path_invalid", error);
        if (!object || !_system.FindAssetHandler(object->GetType()))
            return AuthoringFailure("asset_type_unsupported", "A supported typed candidate is required");
        const auto existing = _system._database.Find(uri);
        if (existing && (!overwrite || existing->_type != object->GetType()))
            return AuthoringFailure("asset_path_conflict", "An asset already owns the requested URI");
        std::error_code fs_error;
        if (!existing && (fs::exists(path, fs_error) || fs_error))
            return AuthoringFailure("asset_file_exists", "Register the existing document to preserve its stable GUID");
        AssetRecord record = existing.value_or(AssetRecord{});
        if (!existing)
        {
            do
            {
                record._guid = Guid::Generate();
            }
            while (_system._database.Find(record._guid));
        }
        record._uri = uri;
        record._type = object->GetType();
        record._domain = EAssetDomain::kProject;
        record._name = PathUtils::GetFileName(uri);
        record._source_reference = String(source_reference);
        AssetLoadResult candidate;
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
        if (!PrepareChildren(record, candidate, true))
            return AuthoringFailure("asset_child_identity_invalid", "Subasset candidate validation failed");
        const auto expected = _system._asset_registry.FindHandle(record._guid).GetRevision();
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
            _system._database._edit_states.at(record._guid) = edit_state;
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
        if (_system._is_committing || _system._is_notifying || !ResolveWritablePath(input, uri, path, error))
            return AuthoringFailure("asset_path_invalid", error);
        AssetRecord record;
        if (!_system.ReadDocumentRecord(uri, record, error) || (expected_type && !_system.IsTypeCompatible(expected_type, record._type)))
            return AuthoringFailure("asset_header_invalid", error);
        const auto existing = _system._database.Find(uri);
        const auto by_guid = _system._database.Find(record._guid);
        if ((existing && (existing->_guid != record._guid || existing->_type != record._type)) ||
            (by_guid && (by_guid->_uri != uri || by_guid->_type != record._type)))
            return AuthoringFailure("asset_identity_conflict", "Document identity conflicts with the registered catalog");
        if (existing)
            return {._success = true, ._reused = true, ._guid = record._guid};
        AssetOperationResult success{._success = true, ._guid = record._guid};
        const auto *mount = _system._storage.FindMount(record._domain);
        AssetSaveFiles files;
        if (!mount || !files.Remember(mount->_database_path) || !SaveDatabase(record._domain, &record))
            return AuthoringFailure("asset_database_save_failed", "Could not persist metadata registration");
        files.MarkWritten(mount->_database_path);
        if (!_system.IndexSubAssets(record, path, true))
            return AuthoringFailure("asset_child_identity_invalid", "Document metadata or child identities conflict with the catalog");
        files._committed = true;
        return success;
    }

    bool AssetEditor::SaveCandidate(AssetRecord record, AssetLoadResult candidate, u64 expected_snapshot_revision, bool mark_modified,
                                      Vector<AssetPublishedEvent> *deferred_events, AssetEditPublication *publication)
    {
        String uri, error;
        Path path;
        if (_system._is_committing || _system._is_notifying || !candidate || !ResolveWritablePath(record._uri, uri, path, error))
            return false;
        const auto handle = _system._asset_registry.FindHandle(record._guid);
        if (handle.GetRevision() != expected_snapshot_revision || !PrepareChildren(record, candidate, false))
            return false;
        auto *handler = _system.FindAssetHandler(record._type);
        if (!handler)
            return false;
        AssetSaveContext context;
        context._record = &record;
        context._snapshot = candidate._object;
        context._database = &_system._database;
        context._registry = &_system._asset_registry;
        context._storage = &_system._storage;
        context._system_path = path;
        context._sub_assets = candidate._sub_assets;
        context._import_setting = candidate._import_setting ? candidate._import_setting.get() : GetImportSetting(record._guid);
        auto saved = handler->Save(context);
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
        const auto extracted = ExtractAssetDocumentReferences(type_name, saved._document);
        candidate._residency = _system.PrepareVersionResidency(record._guid, type_name, extracted, residency_error);
        if (!candidate._residency)
            return false;
        candidate._residency = _system.SpecializeVersionResidency(candidate._object, candidate._residency);
        candidate._dependencies = saved._dependencies;
        candidate._dependency_origins = ExtractDependencyOrigins(extracted);
        for (auto &origin : candidate._dependency_origins)
        {
            if (origin._guid.IsEmpty() && !origin._uri.empty())
            {
                const auto target = _system._database.Find(origin._uri);
                if (target)
                    origin._guid = target->_guid;
            }
            if (!origin._guid.IsEmpty())
            {
                const Guid canonical = _system._database.CanonicalGuid(origin._guid);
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
        const auto *mount = _system._storage.FindMount(record._domain);
        if (!mount)
            return false;
        auto saved_state = EditState(record._guid);
        if (mark_modified)
            saved_state.MarkModified();
        saved_state.MarkSaved(saved_state._revision);
        AssetSaveFiles files;
        if (!files.Remember(path) || !files.Remember(mount->_database_path))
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
            if (!SaveAssetTextAtomically(StringView(reinterpret_cast<const char *>(bytes.data()), bytes.size()), sidecar))
                return false;
            files.MarkWritten(sidecar);
        }
        Vector<Path> native_paths;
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
                fs::create_directories(native_path.parent_path(), fs_error);
                if (fs_error || !files.Remember(native_path) ||
                    !SaveAssetTextAtomically(StringView(reinterpret_cast<const char *>(native._bytes.data()), native._bytes.size()), native_path))
                    return false;
                files.MarkWritten(native_path);
            }
        }
        if (!SaveAssetTextAtomically(saved._document, path))
            return false;
        files.MarkWritten(path);
        if (!SaveDatabase(record._domain, &record))
            return false;
        files.MarkWritten(mount->_database_path);
        Vector<AssetPublishedEvent> events;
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
            auto &database = _system._database;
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
                _system._asset_registry.SetDependencies(handle, record._dependencies);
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
        _system._database._edit_states.at(record._guid) = saved_state;
        _system.RefreshDirtyResidency(record._guid);
        files._committed = true;
        if (publication)
            *publication = {saved_state._revision, events.empty() ? expected_snapshot_revision : events.front()._new_revision};
        try
        {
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
        if (deferred_events)
            *deferred_events = std::move(events);
        else
            _system.NotifyPublishedGroup(events);
        return true;
    }

    bool AssetEditor::Save(const Guid &guid)
    {
        _system.RequireOwner();
        auto record = _system._database.Find(guid);
        if (_system._is_committing || _system._is_notifying || !record || record->_sub_asset || _system._storage.IsReadOnly(record->_domain) ||
            (record->_type == SceneAssetDocument::StaticType() && EditState(record->_guid).IsDirty()))
            return false; // Runtime edits require an explicit capture; the published document may be the last saved version.
        AssetLoadResult candidate;
        candidate._object = _system.GetHandle<Object>(guid).ResolveMutableSnapshot();
        if (!candidate._object)
        {
            // A clean Catalog entry may outlive its evicted current. Never reload over unsaved authoring state.
            if (EditState(guid).IsDirty())
                return false;
            candidate._object = _system.LoadSnapshot<Object>(guid);
            record = _system._database.Find(guid); // Owner load/publication callbacks may unregister or replace the entry.
            if (!record || !candidate._object || candidate._object != _system.GetHandle<Object>(guid).ResolveMutableSnapshot())
                return false;
        }
        candidate._document_guid = record->_guid;
        candidate._document_type = AssetTypeName(record->_type);
        candidate._name = record->_name;
        candidate._source_reference = record->_source_reference;
        if (!PrepareChildren(*record, candidate, false))
            return false;
        return SaveCandidate(*record, std::move(candidate), _system._asset_registry.FindHandle(record->_guid).GetRevision(), false);
    }

    bool AssetEditor::SaveSceneDocument(const Guid &guid, Ref<SceneAssetDocument> document, u64 expected_edit_revision,
                                           u64 expected_snapshot_revision, AssetEditPublication *publication)
    {
        _system.RequireOwner();
        const auto record = _system._database.Find(guid);
        const auto handle = _system._asset_registry.FindHandle(guid);
        if (!record || record->_sub_asset || record->_type != SceneAssetDocument::StaticType() || !document ||
            (!document->_header._guid.empty() && Guid(document->_header._guid) != guid) ||
            (!document->_header._asset_type.empty() && FindAssetType(document->_header._asset_type) != SceneAssetDocument::StaticType()) ||
            _system._is_committing || _system._is_notifying || _system._is_shutting_down || _system._storage.IsReadOnly(record->_domain) ||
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

    Ref<AssetEditSession> AssetEditor::BeginEdit(const Guid &guid)
    {
        _system.RequireOwner();
        const auto record = _system._database.Find(guid);
        if (!record || record->_sub_asset || _system._storage.IsReadOnly(record->_domain))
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
        const auto state = _system._asset_registry.FindHandle(record->_guid).ReadState();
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
        _system.RequireOwner();
        const auto ticket = _system._loader->RequestDiscard(session);
        auto status = _system._loader->Query(ticket);
        if (!status.IsTerminal())
            status = _system._loader->Wait(ticket);
        _system._loader->Release(ticket);
        error = status._error;
        return status._state == EAssetRequestState::kReady;
    }

    bool AssetEditor::PublishEditedAsset(const Guid &guid, Ref<Object> object, u64 expected_revision, u64 expected_snapshot_revision,
                                         String &error, const Vector<AssetDependency> &dependencies, AssetEditPublication *publication)
    {
        _system.RequireOwner();
        error.clear();
        const auto record = _system._database.Find(guid);
        const auto handle = _system._asset_registry.FindHandle(guid);
        if (!record || record->_sub_asset || _system._is_committing || _system._is_notifying ||
            _system._storage.IsReadOnly(record->_domain) || !object || object->GetType() != record->_type ||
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
        _system._database._edit_states.at(guid) = edit_state;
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
        const auto record = _system._database.Find(session._guid);
        const auto handle = _system._asset_registry.FindHandle(session._guid);
        if (!record || session._publishing || _system._is_committing || _system._is_notifying ||
            _system._storage.IsReadOnly(record->_domain) || handle._slot_generation != session._slot_generation ||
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
        _system._database._edit_states.at(session._guid) = edit_state;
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
        const auto record = _system._database.Find(session._guid);
        const auto handle = _system._asset_registry.FindHandle(session._guid);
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
        _system._database.SetEditState(guid, state);
        _system.RefreshDirtyResidency(guid);
        return revision;
    }

    void AssetEditor::RestoreRevision(const Guid &guid, u64 revision)
    {
        auto state = EditState(guid);
        state.RestoreRevision(revision);
        _system._database.SetEditState(guid, state);
        _system.RefreshDirtyResidency(guid);
    }

    AssetEditState AssetEditor::EditState(const Guid &guid) const
    {
        return _system._database.GetEditState(guid).value_or(AssetEditState{});
    }

    const ImportSetting *AssetEditor::GetImportSetting(const Guid &guid) const
    {
        _system.RequireOwner();
        const auto it = _import_settings.find(guid);
        return it == _import_settings.end() ? nullptr : std::visit([](const auto &value) -> const ImportSetting * { return &value; }, it->second);
    }

    const ImportSetting *AssetEditor::GetImportSetting(StringView uri) const
    {
        const auto record = _system._database.Find(AssetSystem::NormalizeAssetPath(String(uri)));
        return record ? GetImportSetting(record->_guid) : nullptr;
    }

    void AssetEditor::SetImportSetting(const Guid &guid, const ImportSetting &setting)
    {
        _system.RequireOwner();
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
        const auto record = _system._database.Find(AssetSystem::NormalizeAssetPath(String(uri)));
        if (record)
            SetImportSetting(record->_guid, setting);
    }

    bool AssetEditor::SaveAllUnsaved()
    {
        bool success = true;
        for (const auto &record : _system._database.Query())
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
        const auto record = _system._database.Find(guid);
        return record && !record->_sub_asset && MovePath(record->_uri, uri, false);
    }
    bool AssetEditor::MoveDirectory(StringView source, StringView target) { return MovePath(source, target, true); }
    bool AssetEditor::Rename(const Guid &guid, const String &name)
    {
        const auto record = _system._database.Find(guid);
        if (!record || name.empty() || name == "." || name == ".." || name.find_first_of("\\/:*?\"<>|") != String::npos)
            return false;
        const auto filename = PathUtils::FromUtf8(record->_uri.substr(record->_uri.find_last_of('/') + 1u));
        return Move(guid, record->_uri.substr(0u, record->_uri.find_last_of('/') + 1u) + name + PathUtils::ToUtf8(filename.extension()));
    }

    bool AssetEditor::Reimport(const Guid &guid)
    {
        return _system.Reload(guid, EAssetUpdateReason::kManualReimport, true);
    }

    Ref<void> AssetEditor::Import(const Path &source, const Path &target, const ImportSetting &setting)
    {
        _system.RequireOwner();
        if (_system._is_notifying || _system._is_committing || _system._is_shutting_down)
            return nullptr;
        String target_uri, error;
        Path checked_target;
        if (!ResolveWritablePath(_system._storage.GetUri(target), target_uri, checked_target, error))
            return nullptr;
        return ImportImpl(source, checked_target, setting);
    }

    void AssetEditor::ImportAsync(const Path &source, const Path &target, const ImportSetting &setting, std::function<void(Ref<void>)> callback)
    {
        _system.RequireOwner();
        if (_system._is_shutting_down)
            return;
        ImportSettingValue copied = setting;
        if (const auto *typed = dynamic_cast<const TextureImportSetting *>(&setting))
            copied = *typed;
        else if (const auto *typed = dynamic_cast<const MeshImportSetting *>(&setting))
            copied = *typed;
        else if (const auto *typed = dynamic_cast<const ShaderImportSetting *>(&setting))
            copied = *typed;
        _system._sync_tasks.push([this, source, target, copied = std::move(copied), callback = std::move(callback)]()
        {
            if (_system._is_shutting_down)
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
        if (ext.empty() || (!AssetSystem::kHDRImageExt.contains(ext) && !AssetSystem::kLDRImageExt.contains(ext) &&
                            !AssetSystem::kMeshExt.contains(ext) && !AssetSystem::kAudioExt.contains(ext)))
		{
			LOG_ERROR("Path {} is not a supported file!", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		auto res_copy_path = dir / p.filename();
        if (AssetSystem::kHDRImageExt.contains(ext) || AssetSystem::kLDRImageExt.contains(ext) || AssetSystem::kAudioExt.contains(ext))
        {
            const String destination_uri = _system.GetAssetUri(dir / Path(p.stem().wstring() + L".alasset"));
            String normalized, error;
            Path destination;
            std::error_code destination_error;
            if (!ResolveWritablePath(destination_uri, normalized, destination, error) || _system._database.Find(normalized).has_value() ||
                fs::exists(destination, destination_error) || destination_error)
            {
                LOG_ERROR("Import destination is unavailable or already owned: {} [{}]", destination_uri, error);
                return nullptr;
            }
        }
		if (resolved_setting->_is_copy)
		{
			FileManager::CopyFile(sys_path, res_copy_path);
			if (StringUtils::ToLower(ext) == ".gltf")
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
		if (_system._database.Find(external_asset_path).has_value())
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
        else if (AssetSystem::kHDRImageExt.contains(ext) || AssetSystem::kLDRImageExt.contains(ext))
        {
            auto tex_import_setting = dynamic_cast<const TextureImportSetting *>(resolved_setting);
            tex_import_setting = tex_import_setting ? tex_import_setting : &TextureImportSetting::Default();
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
            const auto existing = _system._database.Find(normalized);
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
                while (_system._database.Find(output._record._guid) || std::any_of(outputs.begin(), outputs.end(), [&](const auto &previous)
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
                SetImportSetting(output._record._guid, typed ? *typed : TextureImportSetting::Default());
            }
            AssetLoadResult candidate;
            candidate._object = output._object;
            candidate._document_guid = output._record._guid;
            candidate._document_type = AssetTypeName(output._record._type);
            candidate._name = output._record._name;
            candidate._source_reference = output._record._source_reference;
            const bool prepared = PrepareChildren(output._record, candidate, true);
            const auto expected = _system._asset_registry.FindHandle(output._record._guid).GetRevision();
            if (!prepared || !SaveCandidate(output._record, std::move(candidate), expected, true))
            {
                _import_settings.erase(output._record._guid);
                for (const auto &guid : committed_new_outputs)
                    Delete(guid);
                LOG_ERROR("Import save failed; existing overwritten outputs and external sources are not an atomic batch");
                return nullptr;
            }
            if (!output._existed)
                committed_new_outputs.push_back(output._record._guid);
            if (!ret_res)
                ret_res = output._object;
        }

		return ret_res;
	}

}
