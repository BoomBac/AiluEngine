#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetReferences.h"
#include "Assets/PrefabAsset.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "BuildPipeline/PackageManifest.h"
#include "BuildPipeline/RuntimeSupportFiles.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Input/InputActionAsset.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Texture.h"
#include "Scene/EntitySerializer.h"
#include "Scene/PrefabSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Terrain/TerrainQuery.h"
#include "Terrain/TerrainRuntime.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;
    Vector<String> s_checks;

    void Require(bool condition, const String &message)
    {
        if (!condition)
        {
            throw std::runtime_error(message);
        }
        s_checks.push_back(message);
        std::cout << "PASS " << message << '\n';
    }

    String Read(const Path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            throw std::runtime_error("Cannot read " + path.string());
        }
        return {std::istreambuf_iterator<char>(input), {}};
    }

    void Write(const Path &path, StringView bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!output.good())
        {
            throw std::runtime_error("Cannot write " + path.string());
        }
    }

    String JsonText(const rapidjson::Document &document)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        document.Accept(writer);
        return {buffer.GetString(), buffer.GetSize()};
    }

    rapidjson::Document Json(const String &text)
    {
        rapidjson::Document document;
        document.Parse(text.data(), text.size());
        Require(!document.HasParseError() && document.IsObject(), "fixture JSON is an object");
        return document;
    }

    std::map<Path, String> Snapshot(const Path &root)
    {
        std::map<Path, String> files;
        for (const auto &entry : fs::recursive_directory_iterator(root))
        {
            if (entry.is_regular_file())
            {
                files.emplace(entry.path().lexically_relative(root), Build::PackageManifestReader::HashFile(entry.path().wstring()));
            }
        }
        return files;
    }

    class LockedFile final
    {
    public:
        explicit LockedFile(const Path &path)
        {
            _handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            Require(_handle != INVALID_HANDLE_VALUE, "negative save holds a real manifest write/replace lock");
        }
        ~LockedFile() { CloseHandle(_handle); }
        LockedFile(const LockedFile &) = delete;
        LockedFile &operator=(const LockedFile &) = delete;
    private:
        HANDLE _handle = INVALID_HANDLE_VALUE;
    };

    void ShutdownResources()
    {
        if (AssetSystem::TryGet())
        {
            AssetSystem::Get().BeginShutdown();
            AssetSystem::Get().Drain();
            AssetSystem::Get().ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
    }

    void InitializeSource(const Path &root)
    {
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only resources initialize without Application, GraphicsContext or physics");
    }

    Ref<TerrainAsset> MakeTerrain(f32 height, bool two_layers = false)
    {
        TerrainData data;
        String error;
        Require(CreateFlatTerrain({129u, 257u}, {128.0f, 512.0f}, height, data, &error), "create non-square CPU Terrain fixture: " + error);
        data._layers[0]._guid = Guid("b0000000-0000-0000-0000-000000000001");
        data._layers[0]._name = "Base";
        if (two_layers)
        {
            TerrainLayer rock;
            rock._guid = Guid("b0000000-0000-0000-0000-000000000002");
            rock._name = "Rock";
            rock._tile_size = 9.5f;
            rock._roughness = 0.625f;
            rock._normal_strength = 0.875f;
            data._layers.push_back(rock);
            for (size_t index = 0u; index < data._weights.size(); index += 4u)
            {
                const u8 weight = static_cast<u8>((index / 4u) % 256u);
                data._weights[index] = static_cast<u8>(255u - weight);
                data._weights[index + 1u] = weight;
            }
        }
        auto object = MakeRef<TerrainAsset>("Foundation");
        Require(object->SetData(std::move(data), &error), "install valid private Terrain candidate: " + error);
        return object;
    }

    void EqualData(const TerrainData &a, const TerrainData &b)
    {
        Require(a._size == b._size && a._height_resolution == b._height_resolution && a._weight_resolution == b._weight_resolution,
                "round trip preserves physical size and independent-axis resolutions");
        Require(a._heights.size() == b._heights.size() &&
                    std::memcmp(a._heights.data(), b._heights.data(), a._heights.size() * sizeof(f32)) == 0 && a._weights == b._weights,
                "round trip preserves exact authoritative height and RGBA weight bytes");
        Require(a._layers.size() == b._layers.size(), "round trip preserves layer count");
        for (size_t index = 0u; index < a._layers.size(); ++index)
        {
            const auto &x = a._layers[index];
            const auto &y = b._layers[index];
            Require(x._guid == y._guid && x._name == y._name && x._albedo == y._albedo && x._normal == y._normal && x._mask == y._mask &&
                        x._tile_size == y._tile_size && x._roughness == y._roughness && x._normal_strength == y._normal_strength,
                    "round trip preserves stable layer identity, texture identities and material parameters");
        }
    }

    Guid CheckPersistence(const Path &root)
    {
        auto &resources = AssetSystem::Get();
        const String uri = "project://Terrain/Foundation.alasset";
        auto initial = MakeTerrain(-3.0f, true);
        const auto expected = initial->GetData();
        const auto created = resources.Authoring().CreateAndSave(uri, initial);
        Require(created._success && !created._guid.IsEmpty(), "Terrain CreateAndSave commits durable manifest, payload and registered identity");
        const Guid guid = created._guid;
        const auto path = AssetSystem::GetResSysPath(uri);
        const auto first_document = Read(path);
        const auto first_json = Json(first_document);
        Require(first_json.HasMember("_file") && first_json["_file"].IsString(), "Terrain manifest explicitly names its durable payload");
        const Path first_payload = path.parent_path() / first_json["_file"].GetString();
        const auto first_bytes = Read(first_payload);
        Require(!first_bytes.empty() && first_payload.extension() == ".alterrain", "height and weight payload is a native durable file outside DDC");
        const auto handle = resources.GetHandle<TerrainAsset>(guid);
        auto pin = resources.Load<TerrainAsset>(guid);
        auto exact = pin.Resolve();
        Require(exact != nullptr && handle.IsValid(), "registered terrain resolves through the canonical handle and AssetRef");
        EqualData(expected, exact->GetData());
        const u64 revision = handle.GetRevision();
        String error;
        auto invalid = expected;
        invalid._heights[17u] = std::numeric_limits<f32>::quiet_NaN();
        auto invalid_object = MakeRef<TerrainAsset>("Invalid");
        Require(!invalid_object->SetData(std::move(invalid), &error) && !error.empty() && handle.GetRevision() == revision && handle.Resolve() == exact,
                "nonfinite candidate rejection preserves current snapshot and publication revision");
        auto session = resources.Authoring().BeginEdit(guid);
        auto working = session ? std::dynamic_pointer_cast<TerrainAsset>(session->_working) : nullptr;
        Require(working && working.get() != exact.get(), "BeginEdit creates an independent Terrain working copy");
        auto changed = working->GetData();
        changed._heights[0u] = 12.25f;
        working = MakeRef<TerrainAsset>("Changed private candidate");
        Require(working->SetData(changed, &error), "editing a private candidate accepts valid canonical data");
        session->_working = working;
        session->_edit_revision = resources.Authoring().MarkModified(guid);
        Require(exact->GetData()._heights[0u] == -3.0f && handle.Resolve()->GetData()._heights[0u] == -3.0f,
                "private candidate mutation does not change any published or held exact version");
        {
            LockedFile lock(path);
            Require(!resources.Authoring().Save(*session), "locked manifest replacement reports save failure");
            Require(Read(path) == first_document && Read(first_payload) == first_bytes && handle.GetRevision() == revision && handle.Resolve() == exact,
                    "failed multi-file save leaves old manifest, referenced payload and current version valid");
            Require(resources.Authoring().EditState(guid).IsDirty(), "failed save retains visible dirty state");
        }
        Require(resources.Authoring().Save(*session), "save retries after the real file lock is released");
        auto current = handle.Resolve();
        Require(current && current != exact && current->GetData()._heights[0u] == 12.25f && exact->GetData()._heights[0u] == -3.0f &&
                    handle.GetRevision() > revision, "successful save publishes a newer immutable snapshot and preserves old exact references");
        Require(Read(first_payload) == first_bytes && !resources.Authoring().EditState(guid).IsDirty(),
                "successful content-addressed save preserves old payload and clears dirty state");
        EqualData(changed, current->GetData());
        session.reset();
        working.reset();
        const auto current_document = Read(path);
        const auto current_json = Json(current_document);
        const Path current_payload = path.parent_path() / current_json["_file"].GetString();
        const auto current_bytes = Read(current_payload);
        Require(current_payload != first_payload, "changed authoritative bytes select a different durable payload path");
        const auto saved_revision = handle.GetRevision();
        auto bad_payload = current_bytes;
        bad_payload.back() ^= 0x40;
        Write(current_payload, bad_payload);
        Require(!resources.ReloadAsset(guid) && handle.Resolve() == current && handle.GetRevision() == saved_revision,
                "payload checksum failure leaves the prior valid current version and revision intact");
        Write(current_payload, StringView(current_bytes.data(), current_bytes.size() / 2u));
        Require(!resources.ReloadAsset(guid) && handle.Resolve() == current, "truncated payload does not replace the valid snapshot");
        Write(current_payload, current_bytes);
        auto malicious = Json(current_document);
        malicious["_payload_bytes"].SetUint64(std::numeric_limits<u64>::max());
        Write(path, JsonText(malicious));
        Require(!resources.ReloadAsset(guid) && handle.Resolve() == current,
                "malicious declared payload byte length is rejected without replacing the current snapshot");
        malicious = Json(current_document);
        malicious["_file"].SetString("../../outside.alterrain", malicious.GetAllocator());
        Write(path, JsonText(malicious));
        Require(!resources.ReloadAsset(guid) && handle.Resolve() == current, "payload traversal is rejected before reading outside the asset location");
        Write(path, current_document);
        Require(resources.ReloadAsset(guid), "valid durable Terrain can reopen after failed IO and corrupt reloads");
        EqualData(changed, resources.GetHandle<TerrainAsset>(guid).ResolveMutableSnapshot()->GetData());
        auto returned = resources.Authoring().BeginEdit(guid);
        auto returned_working = MakeRef<TerrainAsset>("Return content");
        returned->_working = returned_working;
        Require(returned_working->SetData(expected, &error) && resources.Authoring().Save(*returned),
                "returning content to an earlier hash remains a fresh publish");
        Require(handle.GetRevision() > saved_revision && Read(first_payload) == first_bytes && Read(path) == first_document,
                "content hash and manifest may return to the original bytes while publication revision remains monotonic");
        return guid;
    }

    SceneAssetDocument CheckSceneInstances(const Guid &guid)
    {
        Scene source("Terrain instances", false);
        auto first = source.AddObject("Low terrain");
        auto second = source.AddObject("High terrain");
        auto parent = source.AddObject("Translation parent");
        auto &registry = source.GetRegister();
        registry.AddComponent<ECS::TerrainComponent>(first);
        registry.AddComponent<ECS::TerrainComponent>(second);
        registry.GetComponent<ECS::TerrainComponent>(first)->_terrain.SetGuid(guid);
        registry.GetComponent<ECS::TerrainComponent>(second)->_terrain.SetGuid(guid);
        registry.GetComponent<ECS::TerrainComponent>(first)->_lod_error = 3.25f;
        registry.GetComponent<ECS::TerrainComponent>(first)->_cast_shadow = false;
        registry.GetComponent<ECS::TransformComponent>(first)->_local_transform._position = {10.0f, 5.0f, 20.0f};
        registry.GetComponent<ECS::TransformComponent>(second)->_local_transform._position = {30.0f, 25.0f, 40.0f};
        registry.GetComponent<ECS::TransformComponent>(parent)->_local_transform._position = {1.0f, 2.0f, 3.0f};
        Require(source.Reparent(first, parent, false), "Terrain instance can inherit a translation-only parent");
        Vector3f translation;
        String error;
        Require(ResolveTerrainTranslation(source, first, translation, &error) && translation == Vector3f(11.0f, 7.0f, 23.0f),
                "world query resolves the explicit complete parent translation chain");
        TerrainSample low, high;
        Require(SampleTerrainWorld(source, first, {21.0f, 0.0f, 33.0f}, low, &error) == ETerrainInstanceStatus::kReady &&
                    SampleTerrainWorld(source, second, {40.0f, 0.0f, 50.0f}, high, &error) == ETerrainInstanceStatus::kReady,
                "two instances sample the same canonical Terrain asset without graphics");
        Require(registry.GetComponent<ECS::TerrainComponent>(first)->_terrain.Resolve() ==
                    registry.GetComponent<ECS::TerrainComponent>(second)->_terrain.Resolve(), "instances share exactly one current asset snapshot");
        Require(std::abs(low._position.y - 4.0f) <= 1e-4f && std::abs(high._position.y - 22.0f) <= 1e-4f,
                "shared asset instances have independent translated world heights");
        Require(SampleTerrainWorld(source, first, {-100.0f, 0.0f, 33.0f}, low, &error) == ETerrainInstanceStatus::kOutOfBounds,
                "world query rejects out-of-bounds coordinates instead of edge clamping");
        Require(source.SetEntityEnabled(parent, false) &&
                    SampleTerrainWorld(source, first, {21.0f, 0.0f, 33.0f}, low, &error) == ETerrainInstanceStatus::kDisabled,
                "disabled ancestor gives an explicit disabled instance query state");
        source.SetEntityEnabled(parent, true);
        registry.GetComponent<ECS::TransformComponent>(parent)->_local_transform._scale = {2.0f, 1.0f, 1.0f};
        registry.GetComponent<ECS::TransformComponent>(first)->_local_transform._scale = {0.5f, 1.0f, 1.0f};
        Require(SampleTerrainWorld(source, first, {21.0f, 0.0f, 33.0f}, low, &error) == ETerrainInstanceStatus::kInvalidTransform && !error.empty(),
                "opposing ancestor scales cannot conceal the translation-only contract violation");
        registry.GetComponent<ECS::TransformComponent>(parent)->_local_transform._scale = Vector3f::kOne;
        registry.GetComponent<ECS::TransformComponent>(first)->_local_transform._scale = Vector3f::kOne;
        registry.GetComponent<ECS::TransformComponent>(parent)->SetLocalRotation(Quaternion(0.0f, 0.70710677f, 0.0f, 0.70710677f));
        Require(SampleTerrainWorld(source, first, {21.0f, 0.0f, 33.0f}, low, &error) == ETerrainInstanceStatus::kInvalidTransform,
                "rotated ancestor is explicitly unsupported even when the Terrain itself is unrotated");
        registry.GetComponent<ECS::TransformComponent>(parent)->SetLocalRotation(Quaternion::Identity());
        const auto missing = source.AddObject("Unassigned terrain");
        registry.AddComponent<ECS::TerrainComponent>(missing);
        Require(SampleTerrainWorld(source, missing, {0.0f, 0.0f, 0.0f}, low, &error) == ETerrainInstanceStatus::kMissingAsset,
                "unassigned Terrain component has an explicit missing-asset query state");
        registry.SetComponentEnabled<ECS::TerrainComponent>(first, false);
        Require(SampleTerrainWorld(source, first, {21.0f, 0.0f, 33.0f}, low, &error) == ETerrainInstanceStatus::kDisabled,
                "disabled Terrain component has an explicit disabled query state");
        auto duplicate = source.DuplicateEntity(first);
        Require(duplicate != ECS::kInvalidEntity && duplicate != first && source.GetEntityGuid(duplicate) != source.GetEntityGuid(first) &&
                    registry.GetComponent<ECS::TerrainComponent>(duplicate)->_terrain.GetGuid() == guid &&
                    !registry.IsComponentEnabled<ECS::TerrainComponent>(duplicate),
                "entity duplication preserves Terrain configuration, disabled state and creates a new entity identity");
        auto prefab = PrefabSystem::CreatePrefabDocument(source, first);
        Require(prefab && !prefab->_entities.empty(), "Terrain subtree captures into the common Prefab document");
        Scene prefab_scene("Terrain prefab", false);
        const auto instantiated = PrefabSystem::Instantiate(prefab_scene, *prefab);
        Require(instantiated._root != ECS::kInvalidEntity &&
                    prefab_scene.GetRegister().GetComponent<ECS::TerrainComponent>(instantiated._root)->_terrain.GetGuid() == guid,
                "Prefab instantiation prepares and restores the same Terrain identity");
        SceneAssetDocument document;
        document._header._guid = Guid("b0000000-0000-0000-0000-000000000010").ToString();
        document._header._asset_type = "Ailu::SceneManagement::Scene";
        document._header._asset_name = "Terrain main";
        Require(EntitySerializer::BuildSceneDocument(source, document, &error), "common Scene serializer captures Terrain instance configuration");
        JsonArchive archive;
        document.Serialize(archive);
        SceneAssetDocument loaded;
        JsonArchive load_archive;
        Require(load_archive.LoadFromString(archive.SaveToString()), "Scene JSON round trip can read terrain fields");
        loaded.Deserialize(load_archive);
        auto restored = SceneMgr::InstantiateDocument(loaded, false, &error);
        Require(restored != nullptr, "Terrain scene restores through explicit CPU-only SceneMgr instantiation: " + error);
        const auto restored_first = restored->FindEntity(source.GetEntityGuid(first));
        Require(restored_first != ECS::kInvalidEntity &&
                    restored->GetRegister().GetComponent<ECS::TerrainComponent>(restored_first)->_lod_error == 3.25f &&
                    !restored->GetRegister().GetComponent<ECS::TerrainComponent>(restored_first)->_cast_shadow &&
                    !restored->GetRegister().IsComponentEnabled<ECS::TerrainComponent>(restored_first),
                "terrain identity, disabled component state and nondefault instance settings survive Scene persistence");
        auto cloned = MakeRef<Scene>(*restored);
        EntitySerializer::ResetRuntimeState(*cloned);
        Require(cloned->LifetimeReference().lock() != restored->LifetimeReference().lock() &&
                    cloned->GetRegister().GetComponent<ECS::TerrainComponent>(restored_first)->_terrain.GetGuid() == guid &&
                    !cloned->GetRegister().IsComponentEnabled<ECS::TerrainComponent>(restored_first),
                "Play-style deep ECS clone has independent scene lifetime and retained Terrain identity and disabled state");
        auto follow = AssetSystem::Get().Authoring().BeginEdit(guid);
        auto data = std::dynamic_pointer_cast<TerrainAsset>(follow->_working)->GetData();
        auto following = MakeRef<TerrainAsset>("Instance update");
        follow->_working = following;
        std::fill(data._heights.begin(), data._heights.end(), -4.0f);
        const auto old_exact = registry.GetComponent<ECS::TerrainComponent>(second)->_terrain.Resolve();
        Require(following->SetData(std::move(data), &error) && AssetSystem::Get().Authoring().Save(*follow),
                "new Terrain content is saved while instances retain identity pins");
        Require(registry.GetComponent<ECS::TerrainComponent>(second)->_terrain.Resolve() != old_exact && old_exact->GetData()._heights[0u] == -3.0f &&
                    SampleTerrainWorld(source, second, {40.0f, 0.0f, 50.0f}, high, &error) == ETerrainInstanceStatus::kReady &&
                    std::abs(high._position.y - 21.0f) <= 1e-4f,
                "all identity-following instances see the new asset while old exact references remain usable");
        source.RemoveObject(first);
        Require(SampleTerrainWorld(source, first, {21.0f, 0.0f, 33.0f}, low, &error) == ETerrainInstanceStatus::kInvalidEntity,
                "removed terrain entity cannot be queried through its old full runtime handle");
        return loaded;
    }

    Guid CheckTextureReferences(const Path &root)
    {
        auto &resources = AssetSystem::Get();
        const String texture_uri = "project://Textures/TerrainAlbedo.alasset";
        const auto texture_guid = Guid("b0000000-0000-0000-0000-000000000030");
        const std::array<u8, 34> tga = {0u, 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 2u, 0u, 2u, 0u, 32u, 8u,
                                      0u, 0u, 255u, 255u, 0u, 255u, 0u, 255u, 255u, 0u, 0u, 255u, 255u, 255u, 255u, 255u};
        Write(root / "project/Assets/Textures/TerrainAlbedo.tga", {reinterpret_cast<const char *>(tga.data()), tga.size()});
        Write(AssetSystem::GetResSysPath(texture_uri), R"({"_header":{"_format_version":1,
            "_guid":"b0000000-0000-0000-0000-000000000030","_asset_type":"Ailu::Render::Texture2D",
            "_asset_name":"Terrain albedo","_dependencies":[]},"_file":"TerrainAlbedo.tga",
            "_import_setting":{"_content":"kColor","_is_srgb":true,"_generate_mipmap":true,"_is_readable":false,
            "_max_size":"k2048x2048","_compression":"kNone","_compression_quality":"kFast"}})");
        Require(resources.Authoring().RegisterDocument(texture_uri)._success, "real Terrain layer texture is registered metadata-only");
        auto typed = MakeTerrain(-1.0f);
        auto typed_data = typed->GetData();
        typed_data._layers[0]._albedo = texture_guid;
        typed = MakeRef<TerrainAsset>("Textured terrain");
        String error;
        Require(typed->SetData(typed_data, &error), "typed Terrain candidate stores stable texture identity without a GPU pointer");
        const auto created = resources.Authoring().CreateAndSave("project://Terrain/Textured.alasset", typed);
        Require(created._success, "Terrain with a real Texture2D identity saves through normal authoring");
        const auto before = resources.LoadDiagnostics();
        Require(resources.ReloadAsset(created._guid) && resources.GetHandle<TerrainAsset>(created._guid).ResolveMutableSnapshot()->GetData()._layers[0]._albedo == texture_guid,
                "CPU terrain load validates Texture2D metadata without requiring GPU hydration");
        const auto after = resources.LoadDiagnostics();
        Require(after._texture_worker_prepares == before._texture_worker_prepares &&
                    resources.GetAssetRegistry().QueryResident(Render::Texture2D::StaticType()).empty(),
                "Terrain CPU loading does not construct or prepare the layer GPU texture");
        const auto wrong = resources.Authoring().CreateAndSave("project://Input/WrongLayer.alasset", MakeRef<InputActionAsset>("Wrong layer"));
        Require(wrong._success, "wrong-type layer negative fixture has a valid unrelated registered identity");
        typed_data._layers[0]._albedo = wrong._guid;
        auto wrong_terrain = MakeRef<TerrainAsset>("Wrong texture type");
        Require(wrong_terrain->SetData(typed_data, &error) &&
                    !resources.Authoring().CreateAndSave("project://Terrain/WrongLayer.alasset", wrong_terrain)._success &&
                    !resources.Database().Find("project://Terrain/WrongLayer.alasset"),
                "wrong texture type is rejected before publishing a Terrain asset or Catalog row");
        typed_data._layers[0]._albedo = Guid::Generate();
        auto missing_terrain = MakeRef<TerrainAsset>("Missing layer identity");
        Require(missing_terrain->SetData(typed_data, &error) &&
                    !resources.Authoring().CreateAndSave("project://Terrain/MissingLayer.alasset", missing_terrain)._success,
                "nonempty unavailable texture identity fails explicitly without inventing a handle");
        return created._guid;
    }

    void CheckPackage(const Path &root, const Path &suite, const Guid &terrain_guid, SceneAssetDocument document)
    {
        auto &resources = AssetSystem::Get();
        const auto textured_guid = CheckTextureReferences(root);
        const auto held_texture_terrain = resources.GetHandle<TerrainAsset>(textured_guid).ResolveMutableSnapshot();
        fs::create_directories(root / "project/Assets/Relocated");
        Require(resources.Authoring().Move(textured_guid, "project://Relocated/Textured.alasset") &&
                    resources.Database().Find(textured_guid)->_uri == "project://Relocated/Textured.alasset" && resources.ReloadAsset(textured_guid),
                "cross-directory Terrain move preserves identity and reloads the immutable payload in its original directory");
        EqualData(held_texture_terrain->GetData(), resources.GetHandle<TerrainAsset>(textured_guid).ResolveMutableSnapshot()->GetData());
        SceneEntityDocument textured_row;
        textured_row._entity_guid = Guid("b0000000-0000-0000-0000-000000000040");
        textured_row._tag_component._name = "Textured terrain";
        textured_row._has_transform_component = true;
        textured_row._has_hierarchy_component = true;
        textured_row._has_terrain_component = true;
        textured_row._terrain_component._asset_guid = textured_guid.ToString();
        document._entities.push_back(textured_row);
        auto scene = MakeRef<SceneAssetDocument>(document);
        const auto scene_created = resources.Authoring().CreateAndSave("project://Scenes/main.almap", scene);
        Require(scene_created._success, "scene containing terrain is committed through normal authoring");
        {
            SceneMgr manager;
            const auto editor = manager.OpenScene("project://Scenes/main.almap");
            Require(editor != nullptr, "normal SceneMgr opens the persisted CPU Terrain scene");
            const auto lifetime = editor->LifetimeReference().lock();
            manager.EnterPlayMode();
            Require(manager.IsPlaying() && manager.ActiveScene() != editor.get() && manager.ActiveScene()->LifetimeReference().lock() != lifetime,
                    "actual Play entry creates a distinct Terrain scene and lifetime without GPU allocation");
            const auto play_entity = manager.ActiveScene()->FindEntity(textured_row._entity_guid);
            Require(play_entity != ECS::kInvalidEntity &&
                        manager.ActiveScene()->GetRegister().GetComponent<ECS::TerrainComponent>(play_entity)->_terrain.GetGuid() == textured_guid,
                    "actual Play clone retains the textured Terrain identity through the common ECS path");
            manager.ExitPlayMode();
            manager.ReleaseRetiredRuntimeScene();
            Require(!manager.IsPlaying() && manager.ActiveScene() == editor.get(), "Play exit restores the original Terrain editing scene");
            SceneShutdownContext shutdown;
            manager.ShutdownScenes(shutdown);
        }
        const auto project = root / "project";
        Write(project / "Assets/Shaders/Foundation.hlsl", "#pragma kernel CS\nRWStructuredBuffer<uint> result:register(u0);\n"
              "[numthreads(1,1,1)] void CS(uint3 id:SV_DispatchThreadID){result[id.x]=7;}\n");
        Write(project / "Assets/Shaders/Foundation.alasset", R"({"_header":{"_format_version":1,
            "_guid":"b0000000-0000-0000-0000-000000000050","_asset_type":"Ailu::Render::ComputeShader",
            "_asset_name":"Strict package prerequisite","_dependencies":[]},"_file":"Foundation.hlsl","_kernel":"CS"})");
        Require(resources.Authoring().RegisterDocument("project://Shaders/Foundation.alasset")._success,
                "strict package prerequisite declares one real compute Shader without runtime graphics hydration");
        Write(project / "Terrain.ailuproject", R"({"_file_version":1,"_project_name":"TerrainFoundation",
            "_project_guid":"b0000000-0000-0000-0000-000000000020","_startup_scene":"project://Scenes/main.almap","_build_directory":"Build"})");
        Write(project / "Config/BuildProfiles.json", R"({"version":1,"profiles":{"terrain":{
            "platform":"windows_x64","configuration":"development","scenes":["project://Scenes/main.almap"],
            "additionalAssets":["project://Shaders/Foundation.alasset"],"dynamicReferencePolicy":"strict",
            "shaderPolicy":"strict","packageFormat":"loose"}}})");
        Require(resources.Authoring().SaveDatabase(EAssetDomain::kProject), "build closure uses the real saved project Catalog");
        Build::BuildGraphRequest graph_request;
        graph_request._project_file_path = (project / "Terrain.ailuproject").wstring();
        graph_request._profile_name = "terrain";
        graph_request._engine_asset_root = (root / "EngineRes").wstring();
        graph_request._output_directory = (root / "graph").wstring();
        const auto graph = Build::BuildAssetGraphCollector::Collect(graph_request);
        for (const auto &diagnostic : graph._diagnostics)
        {
            std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
        }
        Require(graph._success && std::any_of(graph._nodes.begin(), graph._nodes.end(), [&](const auto &node) { return node._guid == terrain_guid; }),
                "Scene terrain reference enters the actual dependency closure without additional roots");
        Require(std::any_of(graph._nodes.begin(), graph._nodes.end(), [](const auto &node)
                    { return node._guid == Guid("b0000000-0000-0000-0000-000000000030"); }),
                "Terrain layer Texture2D reference enters the same real build closure");
        Build::PackageBuildRequest request;
        request._project_file_path = graph_request._project_file_path;
        request._profile_name = "terrain";
        request._engine_asset_root = graph_request._engine_asset_root;
        request._player_path = (suite / "Player.exe").wstring();
        request._engine_config_path = (suite / "EngineConfig.json").wstring();
        request._output_directory = (root / "package").wstring();
        request._build_id = "terrain-m1-foundation";
        const auto package = Build::PackageBuilder::Execute(request);
        for (const auto &diagnostic : package._diagnostics)
        {
            std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
        }
        Require(package._success && package._verification._success && package._verification._runtime == "not_run",
                "production strict Cook/Package/Verify succeeds with runtime explicitly not_run");
        const Path package_root = package._package_path;
        Build::PackageManifest manifest;
        String error;
        Require(Build::PackageManifestReader::Load(package._manifest_path, (package_root / "Data").wstring(), manifest, error),
                "strict package manifest validates all declared payload hashes: " + error);
        const auto asset = std::find_if(manifest._assets.begin(), manifest._assets.end(), [&](const auto &item) { return item._guid == terrain_guid; });
        Require(asset != manifest._assets.end() && std::any_of(asset->_files.begin(), asset->_files.end(), [](const auto &file)
                { return Path(file._path).extension() == ".alterrain"; }), "manifest closure includes the native Terrain payload as a verified file");
        Require(std::any_of(manifest._assets.begin(), manifest._assets.end(), [](const auto &item)
                    { return item._guid == Guid("b0000000-0000-0000-0000-000000000030") && item._has_artifact_key; }),
                "strict package includes a cooked actual layer texture with validated artifact identity");
        const auto package_before = Snapshot(package_root);
        const auto expected = resources.GetHandle<TerrainAsset>(terrain_guid).ResolveMutableSnapshot()->GetData();
        ShutdownResources();
        const Path hidden_source = root / "source-hidden";
        fs::rename(project, hidden_source);
        Require(!fs::exists(project / "Assets") && !fs::exists(project / "Library"), "CPU packaged loading has no source assets or developer DDC available");
        AssetSystem::Init();
        AssetSystemInitConfig runtime;
        runtime._engine_root = package_root / "Data/Engine";
        runtime._project_root = package_root;
        runtime._project_asset_root = package_root / "Data/Project";
        runtime._project_library_root = root / "runtime-library";
        runtime._project_database_path = runtime._project_library_root / "AssetDatabase.json";
        runtime._cache_root = runtime._project_library_root;
        runtime._mount_project = true;
        runtime._mount_editor = false;
        runtime._read_only = true;
        runtime._cpu_only = true;
        runtime._validate_builtin_roots = false;
        runtime._runtime_manifest_path = package_root / "Data/manifest.json";
        runtime._runtime_manifest = &manifest;
        runtime._runtime_manifest_data_root = package_root / "Data";
        Require(AssetSystem::Get().Initialize(runtime) == 0, "CPU runtime mounts only the verified package manifest");
        auto packaged = AssetSystem::Get().LoadSnapshot<TerrainAsset>(terrain_guid);
        Require(packaged != nullptr, "Terrain loads from baked package without Editor, original image input or DDC");
        EqualData(expected, packaged->GetData());
        const auto loaded_scene = AssetSystem::Get().LoadSnapshot<SceneAssetDocument>("project://Scenes/main.almap");
        Require(loaded_scene && SceneMgr::InstantiateDocument(*loaded_scene, false, &error) != nullptr,
                "packaged Terrain scene instantiates through normal CPU Scene preparation: " + error);
        packaged.reset();
        ShutdownResources();
        fs::rename(hidden_source, project);
        Require(Snapshot(package_root) == package_before, "source-free CPU loading leaves every packaged byte unchanged");
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    if (argc != 3)
    {
        std::cerr << "usage: TerrainFoundationSmoke <fresh-F-artifact-directory> <matching-runtime-suite-directory>\n";
        return 2;
    }
    const auto root = fs::absolute(argv[1]).lexically_normal();
    const auto suite = fs::absolute(argv[2]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
    {
        return 2;
    }
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "TerrainFoundationBackground");
    JobSystem::Init(2u);
    String failure;
    try
    {
        // This CPU-only fixture supplies the geometry Shader identity required by M2 package closure; it never renders with this fixture shader.
        Write(root / "EngineRes/assetdb.alasset", R"({"assets":[{"guid":"f4f38abe-b1d7-4b98-92bc-2377e495a201",
            "path":"engine://Shaders/hlsl/terrain_native.alasset","type":"Ailu::Render::Shader"}]})");
        Write(root / "EngineRes/Shaders/hlsl/terrain_native.alasset", R"({"_header":{"_format_version":1,
            "_guid":"f4f38abe-b1d7-4b98-92bc-2377e495a201","_asset_type":"Ailu::Render::Shader","_asset_name":"CPU package fixture",
            "_dependencies":[]},"_file":"terrain_native.hlsl","_vs_entry":"VSMain","_ps_entry":"PSMain"})");
        Write(root / "EngineRes/Shaders/hlsl/terrain_native.hlsl",
              "//info begin\n//pass begin::\n//name: terrain_cpu_fixture\n//vert: VSMain\n//pixel: PSMain\n"
              "//Cull: Off\n//Queue: Opaque\n//pass end::\n//info end\n"
              "float4 VSMain(float3 p:POSITION):SV_POSITION{return float4(p,1);}\nfloat4 PSMain():SV_TARGET{return 1;}\n");
        for (const char *relative : Build::kRuntimeInitializationFiles)
        {
            Write(root / "EngineRes" / relative, "Terrain CPU package support fixture");
        }
        fs::create_directories(root / "project/Assets");
        fs::create_directories(root / "project/Library");
        InitializeSource(root);
        const auto terrain = CheckPersistence(root);
        const auto document = CheckSceneInstances(terrain);
        CheckPackage(root, suite, terrain, document);
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "TerrainFoundationSmoke FAIL: " << failure << '\n';
    }
    ShutdownResources();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(failure.empty());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("checks"); writer.Uint64(s_checks.size());
    writer.Key("scope"); writer.String("Terrain CPU publication, durable IO failures, Scene/Prefab/deep clone and strict source-free packaged loading");
    writer.Key("runtime_player"); writer.String("not_run");
    writer.Key("details"); writer.StartArray();
    for (const auto &check : s_checks)
    {
        writer.String(check.c_str());
    }
    writer.EndArray();
    writer.EndObject();
    Write(root / "result.json", {buffer.GetString(), buffer.GetSize()});
    std::cout << "TerrainFoundationSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks.size() << '\n';
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return failure.empty() ? 0 : 1;
}
