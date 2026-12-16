#include "Framework/Common/StringConversion.h"
#include "Framework/Common/LogAppender.h"
#include "Render/Mesh.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Interface/ImportSettings.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Assets/DerivedDataCache.h"
#include "AssetHandlerFixture.h"
#include "Assets/MeshArtifact.h"
#include "Assets/EmbeddedMaterialIdentity.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/AssetHandlers.h"
#include "Objects/JsonArchive.h"
#include "Framework/Parser/FbxMaterialSource.h"
#include "BuildPipeline/CookPipeline.h"
#include "Assets/TextureImporter.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Parser/FbxParser.h"
#include "Project/ProjectManager.h"
#include <filesystem>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <objbase.h>

using Ailu::Render::Mesh;

using namespace Ailu;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    AssetArtifactKey MakeKey(const Path &source, u64 setting_hash, bool texture)
    {
        SourceFingerprint fingerprint;
        Require(CalculateSourceFingerprint(source.wstring(), fingerprint), "source fingerprint");
        AssetArtifactKey key;
        key._source_hash = fingerprint._content_hash;
        key._import_setting_hash = setting_hash;
        key._importer_version = texture ? kTextureImporterVersion : kMeshImporterVersion;
        key._artifact_version = texture ? kTextureArtifactVersion : kMeshArtifactVersion;
        return key;
    }

    void CheckCache(DerivedDataCache &cache, const Guid &guid, const AssetArtifactKey &key,
                    const Vector<u8> &bytes, bool texture)
    {
        Vector<u8> cached;
        Require(!cache.TryLoad(guid, key, cached), "isolated cold cache must miss");
        Require(cache.Store(guid, key, bytes), "store imported artifact");
        Require(cache.TryLoad(guid, key, cached) && cached == bytes, "warm cache byte equality");
        AssetArtifactKey changed = key;
        ++changed._import_setting_hash;
        Require(!cache.TryLoad(guid, changed, cached), "changed settings cannot hit old artifact");
        if (texture)
        {
            TextureArtifact restored;
            Require(DeserializeTextureArtifact(bytes, key, restored) && !restored._pixel_data.empty(),
                    "warm texture artifact decodes");
        }
        else
        {
            MeshArtifact restored;
            Require(DeserializeMeshArtifact(bytes, key, restored) && !restored._positions.empty(),
                    "warm mesh artifact decodes");
        }
    }

    void CheckPersistentIdentities(AssetSystem &resources, const Ref<Render::Mesh> &mesh, const Path &source,
                                   const Path &output)
    {
        const auto original = mesh->GetCacheMaterials().front();
        Require(original._source_id == 2882010777792ull, "actual FBX disk Material UID");
        String error;
        auto fresh = Vector<Render::Mesh::ImportedMaterialInfo>{original};
        Require(ResolveEmbeddedMaterialIdentities(fresh, {}, false, error) && !fresh[0]._local_id.empty() &&
                    !fresh[0]._local_id.starts_with("source:"), "new material receives persistent local GUID");

        const String uri = "project://持久材质_日本_😀.alasset";
        const Path document_path(resources.GetResSysPath(uri));
        const String source_uri = "project://源材质_😀.fbx";
        std::filesystem::copy_file(source, Path(resources.GetResSysPath(source_uri)));
        MeshAssetDocument legacy;
        legacy._header._guid = "81234567-89ab-cdef-0123-456789abcdef";
        legacy._file = ToChar(source.wstring());
        MeshEmbeddedMaterialDocument old;
        old._local_id = "source:40";
        old._source_id = 40u;
        old._name = original._name;
        old._slot = 0u;
        legacy._embedded_materials.push_back(old);
        std::ofstream old_file(document_path, std::ios::binary);
        old_file << R"({"_header":{"_guid":"81234567-89ab-cdef-0123-456789abcdef"},"_file":"model.fbx",
            "_embedded_materials":[{"_local_id":"source:40","_slot":0,
            "_name":"Grass_Wildgrass08","_source_id":40}]})";
        old_file.close();
        Require(old_file.good(), "write legacy manifest without new optional fields");
        Require(ResolveEmbeddedMaterialIdentitiesForDocument(*mesh, document_path, error),
                "authoring prepares legacy material identities before pure handler serialization");
        AssetRecord asset;
        asset._guid = Guid(legacy._header._guid);
        asset._uri = uri;
        asset._type = Render::Mesh::StaticType();
        asset._domain = EAssetDomain::kProject;
        asset._name = mesh->Name();
        asset._source_reference = source_uri;
        MeshAssetHandler mesh_handler;
        MeshImportSetting save_setting;
        save_setting._import_flag = MeshImportSetting::kImportFlagMesh | MeshImportSetting::kImportFlagMaterial;
        resources.Authoring().SetImportSetting(uri, save_setting);
        IAssetHandler &handler = mesh_handler;
        AssetSaveContext save;
        save._record = &asset;
        save._snapshot = mesh;
        save._storage = &resources.Storage();
        save._database = &resources.Database();
        save._registry = &resources.GetAssetRegistry();
        save._import_setting = &save_setting;
        save._system_path = document_path.wstring();
        const auto saved_result = handler.Save(save);
        Require(saved_result._error.empty(), saved_result._error.c_str());
        Require(Test::WriteFixtureDocument(save._system_path, saved_result), "real MeshAssetHandler preserves old material identity on save");
        JsonArchive saved_archive;
        saved_archive.Load(document_path);
        Require(saved_archive.IsLoaded(), "reopen identity document");
        MeshAssetDocument saved;
        saved_archive >> saved;
        Require(saved._header._guid == legacy._header._guid && saved._material_identity_version == 1u &&
                    saved._embedded_materials.size() == 1u &&
                    saved._embedded_materials[0]._local_id == "source:40" &&
                    saved._embedded_materials[0]._source_id == original._source_id &&
                    saved._embedded_materials[0]._legacy_slots == Vector<u16>{0u},
                "old ID and slot alias survive migration");
        auto imported = Vector<Render::Mesh::ImportedMaterialInfo>{original};
        imported[0]._diffuse.r = 0.25f;
        Require(ResolveEmbeddedMaterialIdentities(imported, saved._embedded_materials, true, error) &&
                    imported[0]._local_id == "source:40", "parameter edits keep local identity");
        imported[0]._source_id += 1u;
        imported[0]._local_id.clear();
        Require(ResolveEmbeddedMaterialIdentities(imported, saved._embedded_materials, true, error) &&
                    imported[0]._local_id == "source:40", "exporter UID regeneration preserves unique mapping");
        imported[0]._name = "renamed";
        imported[0]._local_id.clear();
        Require(ResolveEmbeddedMaterialIdentities(imported, saved._embedded_materials, true, error) &&
                    imported[0]._local_id == "source:40", "unique binding preserves renamed material");

        auto a = original, b = original;
        a._source_id = 10u; a._name = "same"; a._binding_key = "node-A";
        b._source_id = 20u; b._name = "same"; b._binding_key = "node-B";
        MeshEmbeddedMaterialDocument old_a, old_b;
        old_a._source_id = 10u; old_a._local_id = "saved-A"; old_a._name = "same"; old_a._binding_key = "node-A";
        old_b._source_id = 20u; old_b._local_id = "saved-B"; old_b._name = "same"; old_b._binding_key = "node-B";
        Vector<Render::Mesh::ImportedMaterialInfo> reordered{b, a, a};
        Require(ResolveEmbeddedMaterialIdentities(reordered, {old_a, old_b}, true, error) &&
                    reordered[0]._local_id == "saved-B" && reordered[1]._local_id == "saved-A" &&
                    reordered[2]._local_id == "saved-A", "reorder, duplicate names and shared materials");
        old_a._binding_key.clear(); old_b._binding_key.clear();
        auto ambiguous = Vector<Render::Mesh::ImportedMaterialInfo>{a, b};
        Require(!ResolveEmbeddedMaterialIdentities(ambiguous, {old_a, old_b}, false, error) &&
                    ambiguous[0]._local_id.empty() && ambiguous[1]._local_id.empty() && !error.empty(),
                    "ambiguous old manifest rejects transaction without mutation");

        MeshArtifact artifact;
        Require(BuildMeshArtifact(*mesh, artifact), "persistent material artifact");
        AssetArtifactKey key;
        key._artifact_version = kMeshArtifactVersion;
        Vector<u8> bytes;
        Require(SerializeMeshArtifact(artifact, key, bytes), "serialize local IDs and aliases");
        MeshArtifact restored;
        Require(DeserializeMeshArtifact(bytes, key, restored) && restored._materials[0]._local_id == "source:40" &&
                    restored._materials[0]._legacy_slots == Vector<u16>{0u}, "artifact restores identity and alias");
        AssetArtifactReader reader;
        Require(reader.Load(bytes, key, EAssetArtifactType::kMesh), "read artifact sections");
        AssetArtifactWriter legacy_writer;
        for (u32 section = 1u; section <= kMeshArtifactMaterialsSection; ++section)
        {
            const auto section_bytes = reader.GetSectionData(section);
            if (!section_bytes.empty()) legacy_writer.AddSection(section, section_bytes);
        }
        Vector<u8> legacy_bytes;
        Require(legacy_writer.Serialize(EAssetArtifactType::kMesh, kMeshArtifactVersion, key, legacy_bytes) &&
                    DeserializeMeshArtifact(legacy_bytes, key, restored) && restored._materials[0]._local_id.empty(),
                    "legacy material layout without optional identity section remains readable");
        Require(ResolveEmbeddedMaterialIdentities(restored._materials, saved._embedded_materials, true, error) &&
                    restored._materials[0]._local_id == "source:40",
                "old artifact reconciles with persistent manifest");

        mesh->GetMutableCacheMaterials() = fresh;
        const String new_uri = "project://新持久材质.alasset";
        AssetRecord new_asset = asset;
        new_asset._guid = Guid("91234567-89ab-cdef-0123-456789abcdef");
        new_asset._uri = new_uri;
        save._record = &new_asset;
        save._system_path = resources.GetResSysPath(new_uri);
        resources.Authoring().SetImportSetting(new_uri, save_setting);
        Require(Test::WriteFixtureDocument(save._system_path, handler.Save(save)), "save new persistent local GUID");
        const Path new_document(save._system_path);
        std::ifstream initial_document(new_document, std::ios::binary);
        const String first_bytes((std::istreambuf_iterator<char>(initial_document)), std::istreambuf_iterator<char>());
        initial_document.close();
        mesh->GetMutableCacheMaterials() = {original};
        Require(ResolveEmbeddedMaterialIdentitiesForDocument(*mesh, new_document, error) &&
                    mesh->GetCacheMaterials()[0]._local_id == fresh[0]._local_id,
                "authoring reimport reconciles the persisted local identity before serialization");
        Require(Test::WriteFixtureDocument(save._system_path, handler.Save(save)) &&
                    mesh->GetCacheMaterials()[0]._local_id == fresh[0]._local_id,
                "pure handler serialization preserves the prepared snapshot identity");
        std::ifstream repeated_document(new_document, std::ios::binary);
        Require(String(std::istreambuf_iterator<char>(repeated_document), {}) == first_bytes,
                "persistent manifest save is byte-identical after reimport");
        repeated_document.close();

        Build::BuildGraphResult graph;
        graph._success = true;
        graph._profile._platform = "windows";
        graph._profile._configuration = "Development";
        auto &node = graph._nodes.emplace_back();
        node._guid = new_asset._guid;
        node._type = "Ailu::Render::Mesh";
        node._logical_path = ToWChar(new_uri);
        node._build_inputs.emplace_back(L"源材质_😀.fbx");
        Build::CookRequest cook;
        cook._project_asset_root = ProjectManager::Get().CurrentProject().AssetDirectory();
        cook._engine_asset_root = AssetSystem::EngineResRootPath();
        cook._intermediate_root = (output / L"CookIdentity").wstring();
        cook._platform = "windows";
        cook._configuration = "Development";
        const auto cold = Build::CookPipeline::Execute(graph, cook);
        Require(cold._success && cold._records.size() == 1u && cold._records[0]._is_cooked,
                "cook real FBX with persisted material manifest");
        const auto warm = Build::CookPipeline::Execute(graph, cook);
        Require(warm._success && warm._records[0]._cache_hit, "persistent FBX warm cook hit");
        cook._force_rebuild = true;
        const auto forced = Build::CookPipeline::Execute(graph, cook);
        Require(forced._success && forced._records[0]._payload_hash == cold._records[0]._payload_hash,
                "forced native cook preserves persistent material payload bytes");
        std::ifstream cooked_file(Path(forced._records[0]._payload_path), std::ios::binary);
        Vector<u8> cooked_bytes((std::istreambuf_iterator<char>(cooked_file)), std::istreambuf_iterator<char>());
        Require(DeserializeMeshArtifact(cooked_bytes, forced._records[0]._artifact_key, restored) &&
                    restored._materials[0]._local_id == fresh[0]._local_id &&
                    forced._records[0]._artifact_key._importer_version == kMeshImporterVersion,
                "cooked runtime payload resolves document local GUID");
        auto conflicting = original;
        conflicting._source_id += 100u;
        mesh->GetMutableCacheMaterials() = {original, conflicting};
        Require(!ResolveEmbeddedMaterialIdentitiesForDocument(*mesh, new_document, error) && !error.empty(),
                "ambiguous reimport refuses authoring preparation before disk save");
        std::ifstream unchanged_document(new_document, std::ios::binary);
        Require(String(std::istreambuf_iterator<char>(unchanged_document), {}) == first_bytes,
                "failed reimport leaves saved manifest unchanged");
        Require(mesh->GetCacheMaterials()[0]._local_id.empty() && mesh->GetCacheMaterials()[1]._local_id.empty(),
                "failed save does not partially assign runtime identities");

        const Path ascii = output / L"source-records-ascii.fbx";
        std::ofstream ascii_file(ascii);
        ascii_file << "; FBX 7.4.0\nObjects: {\nMaterial: 101, \"Material::First\", \"\" {}\n"
                      "Material: 202, \"Material::Second\", \"\" {}\n}\n";
        ascii_file.close();
        Map<String, u64> ids;
        Require(ReadFbxMaterialSourceIds(ascii, ids, error) && ids.at("First") == 101u && ids.at("Second") == 202u,
                "ASCII FBX source Material UIDs");
        std::ofstream duplicate_file(ascii, std::ios::trunc);
        duplicate_file << "Objects: { Material: 101, \"Material::Same\", \"\" {} "
                          "Material: 202, \"Material::Same\", \"\" {} }";
        duplicate_file.close();
        Require(!ReadFbxMaterialSourceIds(ascii, ids, error) && ids.empty(), "duplicate source names fail explicitly");
        std::ofstream truncated_file(ascii, std::ios::trunc);
        truncated_file << "Objects: { Material: 1, \"Material::unterminated";
        truncated_file.close();
        Require(!ReadFbxMaterialSourceIds(ascii, ids, error), "truncated source identity records reject safely");

        String binary("Kaydara FBX Binary  \0\x1a\0", 23u);
        const auto append = [&binary](const auto value)
        { binary.append(reinterpret_cast<const char *>(&value), sizeof(value)); };
        append(u32(7500u));
        const size_t root_header = binary.size();
        binary.append(25u, '\0');
        binary += "Objects";
        binary[root_header + 24u] = 7;
        const size_t material_header = binary.size();
        binary.append(25u, '\0');
        binary += "Material";
        binary[material_header + 24u] = 8;
        const size_t property_start = binary.size();
        binary += 'L'; append(u64(2882010777792ull));
        const String material_name = "Material::Large";
        binary += 'S'; append(u32(material_name.size())); binary += material_name;
        const u64 property_size = binary.size() - property_start;
        binary.append(25u, '\0');
        const u64 material_end = binary.size(), property_count = 2u;
        std::memcpy(binary.data() + material_header, &material_end, sizeof(material_end));
        std::memcpy(binary.data() + material_header + 8u, &property_count, sizeof(property_count));
        std::memcpy(binary.data() + material_header + 16u, &property_size, sizeof(property_size));
        binary.append(25u, '\0');
        const u64 root_end = binary.size();
        std::memcpy(binary.data() + root_header, &root_end, sizeof(root_end));
        const Path large_source = output / L"source-records-7500.fbx";
        std::ofstream large_file(large_source, std::ios::binary);
        large_file.write(binary.data(), static_cast<std::streamsize>(binary.size()));
        large_file.close();
        Require(ReadFbxMaterialSourceIds(large_source, ids, error) && ids.at("Large") == 2882010777792ull,
                "FBX 7500 uses 64-bit record offsets and material UIDs");
    }
}

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    Path source_root, output;
    if (!PathUtils::TryPathFromUtf8(argv[1], source_root) || !PathUtils::TryPathFromUtf8(argv[2], output) ||
        !source_root.is_absolute() || !output.is_absolute() || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    std::filesystem::current_path(output);
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com_result)) return 2;
    LogMgr::Init();
    LogMgr::Get().AddAppender(new FileAppender);
    ProjectManager::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    int result = 0;
    try
    {
        Require(ProjectManager::Get().CreateProject(output.wstring(), "导入工程_日本_😀"), "create project");
        AssetSystemInitConfig resource_config;
        resource_config._engine_root = source_root / L"Engine/Res";
        resource_config._editor_root = source_root / L"Editor/Res";
        resource_config._project_root = ProjectManager::Get().CurrentProject().RootDirectory();
        resource_config._project_asset_root = ProjectManager::Get().CurrentProject().AssetDirectory();
        resource_config._project_library_root = ProjectManager::Get().CurrentProject().LibraryDirectory();
        resource_config._project_database_path = resource_config._project_library_root / "AssetDatabase.json";
        resource_config._cache_root = resource_config._project_library_root;
        resource_config._mount_project = true;
        resource_config._cpu_only = true;
        resource_config._validate_builtin_roots = false;
        AssetSystem resources;
        Require(resources.Initialize(resource_config) == 0, "load all asset databases without GPU");
        std::ofstream inventory(output / L"inventory.tsv", std::ios::binary);
        inventory << "guid\turi\ttype\tnative_path\n";
        for (const AssetRecord &record : resources.Database().Query())
        {
            if (record._sub_asset)
            {
                continue;
            }
            Path native;
            const auto same_record = resources.Database().Find(StringView(record._uri));
            Require(same_record && same_record->_guid == record._guid, "every URI resolves the same metadata identity");
            Require(resources.TryResolveAssetUri(record._uri, native), "every URI resolves native path");
            String native_utf8;
            Require(PathUtils::TryPathToUtf8(native, native_utf8), "inventory native path encoding");
            inventory << record._guid.ToString() << '\t' << record._uri << '\t' << record._type->Name()
                      << '\t' << native_utf8 << '\n';
        }
        inventory.close();
        DerivedDataCache cache((output / L"缓存_日本_😀").wstring());
        std::ofstream report(output / L"imports.tsv", std::ios::binary);
        report << "kind\tsource_hash\tkey_hash\tartifact_bytes\tcold_warm_equal\n";

        const Path texture_source = source_root / L"Engine/Res/Textures/rgba-noise-medium.png";
        const Path texture_unicode = output / L"纹理_日本_😀.png";
        std::filesystem::copy_file(texture_source, texture_unicode);
        TextureImportSetting texture_setting;
        texture_setting._compression = ETextureCompression::kNone;
        TextureImporter texture_importer;
        const auto texture_key = MakeKey(texture_source, HashTextureImportSetting(texture_setting), true);
        Require(texture_key == MakeKey(texture_unicode, HashTextureImportSetting(texture_setting), true),
                "Unicode texture path preserves production artifact key");
        Vector<u8> texture_bytes;
        for (const Path &path : {texture_source, texture_unicode, texture_unicode})
        {
            TextureArtifact artifact;
            Require(texture_importer.Import(path.wstring(), texture_setting, artifact), "real PNG import");
            Vector<u8> bytes;
            Require(SerializeTextureArtifact(artifact, texture_key, bytes), "serialize imported texture");
            if (texture_bytes.empty()) texture_bytes = bytes;
            else Require(texture_bytes == bytes, "original and repeated Unicode texture artifacts identical");
        }
        CheckCache(cache, Guid("71234567-89ab-cdef-0123-456789abcdef"), texture_key, texture_bytes, true);
        report << "texture\t" << texture_key._source_hash << '\t' << texture_key.Hash() << '\t'
               << texture_bytes.size() << "\ttrue\n";

        const Path model_source = output / L"model-ascii.fbx";
        MeshImportSetting mesh_only_setting;
        mesh_only_setting._is_combine_mesh = true;
        FbxParser mesh_only_parser;
        mesh_only_parser.Parser((source_root / L"Engine/Res/breakfast_room/living_room.fbx").wstring(), mesh_only_setting);
        List<Ref<Render::Mesh>> mesh_only_results;
        mesh_only_parser.GetMeshes(mesh_only_results);
        Require(mesh_only_results.size() == 1 && !mesh_only_results.front()->GetCacheMaterials().empty(),
                "mesh-only FBX import preserves geometry and material slots");
        std::filesystem::copy_file(source_root / L"Engine/Res/WaterTest/Grass_Wildgrass08.FBX", model_source);
        const Path model_unicode = output / L"模型_日本_😀.fbx";
        std::filesystem::copy_file(model_source, model_unicode);
        MeshImportSetting mesh_setting;
        mesh_setting._import_flag = MeshImportSetting::kImportFlagMesh | MeshImportSetting::kImportFlagMaterial;
        mesh_setting._is_combine_mesh = true;
        const auto mesh_key = MakeKey(model_source, HashMeshImportSetting(mesh_setting), false);
        Require(mesh_key == MakeKey(model_unicode, HashMeshImportSetting(mesh_setting), false),
                "Unicode FBX path preserves production artifact key");
        Vector<u8> mesh_bytes;
        Vector<String> material_ids;
        Ref<Render::Mesh> identity_mesh;
        bool material_ids_equal = true;
        bool mesh_bytes_equal = true;
        u32 import_index = 0u;
        std::ofstream material_report(output / L"material-imports.tsv", std::ios::binary);
        material_report << "import_index\tlocal_id\n";
        for (const Path &path : {model_source, model_unicode, model_unicode})
        {
            FbxParser parser;
            parser.Parser(path.wstring(), mesh_setting);
            List<Ref<Render::Mesh>> meshes;
            parser.GetMeshes(meshes);
            Require(meshes.size() == 1, "real FBX import yields one combined mesh");
            auto &mesh = *meshes.front();
            identity_mesh = meshes.front();
            mesh.BuildDerivedData();
            MeshArtifact artifact;
            Vector<u8> bytes;
            Require(BuildMeshArtifact(mesh, artifact) && SerializeMeshArtifact(artifact, mesh_key, bytes),
                    "serialize imported FBX geometry and materials");
            Vector<String> ids;
            for (const auto &material : mesh.GetCacheMaterials())
                ids.emplace_back(Render::GetImportedMaterialLocalId(material));
            Require(!ids.empty(), "FBX fixture contains material subassets");
            for (const auto &id : ids)
                material_report << import_index << '\t' << id << '\n';
            const Path imported_path = output / ToWChar(std::format("mesh-{}.artifact", import_index));
            std::ofstream imported_bytes(imported_path, std::ios::binary);
            imported_bytes.write(reinterpret_cast<const char *>(bytes.data()),
                                 static_cast<std::streamsize>(bytes.size()));
            ++import_index;
            if (mesh_bytes.empty()) { mesh_bytes = bytes; material_ids = ids; }
            else
            {
                material_ids_equal = material_ids_equal && material_ids == ids;
                mesh_bytes_equal = mesh_bytes_equal && mesh_bytes == bytes;
            }
        }
        CheckCache(cache, Guid("81234567-89ab-cdef-0123-456789abcdef"), mesh_key, mesh_bytes, false);
        std::ofstream subassets(output / L"subassets.tsv", std::ios::binary);
        subassets << "owner_guid\tlocal_id\n";
        for (const auto &local_id : material_ids)
            subassets << "81234567-89ab-cdef-0123-456789abcdef\t" << local_id << '\n';
        Require(subassets.good(), "write subasset identity report");
        report << "mesh\t" << mesh_key._source_hash << '\t' << mesh_key.Hash() << '\t'
               << mesh_bytes.size() << "\ttrue\n";
        Require(report.good(), "write import report");
        Require(material_ids_equal, "repeated FBX material local IDs");
        Require(mesh_bytes_equal, "repeated FBX geometry and material artifacts");
        CheckPersistentIdentities(resources, identity_mesh, model_unicode, output);
        resources.BeginShutdown();
        resources.Drain();
        resources.ReleaseRuntimeResources();
        std::cout << "AssetImportEncodingSmoke PASS\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    ProjectManager::Shutdown();
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    CoUninitialize();
    return result;
}
