#include "BuildPipeline/CookPipeline.h"

#include "Assets/DerivedDataCache.h"
#include "Assets/AnimationClipArtifact.h"
#include "Assets/AssetDocument.h"
#include "Assets/MeshArtifact.h"
#include "Assets/EmbeddedMaterialIdentity.h"
#include "Assets/TextureImporter.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Path.h"
#include "Framework/Parser/AssetParser.h"
#include "Framework/Parser/GltfParser.h"
#include "Framework/Parser/AssetParser.h"
#include "Objects/JsonArchive.h"

#include "pch.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <set>

#ifdef _WIN32
#include <objbase.h>
#endif

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/istreamwrapper.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

namespace Ailu::Build
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr u32 kCookCacheVersion = 1u;
        constexpr u32 kCookToolVersion = 1u;
        constexpr u64 kFnvOffset = 14695981039346656037ull;
        constexpr u64 kFnvPrime = 1099511628211ull;

        void HashBytes(u64 &hash, const void *data, size_t size)
        {
            const auto *bytes = static_cast<const u8 *>(data);
            for (size_t index = 0u; index < size; ++index)
            {
                hash ^= bytes[index];
                hash *= kFnvPrime;
            }
        }

        void HashString(u64 &hash, const String &value)
        {
            const u32 length = static_cast<u32>(value.size());
            HashBytes(hash, &length, sizeof(length));
            HashBytes(hash, value.data(), value.size());
        }

        void HashPath(u64 &hash, const WString &value)
        {
            HashString(hash, ToChar(PathUtils::FormatFilePath(value)));
        }

        String HashFile(const WString &path, u64 *size = nullptr)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open())
            {
                if (size != nullptr)
                    *size = 0u;
                return {};
            }

            u64 hash = kFnvOffset;
            u64 total_size = 0u;
            Vector<u8> buffer(64u * 1024u);
            while (file.good())
            {
                file.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
                const std::streamsize count = file.gcount();
                if (count > 0)
                {
                    HashBytes(hash, buffer.data(), static_cast<size_t>(count));
                    total_size += static_cast<u64>(count);
                }
            }
            if (size != nullptr)
                *size = total_size;
            return std::format("fnv1a64:{:016x}", hash);
        }

        bool ReadBytes(const WString &path, Vector<u8> &out_data)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open())
                return false;
            file.seekg(0, std::ios::end);
            const std::streamoff size = file.tellg();
            if (size < 0)
                return false;
            file.seekg(0, std::ios::beg);
            out_data.resize(static_cast<size_t>(size));
            if (size > 0)
                file.read(reinterpret_cast<char *>(out_data.data()), size);
            return file.good() || file.eof();
        }

        WString ResolveInputPath(const WString &source, const WString &source_root, const WString &input);

        bool ValidateArtifactFile(const WString &path, const AssetArtifactKey &key, EAssetArtifactType type)
        {
            Vector<u8> data;
            if (!ReadBytes(path, data))
                return false;
            AssetArtifactReader reader;
            return reader.Load(data, key, type);
        }

        bool LoadAssetJson(const WString &path, rapidjson::Document &out_document)
        {
            std::ifstream file(path);
            if (!file.is_open())
                return false;
            rapidjson::IStreamWrapper stream(file);
            out_document.ParseStream(stream);
            return !out_document.HasParseError() && out_document.IsObject();
        }

        template<typename TDocument>
        bool LoadCookDocument(const WString &path, TDocument &document)
        {
            JsonArchive archive;
            archive.Load(path);
            if (!archive.IsLoaded())
                return false;
            if constexpr (requires(TDocument &value, FArchive &ar) { value.Deserialize(ar); })
                document.Deserialize(archive);
            else
            {
                const Type *type = document.GetType();
                if (type == nullptr)
                    return false;
                for (const auto &property : type->GetProperties())
                    property.Deserialize(&document, archive);
            }
            return true;
        }

        String JsonString(const rapidjson::Value &object, const char *name)
        {
            return object.HasMember(name) && object[name].IsString()
                ? String(object[name].GetString(), object[name].GetStringLength()) : String{};
        }

        bool JsonBool(const rapidjson::Value &object, const char *name, bool fallback)
        {
            return object.HasMember(name) && object[name].IsBool() ? object[name].GetBool() : fallback;
        }

        ETextureContent ParseTextureContent(const String &value, ETextureContent fallback)
        {
            if (value == "kNormal") return ETextureContent::kNormal;
            if (value == "kData") return ETextureContent::kData;
            if (value == "kHdr") return ETextureContent::kHdr;
            return value == "kColor" ? ETextureContent::kColor : fallback;
        }

        ETextureCompression ParseTextureCompression(const String &value, ETextureCompression fallback)
        {
            if (value == "kNone") return ETextureCompression::kNone;
            if (value == "kBc1") return ETextureCompression::kBc1;
            if (value == "kBc3") return ETextureCompression::kBc3;
            if (value == "kBc4") return ETextureCompression::kBc4;
            if (value == "kBc5") return ETextureCompression::kBc5;
            if (value == "kBc6H") return ETextureCompression::kBc6H;
            if (value == "kBc7") return ETextureCompression::kBc7;
            return value == "kAuto" ? ETextureCompression::kAuto : fallback;
        }

        ETextureCompressionQuality ParseTextureCompressionQuality(const String &value,
                                                                  ETextureCompressionQuality fallback)
        {
            if (value == "kFast") return ETextureCompressionQuality::kFast;
            if (value == "kHigh") return ETextureCompressionQuality::kHigh;
            return value == "kNormal" ? ETextureCompressionQuality::kNormal : fallback;
        }

        ETextureMaxSize ParseTextureMaxSize(const String &value, ETextureMaxSize fallback)
        {
            static constexpr ETextureMaxSize s_sizes[] = {
                ETextureMaxSize::k32x32, ETextureMaxSize::k64x64, ETextureMaxSize::k128x128,
                ETextureMaxSize::k256x256, ETextureMaxSize::k512x512, ETextureMaxSize::k1024x1024,
                ETextureMaxSize::k2048x2048, ETextureMaxSize::k4096x4096, ETextureMaxSize::k8192x8192,
                ETextureMaxSize::k16384x16384};
            for (const ETextureMaxSize size : s_sizes)
            {
                if (value == std::format("k{}x{}", static_cast<u32>(size), static_cast<u32>(size)))
                    return size;
            }
            return fallback;
        }

        TextureImportSetting ParseTextureImportSetting(const rapidjson::Document &document)
        {
            TextureImportSetting setting = TextureImportSetting::Default();
            if (!document.HasMember("_import_setting") || !document["_import_setting"].IsObject())
                return setting;
            const rapidjson::Value &json_setting = document["_import_setting"];
            setting._content = ParseTextureContent(JsonString(json_setting, "_content"), setting._content);
            setting._is_srgb = JsonBool(json_setting, "_is_srgb", setting._is_srgb);
            setting._generate_mipmap = JsonBool(json_setting, "_generate_mipmap", setting._generate_mipmap);
            setting._is_readable = JsonBool(json_setting, "_is_readable", setting._is_readable);
            setting._max_size = ParseTextureMaxSize(JsonString(json_setting, "_max_size"), setting._max_size);
            setting._compression = ParseTextureCompression(JsonString(json_setting, "_compression"), setting._compression);
            setting._compression_quality = ParseTextureCompressionQuality(JsonString(json_setting, "_compression_quality"),
                                                                          setting._compression_quality);
            return setting;
        }

        u64 HashJsonValue(const rapidjson::Value *value)
        {
            if (value == nullptr)
                return 0u;
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            value->Accept(writer);
            u64 hash = kFnvOffset;
            HashBytes(hash, buffer.GetString(), buffer.GetSize());
            return hash;
        }

        bool WriteBytesAtomic(const WString &path, const Vector<u8> &data)
        {
            const fs::path target(path);
            std::error_code error;
            fs::create_directories(target.parent_path(), error);
            if (error)
                return false;
            const fs::path temporary = target.wstring() + L".tmp";
            {
                std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
                if (!file.is_open())
                    return false;
                if (!data.empty())
                    file.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
                file.flush();
                if (!file)
                    return false;
            }
#ifdef _WIN32
            if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return false;
#else
            fs::rename(temporary, target, error);
            if (error)
                return false;
#endif
            return true;
        }

        bool CookTextureArtifact(const WString &document_path, const WString &source_root, const AssetArtifactKey &key,
                                 Vector<u8> &out_payload)
        {
            rapidjson::Document document;
            if (!LoadAssetJson(document_path, document))
                return false;
            const WString source_path = ResolveInputPath(document_path, source_root,
                                                         ToWChar(JsonString(document, "_file")));
            if (source_path.empty())
                return false;

#ifdef _WIN32
            struct CookComState
            {
                CookComState()
                {
                    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    _available = SUCCEEDED(result) || result == RPC_E_CHANGED_MODE;
                    _uninitialize = SUCCEEDED(result);
                }

                ~CookComState()
                {
                    if (_uninitialize)
                        CoUninitialize();
                }

                bool _available = false;
                bool _uninitialize = false;
            };
            static thread_local CookComState s_com_state;
            if (!s_com_state._available)
                return false;
#endif
            TextureArtifact artifact;
            TextureImporter importer;
            const bool imported = importer.Import(source_path, ParseTextureImportSetting(document), artifact);
            const bool serialized = imported && SerializeTextureArtifact(artifact, key, out_payload);
            return serialized;
        }

        bool ReadJsonFloat(const rapidjson::Value &object, const char *name, f32 &out_value)
        {
            if (!object.HasMember(name) || !object[name].IsNumber())
                return false;
            out_value = object[name].GetFloat();
            return true;
        }

        bool ReadJsonUInt(const rapidjson::Value &object, const char *name, u32 &out_value)
        {
            if (!object.HasMember(name) || !object[name].IsUint())
                return false;
            out_value = object[name].GetUint();
            return true;
        }

        bool ReadJsonVector3(const rapidjson::Value &value, Vector3f &out_value)
        {
            if (!value.IsArray() || value.Size() != 3u || !value[0].IsNumber() || !value[1].IsNumber() ||
                !value[2].IsNumber())
                return false;
            out_value = Vector3f{value[0].GetFloat(), value[1].GetFloat(), value[2].GetFloat()};
            return true;
        }

        bool ReadJsonQuaternion(const rapidjson::Value &value, Quaternion &out_value)
        {
            if (!value.IsArray() || value.Size() != 4u || !value[0].IsNumber() || !value[1].IsNumber() ||
                !value[2].IsNumber() || !value[3].IsNumber())
                return false;
            out_value = Quaternion(value[0].GetFloat(), value[1].GetFloat(), value[2].GetFloat(), value[3].GetFloat());
            return true;
        }

        bool CookMeshArtifact(const WString &document_path, const WString &source_root, const AssetArtifactKey &key,
                              Vector<u8> &out_payload)
        {
            rapidjson::Document document;
            if (!LoadAssetJson(document_path, document))
                return false;
            const WString source_path = ResolveInputPath(document_path, source_root,
                                                         ToWChar(JsonString(document, "_file")));
            if (source_path.empty())
                return false;
            MeshArtifact artifact;
            const String extension = StringUtils::ToLower(fs::path(source_path).extension().string());
            if (extension == ".almesh")
            {
                Vector<u8> source_payload;
                if (!ReadBytes(source_path, source_payload))
                    return false;
                AssetArtifactKey native_key;
                native_key._artifact_version = kMeshArtifactVersion;
                if (!DeserializeMeshArtifact(source_payload, native_key, artifact))
                    return false;
            }
            else if (extension == ".fbx")
            {
                MeshAssetDocument mesh_document;
                if (!LoadCookDocument(document_path, mesh_document))
                    return false;
                MeshImportSetting setting = mesh_document._import_setting;
                setting._import_flag |= MeshImportSetting::kImportFlagMesh;
                setting._mesh_name = mesh_document._inner_file_name;
                if (!mesh_document._skeleton.IsEmpty())
                    setting._skeleton = mesh_document._skeleton;
                auto parser = TStaticAssetLoader<EResourceType::kStaticMesh, EMeshLoader>::GetParser(EMeshLoader::kFbx);
                if (parser == nullptr)
                    return false;
                parser->Parser(source_path, setting);
                List<Ref<Render::Mesh>> meshes;
                parser->GetMeshes(meshes);
                if (meshes.size() != 1u || meshes.front() == nullptr || !BuildMeshArtifact(*meshes.front(), artifact))
                    return false;
            }
            else
                return false;
            MeshAssetDocument identity_document;
            if (!LoadCookDocument(document_path, identity_document)) return false;
            if (identity_document._material_identity_version > 1u) return false;
            for (size_t slot = 0u; slot < identity_document._materials.size() && slot < artifact._materials.size(); ++slot)
                artifact._materials[slot]._asset_guid = Guid(identity_document._materials[slot]);
            if (!identity_document._embedded_materials.empty())
            {
                String identity_error;
                if (!ResolveEmbeddedMaterialIdentities(artifact._materials, identity_document._embedded_materials,
                    identity_document._material_identity_version >= 1u, identity_error))
                {
                    LOG_ERROR("Cook mesh material identity: {}", identity_error);
                    return false;
                }
            }
            return SerializeMeshArtifact(artifact, key, out_payload);
        }

        bool CookAnimationArtifact(const WString &document_path, const AssetArtifactKey &key, Vector<u8> &out_payload)
        {
            rapidjson::Document document;
            if (!LoadAssetJson(document_path, document))
                return false;
            AnimationClip clip;
            String clip_name = JsonString(document, "_clip_name");
            if (clip_name.empty() && document.HasMember("_header") && document["_header"].IsObject())
                clip_name = JsonString(document["_header"], "_asset_name");
            clip.Name(clip_name);
            u32 frame_count = 0u;
            if (ReadJsonUInt(document, "_frame_count", frame_count))
                clip.FrameCount(frame_count);
            f32 value = 0.0f;
            if (ReadJsonFloat(document, "_duration", value))
                clip.Duration(value);
            if (ReadJsonFloat(document, "_frame_rate", value))
                clip.FrameRate(value);
            if (ReadJsonFloat(document, "_frame_duration", value))
                clip.FrameDuration(value);
            if (document.HasMember("_is_looping") && document["_is_looping"].IsBool())
                clip.IsLooping(document["_is_looping"].GetBool());
            if (document.HasMember("_root_motion") && document["_root_motion"].IsObject())
            {
                const rapidjson::Value &root_motion = document["_root_motion"];
                RootMotionSettings &settings = clip.GetRootMotionSettings();
                settings._enabled = JsonBool(root_motion, "_enabled", settings._enabled);
                settings._root_bone_name = JsonString(root_motion, "_root_bone_name");
                const String translation_mode = JsonString(root_motion, "_translation_mode");
                if (translation_mode == "kNone")
                    settings._translation_mode = ERootMotionTranslationMode::kNone;
                else if (translation_mode == "kXYZ")
                    settings._translation_mode = ERootMotionTranslationMode::kXYZ;
                else if (translation_mode == "kXZ")
                    settings._translation_mode = ERootMotionTranslationMode::kXZ;
                const String rotation_mode = JsonString(root_motion, "_rotation_mode");
                if (rotation_mode == "kNone")
                    settings._rotation_mode = ERootMotionRotationMode::kNone;
                else if (rotation_mode == "kFull")
                    settings._rotation_mode = ERootMotionRotationMode::kFull;
                else if (rotation_mode == "kYaw")
                    settings._rotation_mode = ERootMotionRotationMode::kYaw;
            }
            const String skeleton_guid = JsonString(document, "_skeleton");
            const String preview_mesh_guid = JsonString(document, "_preview_mesh_guid");
            if (!skeleton_guid.empty())
                clip.SkeletonGuid(Guid(skeleton_guid));
            if (!preview_mesh_guid.empty())
                clip.PreviewMeshGuid(Guid(preview_mesh_guid));

            if (document.HasMember("_tracks") && document["_tracks"].IsArray())
            {
                for (const auto &track_document : document["_tracks"].GetArray())
                {
                    if (!track_document.IsObject() || !track_document.HasMember("_joint_index") ||
                        !track_document["_joint_index"].IsUint())
                        return false;
                    TransformTrack &track = clip[static_cast<u16>(track_document["_joint_index"].GetUint())];
                    const auto read_vector_keys = [&track_document](const char *name, VectorTrack &target)
                    {
                        if (!track_document.HasMember(name))
                            return true;
                        if (!track_document[name].IsArray())
                            return false;
                        target.Resize(track_document[name].Size());
                        for (u32 index = 0u; index < track_document[name].Size(); ++index)
                        {
                            const auto &key_document = track_document[name][index];
                            Vector3f vector;
                            f32 time = 0.0f;
                            if (!key_document.IsObject() || !ReadJsonFloat(key_document, "_time", time) ||
                                !key_document.HasMember("_value") ||
                                !ReadJsonVector3(key_document["_value"], vector))
                                return false;
                            target[index] = TrackHelpers::FromVector(vector);
                            target[index]._time = time;
                        }
                        return true;
                    };
                    if (!read_vector_keys("_position_keys", track.GetPositionTrack()) ||
                        !read_vector_keys("_scale_keys", track.GetScaleTrack()))
                        return false;
                    if (track_document.HasMember("_rotation_keys"))
                    {
                        const auto &rotation_keys = track_document["_rotation_keys"];
                        if (!rotation_keys.IsArray())
                            return false;
                        auto &target = track.GetRotationTrack();
                        target.Resize(rotation_keys.Size());
                        for (u32 index = 0u; index < rotation_keys.Size(); ++index)
                        {
                            const auto &key_document = rotation_keys[index];
                            Quaternion rotation;
                            f32 time = 0.0f;
                            if (!key_document.IsObject() || !ReadJsonFloat(key_document, "_time", time) ||
                                !key_document.HasMember("_value") ||
                                !ReadJsonQuaternion(key_document["_value"], rotation))
                                return false;
                            target[index] = TrackHelpers::FromQuaternion(rotation);
                            target[index]._time = time;
                        }
                    }
                }
            }
            if (document.HasMember("_sprite_frames") && document["_sprite_frames"].IsArray())
            {
                for (const auto &frame_document : document["_sprite_frames"].GetArray())
                {
                    f32 time = 0.0f;
                    const String sprite = JsonString(frame_document, "_sprite");
                    if (!frame_document.IsObject() || !ReadJsonFloat(frame_document, "_time", time) || sprite.empty())
                        return false;
                    clip.SpriteTrack().AddFrame({time, Guid(sprite)});
                }
            }
            if (document.HasMember("_events") && document["_events"].IsArray())
            {
                for (const auto &event_document : document["_events"].GetArray())
                {
                    f32 time = 0.0f;
                    u32 event_id = 0u;
                    if (!event_document.IsObject() || !ReadJsonFloat(event_document, "_time", time) ||
                        !ReadJsonUInt(event_document, "_event_id", event_id))
                        return false;
                    const String kind = JsonString(event_document, "_kind");
                    clip.AddEvent(AnimationEvent{time, event_id,
                                                  kind == "kGameplay" ? EAnimationEventKind::kGameplay
                                                                        : EAnimationEventKind::kCosmetic});
                }
            }
            if (clip.Duration() <= 0.0f)
                clip.RecalculateDuration();
            AnimationClipArtifact artifact;
            return BuildAnimationClipArtifact(clip, artifact) &&
                   SerializeAnimationClipArtifact(artifact, key, out_payload);
        }

        String DomainName(const BuildAssetNode &node)
        {
            return node._domain == EAssetDomain::kEngine ? "engine" : "project";
        }

        bool ParseLogicalPath(const WString &logical_path, String &domain, WString &relative)
        {
            WString normalized = logical_path;
            std::replace(normalized.begin(), normalized.end(), L'\\', L'/');
            if (normalized.starts_with(L"project://"))
            {
                domain = "project";
                relative = normalized.substr(10u);
            }
            else if (normalized.starts_with(L"engine://"))
            {
                domain = "engine";
                relative = normalized.substr(9u);
            }
            else
                return false;
            while (!relative.empty() && (relative.front() == L'/' || relative.front() == L'\\'))
                relative.erase(relative.begin());
            return !relative.empty();
        }

        WString ResolveInputPath(const WString &source, const WString &source_root, const WString &input)
        {
            const fs::path input_path(input);
            if (input_path.is_absolute() || input_path.has_root_name())
                return {};
            std::error_code error;
            fs::path candidate = fs::path(source).parent_path() / input_path;
            if (!fs::is_regular_file(candidate, error))
                candidate = fs::path(source_root) / input_path;
            return fs::is_regular_file(candidate, error) ? PathUtils::FormatFilePath(candidate.wstring()) : WString{};
        }

        ECookFormat RequestedFormat(const String &type)
        {
            if (type.ends_with("::Texture2D") || type.ends_with("::Texture3D"))
                return ECookFormat::kTexturePayload;
            if (type.ends_with("::Mesh") || type.ends_with("::SkeletonMesh"))
                return ECookFormat::kMeshPayload;
            if (type.ends_with("::AnimationClip"))
                return ECookFormat::kAnimationPayload;
            return ECookFormat::kDocumentCompat;
        }

        void AddDiagnostic(CookResult &result, const BuildAssetNode &node, const char *code, const WString &source,
                           const char *message)
        {
            result._diagnostics.push_back(BuildDiagnostic{code, EBuildDiagnosticSeverity::kError, node._guid, source, {}, message});
        }

        u64 CalculateDependencyHash(const WString &source_path)
        {
            if (StringUtils::ToLower(fs::path(ToChar(source_path)).extension().string()) != ".gltf")
                return 0u;
            u64 dependency_hash = kFnvOffset;
            const fs::path source(source_path);
            for (const String &uri : GltfParser::CollectExternalDependencyUris(source_path))
            {
                const fs::path dependency_path = (source.parent_path() / fs::path(ToWChar(uri))).lexically_normal();
                SourceFingerprint fingerprint;
                if (!CalculateSourceFingerprint(dependency_path.wstring(), fingerprint))
                    fingerprint = {};
                const u64 entry_hash = HashArtifactDependency(uri, fingerprint);
                HashBytes(dependency_hash, &entry_hash, sizeof(entry_hash));
            }
            return dependency_hash;
        }

        bool BuildArtifactKey(const BuildAssetNode &node, const WString &document_path, const WString &source_root,
                              AssetArtifactKey &out_key, EAssetArtifactType &out_type)
        {
            const ECookFormat format = RequestedFormat(node._type);
            if (format == ECookFormat::kDocumentCompat)
                return false;
            SourceFingerprint document_fingerprint;
            if (!CalculateSourceFingerprint(document_path, document_fingerprint))
                return false;

            if (format == ECookFormat::kAnimationPayload)
            {
                out_key._source_hash = document_fingerprint._content_hash;
                out_key._importer_version = kTextureImporterVersion;
                out_key._artifact_version = kAnimationClipArtifactVersion;
                out_type = EAssetArtifactType::kAnimationClip;
                return true;
            }

            WString external_path;
            rapidjson::Document document;
            if (!LoadAssetJson(document_path, document))
                return false;
            if (format == ECookFormat::kTexturePayload)
            {
                external_path = ToWChar(JsonString(document, "_file"));
                out_key._import_setting_hash = HashTextureImportSetting(ParseTextureImportSetting(document));
                out_type = EAssetArtifactType::kTexture;
                out_key._importer_version = kTextureImporterVersion;
                out_key._artifact_version = kTextureArtifactVersion;
            }
            else
            {
                external_path = ToWChar(JsonString(document, "_file"));
                out_key._import_setting_hash = HashJsonValue(document.HasMember("_import_setting")
                                                                  ? &document["_import_setting"] : nullptr);
                out_key._dependency_hash = CalculateDependencyHash(ResolveInputPath(document_path, source_root, external_path));
                out_type = EAssetArtifactType::kMesh;
                out_key._importer_version = kMeshImporterVersion;
                out_key._artifact_version = kMeshArtifactVersion;
            }
            const WString source_path = ResolveInputPath(document_path, source_root, external_path);
            if (source_path.empty())
                return false;
            SourceFingerprint source_fingerprint;
            if (!CalculateSourceFingerprint(source_path, source_fingerprint))
                return false;
            out_key._source_hash = source_fingerprint._content_hash;
            return true;
        }

        bool ReadMeta(const WString &path, const String &cook_key, u64 expected_size, const String &expected_hash)
        {
            std::ifstream file(path);
            if (!file.is_open())
                return false;
            String text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            return text.find(std::format("\"key\":\"{}\"", cook_key)) != String::npos &&
                   text.find(std::format("\"size\":{}", expected_size)) != String::npos &&
                   text.find(std::format("\"hash\":\"{}\"", expected_hash)) != String::npos;
        }

        String JsonEscape(const String &value)
        {
            String escaped;
            escaped.reserve(value.size());
            for (const char ch : value)
            {
                if (ch == '\\' || ch == '"')
                    escaped += '\\';
                escaped += ch;
            }
            return escaped;
        }

        bool WriteReport(const CookResult &result)
        {
            std::ofstream file(result._report_path, std::ios::binary | std::ios::trunc);
            if (!file.is_open())
                return false;
            file << "{\n  \"version\": " << kCookCacheVersion << ",\n  \"assets\": [\n";
            for (size_t index = 0u; index < result._records.size(); ++index)
            {
                const auto &record = result._records[index];
                file << "    {\"guid\":\"" << record._guid.ToString() << "\",\"type\":\""
                     << JsonEscape(record._type) << "\",\"key\":\"" << record._cook_key << "\",\"requestedFormat\":\""
                     << CookFormatName(record._requested_format) << "\",\"format\":\"" << CookFormatName(record._format)
                     << "\",\"reason\":\"" << CookReasonName(record._reason) << "\",\"cacheHit\":"
                     << (record._cache_hit ? "true" : "false") << ",\"payloadSize\":" << record._payload_size
                     << ",\"payloadHash\":\"" << record._payload_hash << "\"}" << (index + 1u == result._records.size() ? "\n" : ",\n");
            }
            file << "  ],\n  \"stats\": {\"assets\": " << result._stats._asset_count
                 << ", \"cacheHits\": " << result._stats._cache_hit_count
                 << ", \"rebuilt\": " << result._stats._rebuilt_count
                 << ", \"cooked\": " << result._stats._cooked_count
                 << ", \"compatibility\": " << result._stats._compatibility_count << "}\n}\n";
            return file.good();
        }
    }

    const char *CookFormatName(const ECookFormat format)
    {
        switch (format)
        {
        case ECookFormat::kTexturePayload: return "cooked-texture-v1";
        case ECookFormat::kMeshPayload: return "cooked-mesh-v1";
        case ECookFormat::kAnimationPayload: return "cooked-animation-v1";
        default: return "document-v1";
        }
    }

    const char *CookReasonName(const ECookReason reason)
    {
        switch (reason)
        {
        case ECookReason::kCacheHit: return "cache_hit";
        case ECookReason::kSourceChanged: return "source_changed";
        case ECookReason::kSettingsChanged: return "settings_changed";
        case ECookReason::kDependencyChanged: return "dependency_changed";
        case ECookReason::kVersionChanged: return "version_changed";
        case ECookReason::kPayloadMissing: return "payload_missing";
        case ECookReason::kIntegrityFailed: return "integrity_failed";
        case ECookReason::kForced: return "forced";
        default: return "no_typed_artifact";
        }
    }

    CookResult CookPipeline::Execute(const BuildGraphResult &graph, const CookRequest &request)
    {
        CookResult result;
        result._cache_root = PathUtils::FormatFilePath((fs::path(request._intermediate_root) / L"BuildCache").wstring());
        result._report_path = (fs::path(result._cache_root) / L"cook-report.json").wstring();
        std::error_code error;
        fs::create_directories(result._cache_root, error);
        if (error)
        {
            result._diagnostics.push_back(BuildDiagnostic{"COOK_CACHE_DIRECTORY_FAILED", EBuildDiagnosticSeverity::kError,
                                                          Guid::EmptyGuid(), result._cache_root, {}, error.message()});
            return result;
        }

        std::map<Guid, const BuildAssetNode *> nodes;
        for (const auto &node : graph._nodes)
            nodes.emplace(node._guid, &node);
        std::map<Guid, u64> cook_hashes;
        std::set<Guid> visiting;

        auto get_source_root = [&request](const BuildAssetNode &node)
        {
            return node._domain == EAssetDomain::kEngine ? request._engine_asset_root : request._project_asset_root;
        };
        auto get_source_path = [&get_source_root](const BuildAssetNode &node)
        {
            String domain;
            WString relative;
            if (!ParseLogicalPath(node._logical_path, domain, relative))
                return WString{};
            return PathUtils::FormatFilePath((fs::path(get_source_root(node)) / fs::path(relative)).wstring());
        };

        std::function<u64(const Guid &)> calculate_hash = [&](const Guid &guid) -> u64
        {
            if (auto found = cook_hashes.find(guid); found != cook_hashes.end())
                return found->second;
            if (!visiting.emplace(guid).second)
                return 0u;
            const BuildAssetNode *node = nodes.at(guid);
            const WString source_path = get_source_path(*node);
            u64 document_size = 0u;
            const String document_hash = HashFile(source_path, &document_size);
            u64 hash = kFnvOffset;
            HashString(hash, guid.ToString());
            HashString(hash, node->_type);
            HashString(hash, request._platform);
            HashString(hash, request._configuration);
            HashString(hash, CookFormatName(RequestedFormat(node->_type)));
            HashBytes(hash, &kCookCacheVersion, sizeof(kCookCacheVersion));
            HashBytes(hash, &kCookToolVersion, sizeof(kCookToolVersion));
            HashString(hash, document_hash);
            HashBytes(hash, &document_size, sizeof(document_size));
            const WString source_root = get_source_root(*node);
            for (const WString &input : node->_build_inputs)
            {
                const WString input_path = ResolveInputPath(source_path, source_root, input);
                u64 input_size = 0u;
                const String input_hash = HashFile(input_path, &input_size);
                HashPath(hash, input);
                HashString(hash, input_hash);
                HashBytes(hash, &input_size, sizeof(input_size));
            }
            for (const auto &reference : node->_references)
            {
                if (reference._kind != EBuildReferenceKind::kBuildInput)
                    continue;
                HashString(hash, reference._guid.ToString());
                auto referenced = nodes.find(reference._guid);
                if (referenced == nodes.end() && !reference._owner_guid.IsEmpty())
                    referenced = nodes.find(reference._owner_guid);
                if (referenced != nodes.end())
                {
                    const Guid dependency_guid = referenced->second->_guid;
                    const u64 dependency_hash = calculate_hash(dependency_guid);
                    HashBytes(hash, &dependency_hash, sizeof(dependency_hash));
                }
            }
            visiting.erase(guid);
            cook_hashes.emplace(guid, hash);
            return hash;
        };

        for (const auto &node : graph._nodes)
        {
            if (!node._package_required)
                continue;
            const WString source_path = get_source_path(node);
            if (source_path.empty() || !fs::is_regular_file(source_path, error))
            {
                AddDiagnostic(result, node, "COOK_SOURCE_MISSING", source_path, "Cook source document is missing");
                continue;
            }
            const WString source_root = get_source_root(node);

            CookAssetRecord record;
            record._guid = node._guid;
            record._type = node._type;
            record._requested_format = RequestedFormat(node._type);
            record._format = ECookFormat::kDocumentCompat;
            record._source_document_path = source_path;
            record._cook_key = std::format("fnv1a64:{:016x}", calculate_hash(node._guid));
            const fs::path payload_path = fs::path(result._cache_root) / (ToWChar(record._cook_key.substr(9u)) + L".payload");
            const fs::path meta_path = fs::path(result._cache_root) / (ToWChar(record._cook_key.substr(9u)) + L".meta.json");
            record._payload_path = payload_path.wstring();

            Vector<u8> typed_payload;
            EAssetArtifactType typed_artifact_type = EAssetArtifactType::kUnknown;
            const bool has_typed_artifact_key = record._requested_format != ECookFormat::kDocumentCompat;
            if (has_typed_artifact_key)
            {
                AssetArtifactKey artifact_key;
                EAssetArtifactType artifact_type = EAssetArtifactType::kUnknown;
                if (BuildArtifactKey(node, source_path, source_root, artifact_key, artifact_type))
                {
                    record._artifact_key = artifact_key;
                    record._has_artifact_key = true;
                    typed_artifact_type = artifact_type;
                    if (!request._project_library_root.empty())
                    {
                        DerivedDataCache derived_data_cache(request._project_library_root);
                        if (derived_data_cache.TryLoad(node._guid, artifact_key, typed_payload))
                        {
                            AssetArtifactReader reader;
                            if (!reader.Load(typed_payload, artifact_key, artifact_type))
                                typed_payload.clear();
                        }
                    }
                }
            }

            u64 cached_size = 0u;
            const String cached_hash = HashFile(record._payload_path, &cached_size);
            const bool cached_artifact_valid = !record._has_artifact_key ||
                                               ValidateArtifactFile(record._payload_path, record._artifact_key,
                                                                     typed_artifact_type);
            const bool cache_valid = !request._force_rebuild && !cached_hash.empty() && cached_size > 0u &&
                                     cached_artifact_valid && ReadMeta(meta_path.wstring(), record._cook_key, cached_size,
                                                                       cached_hash);
            if (cache_valid)
            {
                record._format = record._has_artifact_key ? record._requested_format : ECookFormat::kDocumentCompat;
                record._is_cooked = record._has_artifact_key;
                record._cache_hit = true;
                record._reason = ECookReason::kCacheHit;
                record._payload_size = cached_size;
                record._payload_hash = cached_hash;
                ++result._stats._cache_hit_count;
            }
            else
            {
                if (request._force_rebuild)
                    record._reason = ECookReason::kForced;
                else if (record._requested_format != ECookFormat::kDocumentCompat && !record._has_artifact_key)
                    record._reason = ECookReason::kNoTypedArtifact;
                else if (cached_hash.empty())
                    record._reason = ECookReason::kPayloadMissing;
                else
                    record._reason = ECookReason::kIntegrityFailed;
                if (typed_payload.empty() && record._has_artifact_key &&
                    record._requested_format == ECookFormat::kTexturePayload)
                {
                    CookTextureArtifact(source_path, source_root, record._artifact_key, typed_payload);
                }
                else if (typed_payload.empty() && record._has_artifact_key &&
                         record._requested_format == ECookFormat::kMeshPayload)
                {
                    CookMeshArtifact(source_path, source_root, record._artifact_key, typed_payload);
                }
                else if (typed_payload.empty() && record._has_artifact_key &&
                         record._requested_format == ECookFormat::kAnimationPayload)
                {
                    CookAnimationArtifact(source_path, record._artifact_key, typed_payload);
                }
                if (!typed_payload.empty())
                {
                    record._format = record._requested_format;
                    record._is_cooked = true;
                    if (!request._project_library_root.empty())
                    {
                        DerivedDataCache derived_data_cache(request._project_library_root);
                        derived_data_cache.Store(node._guid, record._artifact_key, typed_payload);
                    }
                }
                Vector<u8> payload;
                payload = typed_payload;
                if (payload.empty() && !ReadBytes(source_path, payload))
                    payload.clear();
                if (payload.empty() || !WriteBytesAtomic(record._payload_path, payload))
                {
                    AddDiagnostic(result, node, "COOK_PAYLOAD_WRITE_FAILED", record._payload_path,
                                  "Cook payload could not be written atomically");
                    continue;
                }
                record._payload_size = payload.size();
                record._payload_hash = HashFile(record._payload_path, &record._payload_size);
                const String meta = std::format("{{\"version\":{},\"guid\":\"{}\",\"key\":\"{}\",\"size\":{},\"hash\":\"{}\"}}\n",
                                                kCookCacheVersion, record._guid.ToString(), record._cook_key,
                                                record._payload_size, record._payload_hash);
                const Vector<u8> meta_bytes(meta.begin(), meta.end());
                if (!WriteBytesAtomic(meta_path.wstring(), meta_bytes))
                {
                    AddDiagnostic(result, node, "COOK_METADATA_WRITE_FAILED", meta_path.wstring(),
                                  "Cook cache metadata could not be written atomically");
                    continue;
                }
                ++result._stats._rebuilt_count;
            }

            if (record._is_cooked)
                ++result._stats._cooked_count;
            else
                ++result._stats._compatibility_count;
            result._records.emplace_back(std::move(record));
        }
        result._stats._asset_count = static_cast<u32>(result._records.size());
        result._success = result._diagnostics.empty();
        WriteReport(result);
        return result;
    }
}
