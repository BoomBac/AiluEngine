#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"

#include "Framework/Common/Application.h"
#include "Render/Texture.h"
#include "Render/Camera.h"
#include "Render/RenderPipeline.h"
#include "Render/Mesh.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Scene.h"
#include "../Engine/Ext/rapidjson/inc/document.h"

#include <chrono>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace Ailu::Tests
{
    struct RenderCpuBenchmarkCameraPose
    {
        Vector3f _position = Vector3f::kZero;
        Vector3f _forward = Vector3f::kForward;
        f32 _fov_y = 60.0f;
        f32 _near = 0.1f;
        f32 _far = 100.0f;

        f32 PitchDegrees() const { return -std::asin(std::clamp(_forward.y, -1.0f, 1.0f)) * Math::kRadToDeg; }
        f32 YawDegrees() const { return std::atan2(_forward.x, _forward.z) * Math::kRadToDeg; }
    };

    struct RenderCpuBenchmarkConfig
    {
        String _case_id;
        String _scene_name;
        u32 _primitive_count = 0u;
        u32 _material_count = 0u;
        u32 _geometry_class_count = 0u;
        u32 _expected_visible_primitive_count_total = 0u;
        u32 _expected_view_count = 1u;
        u32 _dirty_percent = 0u;
        u32 _dirty_entity_count = 0u;
        u32 _render_width = 0u;
        u32 _render_height = 0u;
        RenderCpuBenchmarkCameraPose _camera_pose;
        std::vector<RenderCpuBenchmarkCameraPose> _view_camera_poses;
        std::vector<u32> _expected_visible_primitive_counts;
        std::vector<Guid> _dirty_entity_guids;

        static RenderCpuBenchmarkConfig Load(const std::filesystem::path &path)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input)
                throw std::runtime_error("Cannot open CPU renderer fixture manifest");
            const std::string source((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            rapidjson::Document document;
            document.Parse(source.c_str());
            Require(!document.HasParseError() && document.IsObject(), "Invalid CPU renderer fixture manifest");

            RenderCpuBenchmarkConfig config;
            config._case_id = String(ReadString(document, "case_id"));
            config._scene_name = String(ReadString(document, "scene_name"));
            config._primitive_count = ReadUint(document, "primitive_count");
            config._material_count = ReadUint(document, "material_count");
            config._geometry_class_count = ReadUint(document, "geometry_class_count");
            config._expected_visible_primitive_count_total = ReadUint(document, "expected_visible_primitive_count_total");
            config._expected_view_count = ReadUint(document, "view_count");
            config._dirty_percent = ReadUint(document, "dirty_percent");
            config._dirty_entity_count = ReadUint(document, "dirty_entity_count", false);
            config._render_width = ReadUint(document, "render_width");
            config._render_height = ReadUint(document, "render_height");
            config._camera_pose = ReadCameraPose(document["camera_pose"]);
            if (document.HasMember("view_camera_poses") && document["view_camera_poses"].IsArray())
                for (const auto &pose : document["view_camera_poses"].GetArray())
                    config._view_camera_poses.emplace_back(ReadCameraPose(pose));
            if (document.HasMember("expected_visible_primitive_counts") && document["expected_visible_primitive_counts"].IsArray())
                for (const auto &count : document["expected_visible_primitive_counts"].GetArray())
                {
                    Require(count.IsUint(), "Invalid per-view visible primitive count in fixture manifest");
                    config._expected_visible_primitive_counts.emplace_back(count.GetUint());
                }
            if (document.HasMember("dirty_entity_ids") && document["dirty_entity_ids"].IsArray())
                for (const auto &guid : document["dirty_entity_ids"].GetArray())
                {
                    Require(guid.IsString(), "Invalid dirty entity GUID in CPU renderer fixture manifest");
                    config._dirty_entity_guids.emplace_back(std::string(guid.GetString(), guid.GetStringLength()));
                }
            if (config._dirty_entity_count == 0u)
                config._dirty_entity_count = static_cast<u32>(config._dirty_entity_guids.size());
            Require(!config._case_id.empty() && !config._scene_name.empty() && config._primitive_count > 0u &&
                    config._material_count > 0u && config._geometry_class_count > 0u && config._expected_view_count > 0u &&
                    config._expected_view_count <= 2u && config._render_width > 0u &&
                    config._render_height > 0u && config._camera_pose._fov_y > 0.0f && config._camera_pose._far > config._camera_pose._near,
                    "CPU renderer fixture manifest is missing required values");
            Require(config._dirty_percent <= 100u && config._dirty_entity_count == config._dirty_entity_guids.size(),
                    "CPU renderer dirty entity manifest is inconsistent");
            if (config._expected_view_count > 1u)
                Require(config._view_camera_poses.size() >= config._expected_view_count,
                        "CPU renderer fixture must provide a camera pose for each view");
            Require(config._expected_visible_primitive_counts.size() == config._expected_view_count,
                    "CPU renderer fixture must provide per-view visible primitive counts");
            u32 visible_total = 0u;
            for (const u32 count : config._expected_visible_primitive_counts)
                visible_total += count;
            Require(visible_total == config._expected_visible_primitive_count_total,
                    "CPU renderer fixture total visible primitive count is inconsistent");
            return config;
        }

        static void Require(bool valid, const char *message)
        {
            if (!valid)
                throw std::runtime_error(message);
        }

        static String ReadString(const rapidjson::Value &value, const char *key)
        {
            Require(value.HasMember(key) && value[key].IsString(), "CPU renderer fixture manifest string field missing");
            return String(value[key].GetString(), value[key].GetStringLength());
        }

        static u32 ReadUint(const rapidjson::Value &value, const char *key, bool required = true)
        {
            if (!value.HasMember(key))
            {
                Require(!required, "CPU renderer fixture manifest integer field missing");
                return 0u;
            }
            Require(value[key].IsUint(), "CPU renderer fixture manifest integer field is invalid");
            return value[key].GetUint();
        }

        static RenderCpuBenchmarkCameraPose ReadCameraPose(const rapidjson::Value &value)
        {
            Require(value.IsObject() && value.HasMember("position") && value["position"].IsArray() &&
                    value["position"].Size() == 3u && value.HasMember("forward") && value["forward"].IsArray() &&
                    value["forward"].Size() == 3u && value.HasMember("fov_y") && value["fov_y"].IsNumber() &&
                    value.HasMember("near") && value["near"].IsNumber() && value.HasMember("far") && value["far"].IsNumber(),
                    "CPU renderer camera pose is invalid");
            const auto read_vec3 = [](const rapidjson::Value &array)
            {
                Require(array[0].IsNumber() && array[1].IsNumber() && array[2].IsNumber(), "CPU renderer camera vector is invalid");
                return Vector3f(array[0].GetFloat(), array[1].GetFloat(), array[2].GetFloat());
            };
            RenderCpuBenchmarkCameraPose pose;
            pose._position = read_vec3(value["position"]);
            pose._forward = Normalize(read_vec3(value["forward"]));
            pose._fov_y = value["fov_y"].GetFloat();
            pose._near = value["near"].GetFloat();
            pose._far = value["far"].GetFloat();
            return pose;
        }
    };

    class RenderCpuBenchmarkDriver final
    {
    public:
        explicit RenderCpuBenchmarkDriver(RenderCpuBenchmarkConfig config) : _config(std::move(config))
        {
            _extra_view_count = _config._expected_view_count - 1u;
            _extra_cameras.reserve(_extra_view_count);
            _extra_targets.reserve(_extra_view_count);
            _recorded.resize(_extra_view_count, false);
            _view_membership.resize(_config._primitive_count, 0u);
            for (u32 index = 0u; index < _extra_view_count; ++index)
            {
                const auto &pose = _config._view_camera_poses[index + 1u];
                auto target = Render::RenderTexture::Create(static_cast<u16>(_config._render_width),
                    static_cast<u16>(_config._render_height), std::format("RenderCpuView{}", index + 1u));
                Require(target != nullptr, "Could not create CPU renderer benchmark view target");
                auto camera = std::make_unique<Render::Camera>();
                camera->Position(pose._position);
                camera->LookTo(pose._forward, Vector3f::kUp);
                camera->SetLens(pose._fov_y, static_cast<f32>(_config._render_width) / _config._render_height, pose._near, pose._far);
                camera->OutputSize(static_cast<u16>(_config._render_width), static_cast<u16>(_config._render_height));
                camera->_is_scene_camera = true;
                camera->_is_render_sky_box = false;
                camera->_postprocess_enabled = false;
                camera->TargetTexture(target.get());
                _extra_targets.emplace_back(std::move(target));
                _extra_cameras.emplace_back(std::move(camera));
            }
        }

        void Attach(Render::Renderer &renderer) { renderer.SetFrameScenePreparationStatsEnabled(true); }

        void ApplyMainCamera() const
        {
            auto *camera = Render::Camera::sCurrent;
            Require(camera != nullptr, "CPU renderer benchmark has no active Editor camera");
            const auto &pose = _config._camera_pose;
            camera->Position(pose._position);
            camera->LookTo(pose._forward, Vector3f::kUp);
            camera->SetLens(pose._fov_y, static_cast<f32>(_config._render_width) / _config._render_height, pose._near, pose._far);
            camera->OutputSize(static_cast<u16>(_config._render_width), static_cast<u16>(_config._render_height));
            camera->RenderScale(1.0f);
            camera->SuperResolutionMode(Render::ESuperResolutionMode::kOff);
            camera->_anti_aliasing = Render::EAntiAliasing::kNone;
            camera->_is_render_sky_box = false;
            camera->_postprocess_enabled = false;
            camera->MarkDirty();
        }

        double BeforeUpdate(u32 frame_index, SceneManagement::Scene *scene)
        {
            Require(scene != nullptr, "CPU renderer benchmark has no active scene");
            if (!_dirty_transforms_initialized)
            {
                ValidateSceneFixture(*scene);
                InitializeDirtyTransforms(*scene);
            }
            const auto transform_begin = Clock::now();
            for (u32 index = 0u; index < _dirty_transforms.size(); ++index)
            {
                auto &entry = _dirty_transforms[index];
                Vector3f position = entry._base_position;
                position.x += (frame_index & 1u) == 0u ? 0.015625f : -0.015625f;
                entry._transform->SetLocalPosition(position);
            }
            _last_transform_ms = std::chrono::duration<double, std::milli>(Clock::now() - transform_begin).count();

            auto *pipeline = Render::RenderPipeline::Instance();
            Require(pipeline != nullptr, "CPU renderer benchmark has no RenderPipeline");
            Render::RenderRequest request;
            request._purpose = Render::ERenderPurpose::kCamera;
            request._feature_flags = 0u;
            request._enable_shadows = false;
            for (u32 index = 0u; index < _extra_view_count; ++index)
            {
                _recorded[index] = false;
                const auto sequence = pipeline->SubmitCapture(*scene, *_extra_cameras[index], request, {}, {},
                    [this, index](bool recorded) { _recorded[index] = recorded; });
                Require(sequence != 0u, "Could not queue CPU renderer benchmark view");
            }
            _last_submitted_view_count = _extra_view_count;
            return _last_transform_ms;
        }

        u32 ExtraViewCount() const { return _extra_view_count; }
        u32 ExpectedVisiblePrimitiveCount() const { return _config._expected_visible_primitive_count_total; }
        u32 ExpectedViewCount() const { return _config._expected_view_count; }
        u32 PrimitiveCount() const { return _config._primitive_count; }
        u32 RenderWidth() const { return _config._render_width; }
        u32 RenderHeight() const { return _config._render_height; }
        const RenderCpuBenchmarkConfig &Config() const { return _config; }
        const std::vector<u32> &ExpectedVisiblePrimitiveCounts() const { return _config._expected_visible_primitive_counts; }
        double TransformDriverTimeMs() const { return _last_transform_ms; }

        void ValidateSceneFixture(SceneManagement::Scene &scene)
        {
            std::unordered_set<const Render::Mesh *> meshes;
            std::unordered_set<const Render::Material *> materials;
            u32 primitive_count = 0u;
            for (const auto &renderable : scene.GetRegister().View<ECS::StaticMeshComponent>())
            {
                if (renderable._p_mesh == nullptr)
                    continue;
                meshes.insert(renderable._p_mesh.get());
                primitive_count += renderable._p_mesh->SubmeshCount();
                for (const auto &material : renderable._p_mats)
                    if (material != nullptr)
                        materials.insert(material.get());
            }
            Require(primitive_count == _config._primitive_count && meshes.size() == _config._geometry_class_count &&
                    materials.size() == _config._material_count,
                    "CPU renderer fixture actual Mesh/Submesh/Material counts differ from manifest");
            _actual_primitive_count = primitive_count;
        }

        void CaptureFrameViews(const Render::Renderer &renderer, const SceneManagement::Scene &scene, u64 frame_index,
                               std::array<u32, 4> &visible_counts, u32 &view_count, u32 &visible_queue_count,
                               u32 &visible_primitive_count)
        {
            view_count = 0u;
            visible_queue_count = 0u;
            visible_primitive_count = 0u;
            visible_counts.fill(0u);
            std::fill(_view_membership.begin(), _view_membership.end(), 0u);
            for (const auto &view : renderer.FrameViews())
            {
                if (view._scene_id != scene.ID() || view._frame_index != frame_index)
                    continue;
                Require(view_count < visible_counts.size(), "Unexpected CPU renderer view count");
                for (const auto &[queue_id, objects] : view._cull_result)
                {
                    (void) queue_id;
                    ++visible_queue_count;
                    for (const auto &object : objects)
                    {
                        Require(object._primitive_index < _view_membership.size(), "CPU renderer CullResult primitive index is out of range");
                        const u8 view_bit = static_cast<u8>(1u << view_count);
                        Require((_view_membership[object._primitive_index] & view_bit) == 0u,
                                "CPU renderer CullResult contains a duplicate primitive index");
                        _view_membership[object._primitive_index] |= view_bit;
                    }
                    visible_counts[view_count] += static_cast<u32>(objects.size());
                }
                visible_primitive_count += visible_counts[view_count];
                ++view_count;
            }
            Require(view_count == _config._expected_view_count, "CPU renderer actual View count differs from manifest");
            for (u32 index = 0u; index < view_count; ++index)
                Require(visible_counts[index] == _config._expected_visible_primitive_counts[index],
                        "CPU renderer per-View visible primitive count differs from manifest");
            if (view_count > 1u)
            {
                bool has_view_specific_primitive = false;
                for (const u8 membership : _view_membership)
                    has_view_specific_primitive |= membership == 1u || membership == 2u;
                Require(has_view_specific_primitive, "CPU renderer multi-View fixture did not produce distinct visible primitive sets");
            }
            Require(visible_primitive_count == _config._expected_visible_primitive_count_total,
                    "CPU renderer total visible primitive count differs from manifest");
        }

        void ValidateViewsRecorded() const
        {
            Require(_last_submitted_view_count == _extra_view_count, "CPU renderer view request count mismatch");
            for (bool recorded : _recorded)
                Require(recorded, "CPU renderer extra view did not record this frame");
        }

    private:
        using Clock = std::chrono::steady_clock;
        struct DirtyTransform
        {
            ECS::TransformComponent *_transform = nullptr;
            Vector3f _base_position = Vector3f::kZero;
        };

        static void Require(bool valid, const char *message)
        {
            if (!valid)
                throw std::runtime_error(message);
        }

        void InitializeDirtyTransforms(SceneManagement::Scene &scene)
        {
            Require(_config._dirty_entity_guids.size() == _config._dirty_entity_count,
                    "CPU renderer dirty entity count does not match manifest");
            _dirty_transforms.reserve(_config._dirty_entity_count);
            for (const auto &guid : _config._dirty_entity_guids)
            {
                const auto entity = scene.FindEntity(guid);
                auto *transform = entity == ECS::kInvalidEntity ? nullptr : scene.GetRegister().GetComponent<ECS::TransformComponent>(entity);
                Require(transform != nullptr, "CPU renderer dirty entity is missing a TransformComponent");
                _dirty_transforms.emplace_back(DirtyTransform{transform, transform->GetLocalPosition()});
            }
            _dirty_transforms_initialized = true;
        }

        RenderCpuBenchmarkConfig _config;
        u32 _extra_view_count = 0u;
        std::vector<std::unique_ptr<Render::Camera>> _extra_cameras;
        std::vector<Ref<Render::RenderTexture>> _extra_targets;
        std::vector<DirtyTransform> _dirty_transforms;
        std::vector<bool> _recorded;
        bool _dirty_transforms_initialized = false;
        u32 _last_submitted_view_count = 0u;
        double _last_transform_ms = 0.0;
        u32 _actual_primitive_count = 0u;
        std::vector<u8> _view_membership;
    };
}
