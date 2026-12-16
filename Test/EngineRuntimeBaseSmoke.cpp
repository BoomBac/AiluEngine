#include "Framework/Common/LogAppender.h"
#include "Assets/AssetReferences.h"
#include "Objects/Type.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineRuntime.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "UI/UIFramework.h"
#include "Render/Shader.h"
#include "Render/RenderDefaults.h"
#include "Render/Font.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/Texture.h"
#include "Render/Material.h"
#include "Render/FrameAllocator.h"
#include "Framework/Common/CpuPayload.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/GraphicsContext.h"
#include "Assets/Documents/MaterialDocuments.h"
#include "Assets/Documents/TextureDocuments.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Objects/JsonArchive.h"
#include <functional>
#include <thread>
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/prettywriter.h>

#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace
{
    void CheckAssetLoadGpu(const Ailu::Path &run_root)
    {
        using namespace Ailu;
        using namespace Ailu::Render;
        namespace fs = std::filesystem;
        const auto require = [](bool condition, const char *message)
        {
            if (!condition)
            {
                throw std::runtime_error(message);
            }
        };
        auto &resources = AssetSystem::Get();
        const auto asset_diagnostic = [&](const Guid &guid)
        {
            const auto snapshot = resources.GetAssetDiagnostics(false);
            const auto found = std::find_if(snapshot._assets.begin(), snapshot._assets.end(), [&](const AssetDiagnosticEntry &entry)
            {
                return entry._guid == guid;
            });
            require(found != snapshot._assets.end(), "GPU metrics oracle finds its registered asset in the metadata-only diagnostic snapshot");
            return *found;
        };
        require(g_engine_config._enable_d3d12_debug_layer && !g_engine_config._enable_pix && !g_engine_config._enable_rdc,
                "GPU oracle uses the native debug layer and neither external capture backend");
        AssetSystemProjectMountConfig mount;
        mount._project_root = run_root / "asset-project";
        mount._project_asset_root = mount._project_root / "Assets";
        mount._project_library_root = mount._project_root / "Library";
        mount._project_database_path = mount._project_library_root / "AssetDatabase.json";
        mount._cache_root = mount._project_library_root;
        fs::create_directories(mount._project_asset_root);
        fs::create_directories(mount._project_library_root);
        std::ofstream(mount._project_database_path, std::ios::binary) << "{\"assets\":[]}";
        require(resources.MountProject(mount) == 0, "GPU oracle mounts only its fresh F-drive fixture");
        const auto read_document = [&](const String &uri, auto &document)
        {
            const Path path = AssetSystem::GetResSysPath(uri);
            JsonArchive archive;
            archive.Load(path);
            require(archive.IsLoaded(), "GPU oracle reads current Engine fixture document");
            archive >> document;
            Path source = PathUtils::FromUtf8(document._file);
            if (document._file.find("://") != String::npos)
            {
                source = AssetSystem::GetResSysPath(document._file);
            }
            else if (!source.is_absolute())
            {
                source = path.parent_path() / source;
            }
            const Path copied_source = mount._project_asset_root / ("source-" + PathUtils::ToUtf8(source.filename()));
            fs::copy_file(source, copied_source);
            document._file = PathUtils::ToUtf8(copied_source.filename());
            document._header._guid = Guid::Generate().ToString();
        };
        const auto save_document = [&](const String &uri, auto &document, const Type *type)
        {
            JsonArchive archive;
            for (const auto &property : document.GetType()->GetProperties())
            {
                property.Serialize(&document, archive);
            }
            require(archive.Save(AssetSystem::GetResSysPath(uri)), "GPU oracle saves only copied fixture documents with fresh GUIDs");
            const auto registered = resources.Authoring().RegisterDocument(uri, type);
            require(registered._success, "GPU oracle metadata registers without runtime payloads");
            return registered._guid;
        };
        Texture2DAssetDocument texture_document;
        read_document("engine://Textures/blue_noise.alasset", texture_document);
        const auto texture_guid = save_document("project://texture.alasset", texture_document, Texture2D::StaticType());
        MeshAssetDocument mesh_document;
        read_document("engine://Meshs/src_res/cube.alasset", mesh_document);
        const auto mesh_guid = save_document("project://mesh.alasset", mesh_document, Mesh::StaticType());
        require(!resources.GetHandle<Object>(texture_guid).ResolveMutableSnapshot() && !resources.GetHandle<Object>(mesh_guid).ResolveMutableSnapshot(), "GPU fixture starts with two genuinely unloaded assets");
        const auto before = resources.LoadDiagnostics();
        auto texture = resources.LoadSnapshot<Texture2D>(texture_guid);
        // The first assertions precede every test-side Flush, Apply, fence wait or material/buffer capture.
        require(texture && texture->IsReady() && static_cast<bool>(texture->NativeResource()) && texture->Width() > 0u && texture->Height() > 0u &&
                    texture->CreationFence() != ~u64(0) && texture->UploadRevision() > 0u,
                "first Texture Load returns a completed native upload ready for immediate consumption");
        auto mesh = resources.LoadSnapshot<Mesh>(mesh_guid);
        require(mesh && mesh->GetVertexCount() > 0u && mesh->GetTriangleCount() > 0u && mesh->SubmeshCount() > 0u && mesh->GetVertexBuffer() &&
                    mesh->GetVertexBuffer()->IsReady() && static_cast<bool>(mesh->GetVertexBuffer()->NativeResource()) &&
                    mesh->GetVertexBuffer()->UploadRevision() > 0u && mesh->GetVertexBuffer()->CreationFence() != ~u64(0),
                "first Mesh Load returns actual geometry and native usable vertex backing");
        for (u16 submesh = 0u; submesh < mesh->SubmeshCount(); ++submesh)
        {
            const auto &indices = mesh->GetIndexBuffer(submesh);
            require(indices && indices->IsReady() && static_cast<bool>(indices->NativeResource()) && indices->GetCount() > 0u &&
                        indices->UploadRevision() > 0u && indices->CreationFence() != ~u64(0),
                    "first Mesh Load returns usable native index backing for every submesh");
        }
        const auto cold = resources.LoadDiagnostics();
        const auto cold_texture_metrics = asset_diagnostic(texture_guid);
        const auto cold_mesh_metrics = asset_diagnostic(mesh_guid);
        require(cold_texture_metrics._last_load_reason == EAssetUpdateReason::kInitialLoad && cold_texture_metrics._last_load_duration_ms &&
                    cold_texture_metrics._artifact_hit_count == 0u && cold_texture_metrics._artifact_miss_count == 1u &&
                    cold_mesh_metrics._last_load_reason == EAssetUpdateReason::kInitialLoad && cold_mesh_metrics._last_load_duration_ms &&
                    cold_mesh_metrics._artifact_hit_count == 0u && cold_mesh_metrics._artifact_miss_count == 1u,
                "real first-use Texture TGA and Mesh FBX record one DDC miss apiece in their canonical owner rows");
        const auto owner_thread = static_cast<u64>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
        require(cold._native_decode_prepares - before._native_decode_prepares >= 2u && cold._worker_payload_bytes > before._worker_payload_bytes &&
                    cold._texture_worker_prepares > before._texture_worker_prepares && cold._mesh_worker_prepares > before._mesh_worker_prepares &&
                    cold._last_worker_thread_id != 0u && cold._last_worker_thread_id != owner_thread,
                "fresh Texture and Mesh perform real native decode with owned CPU bytes on background workers");
        const auto blit_shader = resources.GetHandle<Shader>(String("engine://Shaders/hlsl/blit.alasset")).ResolveMutableSnapshot();
        require(blit_shader != nullptr, "normal draw-state oracle uses the actual loaded builtin blit Shader");
        Material material(blit_shader.get(), "M3 first-use texture");
        material.SetTexture("_BlitSourceTex", texture.get());
        FrameAllocator allocator;
        const auto draw = material.CaptureDrawState(0u, 0u, GraphicsContext::Get().GetFrameCount(), allocator, Shader::CaptureGlobalResourceSnapshot());
        bool contains_texture = false;
        for (u16 index = 0u; index < draw._bindings._entry_count; ++index)
        {
            contains_texture |= draw._bindings._entries[index]._resource == texture->Handle();
        }
        require(draw._is_ready && contains_texture, "normal Material draw state immediately binds the newly loaded usable Texture");
        const auto old_texture = texture;
        const auto old_mesh = mesh;
        const auto texture_revision = resources.GetHandle<Texture2D>(texture_guid).GetRevision();
        const auto mesh_revision = resources.GetHandle<Mesh>(mesh_guid).GetRevision();
        require(resources.ReloadAsset(texture_guid) && resources.ReloadAsset(mesh_guid), "warm same-GUID reloads use the unified load pipeline");
        texture = resources.GetHandle<Texture2D>(texture_guid).ResolveMutableSnapshot();
        mesh = resources.GetHandle<Mesh>(mesh_guid).ResolveMutableSnapshot();
        const auto warm = resources.LoadDiagnostics();
        require(texture && mesh && texture != old_texture && mesh != old_mesh && texture->IsReady() && mesh->GetVertexBuffer()->IsReady() &&
                    resources.GetHandle<Texture2D>(texture_guid).GetRevision() == texture_revision + 1u &&
                    resources.GetHandle<Mesh>(mesh_guid).GetRevision() == mesh_revision + 1u && old_texture->IsReady() && old_mesh->GetVertexBuffer()->IsReady(),
                "artifact reload publishes one new usable revision while retained old native snapshots remain alive");
        require(warm._artifact_hydration_prepares - cold._artifact_hydration_prepares >= 2u && warm._worker_payload_bytes > cold._worker_payload_bytes,
                "warm Texture and Mesh hydrate real cached artifacts into owned worker CPU payloads");
        const auto warm_texture_metrics = asset_diagnostic(texture_guid);
        const auto warm_mesh_metrics = asset_diagnostic(mesh_guid);
        require(warm_texture_metrics._artifact_hit_count == 1u && warm_texture_metrics._artifact_miss_count == 1u &&
                    warm_mesh_metrics._artifact_hit_count == 1u && warm_mesh_metrics._artifact_miss_count == 1u,
                "warm same-GUID Texture and FBX Mesh reloads report one validated Asset DDC hit each");
        const u64 warm_texture_revision = resources.GetHandle<Texture2D>(texture_guid).GetRevision();
        const u64 warm_mesh_revision = resources.GetHandle<Mesh>(mesh_guid).GetRevision();
        const bool texture_reimported = resources.Authoring().Reimport(texture_guid);
        const bool mesh_reimported = resources.Authoring().Reimport(mesh_guid);
        const auto reimported_texture = resources.GetHandle<Texture2D>(texture_guid).ResolveMutableSnapshot();
        const auto reimported_mesh = resources.GetHandle<Mesh>(mesh_guid).ResolveMutableSnapshot();
        require(texture_reimported && mesh_reimported && reimported_texture && reimported_mesh && reimported_texture->IsReady() &&
                    reimported_mesh->GetVertexBuffer() && reimported_mesh->GetVertexBuffer()->IsReady() &&
                    resources.GetHandle<Texture2D>(texture_guid).GetRevision() == warm_texture_revision + 1u &&
                    resources.GetHandle<Mesh>(mesh_guid).GetRevision() == warm_mesh_revision + 1u,
                "AssetEditor force reimport publishes new same-GUID Texture and Mesh versions through the unified pipeline");
        const auto reimported_texture_metrics = asset_diagnostic(texture_guid);
        const auto reimported_mesh_metrics = asset_diagnostic(mesh_guid);
        require(reimported_texture_metrics._last_load_reason == EAssetUpdateReason::kManualReimport &&
                    reimported_texture_metrics._artifact_hit_count == 1u && reimported_texture_metrics._artifact_miss_count == 1u &&
                    reimported_mesh_metrics._last_load_reason == EAssetUpdateReason::kManualReimport &&
                    reimported_mesh_metrics._artifact_hit_count == 1u && reimported_mesh_metrics._artifact_miss_count == 1u,
                "forced AssetEditor reimport reports its reason and duration without inventing DDC lookups");
        const Guid absent_shader = Guid::Generate(), absent_texture = Guid::Generate();
        MaterialAssetDocument unbound_document;
        unbound_document._header._guid = Guid::Generate().ToString();
        unbound_document._header._asset_type = Material::StaticType()->FullName();
        unbound_document._header._asset_name = "Unbound fallback";
        unbound_document._shader_guid = absent_shader.ToString();
        AssetTextureBinding absent_binding;
        absent_binding._name = "_MainTex";
        absent_binding._texture_guid = absent_texture.ToString();
        unbound_document._texture_properties.push_back(absent_binding);
        const auto unbound_guid = save_document("project://unbound.alasset", unbound_document, Material::StaticType());
        const auto unbound = resources.LoadSnapshot<Material>(unbound_guid);
        require(unbound && !unbound->GetShader() && unbound->ShaderGuid() == absent_shader && unbound->TextureGuid("_MainTex") == absent_texture,
                "missing Material Shader and Texture keep the existing unbound payload and exact authored GUIDs");
        const auto unbound_dependencies = resources.GetAssetDependencies(unbound_guid);
        const auto has_dependency = [&](const Guid &guid)
        {
            return std::any_of(unbound_dependencies._dependencies.begin(), unbound_dependencies._dependencies.end(),
                [&](const auto &edge) { return edge._guid == guid && edge._type == EAssetDependencyType::kRuntime; });
        };
        require(unbound_dependencies._state == EAssetDependencyState::kComplete && has_dependency(absent_shader) && has_dependency(absent_texture) &&
                    !resources.GetAssetRegistry().FindHandle(absent_shader).IsValid() && !resources.GetAssetRegistry().FindHandle(absent_texture).IsValid(),
                "unbound Material retains unresolved dependency metadata without inventing native Shader or Texture slots");
        texture_document._header._guid = Guid::Generate().ToString();
        texture_document._file = "missing-embedded-source.jpg";
        const auto pending_texture = save_document("project://embedded-pending.alasset", texture_document, Texture2D::StaticType());
        require(!resources.GetHandle<Texture2D>(pending_texture).ResolveMutableSnapshot(), "embedded fallback fixture registers a real Texture document without materializing its payload");
        const auto owner_record = resources.Database().Find(mesh_guid);
        require(owner_record && !owner_record->_sub_asset, "embedded fallback uses the real top-level Mesh owner metadata");
        auto candidate_mesh = MakeRef<Mesh>("Embedded pending Texture fixture");
        Mesh::ImportedMaterialInfo imported(0u, "Pending texture");
        imported._source_id = 456u;
        imported._local_id = "source:456";
        imported._textures[0] = "project://embedded-pending.alasset";
        candidate_mesh->AddCacheMaterial(std::move(imported));
        const auto embedded_before = resources.LoadDiagnostics();
        const auto embedded = resources.BuildEmbeddedMaterialCandidates(*owner_record, candidate_mesh, {}, {}, true);
        const auto embedded_material = embedded.size() == 1u ? std::dynamic_pointer_cast<Material>(embedded.front()._object) : nullptr;
        const auto standard_shader = Shader::s_p_defered_standart_lit.lock();
        require(embedded_material && standard_shader && embedded_material->GetShader() == standard_shader.get() &&
                    std::any_of(embedded.front()._dependencies.begin(), embedded.front()._dependencies.end(), [&](const auto &edge)
                    { return edge._guid == pending_texture && edge._type == EAssetDependencyType::kRuntime; }),
                "actual embedded candidate construction retains standard Material and unresolved registered Texture dependency");
        const auto pending_state = resources.GetHandle<Texture2D>(pending_texture).ReadState();
        require(!resources.GetHandle<Texture2D>(pending_texture).ResolveMutableSnapshot() && pending_state._state == EAssetLoadState::kUnloaded && pending_state._revision == 0u &&
                    resources.LoadDiagnostics()._prepare_count == embedded_before._prepare_count,
                "embedded null-Texture fallback does not manufacture a current Texture or recursively schedule loading");
        const auto authoring_before = resources.LoadDiagnostics();
        const auto authoring_candidates = resources.BuildEmbeddedMaterialCandidates(*owner_record, candidate_mesh);
        const auto authoring_material = authoring_candidates.size() == 1u ? std::dynamic_pointer_cast<Material>(authoring_candidates.front()._object) : nullptr;
        const auto attempted_state = resources.GetHandle<Texture2D>(pending_texture).ReadState();
        require(authoring_material && authoring_material->GetShader() == standard_shader.get() &&
                    std::any_of(authoring_candidates.front()._dependencies.begin(), authoring_candidates.front()._dependencies.end(), [&](const auto &edge)
                    { return edge._guid == pending_texture && edge._type == EAssetDependencyType::kRuntime; }) &&
                    resources.LoadDiagnostics()._prepare_count > authoring_before._prepare_count && !resources.GetHandle<Texture2D>(pending_texture).ResolveMutableSnapshot() &&
                    attempted_state._state == EAssetLoadState::kFailed && !attempted_state._last_error.empty(),
                "normal authoring really attempts unified Texture loading, then preserves standard Material and edge after the expected missing-source failure");
        std::ofstream report(run_root / "asset-load-gpu.json", std::ios::binary);
        report << "{\"passed\":true,\"first_load_native_usable\":true,\"material_draw_ready\":true,\"native_decode_prepares\":"
               << cold._native_decode_prepares - before._native_decode_prepares << ",\"artifact_hydration_prepares\":"
               << warm._artifact_hydration_prepares - cold._artifact_hydration_prepares << ",\"worker_payload_bytes\":"
               << warm._worker_payload_bytes - before._worker_payload_bytes << ",\"worker_thread_id\":" << warm._last_worker_thread_id
               << ",\"owner_thread_id\":" << owner_thread << ",\"texture_revision\":" << texture_revision + 1u
               << ",\"mesh_revision\":" << mesh_revision + 1u << ",\"native_debug_layer\":true,\"pix\":false,\"renderdoc\":false,\"unbound_material_guid_preserved\":true,\"embedded_pending_texture_fallback\":true,\"authoring_embedded_texture_attempt\":true,\"expected_missing_texture_failure\":true"
               << ",\"multithread_rendering\":" << (g_engine_config.isMultiThreadRender ? "true" : "false")
               << ",\"graphics_jobs\":" << (g_engine_config.enable_graphics_job ? "true" : "false")
               << ",\"async_pso_compilation\":" << (g_engine_config._enable_async_pso_compilation ? "true" : "false") << "}";
        require(report.good(), "GPU oracle persists its scoped native result");
        std::cout << "ASSET_LOAD_GPU native_decode=" << cold._native_decode_prepares - before._native_decode_prepares
                  << " artifact_hydration=" << warm._artifact_hydration_prepares - cold._artifact_hydration_prepares
                  << " worker_payload_bytes=" << warm._worker_payload_bytes - before._worker_payload_bytes << " first_native_usable=1 material_draw_ready=1\n";
        resources.UnmountProject(run_root / "Cache");
    }

    #include "AssetResidencyGpu.inl"

    bool IsJobSystemUnavailable()
    {
        try
        {
            static_cast<void>(Ailu::JobSystem::Get());
        }
        catch (const std::logic_error &)
        {
            return true;
        }
        catch (...)
        {
        }
        return false;
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;

    const std::string_view failure_argument = argc > 1 ? std::string_view(argv[1]) : std::string_view{};
    const std::string_view failure_stage = failure_argument == "--fail-after-gpu" ? "after_gpu_runtime" :
                                           failure_argument == "--fail-after-database" ? "after_asset_database" :
                                           failure_argument == "--fail-after-handlers" ? "after_handlers" :
                                           failure_argument == "--fail-after-cpu-metadata" ? "after_cpu_metadata" :
                                                                                           std::string_view{};
    const bool failure_mode = !failure_stage.empty();
    const bool missing_engine_mode = argc > 1 && std::string_view(argv[1]) == "--fail-missing-engine";
    const bool bad_cache_mode = argc > 1 && std::string_view(argv[1]) == "--fail-cache";
    const bool missing_font_mode = argc > 1 && std::string_view(argv[1]) == "--fail-missing-font";
    const bool job_lifecycle_mode = argc > 1 && std::string_view(argv[1]) == "--job-lifecycle";
    const bool asset_load_gpu_mode = argc > 1 && std::string_view(argv[1]) == "--asset-load-gpu";
    const bool asset_residency_gpu_mode = argc > 1 && std::string_view(argv[1]) == "--asset-residency-gpu";
    namespace fs = std::filesystem;
    const auto run_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path run_parent = argc > 2 && (job_lifecycle_mode || asset_load_gpu_mode || asset_residency_gpu_mode || failure_argument == "--artifact-root") ? fs::path(argv[2]) :
        fs::path(L"F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke");
    if ((asset_load_gpu_mode || asset_residency_gpu_mode) && (argc != 3 || !fs::absolute(run_parent).lexically_normal().generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/")))
    {
        std::cerr << "usage: EngineRuntimeBaseSmoke --asset-load-gpu <F:/AiluEngine/TestArtifacts/task-root>\n";
        return 2;
    }
    const fs::path run_root = run_parent / ("run-" + std::to_string(run_id));
    fs::create_directories(run_root);
    fs::current_path(run_root);
    Application::SetAppCachePath((run_root / L"Cache").wstring());
    if (asset_load_gpu_mode || asset_residency_gpu_mode)
    {
        const fs::path source_config = fs::path(Application::GetAiluRoot()) / "Editor/EngineConfig.json";
        std::ifstream input(source_config, std::ios::binary);
        const String text(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>{});
        rapidjson::Document config;
        config.Parse(text.data(), text.size());
        if (!input || config.HasParseError() || !config.IsObject() || !config.HasMember("_enable_d3d12_debug_layer") ||
            !config.HasMember("_enable_pix") || !config.HasMember("_enable_rdc"))
        {
            std::cerr << "FAIL GPU validation could not clone current Engine configuration\n";
            return 2;
        }
        // Keep normal rendering/jobs/reload settings; only select the native validation backend in this isolated copy.
        config["_enable_d3d12_debug_layer"].SetBool(true);
        config["_enable_pix"].SetBool(false);
        config["_enable_rdc"].SetBool(false);
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        config.Accept(writer);
        const fs::path isolated_config = run_root / "EngineConfig.json";
        std::ofstream output(isolated_config, std::ios::binary);
        output.write(buffer.GetString(), buffer.GetSize());
        output.close();
        if (!output)
        {
            std::cerr << "FAIL GPU validation configuration could not be written to its F-drive run directory\n";
            return 2;
        }
        Application::SetEngineConfigPath(isolated_config.wstring());
    }
    LogMgr::Init();
    LogMgr::Get().AddAppender(new FileAppender);

    ApplicationInitContext context;
    context._require_project = false;
    context._graphics_mode = EApplicationGraphicsMode::kOffscreen;
    ApplicationDesc desc;
    desc._window_width = 320u;
    desc._window_height = 200u;
    desc._gameview_width = 320u;
    desc._gameview_height = 200u;
    int failures = 0;

    if (missing_engine_mode)
    {
        context._graphics_mode = EApplicationGraphicsMode::kNone;
        context._runtime_engine_root = (run_root / L"MissingEngine").wstring();
        Application app;
        if (app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL missing Engine resource root was accepted\n";
            ++failures;
        }
        app.Finalize();
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL missing-root failure retained an Application singleton\n";
            ++failures;
        }
        LogMgr::Shutdown();
        std::cout << "Application missing Engine root smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (bad_cache_mode)
    {
        const fs::path cache_blocker = run_root / L"CacheBlocker";
        std::ofstream blocker(cache_blocker, std::ios::binary);
        blocker << "not a directory";
        blocker.close();
        Application::SetAppCachePath(cache_blocker.wstring());
        Application app;
        if (app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL unavailable DDC cache root was accepted\n";
            ++failures;
        }
        app.Finalize();
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL cache-root failure retained an Application singleton\n";
            ++failures;
        }

        ApplicationInitContext retry_context = context;
        retry_context._graphics_mode = EApplicationGraphicsMode::kNone;
        Application retry_app;
        if (retry_app.Initialize(desc, retry_context) != 0)
        {
            std::cerr << "FAIL base could not retry after DDC cache-root failure\n";
            ++failures;
        }
        retry_app.Finalize();
        LogMgr::Shutdown();
        std::cout << "Application cache-root failure smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (missing_font_mode)
    {
        if (argc < 3)
        {
            std::cerr << "FAIL missing Engine root argument for missing-font smoke\n";
            LogMgr::Shutdown();
            return 2;
        }
        context._runtime_engine_root = fs::path(argv[2]).wstring();
        Application app;
        if (app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL missing built-in font atlas was accepted\n";
            ++failures;
        }
        app.Finalize();
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL missing-font failure retained an Application singleton\n";
            ++failures;
        }
        LogMgr::Shutdown();
        std::cout << "Application missing built-in font smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (failure_mode)
    {
        context._graphics_mode = failure_stage == "after_gpu_runtime" ? EApplicationGraphicsMode::kOffscreen
                                                                         : EApplicationGraphicsMode::kNone;
        _putenv_s("AILU_TEST_RESOURCE_INIT_FAILURE_STAGE", failure_stage.data());
        Application failed_app;
        if (failed_app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL injected GPU resource initialization error was ignored\n";
            ++failures;
        }
        failed_app.Finalize();
        _putenv_s("AILU_TEST_RESOURCE_INIT_FAILURE_STAGE", "");
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL failed initialization retained an Application singleton\n";
            ++failures;
        }

        ApplicationInitContext retry_context = context;
        retry_context._graphics_mode = EApplicationGraphicsMode::kNone;
        Application retry_app;
        if (retry_app.Initialize(desc, retry_context) != 0 || retry_app.GetPhysics3DRuntime() != nullptr ||
            UI::UIManager::Get() != nullptr)
        {
            std::cerr << "FAIL CPU no-project base could not retry after injected GPU resource failure\n";
            ++failures;
        }
        retry_app.Finalize();
        LogMgr::Shutdown();
        std::cout << "Application injected " << failure_stage << " smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (job_lifecycle_mode)
    {
        if (!IsJobSystemUnavailable())
        {
            std::cerr << "FAIL JobSystem unexpectedly exists before runtime initialization\n";
            LogMgr::Shutdown();
            return 1;
        }
        JobSystem::Init(2u);
        JobSystem *const initialized_job_system = &JobSystem::Get();
        JobSystem::Init(4u);
        if (initialized_job_system->GetWorkerCount() != 2u || &JobSystem::Get() != initialized_job_system)
            ++failures;
        std::promise<void> resume_job;
        auto handle = initialized_job_system->Dispatch([gate = resume_job.get_future().share(), initialized_job_system]
        {
            if (gate.wait_for(std::chrono::seconds(30)) != std::future_status::ready || &JobSystem::Get() != initialized_job_system)
                throw std::runtime_error("pending job lost its pool during Runtime handoff");
        });

        context._graphics_mode = EApplicationGraphicsMode::kNone;
        Application app;
        const auto result = app.Initialize(desc, context);
        resume_job.set_value();
        if (result != 0)
        {
            std::cerr << "FAIL CPU Application initialization in JobSystem lifecycle smoke\n";
            JobSystem::Shutdown();
            LogMgr::Shutdown();
            return 1;
        }
        if (&JobSystem::Get() != initialized_job_system || JobSystem::Get().GetWorkerCount() != 2u)
        {
            std::cerr << "FAIL EngineRuntime replaced the pre-initialized JobSystem\n";
            ++failures;
        }

        JobSystem::Get().Wait(handle);
        try { handle.Get(); }
        catch (const std::exception &error)
        {
            std::cerr << "FAIL " << error.what() << '\n';
            ++failures;
        }

        EngineRuntime competing_runtime;
        if (competing_runtime.InitializeBase(context, nullptr, desc, {}))
        {
            std::cerr << "FAIL a second runtime acquired the active JobSystem\n";
            ++failures;
        }
        JobSystem::Init(4u);
        JobSystem::Shutdown();
        if (&JobSystem::Get() != initialized_job_system || JobSystem::Get().GetWorkerCount() != 2u)
        {
            std::cerr << "FAIL static Shutdown destroyed an EngineRuntime-owned JobSystem\n";
            ++failures;
        }
        app.Finalize();
        if (!IsJobSystemUnavailable())
        {
            std::cerr << "FAIL EngineRuntime shutdown retained its JobSystem\n";
            ++failures;
        }

        Application restarted_app;
        if (restarted_app.Initialize(desc, context) != 0 || JobSystem::Get().GetWorkerCount() != 6u)
        {
            std::cerr << "FAIL cold Runtime did not start its default pool after handoff shutdown\n";
            ++failures;
        }
        restarted_app.Finalize();
        if (!IsJobSystemUnavailable())
        {
            std::cerr << "FAIL restarted Runtime retained its JobSystem after shutdown\n";
            ++failures;
        }
        LogMgr::Shutdown();
        std::cout << "JobSystem runtime lifecycle smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    Application app;
    if (app.Initialize(desc, context) != 0)
    {
        std::cerr << "FAIL no-project Application base initialization\n";
        return 1;
    }

    {
        AssetSystem &resources = AssetSystem::Get();
        Path project_path;
        const auto defaults = app.GetRenderDefaults();
        const auto font = defaults ? defaults->DefaultFont() : nullptr;
        const bool font_ready = font && !font->_pages.empty() &&
            std::all_of(font->_pages.begin(), font->_pages.end(), [](const auto &page) { return page._texture != nullptr; });
        if (!resources.HasMountedDomain(EAssetDomain::kEngine) ||
            !resources.HasMountedDomain(EAssetDomain::kEditor) ||
            resources.HasMountedDomain(EAssetDomain::kProject) ||
            AssetSystem::TryResolveAssetUri("project://Assets/Main.almap", project_path) || !project_path.empty() ||
            app.GetPhysics3DRuntime() != nullptr ||
            resources.GetHandle<Render::Shader>("engine://Shaders/hlsl/default_ui.alasset").ResolveMutableSnapshot() == nullptr ||
            !font_ready || resources.Database().Find("engine://Fonts/msdf/Open_Sans/atlas.png").has_value() ||
            Render::Texture::s_p_default_white == nullptr || UI::UIManager::Get() != nullptr)
        {
            std::cerr << "FAIL no-project base missing built-in resources or initialized project services\n";
            ++failures;
        }
    }

    if (asset_load_gpu_mode)
    {
        try
        {
            CheckAssetLoadGpu(run_root);
        }
        catch (const std::exception &error)
        {
            std::cerr << "FAIL Asset Load GPU: " << error.what() << '\n';
            ++failures;
        }
    }
    if (asset_residency_gpu_mode)
    {
        try
        {
            CheckAssetResidencyGpu(app, run_root);
        }
        catch (const std::exception &error)
        {
            std::cerr << "FAIL Asset Residency GPU: " << error.what() << '\n';
            ++failures;
        }
    }
    app.Finalize();

    LogMgr::Shutdown();

    std::cout << "Application no-project base smoke: " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
