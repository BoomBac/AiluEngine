#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"

#include "Framework/Common/JobSystem.h"
#include "Render/Camera.h"
#include "Scene/Components/GIComponents.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/StaticDiffuseProbeData.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/RenderSystem.h"
#include "Scene/Scene.h"
#include <fstream>
#include <set>
#include <iterator>
#include <windows.h>

namespace
{
    struct StaticProbeReadOnlyFile
    {
        explicit StaticProbeReadOnlyFile(std::filesystem::path path) : _path(std::move(path))
        {
            _attributes = GetFileAttributesW(_path.c_str());
            _armed = _attributes != INVALID_FILE_ATTRIBUTES && SetFileAttributesW(_path.c_str(), _attributes | FILE_ATTRIBUTE_READONLY) != FALSE;
        }
        ~StaticProbeReadOnlyFile() { Restore(); }
        bool Restore()
        {
            if (!_armed)
                return true;
            if (SetFileAttributesW(_path.c_str(), _attributes) == FALSE)
                return false;
            _armed = false;
            return true;
        }
        std::filesystem::path _path;
        DWORD _attributes = INVALID_FILE_ATTRIBUTES;
        bool _armed = false;
    };

    String ReadStaticProbeFile(const std::filesystem::path &path)
    {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }

    bool VerifyStaticProbeBake(AcceptanceApplication &app, RenderPipeline &pipeline, Scene &scene, Ailu::Render::Camera &main_camera,
                               const std::filesystem::path &directory)
    {
        const auto evidence_root = std::filesystem::weakly_canonical("F:/AiluEngine/TestArtifacts");
        const auto project_root = std::filesystem::weakly_canonical(AssetSystem::ProjectRootPath());
        const auto relative_project = project_root.lexically_relative(evidence_root);
        const auto relative_output = std::filesystem::weakly_canonical(directory).lexically_relative(evidence_root);
        if (relative_project.empty() || relative_project.is_absolute() || relative_output.empty() || relative_output.is_absolute() ||
            *relative_project.begin() == ".." || *relative_project.begin() != *relative_output.begin() ||
            std::next(relative_project.begin()) == relative_project.end() || std::next(relative_output.begin()) == relative_output.end())
        {
            std::cerr << "Production bake requires an isolated project and output under the same task directory in " << evidence_root << '\n';
            return false;
        }
        std::filesystem::create_directories(directory);
        std::ofstream observations(directory / "production-bake.csv");
        observations << "frame,stage,scene,sequence,face_mask,revision\n";
        std::ofstream sh_values(directory / "production-sh.csv");
        sh_values << "frame,stage,revision,coefficient,r,g,b,w\n";
        const u32 previous_pass_count = QuailtySetting::s_static_probe_bake_pass_count;
        const bool previous_async = g_engine_config._enable_async_pso_compilation;
        QuailtySetting::s_static_probe_bake_pass_count = 2u;
        g_engine_config._enable_async_pso_compilation = false;
        for (auto *feature : pipeline.GetRenderer()->GetFeatures())
            feature->SetActive(false);
        main_camera.Position(Vector3f::kZero);
        main_camera._anti_aliasing = EAntiAliasing::kNone;
        main_camera._postprocess_enabled = false;
        main_camera._is_render_sky_box = false;
        auto source = std::dynamic_pointer_cast<Scene>(scene.SharedFromThis());
        auto destination = MakeRef<Scene>("M4 production bake alias destination");
        AddCaptureRoom(scene);
        AddCaptureRoom(*destination);
        const auto make_group = [](Scene &owner)
        {
            const auto entity = owner.AddObject("M4 production static probe");
            auto &group = owner.GetRegister().AddComponent<ECS::CLightProbeGroup>(entity);
            group._probe_count = {1, 1, 1};
            group._size = {4.0f, 4.0f, 4.0f};
            return entity;
        };
        const ECS::Entity source_group = make_group(scene), destination_group = make_group(*destination);
        bool passed = source != nullptr && source_group == destination_group && scene.ID() != destination->ID() &&
                      !scene.GetEntityGuid(source_group).IsEmpty() && scene.GetEntityGuid(source_group) != destination->GetEntityGuid(destination_group);
        u32 stage = 0u, frame = 0u, capture_count = 0u;
        constexpr u64 kSeededRevision = 1000u;
        u64 baseline_revision = 0u, restart_revision = 0u;
        Guid source_asset_guid = Guid::EmptyGuid();
        AssetHandle<StaticDiffuseProbeData> source_handle;
        u64 handle_revision_before_failure = 0u;
        bool handle_publication_consistent = false;
        std::set<u64> initial_revisions;
        bool first_clear_rejected = false, restart_rejected = false, source_rejected = false, destination_completed = false;
        bool distinct_assets = false, source_revision_preserved = false, save_failure_preserved = false, database_persisted = false;
        Scope<StaticProbeReadOnlyFile> read_only_file;
        Ref<StaticDiffuseProbeData> data_before_failure;
        u64 scene_revision_before_failure = 0u;
        String bytes_before_failure;
        const auto baked_data = [](Scene &owner, ECS::Entity entity) -> Ref<StaticDiffuseProbeData>
        {
            const auto *group = owner.GetRegister().GetComponent<ECS::CLightProbeGroup>(entity);
            return group != nullptr && !group->_baked_data.IsEmpty() ?
                AssetSystem::Get().GetHandle<StaticDiffuseProbeData>(group->_baked_data).ResolveMutableSnapshot() : nullptr;
        };
        const auto check_sh = [&](const StaticDiffuseProbeData *data)
        {
            if (data == nullptr || data->_probes.size() != 1u || data->_revision == 0u)
            {
                std::cerr << "Production bake SH unavailable: data=" << data << " revision=" << (data != nullptr ? data->_revision : 0u) << '\n';
                return false;
            }
            f64 magnitude = 0.0;
            u32 coefficient_index = 0u;
            for (const auto &coefficient : data->_probes.front()._coefficients)
            {
                sh_values << frame << ',' << stage << ',' << data->_revision << ',' << coefficient_index++ << ','
                          << coefficient.x << ',' << coefficient.y << ',' << coefficient.z << ',' << coefficient.w << '\n';
                if (!std::isfinite(coefficient.x) || !std::isfinite(coefficient.y) || !std::isfinite(coefficient.z) || !std::isfinite(coefficient.w))
                    return false;
                magnitude += std::abs(coefficient.x) + std::abs(coefficient.y) + std::abs(coefficient.z);
            }
            std::cout << "Production bake SH revision=" << data->_revision << " magnitude=" << magnitude << std::endl;
            return magnitude > 0.1;
        };
        const auto drain_readbacks = [&]()
        {
            // Native GPU completion plus the real readback workers leaves only queued main-thread publication.
            GraphicsContext::Get().WaitForGpu();
            JobSystem::Get().Wait();
        };
        bool pending_capture = false;
        u64 pending_scene = 0u, pending_sequence = 0u;
        u32 pending_face_mask = 0u;
        app._prepare_render = [&]()
        {
            ++frame;
            // In the single-thread fixture, Present submits queued frontend packets after _after_render.
            // Only the next frame can wait for the real readback fence/workers before pumping publication.
            if (pending_capture)
            {
                pending_capture = false;
                drain_readbacks();
                auto *group = scene.GetRegister().GetComponent<ECS::CLightProbeGroup>(source_group);
                if (stage == 7u)
                {
                    // Clearing the first-ever bake keeps an empty asset GUID, so value comparison alone cannot invalidate this result.
                    auto *lighting = scene.GetRegister().GetSystem<ECS::LightingSystem>();
                    if (lighting == nullptr)
                    {
                        std::cerr << "Production bake fixture could not resolve the Engine-owned LightingSystem" << std::endl;
                        passed = false;
                        app.Stop();
                        return;
                    }
                    passed &= group->_baked_data.IsEmpty();
                    lighting->CancelStaticProbeBake(source_group);
                    group->_baked_data = Guid::EmptyGuid();
                    group->_bake_requested = group->_capture_bake_requested = false;
                    app._dispatcher.PumpTasks();
                    const String first_asset_path = std::format("project://StaticDiffuseProbeData_{}.alasset", scene.GetEntityGuid(source_group).ToString());
                    first_clear_rejected = group->_baked_data.IsEmpty() && !AssetSystem::Get().Database().Find(first_asset_path);
                    passed &= first_clear_rejected;
                    group->_bake_requested = true;
                    stage = 1u;
                }
                else if (stage == 8u)
                {
                    app._dispatcher.PumpTasks();
                    const auto data = baked_data(scene, source_group);
                    save_failure_preserved = read_only_file != nullptr && group->_baked_data == source_asset_guid &&
                        data == data_before_failure && data != nullptr && data->_revision == baseline_revision &&
                        data_before_failure->_revision == baseline_revision && scene.EditRevision() == scene_revision_before_failure &&
                        !bytes_before_failure.empty() && ReadStaticProbeFile(read_only_file->_path) == bytes_before_failure;
                    handle_publication_consistent &= source_handle.Resolve().get() == data_before_failure.get() &&
                                                     source_handle.GetRevision() == handle_revision_before_failure;
                    passed &= save_failure_preserved && handle_publication_consistent;
                    if (read_only_file != nullptr)
                        passed &= read_only_file->Restore();
                    group->_bake_requested = true;
                    stage = 2u;
                }
                else if (stage == 2u)
                {
                    // The old GPU result exists, but re-requesting this group invalidates its bake token before publication.
                    group->_bake_requested = true;
                    app._dispatcher.PumpTasks();
                    const auto data = baked_data(scene, source_group);
                    restart_rejected = data != nullptr && data->_revision == baseline_revision;
                    passed &= restart_rejected;
                    stage = 3u;
                }
                else if (stage == 4u)
                {
                    // Both scenes have exactly the same full entity handle, so checking only an entity index would corrupt the destination.
                    // This deliberate late switch follows UpdateScenes; tick the new owner before its first render.
                    SceneMgr::Get().OpenTemporaryScene(destination);
                    SceneMgr::Get().Tick(0.0f);
                    Ailu::Render::Camera::sCurrent = Ailu::Render::Camera::sScene = Ailu::Render::Camera::sMain = &main_camera;
                    app._dispatcher.PumpTasks();
                    const auto data = baked_data(scene, source_group);
                    source_rejected = destination->GetRegister().GetComponent<ECS::CLightProbeGroup>(destination_group)->_baked_data.IsEmpty() &&
                                      data != nullptr && data->_revision == restart_revision;
                    passed &= source_rejected;
                    destination->GetRegister().GetComponent<ECS::CLightProbeGroup>(destination_group)->_bake_requested = true;
                    stage = 5u;
                }
                else
                {
                    app._dispatcher.PumpTasks();
                    auto *active_scene = SceneMgr::Get().ActiveScene();
                    const auto entity = stage == 5u ? destination_group : source_group;
                    const auto data = baked_data(*active_scene, entity);
                    passed &= check_sh(data.get());
                    if (stage == 1u && data != nullptr)
                    {
                        initial_revisions.insert(data->_revision);
                        if (initial_revisions.size() == 2u)
                        {
                            // Simulate loading a persisted bake from an earlier process with a revision ahead of this run's counter.
                            auto seed_data = baked_data(scene, source_group);
                            seed_data->_revision = kSeededRevision;
                            const Guid seed_asset = AssetSystem::Get().GetAssetGuid(seed_data.get());
                            passed &= !seed_asset.IsEmpty() && AssetSystem::Get().Authoring().Save(seed_asset);
                            baseline_revision = kSeededRevision;
                            source_asset_guid = group->_baked_data;
                            source_handle = AssetSystem::Get().GetHandle<StaticDiffuseProbeData>(source_asset_guid);
                            handle_revision_before_failure = source_handle.GetRevision();
                            handle_publication_consistent = source_handle.Resolve().get() == seed_data.get() && handle_revision_before_failure > 0u;
                            passed &= handle_publication_consistent;
                            QuailtySetting::s_static_probe_bake_pass_count = 1u;
                            data_before_failure = AssetSystem::Get().GetHandle<StaticDiffuseProbeData>(source_asset_guid).ResolveMutableSnapshot();
                            scene_revision_before_failure = scene.EditRevision();
                            const auto path = std::filesystem::path(AssetSystem::GetResSysPath(AssetSystem::Get().GuidToAssetPath(source_asset_guid)));
                            bytes_before_failure = ReadStaticProbeFile(path);
                            read_only_file = MakeScope<StaticProbeReadOnlyFile>(path);
                            passed &= read_only_file->_armed && data_before_failure != nullptr && !bytes_before_failure.empty();
                            group->_bake_requested = true;
                            stage = 8u;
                        }
                    }
                    else if (stage == 3u && data != nullptr)
                    {
                        restart_revision = data->_revision;
                        handle_publication_consistent &= source_handle.Resolve().get() == data && data != data_before_failure.get() &&
                                                         source_handle.GetRevision() > handle_revision_before_failure;
                        passed &= restart_revision > baseline_revision && group->_baked_data == source_asset_guid && handle_publication_consistent;
                        group->_bake_requested = true;
                        stage = 4u;
                    }
                    else if (stage == 5u && data != nullptr)
                    {
                        destination_completed = check_sh(data.get()) && data->_revision > restart_revision;
                        const auto &destination_guid = destination->GetRegister().GetComponent<ECS::CLightProbeGroup>(destination_group)->_baked_data;
                        distinct_assets = !destination_guid.IsEmpty() && destination_guid != source_asset_guid;
                        const auto source_data = baked_data(scene, source_group);
                        source_revision_preserved = group->_baked_data == source_asset_guid && source_data != nullptr &&
                                                    source_data->_revision == restart_revision;
                        const String database = ReadStaticProbeFile(AssetSystem::ProjectLibraryRootPath() / "AssetDatabase.json");
                        const auto has_record = [&database](const Guid &guid, const String &uri)
                        {
                            const size_t guid_position = database.find('"' + guid.ToString() + '"');
                            if (guid_position == String::npos)
                                return false;
                            const size_t begin = database.rfind('{', guid_position), end = database.find('}', guid_position);
                            return begin != String::npos && end != String::npos &&
                                   database.substr(begin, end - begin).find('"' + uri + '"') != String::npos;
                        };
                        database_persisted = has_record(source_asset_guid, AssetSystem::Get().GuidToAssetPath(source_asset_guid)) &&
                                             has_record(destination_guid, AssetSystem::Get().GuidToAssetPath(destination_guid));
                        passed &= destination_completed && distinct_assets && source_revision_preserved && database_persisted;
                        stage = 6u;
                        app.Stop();
                    }
                }
                const auto data = baked_data(*SceneMgr::Get().ActiveScene(), stage == 5u || stage == 6u ? destination_group : source_group);
                observations << frame << ',' << stage << ',' << pending_scene << ',' << pending_sequence << ',' << pending_face_mask << ','
                             << (data != nullptr ? data->_revision : 0u) << '\n';
                if (!passed)
                    app.Stop();
            }
            if (frame == 30u)
            {
                scene.GetRegister().GetComponent<ECS::CLightProbeGroup>(source_group)->_bake_requested = true;
                stage = 7u;
            }
            if (frame > 180u || !passed)
                app.Stop();
        };
        app._after_render = [&]()
        {
            if (stage == 0u || stage == 6u)
                return;
            const auto snapshots = pipeline.GetRenderer()->GetRenderGraphDebugSnapshots();
            const auto tail = std::find_if(snapshots.begin(), snapshots.end(), [&](const auto &snapshot)
            {
                return snapshot._frame_index == GraphicsContext::Get().GetFrameCount() &&
                    std::any_of(snapshot._passes.begin(), snapshot._passes.end(), [](const auto &pass)
                                { return pass._name == "StaticDiffuseProbeReadback"; });
            });
            if (tail == snapshots.end())
                return;
            ++capture_count;
            u32 face_mask = 0u;
            for (const auto &snapshot : snapshots)
                if (snapshot._request_sequence == tail->_request_sequence && snapshot._frame_index == tail->_frame_index)
                {
                    passed &= snapshot._execution_status == "Executed" && snapshot._array_slice < 6u;
                    face_mask |= 1u << snapshot._array_slice;
                }
            passed &= face_mask == 63u;
            pending_capture = true;
            pending_scene = tail->_scene_identity;
            pending_sequence = tail->_request_sequence;
            pending_face_mask = face_mask;
        };
        app.Run();
        app._prepare_render = {};
        app._after_render = {};
        drain_readbacks();
        app._dispatcher.PumpTasks();
        if (source != nullptr && SceneMgr::Get().ActiveScene() != source.get())
            SceneMgr::Get().OpenTemporaryScene(source);
        Ailu::Render::Camera::sCurrent = Ailu::Render::Camera::sScene = Ailu::Render::Camera::sMain = &main_camera;
        QuailtySetting::s_static_probe_bake_pass_count = previous_pass_count;
        g_engine_config._enable_async_pso_compilation = previous_async;
        passed &= stage == 6u && initial_revisions.size() == 2u && first_clear_rejected && restart_rejected && source_rejected && destination_completed &&
                  distinct_assets && source_revision_preserved && save_failure_preserved && database_persisted && handle_publication_consistent &&
                  restart_revision > kSeededRevision && capture_count == 8u;
        std::ofstream report(directory / "production-bake.json");
        report << "{\"passed\":" << (passed ? "true" : "false") << ",\"two_pass_revisions\":" << initial_revisions.size()
               << ",\"capture_count\":" << capture_count << ",\"first_clear_rejected\":" << (first_clear_rejected ? "true" : "false")
               << ",\"restart_stale_rejected\":" << (restart_rejected ? "true" : "false")
               << ",\"scene_stale_rejected\":" << (source_rejected ? "true" : "false")
               << ",\"destination_completed\":" << (destination_completed ? "true" : "false")
               << ",\"distinct_assets\":" << (distinct_assets ? "true" : "false")
               << ",\"source_revision_preserved\":" << (source_revision_preserved ? "true" : "false")
               << ",\"save_failure_preserved\":" << (save_failure_preserved ? "true" : "false")
               << ",\"database_persisted\":" << (database_persisted ? "true" : "false")
               << ",\"handle_publication_consistent\":" << (handle_publication_consistent ? "true" : "false")
               << ",\"seeded_revision\":" << kSeededRevision << ",\"restart_revision\":" << restart_revision
               << ",\"aliased_entity\":" << source_group << ",\"frames\":" << frame << "}\n";
        std::cout << "Production StaticDiffuseProbe bake: two_pass=" << initial_revisions.size() << " captures=" << capture_count
                  << " first_clear_rejected=" << first_clear_rejected << " restart_rejected=" << restart_rejected << " scene_rejected=" << source_rejected
                  << " destination_completed=" << destination_completed << " distinct_assets=" << distinct_assets
                  << " source_preserved=" << source_revision_preserved << " save_failure_preserved=" << save_failure_preserved
                  << " database_persisted=" << database_persisted << " handle_publication_consistent=" << handle_publication_consistent
                  << " pass=" << passed << '\n';
        return passed;
    }
}
