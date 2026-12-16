#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Features/Surfel/SurfelPlacement.h"
#include "Render/Features/Surfel/SurfelGI.h"
#include "Render/Features/Surfel/SurfelSceneGeometry.h"
#include "Render/LightTransport/CpuTraceSceneAdapter.h"
#include "Render/LightTransport/SurfelReferenceFill.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Scene.h"
#include "Scene/TransformSystem.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::Render;
    using namespace Ailu::SceneManagement;
    namespace LT = Ailu::Render::LightTransport;

    void Require(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    class FixtureStandardShader final : public Shader
    {
    public:
        FixtureStandardShader()
        {
            Name("defered_standard_lit");
            ShaderPass pass{};
            pass._index = 0u;
            pass._name = "Surfel Reference ECS Fixture";
            pass._render_queue = Shader::kRenderQueueOpaque;
            pass._variants.emplace(0u, ShaderPass::PassVariant{});
            AddColor(pass, StandardMaterialProperty::kAlbedo._value_name, {1.0f, 1.0f, 1.0f, 1.0f});
            AddColor(pass, StandardMaterialProperty::kEmission._value_name, {0.0f, 0.0f, 0.0f, 1.0f});
            AddScalar(pass, StandardMaterialProperty::kRoughness._value_name, 0.6f);
            AddScalar(pass, StandardMaterialProperty::kMetallic._value_name, 0.0f);
            AddScalar(pass, "_Anisotropy", 0.0f);
            AddScalar(pass, "_Transmission", 0.0f);
            _passes.push_back(std::move(pass));
        }

    private:
        static void AddColor(ShaderPass &pass, const String &name, const Vector4f &value)
        {
            pass._shader_prop_infos.emplace_back(name, name, EShaderPropertyType::kColor, value);
        }

        static void AddScalar(ShaderPass &pass, const String &name, float value)
        {
            pass._shader_prop_infos.emplace_back(name, name, EShaderPropertyType::kRange, Vector4f(value, 0.0f, 0.0f, 0.0f));
        }
    };

    Ref<Material> MakeMaterial(const Ref<FixtureStandardShader> &shader, Vector4f albedo, const String &name)
    {
        auto material = MakeRef<Material>(shader.get(), name);
        auto *albedo_property = material->GetShaderProperty(StandardMaterialProperty::kAlbedo._value_name);
        Require(albedo_property != nullptr, "fixture Standard Lit material is missing its albedo property");
        albedo_property->SetValue(albedo);
        return material;
    }

    Ref<Mesh> MakeMesh(HeapVector<Vector3f, EMemoryTag::kResource> vertices, HeapVector<Vector3f, EMemoryTag::kResource> normals,
                       HeapVector<u32, EMemoryTag::kResource> indices, const String &name)
    {
        auto mesh = MakeRef<Mesh>(name);
        mesh->SetVertices(std::move(vertices));
        mesh->SetNormals(std::move(normals));
        mesh->AddSubmesh(std::move(indices));
        return mesh;
    }

    Entity AddMesh(Scene &scene, const String &name, const Guid &guid, const Ref<Mesh> &mesh,
                   const Ref<Material> &material)
    {
        const Entity entity = scene.AddObject(name, guid, true);
        auto &component = scene.GetRegister().AddComponent<StaticMeshComponent>(entity);
        component._p_mesh = mesh;
        component._p_mats.push_back(material);
        component._material_guids.push_back(Guid::Generate());
        scene.MarkStructureChanged();
        return entity;
    }

    void UpdateTransforms(Scene &scene)
    {
        auto &registry = scene.GetRegister();
        Signature signature;
        signature.set(registry.GetComponentTypeID<TransformComponent>(), true);
        auto *system = registry.RegisterSystem<TransformSystem>(signature);
        for (Entity entity : registry.EntityView<TransformComponent>())
            registry.EntitySignatureChanged(entity);
        system->Update(registry, 0.0f);
    }

    void WaitForReferenceFill(SurfelGIFeature &feature, const String &expected_phase)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (feature.ReferencePending() && std::chrono::steady_clock::now() < deadline)
        {
            feature.PollReferenceFill();
            if (feature.ReferencePending())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        feature.PollReferenceFill();
        Require(!feature.ReferencePending(), expected_phase + " timed out waiting for CPU job completion");
        Require(feature.ReferenceLastSucceeded(), expected_phase + " failed: " + feature.ReferenceLastMessage());
    }

    struct BlockedJobWorkers
    {
        explicit BlockedJobWorkers(JobSystem &jobs) : _jobs(&jobs), _release(_release_promise.get_future().share())
        {
            const u32 worker_count = std::max(jobs.GetWorkerCount(), 1u);
            _handles.reserve(worker_count);
            for (u32 worker_index = 0u; worker_index < worker_count; ++worker_index)
            {
                _handles.emplace_back(jobs.Dispatch([this]
                {
                    {
                        std::lock_guard lock(_mutex);
                        ++_started;
                    }
                    _started_cv.notify_one();
                    _release.wait();
                }));
            }
            std::unique_lock lock(_mutex);
            _started_cv.wait(lock, [this, worker_count] { return _started == worker_count; });
        }

        ~BlockedJobWorkers()
        {
            if (!_released)
                Release(*_jobs);
        }

        void Release(JobSystem &jobs)
        {
            if (_released)
                return;
            _released = true;
            _release_promise.set_value();
            for (const auto &handle : _handles)
            {
                jobs.Wait(handle);
                handle.Get();
            }
            _handles.clear();
        }

        JobSystem *_jobs = nullptr;
        std::promise<void> _release_promise;
        std::shared_future<void> _release;
        std::mutex _mutex;
        std::condition_variable _started_cv;
        u32 _started = 0u;
        std::vector<WaitHandle> _handles;
        bool _released = false;
    };

    void AddFloorAndRedWall(Scene &scene, const Ref<FixtureStandardShader> &shader)
    {
        const auto floor = MakeMesh(
            {{-2.0f, 0.0f, -2.0f}, {2.0f, 0.0f, -2.0f}, {2.0f, 0.0f, 2.0f}, {-2.0f, 0.0f, 2.0f}},
            HeapVector<Vector3f, EMemoryTag::kResource>(4u, Vector3f(0.0f, 1.0f, 0.0f)), {0u, 2u, 1u, 0u, 3u, 2u}, "SurfelReferenceFloor");
        const auto wall = MakeMesh(
            {{1.0f, 0.0f, -2.0f}, {1.0f, 4.0f, -2.0f}, {1.0f, 4.0f, 2.0f}, {1.0f, 0.0f, 2.0f}},
            HeapVector<Vector3f, EMemoryTag::kResource>(4u, Vector3f(-1.0f, 0.0f, 0.0f)), {0u, 2u, 1u, 0u, 3u, 2u}, "SurfelReferenceRedWall");
        AddMesh(scene, "Floor", Guid("00000000-0000-0000-0000-000000000071"), floor,
                MakeMaterial(shader, {0.8f, 0.8f, 0.8f, 1.0f}, "SurfelReferenceFloorMaterial"));
        AddMesh(scene, "RedWall", Guid("00000000-0000-0000-0000-000000000072"), wall,
                MakeMaterial(shader, {0.8f, 0.2f, 0.1f, 1.0f}, "SurfelReferenceRedMaterial"));
    }

    void AddPointLight(Scene &scene)
    {
        const Entity light_entity = scene.AddObject("ReferencePointLight", Guid("00000000-0000-0000-0000-000000000073"), true);
        auto &light = scene.GetRegister().AddComponent<LightComponent>(light_entity);
        light._type = ELightType::kPoint;
        light._light._intensity = 40.0f;
        light._light._light_color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        light._light._source_radius = 0.0f;
        scene.GetRegister().GetComponent<TransformComponent>(light_entity)->SetLocalPosition({0.0f, 3.0f, 0.0f});
        scene.MarkStructureChanged();
    }

    void TestRealPlacementReference(const std::filesystem::path &artifact_root)
    {
        JobSystem::Init(4u);
        struct JobSystemShutdown
        {
            ~JobSystemShutdown() { JobSystem::Shutdown(); }
        } job_system_shutdown;
        AssetSystem resources;
        const auto metadata_engine_root = artifact_root / "metadata-engine";
        std::filesystem::create_directories(metadata_engine_root);
        {
            std::ofstream asset_database(metadata_engine_root / "assetdb.alasset", std::ios::out | std::ios::trunc);
            Require(asset_database.good(), "could not create the empty CPU-only engine asset database");
            asset_database << "{\"assets\":[]}";
            Require(asset_database.good(), "failed to write the empty CPU-only engine asset database");
        }
        AssetSystemInitConfig resource_config;
        resource_config._engine_root = metadata_engine_root.wstring();
        resource_config._mount_editor = false;
        resource_config._read_only = true;
        resource_config._cpu_only = true;
        resource_config._validate_builtin_roots = true;
        Require(resources.Initialize(resource_config) == 0, "CPU-only metadata ResourceMgr initialization failed");
        {
        Scene scene("LightTransportSurfelReferenceSceneSmoke", false);
        const auto shader = MakeRef<FixtureStandardShader>();
        AddFloorAndRedWall(scene, shader);
        AddPointLight(scene);
        UpdateTransforms(scene);

        SurfelGIFeature feature;
        auto &placement_config = feature.StaticPlacementConfig();
        placement_config._sample_spacing = 1.5f;
        placement_config._seed = 2026u;
        placement_config._max_candidate_count = 10000u;
        placement_config._max_surfel_count = 4096u;
        Require(feature.RebuildStatic(scene), "feature must run real ECS extraction/candidate generation/placement: " +
                    feature.StaticBuildStats()._message);
        const u64 geometry_checksum = feature.StaticGeometryChecksum();
        const auto initial_debug_points = feature.DebugSource().Points();
        const auto initial_runtime_span = feature.StaticSurfelData();
        const std::vector<Surfel> initial_runtime_surfels(initial_runtime_span.begin(), initial_runtime_span.end());
        Require(!initial_debug_points.empty() && initial_debug_points.size() == initial_runtime_surfels.size() &&
                    initial_debug_points.size() <= SurfelDebugSource::kMaxDebugSurfels,
                "feature placement must publish matching fixed debug and runtime CPU point arrays");
        Require(feature.StaticBuildStats()._scene._source_triangles == 4u &&
                    feature.StaticBuildStats()._candidates._candidate_count > 0u &&
                    feature.StaticBuildStats()._placement._accepted_count == initial_debug_points.size(),
                "feature build statistics prove the real extraction, candidate, and placement stages completed");
        const u64 point_revision = feature.DebugSource().PointRevision();

        std::vector<LT::SurfelReferencePoint> points;
        points.reserve(initial_debug_points.size());
        size_t floor_point_index = initial_debug_points.size();
        float nearest_floor_distance = std::numeric_limits<float>::infinity();
        for (size_t index = 0u; index < initial_debug_points.size(); ++index)
        {
            const auto &surfel = initial_debug_points[index];
            LT::SurfelReferencePoint point;
            point._stable_id = static_cast<LT::uint>(index);
            point._position = surfel._position;
            point._normal = surfel._normal;
            points.push_back(point);
            if (surfel._normal.y > 0.9f)
            {
                const Vector3f displacement = surfel._position - Vector3f(0.0f, 0.0f, 0.0f);
                const float distance = DotProduct(displacement, displacement);
                if (distance < nearest_floor_distance)
                {
                    nearest_floor_distance = distance;
                    floor_point_index = index;
                }
            }
        }
        Require(floor_point_index < points.size(), "feature placement output must include a floor receiver Surfel");

        const auto cpu_scene = LT::BuildCpuTraceSceneSnapshot(scene);
        Require(cpu_scene._success && cpu_scene._scene.IsBuilt(), "real ECS scene must build an owned CPU trace snapshot: " + cpu_scene._error);
        auto &settings = feature.ReferenceConfig();
        String fill_error;
        settings._mode = LT::ESurfelReferenceMode::kManualConstant;
        settings._manual_irradiance = LT::float3(0.75f, 0.5f, 0.25f);
        Require(feature.FillReference(nullptr, fill_error), "feature manual reference fill was not accepted: " + fill_error);
        WaitForReferenceFill(feature, "manual reference fill");
        for (size_t index = 0u; index < feature.DebugSource().Points().size(); ++index)
        {
            const auto &point = feature.DebugSource().Points()[index];
            Require(point._irradiance == Vector3f(0.75f, 0.5f, 0.25f) && point._sample_count == 0u &&
                        point._position == initial_debug_points[index]._position && point._normal == initial_debug_points[index]._normal,
                    "feature ManualConstant writes exact values/count while preserving placement geometry");
        }

        settings._mode = LT::ESurfelReferenceMode::kAnalyticGradient;
        settings._gradient_axis = LT::float3(1.0f, 0.0f, 0.0f);
        settings._gradient_scale = LT::float3(0.1f, 0.2f, 0.3f);
        settings._gradient_offset = LT::float3(0.3f, 0.2f, 0.1f);
        Require(feature.FillReference(nullptr, fill_error), "feature gradient reference fill was not accepted: " + fill_error);
        WaitForReferenceFill(feature, "analytic gradient reference fill");
        for (size_t index = 0u; index < feature.DebugSource().Points().size(); ++index)
        {
            const auto &point = feature.DebugSource().Points()[index];
            const float x = initial_debug_points[index]._position.x;
            const LT::float3 expected(std::max(0.0f, 0.3f + 0.1f * x), std::max(0.0f, 0.2f + 0.2f * x),
                                    std::max(0.0f, 0.1f + 0.3f * x));
            Require(point._irradiance == Vector3f(expected.x, expected.y, expected.z) && point._sample_count == 0u,
                    "feature AnalyticGradient writes the exact world-space values with no traced samples");
        }

        settings._mode = LT::ESurfelReferenceMode::kCpuReference;
        settings._profile = LT::ECpuIrradianceProfile::kLambertReference;
        settings._seed = 37u;
        settings._samples_per_surfel = 512u;
        settings._max_total_samples = LT::kMaxSurfelReferenceTotalSamples;
        settings._environment_enabled = false;
        std::mutex progress_mutex;
        std::vector<u64> progress_samples;
        const auto on_progress = [&progress_mutex, &progress_samples](u64 completed, u64 total)
        {
            if (completed > total)
                throw std::runtime_error("feature CPU reference progress exceeded total samples");
            std::lock_guard lock(progress_mutex);
            progress_samples.push_back(completed);
        };
        const std::thread::id owner_thread = std::this_thread::get_id();
        u32 completion_count = 0u;
        u64 completion_request_id = 0u;
        bool completion_succeeded = false;
        std::thread::id completion_thread;
        const auto on_complete = [&](u64 request_id, bool succeeded, const String &)
        {
            ++completion_count;
            completion_request_id = request_id;
            completion_succeeded = succeeded;
            completion_thread = std::this_thread::get_id();
        };
        Require(feature.FillReference(&scene, fill_error, on_complete, on_progress),
                "feature CPU reference fill was not accepted: " + fill_error);
        Require(feature.ReferencePending(), "CPU reference fill must return while its JobSystem request is pending");
        String duplicate_error;
        Require(!feature.FillReference(&scene, duplicate_error),
                "feature must reject a duplicate request while a fill is pending");
        const u64 first_request_id = feature.ReferenceRequestId();
        Require(first_request_id != 0u && feature.ReferenceTotalSamples() == points.size() * settings._samples_per_surfel,
                "accepted CPU fill exposes its request ID and total sample work");
        WaitForReferenceFill(feature, "first CPU reference fill");
        Require(completion_count == 1u && completion_request_id == first_request_id && completion_succeeded &&
                    completion_thread == owner_thread,
                "feature completion callback reports the request exactly once on the owner thread");
        {
            std::lock_guard lock(progress_mutex);
            Require(!progress_samples.empty() && progress_samples.back() == feature.ReferenceTotalSamples() &&
                        std::is_sorted(progress_samples.begin(), progress_samples.end()),
                    "feature forwards monotonic worker progress and reaches the requested sample total");
        }
        Require(feature.ReferenceLastSucceeded(), "feature must publish a successful CPU reference result");
        const auto &filled = feature.ReferenceStats();
        Require(filled._points.size() == points.size() && filled._input_point_hash == filled._output_point_hash &&
                    filled._total_samples == points.size() * settings._samples_per_surfel,
                "feature fill must preserve the exact placement hash and record actual accumulated samples");
        const auto floor_irradiance = feature.DebugSource().Points()[floor_point_index]._irradiance;
        Require(std::isfinite(floor_irradiance.x) && std::isfinite(floor_irradiance.y) && std::isfinite(floor_irradiance.z) &&
                    floor_irradiance.x > 0.0f && floor_irradiance.y > 0.0f && floor_irradiance.z > 0.0f &&
                    std::abs(floor_irradiance.x - floor_irradiance.y * 4.0f) < 1e-3f &&
                    std::abs(floor_irradiance.x - floor_irradiance.z * 8.0f) < 1e-3f,
                "a placed floor Surfel must receive finite red indirect color bleed from the actual ECS red wall");
        for (size_t index = 0u; index < filled._points.size(); ++index)
        {
            const auto &point = filled._points[index];
            const auto &debug_point = feature.DebugSource().Points()[index];
            const auto &runtime_point = feature.StaticSurfelData()[index];
            Require(std::isfinite(point._irradiance.x) && std::isfinite(point._irradiance.y) && std::isfinite(point._irradiance.z),
                    "all actual placement reference values must be finite");
            Require(point._stable_id == index && point._sample_count == settings._samples_per_surfel &&
                        debug_point._position == initial_debug_points[index]._position &&
                        debug_point._normal == initial_debug_points[index]._normal &&
                        debug_point._irradiance == point._irradiance && debug_point._sample_count == point._sample_count &&
                        runtime_point._position == initial_runtime_surfels[index]._position &&
                        runtime_point._normal == initial_runtime_surfels[index]._normal &&
                        runtime_point._surface_id == initial_runtime_surfels[index]._surface_id &&
                        runtime_point._spacing == initial_runtime_surfels[index]._spacing &&
                        runtime_point._irradiance == point._irradiance && runtime_point._sample_count == point._sample_count,
                    "debug and runtime feature buffers receive lighting while preserving the exact placed point geometry");
        }
        Require(feature.StaticGeometryChecksum() == geometry_checksum,
                "CPU reference fill must not change placement geometry or stable ordering");

        const auto first_fill_values = filled._points;
        Require(feature.FillReference(&scene, fill_error), "repeat feature CPU fill was not accepted: " + fill_error);
        Require(feature.ReferenceRequestId() > first_request_id, "repeat fill must receive a fresh request ID");
        WaitForReferenceFill(feature, "repeat CPU reference fill");
        const auto &repeated = feature.ReferenceStats();
        Require(repeated._points.size() == first_fill_values.size(), "repeat fill retains the placement point count");
        for (size_t index = 0u; index < repeated._points.size(); ++index)
            Require(repeated._points[index]._irradiance == first_fill_values[index]._irradiance,
                    "same snapshot and settings must reproduce the feature's per-Surfel result");

        String export_error;
        const String csv_path = (artifact_root / "surfel-placement-reference.csv").string();
        const String json_path = (artifact_root / "surfel-placement-reference.json").string();
        Require(feature.ExportReference(csv_path, export_error), "feature CSV export failed: " + export_error);
        Require(feature.ExportReference(json_path, export_error), "feature JSON export failed: " + export_error);
        Require(std::filesystem::exists(csv_path) && std::filesystem::exists(json_path),
                "feature export must produce both requested files");
        const auto blocked_export = artifact_root / "blocked-target.json";
        std::filesystem::create_directories(blocked_export);
        std::ofstream(blocked_export / "keep.txt") << "preserve existing target";
        Require(!feature.ExportReference(blocked_export.string(), export_error) && !export_error.empty() &&
                    std::filesystem::is_directory(blocked_export) && std::filesystem::exists(blocked_export / "keep.txt"),
                "failed atomic export must retain the existing target and complete reference data");
        Require(feature.ReferenceStats()._success && feature.DebugSource().Points()[floor_point_index]._irradiance == floor_irradiance,
                "export failure must not modify published lighting");
        std::ofstream chain(artifact_root / "surfel-placement-chain.json", std::ios::out | std::ios::trunc);
        Require(chain.good(), "could not create real placement chain summary");
        chain << "{\n  \"scene_revision\": \"" << cpu_scene._scene.SnapshotRevision() << "\",\n"
              << "  \"point_revision\": \"" << point_revision << "\",\n"
              << "  \"extracted_triangles\": " << feature.StaticBuildStats()._scene._source_triangles << ",\n"
              << "  \"generated_candidates\": " << feature.StaticBuildStats()._candidates._candidate_count << ",\n"
              << "  \"placed_surfels\": " << feature.DebugSource().PointCount() << ",\n"
              << "  \"filled_points\": " << filled._points.size() << ",\n"
              << "  \"sample_count_per_point\": " << settings._samples_per_surfel << ",\n"
              << "  \"total_samples\": " << filled._total_samples << ",\n"
              << "  \"point_hash\": \"" << filled._output_point_hash << "\",\n"
              << "  \"floor_irradiance\": [" << floor_irradiance.x << ',' << floor_irradiance.y << ','
              << floor_irradiance.z << "]\n}\n";
        Require(chain.good(), "failed to write real placement chain summary");
        std::cout << "LightTransportSurfelReferenceSceneSmoke PASS triangles=" << feature.StaticBuildStats()._scene._source_triangles
                  << " candidates=" << feature.StaticBuildStats()._candidates._candidate_count
                  << " surfels=" << feature.DebugSource().PointCount()
                  << " floor_irradiance=" << floor_irradiance.x << ',' << floor_irradiance.y << ',' << floor_irradiance.z
                  << " elapsed_ms=" << filled._elapsed_milliseconds << '\n';

        Vector<SurfelDebugData> changed_points = feature.DebugSource().Points();
        const u64 previous_point_revision = feature.DebugSource().PointRevision();
        changed_points[floor_point_index]._radius += 0.01f;
        Require(feature.DebugSource().TrySetPoints(changed_points) &&
                    feature.DebugSource().PointRevision() != previous_point_revision && !feature.ReferenceLastSucceeded(),
                "changing the fixed point revision invalidates the prior reference metadata");
        const auto filled_points_copy = feature.DebugSource().Points();
        const u64 filled_checksum = feature.StaticGeometryChecksum();
        settings._max_distance = std::numeric_limits<float>::quiet_NaN();
        Require(!feature.FillReference(&scene, fill_error) && !fill_error.empty(),
                "invalid CPU reference parameters must fail without publishing a partial replacement");
        Require(feature.DebugSource().Points().size() == filled_points_copy.size() &&
                    feature.DebugSource().Points()[floor_point_index]._irradiance == filled_points_copy[floor_point_index]._irradiance &&
                    feature.StaticGeometryChecksum() == filled_checksum,
                "failed feature fill preserves the last complete lighting values and the original placement");
        settings._max_distance = 10000.0f;
        feature.ResetReference();
        Require(feature.ReferenceLastSucceeded() && !feature.ReferenceStats()._success &&
                    feature.StaticGeometryChecksum() == geometry_checksum,
                "Reset clears lighting history but retains the fixed static placement snapshot");
        for (const auto &point : feature.DebugSource().Points())
            Require(point._irradiance == Vector3f::kZero && point._sample_count == 0u,
                    "Reset restores zero irradiance and zero actual sample counts");

        Require(feature.FillReference(&scene, fill_error), "reference refill before scene-switch test must be accepted");
        WaitForReferenceFill(feature, "reference refill before scene-switch test");
        Scene next_scene("SurfelReferenceNextScene", false);
        feature.SynchronizeStaticScene(next_scene);
        Require(feature.DebugSource().IsEmpty() && feature.StaticSurfelData().empty() && !feature.ReferenceStats()._success,
                "switching the scene must clear old placement and reference provenance");

        SurfelDebugSource capacity_source;
        Vector<SurfelDebugData> capacity_points(SurfelDebugSource::kMaxDebugSurfels);
        Require(capacity_source.TrySetPoints(capacity_points) && capacity_source.PointCount() == 4096u,
                "the actual debug source must accept its exact 4096-point capacity");
        const u64 capacity_revision = capacity_source.PointRevision();
        capacity_points.emplace_back();
        capacity_source.SetPoints(capacity_points);
        Require(capacity_source.PointCount() == 4096u && capacity_source.PointRevision() == capacity_revision &&
                    !capacity_source.TrySetPoints(capacity_points),
                "both actual source entry points must reject 4097 points without truncation or replacing the prior snapshot");

        auto &jobs = JobSystem::Get();
        {
            BlockedJobWorkers blocked(jobs);
            feature.LoadDefaultDebugFixture();
            feature.ReferenceConfig()._mode = LT::ESurfelReferenceMode::kCpuReference;
            feature.ReferenceConfig()._profile = LT::ECpuIrradianceProfile::kLambertReference;
            feature.ReferenceConfig()._samples_per_surfel = 4096u;
            u32 cancel_notification_count = 0u;
            u64 cancelled_request_id = 0u;
            bool cancellation_succeeded = true;
            std::thread::id cancellation_thread;
            Require(feature.FillReference(&next_scene, fill_error,
                        [&](u64 request_id, bool succeeded, const String &)
                        {
                            ++cancel_notification_count;
                            cancelled_request_id = request_id;
                            cancellation_succeeded = succeeded;
                            cancellation_thread = std::this_thread::get_id();
                        }) && feature.ReferencePending(),
                    "CPU reference request remains pending while all JobSystem workers are occupied");
            const u64 pending_request_id = feature.ReferenceRequestId();
            feature.ClearDebugFixture();
            Require(cancel_notification_count == 1u && cancelled_request_id == pending_request_id &&
                        !cancellation_succeeded && cancellation_thread == owner_thread,
                    "clearing the point set notifies the accepted request exactly once on the owner thread");
            blocked.Release(jobs);
            jobs.Wait();
            Require(!feature.ReferencePending() && feature.DebugSource().IsEmpty() && !feature.ReferenceStats()._success,
                    "clearing the point set cancels pending reference publication safely");
        }
        {
            BlockedJobWorkers blocked(jobs);
            {
                SurfelGIFeature retiring_feature;
                retiring_feature.LoadDefaultDebugFixture();
                retiring_feature.ReferenceConfig()._mode = LT::ESurfelReferenceMode::kCpuReference;
                retiring_feature.ReferenceConfig()._profile = LT::ECpuIrradianceProfile::kLambertReference;
                retiring_feature.ReferenceConfig()._samples_per_surfel = 4096u;
                Require(retiring_feature.FillReference(&next_scene, fill_error) && retiring_feature.ReferencePending(),
                        "feature destruction test successfully queues CPU reference work");
            }
            blocked.Release(jobs);
            jobs.Wait();
            Require(jobs.GetWorkerCount() > 0u,
                    "pending JobSystem work drains after its Surfel feature owner is destroyed");
        }
        {
            BlockedJobWorkers blocked(jobs);
            Scene edited_scene("SurfelReferenceEditedDuringFill", false);
            SurfelGIFeature edited_feature;
            edited_feature.LoadDefaultDebugFixture();
            edited_feature.ReferenceConfig()._mode = LT::ESurfelReferenceMode::kCpuReference;
            edited_feature.ReferenceConfig()._profile = LT::ECpuIrradianceProfile::kLambertReference;
            edited_feature.ReferenceConfig()._samples_per_surfel = 4096u;
            Require(edited_feature.FillReference(&edited_scene, fill_error) && edited_feature.ReferencePending(),
                    "scene-revision invalidation test queued an asynchronous CPU request");
            edited_scene.MarkStructureChanged();
            blocked.Release(jobs);
            edited_feature.PollReferenceFill();
            jobs.Wait();
            edited_feature.PollReferenceFill();
            Require(!edited_feature.ReferencePending() && !edited_feature.ReferenceStats()._success,
                    "scene edit revision changes cancel stale worker output before publication");
        }
        {
            BlockedJobWorkers blocked(jobs);
            auto retiring_scene = std::make_unique<Scene>("SurfelReferenceDestroyedScene", false);
            SurfelGIFeature scene_bound_feature;
            scene_bound_feature.LoadDefaultDebugFixture();
            scene_bound_feature.ReferenceConfig()._mode = LT::ESurfelReferenceMode::kCpuReference;
            scene_bound_feature.ReferenceConfig()._profile = LT::ECpuIrradianceProfile::kLambertReference;
            scene_bound_feature.ReferenceConfig()._samples_per_surfel = 4096u;
            Require(scene_bound_feature.FillReference(retiring_scene.get(), fill_error) &&
                        scene_bound_feature.ReferencePending(),
                    "scene-destruction invalidation test queued an asynchronous CPU request");
            retiring_scene.reset();
            blocked.Release(jobs);
            scene_bound_feature.PollReferenceFill();
            jobs.Wait();
            Require(!scene_bound_feature.ReferencePending() && !scene_bound_feature.ReferenceStats()._success,
                    "destroyed Scene lifetime invalidates worker output without dereferencing the retired Scene");
        }
        }
        resources.Finalize();
    }
}

int main(int argc, char **argv)
{
    const std::filesystem::path artifact_root = argc > 1 ? argv[1] :
        "F:/AiluEngine/TestArtifacts/LightTransport_M4_20261126";
    std::filesystem::create_directories(artifact_root);
    std::filesystem::current_path(artifact_root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        TestRealPlacementReference(artifact_root);
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportSurfelReferenceSceneSmoke FAIL: " << error.what() << '\n';
        exit_code = 1;
    }
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
