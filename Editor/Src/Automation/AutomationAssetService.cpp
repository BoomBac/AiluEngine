#include "Automation/AutomationAssetService.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "EditorApp.h"
#include "Automation/AutomationVfxService.h"
#include "Automation/AutomationTerrainService.h"
#include "Terrain/TerrainAsset.h"
#include "Vfx/VfxAsset.h"

#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationReadModel.h"
#include "Assets/AssetDiagnostics.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetStorage.h"
#include "Assets/PrefabAsset.h"
#include "Assets/MeshArtifact.h"
#include "Assets/AssetHandlers.h"
#include "Framework/Parser/GltfParser.h"
#include "Objects/JsonArchive.h"
#include "Framework/Core/FnvHash.h"
#include "Render/Mesh.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Scene/Scene.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <fstream>
#include <format>
#include <cmath>
#include <array>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            using AssetLoadClock = std::chrono::steady_clock;
            inline constexpr size_t kMaxAssetRequests = 64u;
            inline constexpr size_t kMaxAssetRequestsPerSession = 8u;
            inline constexpr auto kAssetRequestTtl = std::chrono::minutes(5);

            struct OwnedAssetRequest
            {
                AssetLoadTicket _ticket;
                AssetResidencyPin _pin;
                String _caller;
                String _session_id;
                AssetLoadClock::time_point _created = AssetLoadClock::now();
            };

            std::map<String, OwnedAssetRequest> s_asset_requests;

            struct CatalogBoundsEntry
            {
                String _source_hash;
                const Type *_type = nullptr;
                u64 _edit_revision = 0u;
                AABB _bounds;
                AssetArtifactKey _key;
                u64 _geometry_hash = 0u;
            };
            std::map<Guid, CatalogBoundsEntry> s_catalog_bounds;

            String RequestCaller(const EditorAutomationContext &context)
            {
                return context._request != nullptr ? context._request->_caller : String{};
            }

            String LoadStateName(EAssetLoadState state)
            {
                switch (state)
                {
                    case EAssetLoadState::kUnloaded: return "unloaded";
                    case EAssetLoadState::kQueued: return "queued";
                    case EAssetLoadState::kLoading: return "loading";
                    case EAssetLoadState::kReady: return "ready";
                    case EAssetLoadState::kReloading: return "reloading";
                    case EAssetLoadState::kFailed: return "failed";
                }
                return "unknown";
            }

            String AssetUpdateReasonName(EAssetUpdateReason reason)
            {
                switch (reason)
                {
                    case EAssetUpdateReason::kInitialLoad: return "initial_load";
                    case EAssetUpdateReason::kSourceChanged: return "source_changed";
                    case EAssetUpdateReason::kImportSettingChanged: return "import_setting_changed";
                    case EAssetUpdateReason::kDependencyChanged: return "dependency_changed";
                    case EAssetUpdateReason::kManualReimport: return "manual_reimport";
                    case EAssetUpdateReason::kArtifactChanged: return "artifact_changed";
                    case EAssetUpdateReason::kEvicted: return "evicted";
                }
                return "unknown";
            }

            String RequestStateName(EAssetRequestState state)
            {
                switch (state)
                {
                    case EAssetRequestState::kQueued: return "queued";
                    case EAssetRequestState::kLoading: return "loading";
                    case EAssetRequestState::kReady: return "ready";
                    case EAssetRequestState::kFailed: return "failed";
                    case EAssetRequestState::kCancelled: return "cancelled";
                }
                return "unknown";
            }

            String DependencyTypeName(EAssetDependencyType type)
            {
                switch (type)
                {
                    case EAssetDependencyType::kRuntime: return "runtime";
                    case EAssetDependencyType::kBuild: return "build";
                    case EAssetDependencyType::kBuildAndRuntime: return "build_and_runtime";
                }
                return "unknown";
            }

            String DependencyStateName(EAssetDependencyState state)
            {
                switch (state)
                {
                    case EAssetDependencyState::kUnknown: return "unknown";
                    case EAssetDependencyState::kError: return "error";
                    case EAssetDependencyState::kComplete: return "complete";
                }
                return "unknown";
            }

            String AssetDomainName(EAssetDomain domain)
            {
                switch (domain)
                {
                    case EAssetDomain::kEngine: return "engine";
                    case EAssetDomain::kEditor: return "editor";
                    case EAssetDomain::kProject: return "project";
                    case EAssetDomain::kRuntime: return "runtime";
                }
                return "unknown";
            }

            String PinReasonName(EAssetPinReason reason)
            {
                switch (reason)
                {
                    case EAssetPinReason::kConsumer: return "consumer";
                    case EAssetPinReason::kDependency: return "dependency";
                    case EAssetPinReason::kInFlight: return "in_flight";
                    case EAssetPinReason::kEditorDirty: return "editor_dirty";
                    case EAssetPinReason::kEditSession: return "edit_session";
                    case EAssetPinReason::kExplicitKeep: return "explicit_keep";
                    case EAssetPinReason::kCount: break;
                }
                return "unknown";
            }

            const AssetDiagnosticEntry *FindDiagnostic(const AssetDiagnosticSnapshot &snapshot, const Guid &guid)
            {
                const auto found = std::find_if(snapshot._assets.begin(), snapshot._assets.end(), [&guid](const AssetDiagnosticEntry &entry)
                {
                    return entry._guid == guid;
                });
                if (found != snapshot._assets.end())
                {
                    return &*found;
                }
                return nullptr;
            }

            AutomationObject DescribeDiagnostic(const AssetDiagnosticEntry &entry)
            {
                AutomationObject result;
                result.emplace("asset_guid", AutomationValue(entry._guid.ToString()));
                result.emplace("owner_guid", AutomationValue(entry._owner_guid.IsEmpty() ? String{} : entry._owner_guid.ToString()));
                result.emplace("path", AutomationValue(entry._uri));
                result.emplace("name", AutomationValue(entry._name));
                result.emplace("type", AutomationValue(NormalizeTypeName(entry._type)));
                result.emplace("domain", AutomationValue(AssetDomainName(entry._domain)));
                result.emplace("state", AutomationValue(LoadStateName(entry._state)));
                result.emplace("revision", AutomationValue(entry._revision));
                result.emplace("requested_revision", AutomationValue(entry._requested_revision));
                result.emplace("resident", AutomationValue(entry._resident));
                result.emplace("evictable", AutomationValue(entry._evictable));
                result.emplace("eviction_block_reason", AutomationValue(entry._eviction_block_reason));
                result.emplace("pin_count", AutomationValue(entry._residency._pin_count));
                AutomationObject pins;
                for (size_t index = 0u; index < kAssetPinReasonCount; ++index)
                {
                    pins.emplace(PinReasonName(static_cast<EAssetPinReason>(index)), AutomationValue(entry._residency._counts[index]));
                }
                result.emplace("pin_counts", AutomationValue(std::move(pins)));
                result.emplace("last_error", AutomationValue(entry._last_error));
                result.emplace("cpu_payload_bytes", entry._cpu_payload_bytes ? AutomationValue(*entry._cpu_payload_bytes) : AutomationValue{});
                result.emplace("gpu_payload_bytes", entry._gpu_payload_bytes ? AutomationValue(*entry._gpu_payload_bytes) : AutomationValue{});
                result.emplace("last_load_reason", entry._last_load_reason ?
                    AutomationValue(AssetUpdateReasonName(*entry._last_load_reason)) : AutomationValue{});
                result.emplace("last_load_duration_ms", entry._last_load_duration_ms ? AutomationValue(*entry._last_load_duration_ms) : AutomationValue{});
                result.emplace("artifact_hit_count", entry._artifact_hit_count ? AutomationValue(*entry._artifact_hit_count) : AutomationValue{});
                result.emplace("artifact_miss_count", entry._artifact_miss_count ? AutomationValue(*entry._artifact_miss_count) : AutomationValue{});
                return result;
            }

            void ReleaseOwnedAssetRequest(const String &request_id, OwnedAssetRequest &request)
            {
                auto &resources = AssetSystem::Get();
                resources.CancelLoad(request._ticket);
                resources.ReleaseLoad(request._ticket);
                s_asset_requests.erase(request_id);
            }

            bool OwnsRequest(const EditorAutomationContext &context, const AutomationObject &arguments, OwnedAssetRequest *&request,
                             String &request_id)
            {
                const auto caller = RequestCaller(context);
                const auto id = arguments.find("request_id");
                const auto session = arguments.find("session_id");
                if (caller.empty() || id == arguments.end() || !id->second.IsString() || session == arguments.end() || !session->second.IsString())
                {
                    return false;
                }
                request_id = id->second.AsString();
                const auto found = s_asset_requests.find(request_id);
                if (found == s_asset_requests.end() || found->second._caller != caller || found->second._session_id != session->second.AsString())
                {
                    return false;
                }
                request = &found->second;
                return true;
            }

            String AssetName(const std::optional<AssetRecord> &asset)
            {
                if (!asset->_name.empty())
                {
                    return asset->_name;
                }
                const String path = asset->_uri;
                const size_t pos = path.find_last_of("/\\");
                return pos == String::npos ? path : path.substr(pos + 1);
            }

            String AssetTypeName(const std::optional<AssetRecord> &asset)
            {
                if (asset->_type != nullptr)
                {
                    return NormalizeTypeName(asset->_type->FullName());
                }
                return String{};
            }


            bool HashCatalogFile(const Path &path, u64 &hash)
            {
                constexpr u64 kMaxBytes = 64ull * 1024ull * 1024ull;
                std::ifstream input(path, std::ios::binary | std::ios::ate);
                const auto size = input ? input.tellg() : std::streampos(-1);
                if (size < 0 || static_cast<u64>(size) > kMaxBytes)
                    return false;
                const String length = std::format("{}:", static_cast<u64>(size));
                hash = Hash::Fnv1a64(length.data(), length.size(), hash);
                input.seekg(0);
                std::array<char, 16384> buffer{};
                while (input)
                {
                    input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                    hash = Hash::Fnv1a64(buffer.data(), static_cast<size_t>(input.gcount()), hash);
                }
                return input.eof() && !input.bad();
            }

            std::optional<Path> CatalogSourcePath(const AssetRecord &asset)
            {
                if (asset._source_reference.empty())
                    return std::nullopt;
                auto &storage = AssetSystem::Get().Storage();
                String source = asset._source_reference;
                if (!PathUtils::IsSystemPath(source) && source.find('/') == String::npos && source.find('\\') == String::npos)
                    source = asset._uri.substr(0u, asset._uri.find_last_of('/') + 1u) + source;
                Path path;
                if (PathUtils::IsSystemPath(source))
                    path = PathUtils::FromUtf8(source);
                else if (!storage.Resolve(source, path, asset._domain))
                    return std::nullopt;
                std::error_code error;
                const auto canonical = std::filesystem::canonical(path, error);
                if (error || storage.GetUri(canonical).empty())
                    return std::nullopt;
                return canonical;
            }

            bool ReadCatalogNativeMesh(const AssetRecord &asset, MeshArtifact &artifact)
            {
                const auto path = CatalogSourcePath(asset);
                if (!path || path->extension() != ".almesh")
                    return false;
                std::ifstream input(*path, std::ios::binary | std::ios::ate);
                const auto size = input ? input.tellg() : std::streampos(-1);
                if (size <= 0 || static_cast<u64>(size) > 64ull * 1024ull * 1024ull)
                    return false;
                Vector<u8> bytes(static_cast<size_t>(size));
                input.seekg(0);
                AssetArtifactKey key;
                key._artifact_version = kMeshArtifactVersion;
                return static_cast<bool>(input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))) &&
                       DeserializeMeshArtifact(bytes, key, artifact);
            }

            AutomationValue BoundsValue(const AABB &bounds)
            {
                AutomationArray minimum, maximum;
                for (size_t index = 0u; index < 3u; ++index)
                {
                    if (!std::isfinite(bounds._min[index]) || !std::isfinite(bounds._max[index]) || bounds._min[index] > bounds._max[index])
                        return {};
                    minimum.emplace_back(static_cast<f64>(bounds._min[index]));
                    maximum.emplace_back(static_cast<f64>(bounds._max[index]));
                }
                return AutomationValue(AutomationObject{{"min", AutomationValue(std::move(minimum))},
                    {"max", AutomationValue(std::move(maximum))}, {"unit", AutomationValue("m")}, {"space", AutomationValue("local")}});
            }
        }// namespace

        std::optional<String> AutomationAssetService::CatalogSourceHash(const AssetRecord &asset)
        {
            auto &storage = AssetSystem::Get().Storage();
            Path document;
            if (!storage.Resolve(asset._uri, document, asset._domain))
                return std::nullopt;
            std::error_code error;
            const auto canonical_document = std::filesystem::canonical(document, error);
            if (error || storage.GetUri(canonical_document).empty())
                return std::nullopt;
            u64 hash = Hash::kFnv1a64OffsetBasis;
            if (!HashCatalogFile(canonical_document, hash))
                return std::nullopt;
            if (!asset._source_reference.empty())
            {
                const auto source = CatalogSourcePath(asset);
                if (!source || !HashCatalogFile(*source, hash))
                    return std::nullopt;
                if (source->extension() == ".gltf")
                {
                    const auto size = std::filesystem::file_size(*source, error);
                    if (error || size > 16ull * 1024ull * 1024ull)
                        return std::nullopt;
                    const auto dependencies = GltfParser::CollectExternalDependencyUris(source->wstring());
                    if (dependencies.size() > 64u)
                        return std::nullopt;
                    u64 total = 0u;
                    for (const auto &uri : dependencies)
                    {
                        Path dependency;
                        if (!GltfParser::TryResolveExternalDependencyPath(source->wstring(), uri, dependency))
                            return std::nullopt;
                        const auto canonical = std::filesystem::canonical(dependency, error);
                        const auto bytes = error ? 0u : std::filesystem::file_size(canonical, error);
                        if (error || storage.GetUri(canonical).empty() || bytes > 64ull * 1024ull * 1024ull - total)
                            return std::nullopt;
                        total += bytes;
                        hash = Hash::Fnv1a64(uri.data(), uri.size(), hash);
                        if (!HashCatalogFile(canonical, hash))
                            return std::nullopt;
                    }
                }
            }
            return std::format("{:016x}", hash);
        }

        bool AutomationAssetService::CatalogGeometrySourceMatches(const AssetRecord &asset, u64 *source_geometry, u64 *published_geometry)
        {
            if (source_geometry)
                *source_geometry = 0u;
            if (published_geometry)
                *published_geometry = 0u;
            if (asset._type != Render::Mesh::StaticType())
                return false;
            const auto handle = AssetSystem::Get().GetHandle<Render::Mesh>(asset._guid);
            const auto state = handle.ReadState();
            const auto mesh = handle.Resolve();
            if (!mesh || state._state != EAssetLoadState::kReady || !state._revision || state._last_update_failed)
                return false;
            const auto edit = AssetSystem::Get().Authoring().EditState(asset._guid);
            const auto source_hash = CatalogSourceHash(asset);
            if (!source_hash || edit.IsDirty())
                return false;
            const auto cached = s_catalog_bounds.find(asset._guid);
            u64 expected = 0u;
            if (cached != s_catalog_bounds.end())
            {
                if (*source_hash != cached->second._source_hash || asset._type != cached->second._type ||
                    edit._revision != cached->second._edit_revision)
                    return false;
                expected = cached->second._geometry_hash;
            }
            else
            {
                MeshArtifact source;
                if (!ReadCatalogNativeMesh(asset, source))
                    return false;
                expected = HashMeshGeometry(source);
            }
            const u64 actual = HashMeshGeometry(*mesh);
            if (source_geometry)
                *source_geometry = expected;
            if (published_geometry)
                *published_geometry = actual;
            return expected == actual;
        }

        bool AutomationAssetService::CatalogSnapshotSourceMatches(const AssetRecord &asset)
        {
            if (!CatalogGeometrySourceMatches(asset))
                return false;
            const auto handle = AssetSystem::Get().GetHandle<Render::Mesh>(asset._guid);
            const auto cached = s_catalog_bounds.find(asset._guid);
            if (cached != s_catalog_bounds.end())
                return handle.ReadState()._artifact_key == cached->second._key;
            const auto mesh = handle.Resolve();
            if (!mesh)
                return false;
            // Native meshes have no importer source key, so compare their complete CPU artifacts.
            MeshArtifact source, snapshot;
            if (!ReadCatalogNativeMesh(asset, source) || !BuildMeshArtifact(*mesh, snapshot))
                return false;
            AssetArtifactKey key;
            key._artifact_version = kMeshArtifactVersion;
            Vector<u8> source_bytes, snapshot_bytes;
            return SerializeMeshArtifact(source, key, source_bytes) && SerializeMeshArtifact(snapshot, key, snapshot_bytes) &&
                   source_bytes == snapshot_bytes;
        }

        void AutomationAssetService::Register(EditorAutomationRegistry &registry)
        {
            {
                AutomationMethodDesc desc;
                desc._name = "asset.save";
                desc._description = "Persist a registered project asset at the expected editing revision. Destructive, not undoable.";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("asset_guid", "Persistent asset GUID (or supply asset_path).", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("asset_path", "Registered project asset URI (or supply asset_guid).", EAutomationValueType::kString);
                desc._input_schema.AddParam("expected_revision", "Required editing revision from asset.inspect.", EAutomationValueType::kInteger, true);
                registry.Register("asset.save", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    const bool by_guid = arguments.contains("asset_guid"), by_path = arguments.contains("asset_path");
                    if (by_guid == by_path || !arguments.at("expected_revision").IsInt() || arguments.at("expected_revision").AsInt() < 0)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Supply one asset GUID or path and a nonnegative revision");
                    auto &resources = AssetSystem::Get();
                    auto asset = by_guid ? resources.Database().Find(Guid(arguments.at("asset_guid").AsString()))
                                           : resources.Database().Find(arguments.at("asset_path").AsString());
                    if (!asset || asset->_domain != EAssetDomain::kProject)
                    {
                        return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Registered project asset not found");
                    }
                    if (AssetSystem::Get().Authoring().EditState(asset->_guid)._revision != arguments.at("expected_revision").AsUInt())
                        return AutomationResult::Fail("asset_revision_conflict", "Asset changed before save");
                    bool saved = false;
                    String save_error;
                    if (asset->_type == SceneAssetDocument::StaticType())
                    {
                        SceneManagement::SceneMgr *scenes = nullptr;
                        try
                        {
                            scenes = &SceneManagement::SceneMgr::Get();
                        }
                        catch (const std::logic_error &)
                        {
                            return AutomationResult::Fail("asset_save_failed", "Scene save requires an active editing Scene owner");
                        }
                        auto *scene = scenes->ActiveScene();
                        if (!scene || scene->AssetGuid() != asset->_guid || scenes->IsPlaying() || scenes->IsSimulating() || scenes->IsTemporaryScene())
                        {
                            return AutomationResult::Fail("asset_save_failed", "Open the matching authored Scene in Edit mode before saving");
                        }
                        saved = scenes->SaveScene(*scene, &save_error);
                    }
                    else
                    {
                        saved = resources.Authoring().Save(asset->_guid);
                    }
                    if (!saved)
                    {
                        return AutomationResult::Fail("asset_save_failed", save_error.empty() ?
                            "Asset could not be persisted; it remains unsaved" : save_error);
                    }
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"saved", AutomationValue(true)},
                        {"asset_guid", AutomationValue(asset->_guid.ToString())},
                        {"revision", AutomationValue(AssetSystem::Get().Authoring().EditState(asset->_guid)._revision)}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.query";
                desc._description = "Query project assets by name, type and path prefix.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("name", "Asset name substring filter.", EAutomationValueType::kString);
                desc._input_schema.AddParam("type", "Asset type filter (e.g. Ailu.Render.Material).", EAutomationValueType::kString);
                desc._input_schema.AddParam("path_prefix", "Asset path prefix filter.", EAutomationValueType::kString);
                desc._input_schema.AddParam("domain", "Optional asset domain filter: engine, editor, project or runtime.", EAutomationValueType::kString);
                desc._input_schema.AddParam("state", "Optional runtime state filter.", EAutomationValueType::kString);
                desc._input_schema.AddParam("limit", "Maximum number of items.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("after_path", "Exclusive URI cursor from next_after_path.", EAutomationValueType::kString);
                registry.Register("asset.query", std::move(desc), HandleQuery);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.inspect";
                desc._description = "Inspect asset metadata, dependency state and residency without loading the payload.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("asset_guid", "Persistent guid of the asset.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("asset_path", "Asset path (e.g. Assets/Materials/M.alasset).", EAutomationValueType::kString);
                registry.Register("asset.inspect", std::move(desc), HandleInspect);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.catalog_metadata";
                desc._description = "Read bounded source proof and available CPU bounds without loading GPU resources.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("asset_guid", "Persistent asset GUID.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("prepare_mesh", "Explicitly prepare bounded glTF CPU geometry for bounds.", EAutomationValueType::kBool);
                registry.Register("asset.catalog_metadata", std::move(desc), HandleCatalogMetadata);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.move";
                desc._description = "Move a clean project asset through the existing authoring owner. Destructive, without Undo.";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._run_mode = EAutomationRunMode::kEdit;
                desc._input_schema.AddParam("asset_guid", "Original asset GUID.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("expected_path", "Original canonical project URI.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("expected_revision", "Original editing revision.", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("expected_published_revision", "Original published revision.", EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("target_path", "Canonical destination project URI.", EAutomationValueType::kString, true);
                registry.Register("asset.move", std::move(desc), HandleMove);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.residency.stats";
                desc._description = "Return asset residency and retirement counters without loading assets.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("asset.residency.stats", std::move(desc), [](EditorAutomationContext &, const AutomationObject &)
                {
                    const auto snapshot = AssetSystem::Get().GetAssetDiagnostics(true);
                    const auto &stats = snapshot._stats;
                    AutomationObject result;
                    result.emplace("registered_count", AutomationValue(stats._registered_count));
                    result.emplace("resident_count", AutomationValue(stats._resident_count));
                    result.emplace("in_flight_count", AutomationValue(stats._in_flight_count));
                    result.emplace("failed_count", AutomationValue(stats._failed_count));
                    result.emplace("evictable_count", AutomationValue(stats._evictable_count));
                    result.emplace("payload_measurement_available", AutomationValue(stats._payload_measurement_available));
                    result.emplace("cpu_live_payload_bytes", stats._payload_measurement_available ?
                        AutomationValue(stats._cpu_live_payload_bytes) : AutomationValue{});
                    result.emplace("gpu_live_payload_bytes", stats._gpu_payload_available ? AutomationValue(stats._gpu_live_payload_bytes) : AutomationValue{});
                    result.emplace("gpu_payload_complete", AutomationValue(stats._gpu_payload_complete));
                    result.emplace("evictable_payload_bytes", AutomationValue(stats._evictable_payload_bytes));
                    result.emplace("retired_cpu_payload_bytes", AutomationValue(stats._retired_cpu_payload_bytes));
                    result.emplace("retired_gpu_payload_bytes", AutomationValue(stats._retired_gpu_payload_bytes));
                    result.emplace("pending_retire_bytes", stats._pending_retire_available ? AutomationValue(stats._pending_retire_bytes) : AutomationValue{});
                    result.emplace("pending_retire_count", stats._pending_retire_available ? AutomationValue(stats._pending_retire_count) : AutomationValue{});
                    result.emplace("untracked_cpu_payload_count", AutomationValue(stats._untracked_cpu_payload_count));
                    result.emplace("untracked_gpu_payload_count", AutomationValue(stats._untracked_gpu_payload_count));
                    result.emplace("retirement_tracking_failures", AutomationValue(stats._retirement_tracking_failures));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.residency.trim";
                desc._description = "Evict eligible unused asset groups at an owner-thread stable point.";
                desc._permission = EAutomationPermission::kSafeWrite;
                registry.Register("asset.residency.trim", std::move(desc), [](EditorAutomationContext &, const AutomationObject &)
                {
                    const u64 evicted = AssetSystem::Get().EvictUnused();
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"evicted_groups", AutomationValue(evicted)}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.load";
                desc._description = "Queue a nonblocking asset request owned by the caller's explicit automation session.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("asset_guid", "Persistent GUID of the asset.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("session_id", "Caller-owned session key used for bounded request cleanup.", EAutomationValueType::kString, true);
                registry.Register("asset.load", std::move(desc), [](EditorAutomationContext &context, const AutomationObject &arguments)
                {
                    const String caller = RequestCaller(context);
                    const String session_id = ReadStringMember(arguments, "session_id");
                    if (caller.empty() || session_id.empty() || session_id.size() > 128u)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                            "A transport caller and session_id of 1..128 characters are required");
                    auto &resources = AssetSystem::Get();
                    const Guid guid(ReadStringMember(arguments, "asset_guid"));
                    const auto asset = resources.Database().Find(guid);
                    if (!guid.IsValid() || !asset)
                    {
                        return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Registered asset not found");
                    }
                    if (s_asset_requests.size() >= kMaxAssetRequests)
                        return AutomationResult::Fail("asset_request_limit", "Asset request table is full; release an existing request");
                    const size_t session_count = std::count_if(s_asset_requests.begin(), s_asset_requests.end(), [&](const auto &entry)
                    {
                        return entry.second._caller == caller && entry.second._session_id == session_id;
                    });
                    if (session_count >= kMaxAssetRequestsPerSession)
                        return AutomationResult::Fail("asset_session_request_limit",
                            "This automation session already owns the maximum number of asset requests");
                    AssetResidencyPin pin = resources.PinAsset(guid, EAssetPinReason::kExplicitKeep);
                    if (!pin)
                    {
                        return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Asset identity could not be pinned");
                    }
                    const AssetLoadTicket ticket = resources.RequestLoad(guid, asset->_type);
                    if (!ticket)
                    {
                        return AutomationResult::Fail("asset_request_failed", "Asset loader rejected the request");
                    }
                    String request_id;
                    do
                    {
                        request_id = Guid::Generate().ToString();
                    } while (s_asset_requests.contains(request_id));
                    s_asset_requests.emplace(request_id, OwnedAssetRequest{ticket, std::move(pin), caller, session_id});
                    if (auto *editor = dynamic_cast<EditorApp *>(Application::Instance()))
                        editor->GetProgressService().TrackAssetLoad(ticket, "Automation asset load");
                    const AssetLoadStatus status = resources.QueryLoad(ticket);
                    return AutomationResult::Ok(AutomationValue(AutomationObject{
                        {"request_id", AutomationValue(request_id)}, {"session_id", AutomationValue(session_id)},
                        {"state", AutomationValue(RequestStateName(status._state))}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.await_ready";
                desc._description = "Poll an asset request; each call returns immediately and never blocks the owner tick.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("request_id", "Request token returned by asset.load.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("session_id", "Owning session key supplied to asset.load.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("timeout_ms", "Maximum request age before cancellation (0..300000).", EAutomationValueType::kInteger);
                registry.Register("asset.await_ready", std::move(desc), [](EditorAutomationContext &context, const AutomationObject &arguments)
                {
                    OwnedAssetRequest *request = nullptr;
                    String request_id;
                    if (!OwnsRequest(context, arguments, request, request_id))
                        return AutomationResult::Fail("asset_request_not_found", "Asset request does not belong to this caller and session");
                    const u64 timeout_ms = static_cast<u64>(std::clamp<i64>(ReadIntMember(arguments, "timeout_ms", 30000), 0, 300000));
                    auto &resources = AssetSystem::Get();
                    const AssetLoadStatus status = resources.QueryLoad(request->_ticket);
                    const bool timed_out = !status.IsTerminal() &&
                        (timeout_ms == 0u || AssetLoadClock::now() - request->_created >= std::chrono::milliseconds(timeout_ms));
                    if (timed_out)
                    {
                        resources.CancelLoad(request->_ticket);
                        resources.ReleaseLoad(request->_ticket);
                        s_asset_requests.erase(request_id);
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"request_id", AutomationValue(request_id)}, {"state", AutomationValue("timeout")}, {"timed_out", AutomationValue(true)}}));
                    }
                    return AutomationResult::Ok(AutomationValue(AutomationObject{
                        {"request_id", AutomationValue(request_id)}, {"state", AutomationValue(RequestStateName(status._state))},
                        {"revision", AutomationValue(status._revision)}, {"error", AutomationValue(status._error)},
                        {"timed_out", AutomationValue(false)}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.release";
                desc._description = "Release one owned request or all requests in the caller's explicit automation session.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("session_id", "Owning session key.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("request_id", "Optional request token; omit to release the whole session.", EAutomationValueType::kString);
                registry.Register("asset.release", std::move(desc), [](EditorAutomationContext &context, const AutomationObject &arguments)
                {
                    const String caller = RequestCaller(context);
                    const String session_id = ReadStringMember(arguments, "session_id");
                    if (caller.empty() || session_id.empty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "A transport caller and session_id are required");
                    if (const auto id = arguments.find("request_id"); id != arguments.end())
                    {
                        OwnedAssetRequest *request = nullptr;
                        String request_id;
                        if (!OwnsRequest(context, arguments, request, request_id))
                            return AutomationResult::Fail("asset_request_not_found", "Asset request does not belong to this caller and session");
                        ReleaseOwnedAssetRequest(request_id, *request);
                        return AutomationResult::Ok(AutomationValue(AutomationObject{{"released_count", AutomationValue(1u)}}));
                    }
                    Vector<String> owned;
                    for (const auto &[request_id, request] : s_asset_requests)
                    {
                        if (request._caller == caller && request._session_id == session_id)
                        {
                            owned.push_back(request_id);
                        }
                    }
                    for (const String &request_id : owned)
                    {
                        auto found = s_asset_requests.find(request_id);
                        if (found != s_asset_requests.end())
                        {
                            ReleaseOwnedAssetRequest(request_id, found->second);
                        }
                    }
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"released_count", AutomationValue(static_cast<u64>(owned.size()))}}));
                });
            }
        }

        AutomationResult AutomationAssetService::HandleQuery(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const String name_filter = ReadStringMember(arguments, "name");
            const String type_filter = ReadStringMember(arguments, "type");
            const String path_prefix = ReadStringMember(arguments, "path_prefix");
            const String domain_filter = ReadStringMember(arguments, "domain");
            const String state_filter = ReadStringMember(arguments, "state");
            const String after_path = ReadStringMember(arguments, "after_path");
            const i64 limit = std::clamp<i64>(ReadIntMember(arguments, "limit", 20), 0, 500);

            AutomationArray items;
            bool has_more = false;
            const auto snapshot = AssetSystem::Get().GetAssetDiagnostics(false);
            Vector<const AssetDiagnosticEntry *> ordered;
            ordered.reserve(snapshot._assets.size());
            for (const auto &entry : snapshot._assets)
                ordered.push_back(&entry);
            std::sort(ordered.begin(), ordered.end(), [](const auto *left, const auto *right)
            {
                return left->_uri != right->_uri ? left->_uri < right->_uri : left->_guid < right->_guid;
            });
            String last_path;
            for (const auto *entry_ptr : ordered)
            {
                const auto &entry = *entry_ptr;
                if (!after_path.empty() && entry._uri <= after_path)
                    continue;
                const String name = entry._name.empty() ? PathUtils::GetFileName(entry._uri) : entry._name;
                const String domain = entry._domain == EAssetDomain::kEngine ? "engine" : entry._domain == EAssetDomain::kEditor ? "editor" :
                    entry._domain == EAssetDomain::kProject ? "project" : "runtime";
                if ((!name_filter.empty() && name.find(name_filter) == String::npos) ||
                    (!type_filter.empty() && NormalizeTypeName(entry._type) != type_filter) ||
                    (!path_prefix.empty() && entry._uri.rfind(path_prefix, 0) != 0) ||
                    (!domain_filter.empty() && domain != domain_filter) ||
                    (!state_filter.empty() && LoadStateName(entry._state) != state_filter))
                {
                    continue;
                }
                if (static_cast<i64>(items.size()) >= limit)
                {
                    has_more = true;
                    break;
                }
                AutomationObject item = DescribeDiagnostic(entry);
                item.insert_or_assign("name", AutomationValue(name));
                items.emplace_back(AutomationValue(std::move(item)));
                last_path = entry._uri;
            }

            AutomationObject result;
            result.emplace("items", AutomationValue(std::move(items)));
            result.emplace("has_more", AutomationValue(has_more));
            result.emplace("next_after_path", AutomationValue(has_more ? last_path : String{}));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationAssetService::HandleMove(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto &edit_revision = arguments.at("expected_revision");
            const auto &published_revision = arguments.at("expected_published_revision");
            if (!edit_revision.IsInt() || edit_revision.AsInt() < 0 || !published_revision.IsInt() || published_revision.AsInt() < 0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected revisions must be nonnegative integers");
            const Guid guid(arguments.at("asset_guid").AsString());
            auto &resources = AssetSystem::Get();
            auto &authoring = resources.Authoring();
            String source_uri, target_uri, error;
            Path source_path, target_path;
            const String expected_path = arguments.at("expected_path").AsString();
            const String target = arguments.at("target_path").AsString();
            if (!authoring.ResolveWritablePath(expected_path, source_uri, source_path, error) ||
                !authoring.ResolveWritablePath(target, target_uri, target_path, error) || source_uri != expected_path || target_uri != target ||
                source_path.extension() != target_path.extension() || source_uri == target_uri)
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Move requires distinct canonical project URIs with the same extension");
            const auto asset = resources.Database().Find(guid);
            if (!asset || asset->_domain != EAssetDomain::kProject || asset->_sub_asset || asset->_uri != source_uri ||
                authoring.EditState(guid)._revision != edit_revision.AsUInt() ||
                resources.GetHandle<Object>(guid).GetRevision() != published_revision.AsUInt() || authoring.EditState(guid).IsDirty())
                return AutomationResult::Fail(AutomationErrors::kAssetConflict, "Asset identity, path, revision or saved state changed before move");
            if (!authoring.Move(guid, target_uri))
            {
                auto failure = AutomationError::Make(AutomationErrors::kContentWriteFailed, "Asset owner could not confirm the move or its recovery");
                failure._details.emplace("state_restored", AutomationValue(false));
                failure._details.emplace("asset_guid", AutomationValue(guid.ToString()));
                failure._details.emplace("previous_path", AutomationValue(source_uri));
                failure._details.emplace("target_path", AutomationValue(target_uri));
                if (const auto current = resources.Database().Find(guid))
                    failure._details.emplace("current_path", AutomationValue(current->_uri));
                failure._details.emplace("rollback_failures", AutomationValue(AutomationArray{
                    AutomationValue(AutomationObject{{"code", AutomationValue(AutomationErrors::kContentWriteFailed)},
                        {"message", AutomationValue("Asset owner did not expose a complete rollback result")}})}));
                failure._details.emplace("recovery", AutomationValue("Inspect asset identity, source files and destination before retrying"));
                return AutomationResult::Fail(std::move(failure));
            }
            const auto moved = resources.Database().Find(guid);
            if (!moved || moved->_uri != target_uri)
            {
                auto failure = AutomationError::Make(AutomationErrors::kAssetConflict, "Move completed without the expected registered destination");
                failure._details.emplace("state_restored", AutomationValue(false));
                failure._details.emplace("asset_guid", AutomationValue(guid.ToString()));
                failure._details.emplace("previous_path", AutomationValue(source_uri));
                failure._details.emplace("target_path", AutomationValue(target_uri));
                if (moved)
                    failure._details.emplace("current_path", AutomationValue(moved->_uri));
                failure._details.emplace("rollback_failures", AutomationValue(AutomationArray{
                    AutomationValue(AutomationObject{{"code", AutomationValue(AutomationErrors::kAssetConflict)},
                        {"message", AutomationValue("The registered destination could not be confirmed")}})}));
                failure._details.emplace("recovery", AutomationValue("Inspect asset identity, source files and destination before retrying"));
                return AutomationResult::Fail(std::move(failure));
            }
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"asset_guid", AutomationValue(guid.ToString())},
                {"previous_path", AutomationValue(source_uri)}, {"path", AutomationValue(moved->_uri)},
                {"revision", AutomationValue(authoring.EditState(guid)._revision)},
                {"published_revision", AutomationValue(resources.GetHandle<Object>(guid).GetRevision())}}));
        }

        AutomationResult AutomationAssetService::HandleCatalogMetadata(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const Guid guid(arguments.at("asset_guid").AsString());
            const auto asset = AssetSystem::Get().Database().Find(guid);
            if (!asset || !asset->_type)
                return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "asset not found");
            const auto source_hash = CatalogSourceHash(*asset);
            const auto handle = AssetSystem::Get().GetHandle<Object>(guid);
            AutomationValue bounds, member_count, root_index;
            bool metadata_ready = false;
            String bounds_basis;
            String artifact_key, metadata_error;
            if (asset->_type == Render::Mesh::StaticType())
            {
                if (source_hash)
                {
                    MeshArtifact artifact;
                    if (ReadCatalogNativeMesh(*asset, artifact) && !artifact._bounds.empty())
                    {
                        bounds = BoundsValue(artifact._bounds[0]);
                        bounds_basis = "native_mesh_source";
                    }
                    if (bounds.IsNull())
                    {
                        const auto edit = AssetSystem::Get().Authoring().EditState(guid);
                        auto cached = s_catalog_bounds.find(guid);
                        if (cached != s_catalog_bounds.end() && (cached->second._source_hash != *source_hash ||
                            cached->second._type != asset->_type || cached->second._edit_revision != edit._revision))
                        {
                            s_catalog_bounds.erase(cached);
                            cached = s_catalog_bounds.end();
                        }
                        const auto requested = arguments.find("prepare_mesh");
                        if (cached == s_catalog_bounds.end() && requested != arguments.end() && requested->second.AsBool() && !edit.IsDirty())
                        {
                            auto &storage = AssetSystem::Get().Storage();
                            AssetPrepareContext context;
                            context._record = &*asset;
                            if (storage.Resolve(asset->_uri, context._system_path, asset->_domain))
                            {
                                for (const auto &mount : storage.Mounts())
                                    context._mount_roots.emplace_back(mount._scheme, mount._asset_root);
                                AABB measured;
                                AssetArtifactKey key;
                                u64 geometry_hash = 0u;
                                if (MeshAssetHandler::ReadCatalogBounds(context, measured, key, geometry_hash, metadata_error) &&
                                    CatalogSourceHash(*asset) == source_hash)
                                {
                                    if (s_catalog_bounds.size() >= 256u)
                                        s_catalog_bounds.erase(s_catalog_bounds.begin());
                                    s_catalog_bounds.insert_or_assign(guid, CatalogBoundsEntry{*source_hash, asset->_type, edit._revision,
                                        measured, key, geometry_hash});
                                    cached = s_catalog_bounds.find(guid);
                                }
                            }
                        }
                        if (cached != s_catalog_bounds.end())
                        {
                            bounds = BoundsValue(cached->second._bounds);
                            bounds_basis = "cpu_prepared_gltf";
                            artifact_key = std::format("{:016x}", cached->second._key.Hash());
                        }
                    }
                }
                // Resolve only an existing snapshot. Imported source changes cannot be proven to match it.
                if (bounds.IsNull())
                {
                    const auto mesh = AssetSystem::Get().GetHandle<Render::Mesh>(guid).Resolve();
                    if (mesh && !mesh->BoundBox().empty())
                    {
                        bounds = BoundsValue(mesh->BoundBox()[0]);
                        bounds_basis = "resident_snapshot";
                    }
                }
                metadata_ready = !bounds.IsNull() && bounds_basis != "resident_snapshot";
            }
            else if (asset->_type == PrefabAssetDocument::StaticType() && source_hash)
            {
                Path path;
                if (AssetSystem::Get().Storage().Resolve(asset->_uri, path, asset->_domain))
                {
                    std::ifstream input(path, std::ios::binary | std::ios::ate);
                    const auto length = input ? input.tellg() : std::streampos(-1);
                    if (length >= 0 && static_cast<u64>(length) <= 64ull * 1024ull * 1024ull)
                    {
                        String text(static_cast<size_t>(length), '\0');
                        input.seekg(0);
                        JsonArchive archive;
                        PrefabAssetDocument document;
                        if (input.read(text.data(), static_cast<std::streamsize>(length)) && archive.LoadFromString(text))
                        {
                            archive >> static_cast<Object &>(document);
                            if (document._header._guid == guid.ToString() && !document._root.IsEmpty() && document._entities.size() <= 256u)
                            {
                                size_t found = 0u, index = 0u;
                                for (size_t i = 0u; i < document._entities.size(); ++i)
                                    if (document._entities[i]._guid == document._root)
                                    {
                                        ++found;
                                        index = i;
                                    }
                                if (found == 1u)
                                {
                                    member_count = AutomationValue(static_cast<u64>(document._entities.size()));
                                    root_index = AutomationValue(static_cast<u64>(index));
                                    metadata_ready = true;
                                }
                            }
                        }
                    }
                }
            }
            u64 source_geometry = 0u, published_geometry = 0u;
            const bool geometry_matches = source_hash.has_value() && CatalogGeometrySourceMatches(*asset, &source_geometry, &published_geometry);
            const bool snapshot_matches = geometry_matches && CatalogSnapshotSourceMatches(*asset);
            if (source_hash && CatalogSourceHash(*asset) != source_hash)
                return AutomationResult::Fail(AutomationErrors::kAssetConflict, "Asset source changed during metadata inspection");
            AutomationObject result{{"asset_guid", AutomationValue(guid.ToString())}, {"path", AutomationValue(asset->_uri)},
                {"type", AutomationValue(NormalizeTypeName(asset->_type->FullName()))},
                {"revision", AutomationValue(AssetSystem::Get().Authoring().EditState(guid)._revision)},
                {"published_revision", AutomationValue(handle.GetRevision())},
                {"source_hash", source_hash ? AutomationValue(*source_hash) : AutomationValue{}},
                {"bounds", std::move(bounds)}, {"member_count", std::move(member_count)}, {"root_index", std::move(root_index)},
                {"bounds_basis", AutomationValue(bounds_basis)},
                {"artifact_key", artifact_key.empty() ? AutomationValue{} : AutomationValue(artifact_key)},
                {"metadata_error", AutomationValue(metadata_error)},
                {"geometry_source_matches", AutomationValue(geometry_matches)},
                {"source_geometry_hash", source_geometry ? AutomationValue(std::format("{:016x}", source_geometry)) : AutomationValue{}},
                {"published_geometry_hash", published_geometry ? AutomationValue(std::format("{:016x}", published_geometry)) : AutomationValue{}},
                {"snapshot_source_matches", AutomationValue(snapshot_matches)},
                {"license", AutomationValue{}}, {"thumbnail", AutomationValue{}},
                {"metadata_status", AutomationValue(source_hash && metadata_ready ? "ready" : "unknown")}};
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationAssetService::HandleInspect(EditorAutomationContext &, const AutomationObject &arguments)
        {
            std::optional<AssetRecord> asset;

            if (const auto it = arguments.find("asset_guid"); it != arguments.end())
            {
                const Guid guid(it->second.AsString());
                if (!guid.IsValid() || guid.IsEmpty())
                    return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "asset_guid is missing or invalid");
                asset = AssetSystem::Get().Database().Find(guid);
                if (!asset)
                    return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "asset not found");
            }
            else if (const auto it = arguments.find("asset_path"); it != arguments.end())
            {
                asset = AssetSystem::Get().Database().Find(it->second.AsString());
                if (!asset)
                    return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "asset not found");
            }
            else
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_guid or asset_path is required");
            }

            const auto snapshot = AssetSystem::Get().GetAssetDiagnostics(false);
            const AssetDiagnosticEntry *diagnostic = FindDiagnostic(snapshot, asset->_guid);
            if (diagnostic == nullptr)
                return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "asset diagnostics are unavailable for this identity");
            AutomationObject result = DescribeDiagnostic(*diagnostic);
            result.emplace("asset_guid", AutomationValue(asset->_guid.ToString()));
            result.emplace("published_revision", AutomationValue(diagnostic->_revision));
            const u64 edit_revision = AssetSystem::Get().Authoring().EditState(asset->_guid)._revision;
            result.insert_or_assign("revision", AutomationValue(edit_revision));
            result.insert_or_assign("name", AutomationValue(AssetName(asset)));
            result.insert_or_assign("type", AutomationValue(AssetTypeName(asset)));
            result.insert_or_assign("path", AutomationValue(asset->_uri));
            result.emplace("edit_revision", AutomationValue(edit_revision));
            const AssetDependencyQuery dependencies = AssetSystem::Get().Database().GetDependencies(asset->_guid);
            AutomationArray dependency_items;
            for (const AssetDependency &dependency : dependencies._dependencies)
            {
                AutomationArray fields;
                for (const auto &origin : dependencies._origins)
                {
                    const auto target = origin._guid.IsEmpty() ? AssetSystem::Get().Database().Find(origin._uri) :
                        AssetSystem::Get().Database().Find(origin._guid);
                    const Guid identity = target ? target->_guid : origin._guid;
                    if (identity == dependency._guid && !origin._field.empty())
                        fields.emplace_back(AutomationValue(origin._field));
                }
                String first_field = fields.empty() ? "unknown" : fields.front().AsString();
                for (const auto &field : fields)
                {
                    if (!field.AsString().starts_with("Header.Dependencies"))
                    {
                        first_field = field.AsString();
                        break;
                    }
                }
                dependency_items.emplace_back(AutomationObject{{"asset_guid", AutomationValue(dependency._guid.ToString())},
                    {"type", AutomationValue(DependencyTypeName(dependency._type))}, {"origin", AutomationValue(first_field)},
                    {"origins", AutomationValue(std::move(fields))}});
            }
            AutomationArray origin_items;
            for (const auto &origin : dependencies._origins)
            {
                const auto target = origin._guid.IsEmpty() ? AssetSystem::Get().Database().Find(origin._uri) :
                    AssetSystem::Get().Database().Find(origin._guid);
                const Guid identity = target ? target->_guid : origin._guid;
                origin_items.emplace_back(AutomationObject{{"asset_guid", identity.IsEmpty() ? AutomationValue{} : AutomationValue(identity.ToString())},
                    {"asset_path", origin._uri.empty() ? AutomationValue{} : AutomationValue(origin._uri)},
                    {"type", AutomationValue(DependencyTypeName(origin._type))}, {"field", AutomationValue(origin._field)}});
            }
            result.emplace("dependency_state", AutomationValue(DependencyStateName(dependencies._state)));
            result.emplace("dependency_error", AutomationValue(dependencies._error));
            result.emplace("dependencies", AutomationValue(std::move(dependency_items)));
            result.emplace("dependency_origins", AutomationValue(std::move(origin_items)));

            if (diagnostic->_resident && asset->_type == VfxAsset::StaticType())
            {
                const AutomationResult vfx = AutomationVfxService::Inspect(asset->_guid, false);
                if (vfx._success && vfx._data.IsObject())
                {
                    for (const auto &[key, value] : vfx._data.AsObject())
                    {
                        result.insert_or_assign(key, value);
                    }
                    result.insert_or_assign("revision", AutomationValue(edit_revision));
                    result.insert_or_assign("published_revision", AutomationValue(diagnostic->_revision));
                }
            }
            else if (diagnostic->_resident && asset->_type == TerrainAsset::StaticType())
            {
                const AutomationResult terrain = AutomationTerrainService::Inspect(asset->_guid, false);
                if (terrain._success && terrain._data.IsObject())
                {
                    for (const auto &[key, value] : terrain._data.AsObject())
                        result.insert_or_assign(key, value);
                    result.insert_or_assign("revision", AutomationValue(edit_revision));
                    result.insert_or_assign("published_revision", AutomationValue(diagnostic->_revision));
                }
            }
            else if (diagnostic->_resident)
            {
                const String type_name = AssetTypeName(asset);
                const auto object = AssetSystem::Get().GetHandle<Object>(asset->_guid).ResolveMutableSnapshot();
                const IAutomationTypeAdapter *adapter = AutomationAdapterRegistry::Get().Resolve(type_name);
                if (object != nullptr && adapter != nullptr)
                {
                    AutomationObject properties;
                    for (const String &path : AutomationReadablePaths(adapter, type_name))
                    {
                        AutomationResult value = adapter->ReadProperty(type_name, object.get(), path);
                        if (value._success)
                        {
                            properties.emplace(path, std::move(value._data));
                        }
                    }
                    result.emplace("properties", AutomationValue(std::move(properties)));
                }
            }

            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        void AutomationAssetService::Tick()
        {
            if (AssetSystem::TryGet() == nullptr)
            {
                return;
            }
            Vector<String> expired;
            const auto now = AssetLoadClock::now();
            for (const auto &[request_id, request] : s_asset_requests)
            {
                if (now - request._created >= kAssetRequestTtl)
                {
                    expired.push_back(request_id);
                }
            }
            for (const String &request_id : expired)
            {
                const auto found = s_asset_requests.find(request_id);
                if (found != s_asset_requests.end())
                {
                    ReleaseOwnedAssetRequest(request_id, found->second);
                }
            }
        }

        void AutomationAssetService::Shutdown()
        {
            if (AssetSystem::TryGet() != nullptr)
            {
                for (auto &[request_id, request] : s_asset_requests)
                {
                    (void) request_id;
                    AssetSystem::Get().CancelLoad(request._ticket);
                    AssetSystem::Get().ReleaseLoad(request._ticket);
                }
            }
            s_asset_requests.clear();
            s_catalog_bounds.clear();
        }
    }// namespace Editor
}// namespace Ailu
