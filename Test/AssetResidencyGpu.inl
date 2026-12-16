#include "Render/GpuResourceRegistry.h"
#include "Framework/Common/CpuPayloadContext.h"
// Included by EngineRuntimeBaseSmoke.cpp after native/runtime declarations.
    void CheckAssetResidencyGpu(Ailu::Application &app, const Ailu::Path &run_root)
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
        auto &graphics = GraphicsContext::Get();
        require(g_engine_config._enable_d3d12_debug_layer && !g_engine_config._enable_pix && !g_engine_config._enable_rdc,
                "M4 native oracle selects GBV without external capture backend");
        require(g_engine_config.isMultiThreadRender && g_engine_config.enable_graphics_job && g_engine_config._enable_async_pso_compilation,
                "M4 oracle preserves normal multithread graphics jobs and asynchronous PSO configuration");
        AssetSystemProjectMountConfig mount;
        mount._project_root = run_root / "residency-project";
        mount._project_asset_root = mount._project_root / "Assets";
        mount._project_library_root = mount._project_root / "Library";
        mount._project_database_path = mount._project_library_root / "AssetDatabase.json";
        mount._cache_root = mount._project_library_root;
        fs::create_directories(mount._project_asset_root);
        fs::create_directories(mount._project_library_root);
        std::ofstream(mount._project_database_path, std::ios::binary) << "{\"assets\":[]}";
        require(resources.MountProject(mount) == 0, "M4 oracle mounts a fresh isolated F-drive project");
        const auto clone_source = [&](const String &uri, auto &document)
        {
            const auto path = AssetSystem::GetResSysPath(uri);
            JsonArchive archive;
            archive.Load(path);
            require(archive.IsLoaded(), "read current asset fixture document");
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
            const auto target = mount._project_asset_root / ("source-" + PathUtils::ToUtf8(source.filename()));
            if (!fs::exists(target))
            {
                fs::copy_file(source, target);
            }
            document._file = PathUtils::ToUtf8(target.filename());
            document._header._guid = Guid::Generate().ToString();
        };
        const auto write_document = [&](const String &uri, auto &document)
        {
            JsonArchive archive;
            for (const auto &property : document.GetType()->GetProperties())
            {
                property.Serialize(&document, archive);
            }
            require(archive.Save(AssetSystem::GetResSysPath(uri)), "save copied M4 fixture document");
        };
        const auto register_document = [&](const String &uri, auto &document, const Type *type)
        {
            write_document(uri, document);
            const auto result = resources.Authoring().RegisterDocument(uri, type);
            require(result._success, "register M4 fixture metadata without runtime materialization");
            return result._guid;
        };
        Texture2DAssetDocument texture_document;
        clone_source("engine://Textures/blue_noise.alasset", texture_document);
        const auto texture_guid = register_document("project://texture-a.alasset", texture_document, Texture2D::StaticType());
        texture_document._header._guid = Guid::Generate().ToString();
        const auto second_texture_guid = register_document("project://texture-b.alasset", texture_document, Texture2D::StaticType());
        MeshAssetDocument mesh_document;
        clone_source("engine://Meshs/src_res/cube.alasset", mesh_document);
        const auto mesh_guid = register_document("project://mesh.alasset", mesh_document, Mesh::StaticType());
        const auto common_path = AssetSystem::GetResSysPath("engine://Shaders/hlsl/common.hlsli").generic_string();
        std::ofstream shader_source(mount._project_asset_root / "residency.hlsl", std::ios::binary);
        shader_source << "//info begin\n//pass begin::\n//name: ResidencyRaster\n//vert: VSMain\n//pixel: PSMain\n"
                      << "//Cull: Off\n//ZTest: Always\n//ZWrite: Off\n//pass end::\n//info end\n#include \"" << common_path << "\"\n"
                      << "TEXTURE2D(_BlitSourceTex)\nstruct Varyings {float4 position:SV_POSITION; float2 uv:TEXCOORD0;};\n"
                      << "Varyings VSMain(float3 position:POSITION) {Varyings o; o.position=float4(position.xy,0,1); o.uv=position.xy+0.5; return o;}\n"
                      << "float4 PSMain(Varyings i):SV_TARGET {return SAMPLE_TEXTURE2D_LOD(_BlitSourceTex,g_LinearClampSampler,i.uv,0);}\n";
        shader_source.close();
        require(shader_source.good(), "persist native fixture shader under new M4 project");
        ShaderAssetDocument shader_document;
        shader_document._header._guid = Guid::Generate().ToString();
        shader_document._header._asset_type = Shader::StaticType()->FullName();
        shader_document._header._asset_name = "M4 Residency Raster";
        shader_document._file = "residency.hlsl";
        shader_document._vs_entry = "VSMain";
        shader_document._ps_entry = "PSMain";
        const auto shader_guid = register_document("project://shader.alasset", shader_document, Shader::StaticType());
        auto shader_pin = resources.Load<Shader>(shader_guid);
        auto shader = shader_pin.Get();
        require(shader != nullptr, "M4 draw oracle loads its native raster fixture through the asset pipeline");
        MaterialAssetDocument material_document;
        material_document._header._guid = Guid::Generate().ToString();
        material_document._header._asset_type = Material::StaticType()->FullName();
        material_document._header._asset_name = "M4 pinned exact material";
        material_document._shader_guid = shader_pin.GetGuid().ToString();
        AssetTextureBinding binding;
        binding._name = "_BlitSourceTex";
        binding._texture_guid = texture_guid.ToString();
        material_document._texture_properties.push_back(binding);
        const auto material_guid = register_document("project://material.alasset", material_document, Material::StaticType());
        auto target = RenderTexture::Create(64u, 64u, "M4 Residency Output");
        graphics.FlushPendingCommands();
        const auto submit_frame = [&](const Ref<Mesh> &mesh, const Ref<Material> &material, bool capture, const String &name)
        {
            FrameResourceManager::Get().NewFrame();
            auto command = CommandBufferPool::Get("M4 " + name);
            command->SetRenderTarget(target.get());
            command->ClearRenderTarget(Color(0.05f, 0.1f, 0.15f, 1.0f));
            if (mesh && material)
            {
                command->DrawMesh(mesh.get(), material.get(), Matrix4x4f::Identity());
            }
            ImageCaptureSessionId session = 0u;
            if (capture)
            {
                ImageCaptureSequenceDesc sequence;
                sequence._output_directory = (run_root / "capture" / name).wstring();
                sequence._file_prefix = name;
                sequence._output_format = EImageCaptureOutputFormat::kPng;
                sequence._tone_map_hdr = false;
                ImageCaptureTextureDesc source;
                source._debug_name = "M4ResidencyOutput";
                source._has_explicit_restore_state = true;
                source._restore_state = EResourceState::kRenderTarget;
                session = ImageCaptureService::CaptureOnce(*command, target.get(), source, sequence);
            }
            graphics.ExecuteCommandBuffer(command);
            CommandBufferPool::Release(command);
            graphics.EndFrame();
            app.NotifyRender();
            app.WaitForRender();
            require(app.State() == EApplicationState::EApplicationState_Running, "M4 frame submit keeps normal render worker alive");
            return session;
        };
        const auto drain = [&]()
        {
            // CPU recording/submission has already joined; this is an explicit test retirement drain, not loader readiness.
            graphics.WaitForGpu();
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            GpuResourceRegistry::Get().RetireAndCollect(graphics.GetFenceValueGPU());
        };
        const auto wait_capture = [&](ImageCaptureSessionId session)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            for (;;)
            {
                ImageCaptureService::Tick();
                const auto state = ImageCaptureService::GetStatus(session);
                require(state._state != EImageCaptureState::kFailed, "M4 scoped native capture transport succeeds");
                if (state._state == EImageCaptureState::kCompleted)
                {
                    require(state._completed_frame_count == 1u, "M4 scoped capture contains its submitted frame");
                    return;
                }
                require(std::chrono::steady_clock::now() < deadline, "M4 capture transport completes before deadline");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        };
        const auto sample_gpu = [&]()
        {
            const auto snapshot = graphics.QueryGpuMemorySnapshot(true);
            require(snapshot._available && !snapshot._submission_failed, "actual backend allocator telemetry is available and healthy");
            return snapshot;
        };
        const auto live_bytes = [](const GpuMemorySnapshot &snapshot)
        {
            u64 bytes = 0u;
            for (const auto &memory_class : snapshot._classes)
            {
                bytes += memory_class._live_bytes + memory_class._dedicated_bytes;
            }
            return bytes;
        };
        const auto allocation_ids = [&](const Ref<Texture2D> &texture, const Ref<Mesh> &mesh)
        {
            Vector<u64> ids;
            const auto append = [&](auto *resource)
            {
                if (!resource || !resource->NativeResource())
                {
                    return;
                }
                std::optional<u64> bytes;
                u64 backing = 0u;
                bool dedicated = false;
                GpuNativeAllocationInfo info;
                graphics.QueryNativeResourceBackingInfo(resource->NativeResource()._res, bytes, backing, dedicated, &info);
                if (info._allocation_id != 0u)
                {
                    ids.push_back(info._allocation_id);
                }
            };
            append(texture.get());
            append(mesh->GetVertexBuffer().get());
            for (u16 index = 0u; index < mesh->SubmeshCount(); ++index)
            {
                append(mesh->GetIndexBuffer(index).get());
            }
            return ids;
        };
        auto a_mesh = resources.Load<Mesh>(mesh_guid);
        auto b_mesh = a_mesh;
        auto a_material = resources.Load<Material>(material_guid);
        auto b_material = a_material;
        require(a_mesh.Get() && a_material.Get(), "shared A and B load usable Mesh and Material through the one M3 pipeline");
        auto old_material = a_material.Get();
        auto old_texture = resources.GetHandle<Texture2D>(texture_guid).ResolveMutableSnapshot();
        auto exact_mesh = a_mesh.Get();
        {
            auto cyclic_document = texture_document;
            cyclic_document._header._guid = Guid::Generate().ToString();
            cyclic_document._header._dependencies = {{material_guid, EAssetDependencyType::kRuntime}};
            const auto cyclic_guid = register_document("project://dynamic-cycle-texture.alasset", cyclic_document, Texture2D::StaticType());
            auto cyclic_pin = resources.Load<Texture2D>(cyclic_guid);
            require(cyclic_pin.Get() && old_material->TextureGuid("_BlitSourceTex") == texture_guid,
                    "acyclic Texture B to Material A to original Texture loads through the real pipeline");
            const auto previous_guid = old_material->TextureGuid("_BlitSourceTex");
            const auto previous_bindings = old_material->BoundTextures();
            const auto texture_handle = resources.GetHandle<Texture2D>(texture_guid);
            const auto previous_demand = resources.GetAssetRegistry().QueryResidency(texture_handle)._pin_count;
            bool cycle_rejected = false;
            try
            {
                old_material->SetTexture("_BlitSourceTex", cyclic_pin.Get().get());
            }
            catch (const std::logic_error &error)
            {
                cycle_rejected = String(error.what()).find("cycle") != String::npos;
            }
            const auto &bindings_after = old_material->BoundTextures();
            require(cycle_rejected && old_material->TextureGuid("_BlitSourceTex") == previous_guid &&
                        bindings_after.size() == previous_bindings.size() &&
                        std::all_of(previous_bindings.begin(), previous_bindings.end(), [&](const auto &binding_before)
                        {
                            const auto found = bindings_after.find(binding_before.first);
                            return found != bindings_after.end() && found->second == binding_before.second;
                        }) && resources.GetAssetRegistry().QueryResidency(texture_handle)._pin_count == previous_demand,
                    "dynamic Material A to Texture B cycle fails before GUID snapshot bindings or original Texture demand change");
            auto retired_cyclic_texture = cyclic_pin.Get();
            cyclic_document._header._dependencies.clear();
            write_document("project://dynamic-cycle-texture.alasset", cyclic_document);
            require(resources.ReloadAsset(cyclic_guid) && cyclic_pin.Get() != retired_cyclic_texture &&
                        resources.GetAssetGuid(retired_cyclic_texture.get()).IsEmpty(),
                    "Texture B2 has no Required dependency while retained exact B1 no longer has a current GUID mapping");
            bool retired_cycle_rejected = false;
            try
            {
                old_material->SetTexture("_BlitSourceTex", retired_cyclic_texture.get());
            }
            catch (const std::logic_error &error)
            {
                retired_cycle_rejected = String(error.what()).find("cycle") != String::npos;
            }
            const auto &retired_bindings_after = old_material->BoundTextures();
            require(retired_cycle_rejected && old_material->TextureGuid("_BlitSourceTex") == previous_guid &&
                        retired_bindings_after.size() == previous_bindings.size() &&
                        std::all_of(previous_bindings.begin(), previous_bindings.end(), [&](const auto &binding_before)
                        {
                            const auto found = retired_bindings_after.find(binding_before.first);
                            return found != retired_bindings_after.end() && found->second == binding_before.second;
                        }) && resources.GetAssetRegistry().QueryResidency(texture_handle)._pin_count == previous_demand,
                    "retired exact B1 binding cycle is rejected before GUID bindings or original Texture demand change despite current B2 being acyclic");
            retired_cyclic_texture.reset();
            cyclic_pin.Reset();
            resources.EvictUnused();
            require(!resources.GetHandle<Texture2D>(cyclic_guid).ResolveMutableSnapshot(), "negative cycle fixture releases B and its Material demand before remaining residency checks");
        }
        require(old_texture && old_texture->IsReady() && exact_mesh->GetVertexBuffer()->IsReady(), "M4 dependencies expose usable native backings before draw");
        const auto old_texture_handle = resources.GetHandle<Texture2D>(texture_guid);
        const auto mesh_handle = a_mesh.Handle();
        const auto material_handle = a_material.Handle();
        const auto tracked_ids = allocation_ids(old_texture, exact_mesh);
        require(tracked_ids.size() >= 3u, "M4 records actual native allocation identities for Texture and Mesh buffers");
        CpuPayloadContext payload_context;
        const auto mesh_provider = dynamic_cast<ICpuPayloadProvider *>(exact_mesh.get());
        const auto texture_provider = dynamic_cast<ICpuPayloadProvider *>(old_texture.get());
        require(mesh_provider && texture_provider, "M4 fixture exposes current CPU payload provider interfaces");
        const auto mesh_payload = mesh_provider->GetCpuPayloadUsage(payload_context);
        const auto texture_payload = texture_provider->GetCpuPayloadUsage(payload_context);
        require(mesh_payload._available && texture_payload._available && mesh_payload._used_bytes + texture_payload._used_bytes > 0u,
                "M4 real fixture owns measurable CPU payload beyond metadata");
        {
            const char *fixture_value = std::getenv("AILU_ASSET_RESIDENCY_FIXTURE");
            require(fixture_value && fixture_value[0], "persistent alias GPU fixture has an explicit scoped F-drive source");
            const auto fixture_root = fs::absolute(Path(fixture_value)).lexically_normal();
            require(fixture_root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/"), "persistent alias source stays under artifact root");
            const auto source_mesh_directory = fixture_root / "Assets/Fixture/Meshes";
            MeshAssetDocument embedded_document;
            JsonArchive archive;
            archive.Load(source_mesh_directory / "Embedded.alasset");
            require(archive.IsLoaded(), "read the real prepared two-material Mesh document with persisted local IDs and legacy slots");
            archive >> embedded_document;
            const auto embedded_directory = mount._project_asset_root / "embedded";
            fs::create_directories(embedded_directory);
            fs::copy_file(source_mesh_directory / "Embedded.gltf", embedded_directory / "Embedded.gltf");
            embedded_document._header._guid = Guid::Generate().ToString();
            embedded_document._file = "embedded/Embedded.gltf";
            const auto embedded_guid = register_document("project://embedded.alasset", embedded_document, Mesh::StaticType());
            const auto extracted = ExtractMeshSubAssets(embedded_guid, embedded_document);
            require(extracted._errors.empty() && extracted._sub_assets.size() == 2u && !extracted._sub_assets.front()._legacy_aliases.empty(),
                    "actual Mesh identity extraction derives persistent legacy aliases from the preserved document fields");
            const auto child_guid = extracted._sub_assets.front()._guid;
            const auto legacy_alias = extracted._sub_assets.front()._legacy_aliases.front();
            require(!resources.GetHandle<Object>(embedded_guid).ResolveMutableSnapshot() && !resources.GetHandle<Object>(child_guid).ResolveMutableSnapshot(), "persistent alias test begins genuinely cold");
            auto alias_pin = resources.Load<Material>(legacy_alias);
            const auto child_handle = alias_pin.Handle();
            const auto owner_handle = resources.GetHandle<Mesh>(embedded_guid);
            const auto child_generation = child_handle._slot_generation;
            const auto child_revision = child_handle.GetRevision();
            require(alias_pin.Get() && alias_pin.GetGuid() == child_guid && owner_handle.ReadState()._state == EAssetLoadState::kReady &&
                        child_handle.ReadState()._state == EAssetLoadState::kReady && resources.GetAssetRegistry().QueryResidency(owner_handle)._pin_count == 1u,
                    "cold legacy Material alias loads the real Mesh owner group and holds its single group residency demand");
            alias_pin.Reset();
            resources.EvictUnused();
            const auto preserved_alias = resources.Database().Find(legacy_alias);
            const auto preserved_child = resources.Database().Find(child_guid);
            const auto evicted_revision = child_handle.GetRevision();
            require(!owner_handle.Resolve() && !child_handle.Resolve() && child_handle.IsValid() &&
                        child_handle._slot_generation == child_generation && evicted_revision > child_revision &&
                        preserved_alias && preserved_alias->_guid == child_guid && preserved_child && preserved_child->_sub_asset &&
                        preserved_child->_sub_asset->_owner_guid == embedded_guid,
                    "eviction preserves the real document alias and child owner locator while clearing all group current payloads");
            alias_pin = resources.Load<Material>(legacy_alias);
            require(alias_pin.Get() && alias_pin.GetGuid() == child_guid && alias_pin.Handle()._slot_generation == child_generation &&
                        child_handle.GetRevision() > evicted_revision && owner_handle.Resolve() && resources.Database().Find(legacy_alias)->_guid == child_guid,
                    "same M3 pipeline reloads persisted legacy alias into the same canonical child generation with a strictly newer revision");
            alias_pin.Reset();
            resources.EvictUnused();
            require(!owner_handle.Resolve() && !child_handle.Resolve(), "persistent alias test releases its final demand before main GPU warm-up retirement drain");
        }
        for (u32 frame = 0u; frame < 4u; ++frame)
        {
            submit_frame(exact_mesh, old_material, false, "warm");
            drain();
        }
        const auto loaded_gpu = sample_gpu();
        a_mesh.Reset();
        a_material.Reset();
        resources.EvictUnused();
        require(mesh_handle.Resolve() && material_handle.Resolve(), "B demand keeps shared assets resident after A releases");
        const auto shared_capture = submit_frame(exact_mesh, b_material.Get(), true, "shared-b");
        material_document._texture_properties.front()._texture_guid = second_texture_guid.ToString();
        write_document("project://material.alasset", material_document);
        require(resources.ReloadAsset(material_guid) && b_material.Get() != old_material && resources.GetHandle<Texture2D>(second_texture_guid).ResolveMutableSnapshot(),
                "material V2 commits new Texture dependency while V1 remains a concrete version");
        b_mesh.Reset();
        b_material.Reset();
        const auto before_trim = resources.ResidencyDiagnostics();
        resources.EvictUnused();
        resources.EvictUnused();
        require(!mesh_handle.Resolve() && !material_handle.Resolve() && old_texture_handle.Resolve() &&
                    resources.GetAssetRegistry().QueryResidency(old_texture_handle)._pin_count > 0u,
                "eviction clears current Mesh/Material while retired Material V1 retains its Texture demand");
        require(resources.ResidencyDiagnostics()._resident_groups < before_trim._resident_groups && old_material->GetShader() == shader.get(),
                "logical residency falls without invalidating old material shader binding");
        const auto retired_capture = submit_frame(exact_mesh, old_material, true, "retired-v1");
        drain();
        wait_capture(shared_capture);
        wait_capture(retired_capture);
        Weak<Mesh> weak_mesh = exact_mesh;
        Weak<Texture2D> weak_texture = old_texture;
        Weak<Material> weak_material = old_material;
        old_material.reset();
        exact_mesh.reset();
        old_texture.reset();
        for (u32 frame = 0u; frame < 4u; ++frame)
        {
            resources.EvictUnused();
            submit_frame({}, {}, false, "retirement");
            drain();
        }
        require(weak_mesh.expired() && weak_texture.expired() && weak_material.expired(),
                "concrete CPU objects and their measured payload die only after actual final snapshot release");
        const auto drained_gpu = sample_gpu();
        for (const auto id : tracked_ids)
        {
            require(std::none_of(drained_gpu._allocations.begin(), drained_gpu._allocations.end(),
                [id](const auto &allocation) { return allocation._allocation_id == id; }), "fence retirement drain removes the actual tracked native allocation");
        }
        require(live_bytes(drained_gpu) < live_bytes(loaded_gpu), "native live allocation bytes fall after exact owners and fences retire");
        std::ofstream cycles(run_root / "residency-cycles.jsonl", std::ios::binary);
        u64 first_stable_live = 0u;
        u64 last_stable_live = 0u;
        for (u32 iteration = 0u; iteration < 20u; ++iteration)
        {
            auto mesh_pin = resources.Load<Mesh>(mesh_guid);
            auto material_pin = resources.Load<Material>(material_guid);
            auto mesh_snapshot = mesh_pin.Get();
            auto material_snapshot = material_pin.Get();
            auto texture_snapshot = resources.GetHandle<Texture2D>(second_texture_guid).ResolveMutableSnapshot();
            const auto ids = allocation_ids(texture_snapshot, mesh_snapshot);
            submit_frame(mesh_snapshot, material_snapshot, false, "cycle-use");
            mesh_pin.Reset();
            material_pin.Reset();
            resources.EvictUnused();
            mesh_snapshot.reset();
            material_snapshot.reset();
            texture_snapshot.reset();
            for (u32 frame = 0u; frame < 4u; ++frame)
            {
                resources.EvictUnused();
                submit_frame({}, {}, false, "cycle-retire");
                drain();
            }
            const auto stable = sample_gpu();
            for (const auto id : ids)
            {
                require(std::none_of(stable._allocations.begin(), stable._allocations.end(),
                    [id](const auto &allocation) { return allocation._allocation_id == id; }), "repeated cycle leaves none of its native allocation IDs live");
            }
            require(!mesh_handle.Resolve() && !material_handle.Resolve() && !resources.GetHandle<Texture2D>(second_texture_guid).ResolveMutableSnapshot(),
                    "repeated cycle returns all fixture current payloads to Unloaded");
            const auto mesh_metrics = [&]()
            {
                const auto snapshot = resources.GetAssetDiagnostics(false);
                const auto found = std::find_if(snapshot._assets.begin(), snapshot._assets.end(), [&](const AssetDiagnosticEntry &entry)
                {
                    return entry._guid == mesh_guid;
                });
                require(found != snapshot._assets.end(), "each drained GPU cycle retains its Mesh owner's load observations");
                return *found;
            }();
            require(mesh_metrics._last_load_reason == EAssetUpdateReason::kInitialLoad && mesh_metrics._last_load_duration_ms &&
                        mesh_metrics._artifact_hit_count && mesh_metrics._artifact_miss_count,
                    "20-cycle GPU residency and fence retirement retain measured Mesh DDC and attempt statistics after eviction");
            last_stable_live = live_bytes(stable);
            if (iteration == 0u)
            {
                first_stable_live = last_stable_live;
            }
            cycles << "{\"cycle\":" << iteration << ",\"gpu_live_bytes\":" << last_stable_live
                   << ",\"resident_fixture_payloads\":0,\"fixture_native_allocations\":0,\"mesh_ddc_hits\":"
                   << *mesh_metrics._artifact_hit_count << ",\"mesh_ddc_misses\":" << *mesh_metrics._artifact_miss_count << "}\n";
        }
        require(cycles.good() && last_stable_live <= first_stable_live, "20 drained cycles have no net growth in native live allocation bytes");
        std::ofstream report(run_root / "asset-residency-gpu.json", std::ios::binary);
        report << "{\"milestone\":\"M4\",\"passed\":true,\"cycles\":20,\"shared_last_pin\":true,\"material_v1_dependencies\":true,"
               << "\"dynamic_binding_cycle_rejected\":true,\"retired_binding_cycle_rejected\":true,\"persistent_mesh_alias_eviction_reload\":true,\"native_allocation_ids_retired\":true,\"cpu_payload_reclaimed\":true,\"capture_transport\":true,\"measured_fixture_cpu_bytes\":"
               << mesh_payload._used_bytes + texture_payload._used_bytes << ",\"loaded_native_live_bytes\":" << live_bytes(loaded_gpu)
               << ",\"drained_native_live_bytes\":" << live_bytes(drained_gpu) << ",\"first_cycle_live_bytes\":" << first_stable_live
               << ",\"last_cycle_live_bytes\":" << last_stable_live << ",\"frames\":" << graphics.GetFrameCount()
               << ",\"multithread_rendering\":true,\"graphics_jobs\":true,\"async_pso_compilation\":true,"
               << "\"scope\":\"real native frames, logical residency, concrete CPU payload and allocator live ranges; no process-memory or physical residency claim\"}";
        require(report.good(), "M4 GPU oracle persists its own acceptance report");
        resources.UnmountProject(run_root / "Cache");
        std::cout << "ASSET_RESIDENCY_GPU PASS cycles=20 native_retired=1 cpu_payload_reclaimed=1 shared_last_pin=1 material_v1=1\n";
    }
