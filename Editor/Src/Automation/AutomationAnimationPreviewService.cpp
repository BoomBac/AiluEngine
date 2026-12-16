#include "Render/RenderingData.h"
#include "Automation/AutomationAnimationPreviewService.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Animation/AnimationClipPreview.h"
#include "Animation/AnimationControllerAsset.h"
#include "Animation/AnimationPreviewSample.h"
#include "Animation/SkeletonAsset.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Project/ProjectManager.h"
#include "Render/2D/Sprite.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderPipeline.h"
#include "Scene/Components/SpriteComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Color.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <span>

namespace Ailu::Editor
{
    namespace
    {
        using Value = AutomationValue;
        using Body = AutomationObject;
        using Array = AutomationArray;
        namespace fs = std::filesystem;
        constexpr u64 kMaxReadBytes = 8ull * 1024ull * 1024ull;
        constexpr u64 kMaxPixels = 8ull * 1024ull * 1024ull;
        constexpr size_t kMaxSamples = 8u;
        constexpr size_t kMaxRetained = 8u;
        constexpr size_t kMaxDependencies = 128u;

        struct PreviewError : std::runtime_error
        {
            String _code;
            PreviewError(String code, String message) : std::runtime_error(std::move(message)), _code(std::move(code)) {}
        };

        void Require(bool condition, const char *code, const char *message)
        {
            if (!condition)
                throw PreviewError(code, message);
        }

        const Value &Required(const Body &arguments, const char *name)
        {
            const auto found = arguments.find(name);
            Require(found != arguments.end(), "invalid_argument", "A required preview field is missing.");
            return found->second;
        }

        void Fields(const Body &arguments, std::initializer_list<StringView> allowed)
        {
            for (const auto &[name, value] : arguments)
            {
                (void)value;
                Require(std::find(allowed.begin(), allowed.end(), StringView(name)) != allowed.end(),
                        "invalid_argument", "Unknown preview field.");
            }
        }

        Guid GuidField(const Body &arguments, const char *name)
        {
            const auto &value = Required(arguments, name);
            Require(value.IsString() && value.AsString().size() == 36u, "invalid_argument", "Expected a nonempty canonical GUID.");
            Guid guid(value.AsString());
            Require(guid.IsValid() && !guid.IsEmpty() && guid.ToString() == value.AsString(),
                    "invalid_argument", "Expected a nonempty canonical GUID.");
            return guid;
        }

        f32 Number(const Value &value)
        {
            const f64 number = value.AsFloat(std::numeric_limits<f64>::quiet_NaN());
            Require(value.IsNumber() && std::isfinite(number) && std::abs(number) <= std::numeric_limits<f32>::max(),
                    "invalid_argument", "Preview numbers must be finite representable floats.");
            return static_cast<f32>(number);
        }

        u64 Revision(const Body &arguments, const char *name)
        {
            const auto &value = Required(arguments, name);
            Require(value.IsInt() && value.AsInt(-1) >= 0, "invalid_argument", "Preview revisions must be nonnegative integers.");
            return value.AsUInt();
        }

        Value VectorValue(const Vector3f &value)
        {
            return Value(Array{Value(value.x), Value(value.y), Value(value.z)});
        }

        String Base64(const Vector<u8> &bytes)
        {
            constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            String result;
            result.reserve(((bytes.size() + 2u) / 3u) * 4u);
            for (size_t index = 0u; index < bytes.size(); index += 3u)
            {
                const u32 word = static_cast<u32>(bytes[index]) << 16u |
                    (index + 1u < bytes.size() ? static_cast<u32>(bytes[index + 1u]) << 8u : 0u) |
                    (index + 2u < bytes.size() ? static_cast<u32>(bytes[index + 2u]) : 0u);
                result.push_back(kAlphabet[(word >> 18u) & 63u]);
                result.push_back(kAlphabet[(word >> 12u) & 63u]);
                result.push_back(index + 1u < bytes.size() ? kAlphabet[(word >> 6u) & 63u] : '=');
                result.push_back(index + 2u < bytes.size() ? kAlphabet[word & 63u] : '=');
            }
            return result;
        }

        bool Within(const fs::path &root, const fs::path &path)
        {
            std::error_code error;
            const auto canonical_root = fs::weakly_canonical(root, error);
            if (error || canonical_root.empty() || canonical_root == canonical_root.root_path())
                return false;
            const auto canonical_path = fs::weakly_canonical(path, error);
            if (error)
                return false;
            const auto relative = canonical_path.lexically_relative(canonical_root);
            return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
        }

        Vector<u8> ReadPng(const fs::path &path, u64 limit)
        {
            std::error_code error;
            const u64 size = fs::file_size(path, error);
            Require(!error && size >= 8u && size <= limit, "capture_image_invalid", "PNG unavailable or exceeds its byte limit.");
            Vector<u8> bytes(static_cast<size_t>(size));
            std::ifstream file(path, std::ios::binary);
            Require(file && static_cast<bool>(file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))),
                    "capture_image_invalid", "PNG could not be read completely.");
            constexpr std::array<u8, 8u> kPngSignature{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
            Require(std::equal(kPngSignature.begin(), kPngSignature.end(), bytes.begin()), "capture_image_invalid", "Invalid PNG signature.");
            return bytes;
        }

        struct Dependency
        {
            Guid _guid;
            Ref<Object> _object;
            AssetResidencyPin _pin;
            const Object *_identity = nullptr;
            u64 _edit_revision = 0u;
            u64 _published_revision = 0u;
            bool _dirty = false;
        };

        struct Frame
        {
            AnimationPreviewSample _sample;
            Body _metadata;
            fs::path _path;
            String _sha256;
            u64 _size = 0u;
        };

        struct Job
        {
            Guid _id, _project, _source;
            fs::path _root, _directory;
            Vector<Dependency> _dependencies;
            Vector<Frame> _frames;
            u32 _width = 256u, _height = 256u;
            size_t _index = 0u;
            String _status = "pending", _error_code, _error;
            std::chrono::steady_clock::time_point _started = std::chrono::steady_clock::now();
            std::shared_ptr<std::atomic<bool>> _token = std::make_shared<std::atomic<bool>>(true);
            std::shared_ptr<std::atomic<u64>> _render_frame = std::make_shared<std::atomic<u64>>(0u);
            Render::ImageCaptureSessionId _image_session = 0u;
            Scope<AnimationClipPreview> _preview;
            Ref<SceneManagement::Scene> _scene;
            ECS::Entity _entity = ECS::kInvalidEntity;
            Scope<Render::Camera> _camera;
            Ref<Render::RenderTexture> _target;
            bool _prepared = false, _submitted = false, _resources_released = false;

            bool Active() const { return _status == "pending" || _status == "capturing"; }

            Ref<Object> Pin(const Guid &guid)
            {
                for (const auto &dependency : _dependencies)
                {
                    if (dependency._guid == guid)
                        return dependency._object;
                }
                Require(_dependencies.size() < kMaxDependencies, "preview_limit", "Preview dependency limit exceeded.");
                auto &resources = AssetSystem::Get();
                const auto asset = resources.Database().Find(guid);
                auto binding = resources.BindAssetReference(guid);
                const auto snapshot = binding._handle.ResolveMutableSnapshot();
                Require(asset && binding._pin && snapshot != nullptr,
                        "not_ready", "A preview dependency is not a ready published asset.");
                const auto edit = resources.Authoring().EditState(asset->_guid);
                _dependencies.push_back({guid, snapshot, std::move(binding._pin), snapshot.get(), edit._revision,
                    binding._handle.GetRevision(), edit.IsDirty()});
                return snapshot;
            }

            bool Current() const
            {
                auto &manager = ProjectManager::Get();
                if (!manager.HasOpenedProject() || manager.CurrentProject().Descriptor()._project_guid != _project ||
                    fs::path(manager.CurrentProject().RootDirectory()).lexically_normal() != _root)
                    return false;
                for (const auto &dependency : _dependencies)
                {
                    auto &resources = AssetSystem::Get();
                    const auto asset = resources.Database().Find(dependency._guid);
                    const auto handle = resources.GetHandle<Object>(dependency._guid);
                    const auto edit = resources.Authoring().EditState(dependency._guid);
                    if (!asset || !dependency._pin.IsActive() || edit._revision != dependency._edit_revision ||
                        edit.IsDirty() != dependency._dirty || handle.GetRevision() != dependency._published_revision ||
                        handle.Resolve().get() != dependency._identity)
                        return false;
                }
                return true;
            }

            void Finish(const char *status, String code = {}, String error = {})
            {
                // Expire queued render callbacks before cancellation or releasing any owner state.
                _token->store(false, std::memory_order_release);
                _status = status;
                _error_code = std::move(code);
                _error = std::move(error);
                if (_image_session != 0u && StringView(status) != "completed")
                    Render::ImageCaptureService::Cancel(_image_session);
            }

            void Release()
            {
                if (_resources_released || Active())
                    return;
                if (_image_session != 0u)
                {
                    if (Render::ImageCaptureService::GetStatus(_image_session)._in_flight_count != 0u)
                        return;
                    Render::ImageCaptureService::ReleaseSession(_image_session);
                    _image_session = 0u;
                }
                _preview.reset();
                _camera.reset();
                _scene.reset();
                _target.reset();
                for (auto &dependency : _dependencies)
                {
                    dependency._object.reset();
                    dependency._pin.Reset();
                }
                for (auto &frame : _frames)
                    frame._sample = {};
                _resources_released = true;
            }

            Body Status() const
            {
                Array dependencies, frames;
                for (const auto &dependency : _dependencies)
                {
                    dependencies.emplace_back(Value(Body{{"asset_guid", Value(dependency._guid.ToString())},
                        {"revision", Value(dependency._edit_revision)}, {"snapshot_revision", Value(dependency._published_revision)},
                        {"dirty", Value(dependency._dirty)}}));
                }
                for (const auto &frame : _frames)
                    frames.emplace_back(Value(frame._metadata));
                return Body{{"request_id", Value(_id.ToString())}, {"project_guid", Value(_project.ToString())},
                    {"asset_guid", Value(_source.ToString())}, {"status", Value(_status)}, {"error_code", Value(_error_code)},
                    {"error", Value(_error)}, {"resources_released", Value(_resources_released)},
                    {"dependencies", Value(std::move(dependencies))}, {"samples", Value(std::move(frames))}};
            }
        };

        AnimationPreviewOptions Options(const Body &arguments)
        {
            AnimationPreviewOptions options;
            const auto &units = Required(arguments, "units");
            Require(units.IsString() && (units.AsString() == "s" || units.AsString() == "normalized"),
                    "invalid_argument", "Preview units must be s or normalized.");
            options._normalized = units.AsString() == "normalized";
            if (const auto found = arguments.find("loop"); found != arguments.end())
            {
                Require(found->second.IsBool(), "invalid_argument", "loop must be boolean.");
                options._loop = found->second.AsBool();
            }
            if (const auto found = arguments.find("state"); found != arguments.end())
            {
                Require(found->second.IsString(), "invalid_argument", "state must be a string.");
                options._state = found->second.AsString();
            }
            if (const auto found = arguments.find("blend_position"); found != arguments.end())
            {
                Require(found->second.IsArray() && found->second.AsArray().size() == 2u, "invalid_argument", "blend_position requires two numbers.");
                options._blend_position = {Number(found->second.AsArray()[0u]), Number(found->second.AsArray()[1u])};
            }
            if (const auto found = arguments.find("parameters"); found != arguments.end())
            {
                Require(found->second.IsArray() && found->second.AsArray().size() <= 128u,
                        "invalid_argument", "parameters must be an array of at most128.");
                for (const auto &item : found->second.AsArray())
                {
                    Require(item.IsObject(), "invalid_argument", "Each parameter must be a typed object.");
                    const auto &body = item.AsObject();
                    Fields(body, {"name", "type", "value"});
                    const auto &name = Required(body, "name");
                    const auto &type = Required(body, "type");
                    const auto &value = Required(body, "value");
                    Require(name.IsString() && !name.AsString().empty() && type.IsString(), "invalid_argument", "Parameter name/type required.");
                    AnimationParameterSnapshot parameter;
                    parameter._name = name.AsString();
                    if (type.AsString() == "float")
                    {
                        parameter._type = EAnimationParameterType::kFloat;
                        parameter._float_value = Number(value);
                    }
                    else if (type.AsString() == "int")
                    {
                        Require(value.IsInt() && value.AsFloat() >= std::numeric_limits<i32>::min() && value.AsFloat() <= std::numeric_limits<i32>::max(),
                                "invalid_argument", "Int parameter requires an exact signed32 integer.");
                        parameter._type = EAnimationParameterType::kInt;
                        parameter._int_value = static_cast<i32>(value.AsInt());
                    }
                    else
                    {
                        Require((type.AsString() == "bool" || type.AsString() == "trigger") && value.IsBool(),
                                "invalid_argument", "Boolean/trigger parameter requires an exact boolean.");
                        parameter._type = type.AsString() == "bool" ? EAnimationParameterType::kBool : EAnimationParameterType::kTrigger;
                        parameter._bool_value = value.AsBool();
                    }
                    options._parameters.push_back(std::move(parameter));
                }
            }
            return options;
        }

        Value SampleValue(const AnimationPreviewSample &sample, f32 requested, const AnimationPreviewOptions &options)
        {
            Array motions, pose, parameters;
            for (u8 index = 0u; index < sample._evaluation._sample_count; ++index)
            {
                const auto &motion = sample._evaluation._samples[index];
                motions.emplace_back(Value(Body{{"clip_guid", Value(motion._clip.ToString())}, {"time", Value(motion._time)},
                    {"weight", Value(motion._weight)}, {"normalized_time", Value(motion._normalized_time)}, {"loop", Value(motion._loop)}}));
            }
            for (u32 index = 0u; index < sample._pose.Size(); ++index)
            {
                const auto local = sample._pose.GetLocalTransform(index);
                pose.emplace_back(Value(Body{{"joint_index", Value(index)}, {"position", VectorValue(local._position)},
                    {"rotation", Value(Array{Value(local._rotation.x), Value(local._rotation.y), Value(local._rotation.z), Value(local._rotation.w)})},
                    {"scale", VectorValue(local._scale)}}));
            }
            for (const auto &parameter : sample._parameters)
            {
                const char *type = parameter._type == EAnimationParameterType::kFloat ? "float" :
                    parameter._type == EAnimationParameterType::kInt ? "int" : parameter._type == EAnimationParameterType::kBool ? "bool" : "trigger";
                const Value value = parameter._type == EAnimationParameterType::kFloat ? Value(parameter._float_value) :
                    parameter._type == EAnimationParameterType::kInt ? Value(parameter._int_value) : Value(parameter._bool_value);
                parameters.emplace_back(Value(Body{{"name", Value(parameter._name)}, {"type", Value(type)}, {"value", value}}));
            }
            return Value(Body{{"requested_time", Value(requested)}, {"units", Value(options._normalized ? "normalized" : "s")},
                {"actual_seconds", Value(sample._seconds)}, {"duration_seconds", Value(sample._duration_seconds)},
                {"time_domain", Value(sample._controller_clock ? "controller_state_clock" : "motion_clock")}, {"state", Value(sample._state)},
                {"sprite_guid", Value(sample._sprite.ToString())}, {"skeleton_guid", Value(sample._skeleton.ToString())},
                {"loop", Value(options._loop)}, {"motions", Value(std::move(motions))}, {"pose", Value(std::move(pose))},
                {"parameters", Value(std::move(parameters))}});
        }

        Guid MotionClip(Job &job, const Ref<Object> &source, const AnimationPreviewOptions &options)
        {
            if (std::dynamic_pointer_cast<AnimationClip>(source) != nullptr)
                return job._source;
            Ref<Object> motion = source;
            if (const auto controller = std::dynamic_pointer_cast<AnimationControllerAsset>(source); controller != nullptr)
            {
                Require(controller->States().size() <= 4096u && !options._state.empty(), "invalid_argument", "Controller requires an explicit state.");
                Guid motion_guid = Guid::EmptyGuid();
                for (const auto &state : controller->States())
                {
                    if (state._name == options._state)
                    {
                        Require(motion_guid.IsEmpty(), "invalid_argument", "Ambiguous Controller state.");
                        motion_guid = state._motion._asset;
                    }
                }
                Require(!motion_guid.IsEmpty(), "invalid_argument", "Controller state does not exist.");
                motion = job.Pin(motion_guid);
                if (std::dynamic_pointer_cast<AnimationClip>(motion) != nullptr)
                    return motion_guid;
            }
            const auto blend = std::dynamic_pointer_cast<BlendSpaceAsset>(motion);
            Require(blend != nullptr && !blend->Samples().empty() && blend->Samples().size() <= 128u,
                    "unsupported", "Expected a bounded nonempty native BlendSpace motion.");
            // Pin all inputs, including zero-weight neighbors. Selecting the first here only resolves the common binding, never a take choice.
            for (const auto &input : blend->Samples())
                job.Pin(input._clip);
            return blend->Samples().front()._clip;
        }

        void Configure(Job &job, const Body &arguments, const AnimationPreviewOptions &options)
        {
            const auto source = job.Pin(job._source);
            const auto &source_pin = job._dependencies.front();
            Require(source_pin._edit_revision == Revision(arguments, "expected_revision") &&
                    source_pin._published_revision == Revision(arguments, "expected_snapshot_revision"),
                    "asset_revision_conflict", "Preview source edit/published revision changed.");
            const Guid clip_guid = MotionClip(job, source, options);
            const auto first_clip = std::dynamic_pointer_cast<AnimationClip>(job.Pin(clip_guid));
            Require(first_clip != nullptr, "not_ready", "Preview motion Clip unavailable.");
            Ref<SkeletonAsset> skeleton;
            Ref<Render::SkeletonMesh> mesh;
            if (first_clip->Size() != 0u)
            {
                const Guid skeleton_guid = first_clip->SkeletonGuid();
                if (arguments.contains("skeleton_guid"))
                    Require(GuidField(arguments, "skeleton_guid") == skeleton_guid, "incompatible_skeleton", "Explicit Skeleton does not match the Clip.");
                skeleton = std::dynamic_pointer_cast<SkeletonAsset>(job.Pin(skeleton_guid));
                Require(skeleton != nullptr, "not_ready", "Preview Skeleton asset unavailable.");
                const Guid mesh_guid = arguments.contains("mesh_guid") ? GuidField(arguments, "mesh_guid") : first_clip->PreviewMeshGuid();
                mesh = std::dynamic_pointer_cast<Render::SkeletonMesh>(job.Pin(mesh_guid));
                Require(mesh != nullptr && mesh->SkeletonGuid() == skeleton_guid &&
                        mesh->SkeletonSnapshot().get() == skeleton.get() && mesh->GetVertexBuffer() != nullptr &&
                        mesh->SubmeshCount() > 0u && !mesh->GetIndices(0u).empty() && !mesh->BoundBox().empty(),
                        "incompatible_skeleton", "Preview mesh must be ready and bound to the exact pinned Skeleton.");
            }
            else
                Require(!arguments.contains("skeleton_guid") && !arguments.contains("mesh_guid"),
                        "invalid_argument", "Sprite preview does not accept Skeleton/mesh overrides.");
            const auto &times = Required(arguments, "times");
            Require(times.IsArray() && !times.AsArray().empty() && times.AsArray().size() <= kMaxSamples,
                    "invalid_argument", "Preview requires1..8 sample times.");
            if (const auto resolution = arguments.find("resolution"); resolution != arguments.end())
            {
                Require(resolution->second.IsArray() && resolution->second.AsArray().size() == 2u,
                        "invalid_argument", "resolution requires [width,height].");
                const auto &values = resolution->second.AsArray();
                for (const auto &value : values)
                    Require(value.IsInt() && value.AsInt() >= 32 && value.AsInt() <= 1024,
                            "invalid_argument", "Resolution dimensions must be integers32..1024.");
                job._width = static_cast<u32>(values[0u].AsUInt());
                job._height = static_cast<u32>(values[1u].AsUInt());
            }
            Require(static_cast<u64>(job._width) * job._height * times.AsArray().size() <= kMaxPixels,
                    "preview_limit", "Preview exceeds8M total pixels.");
            const AnimationAuthoring::AssetResolver resolve = [&](const Guid &guid) { return job.Pin(guid); };
            AABB framing = AABB::Infinity();
            for (const auto &time : times.AsArray())
            {
                Frame frame;
                String code, error;
                const f32 requested = Number(time);
                if (!SampleAnimationPreview(*source, job._source, options, requested, resolve,
                                            skeleton == nullptr ? nullptr : &skeleton->GetSkeleton(), frame._sample, code, error))
                    throw PreviewError(code, error);
                Require(frame._sample._pose.Size() <= 256u, "preview_limit", "Preview value receipts support at most256 joints.");
                frame._metadata = SampleValue(frame._sample, requested, options).AsObject();
                frame._metadata.emplace("status", Value("pending"));
                if (mesh != nullptr)
                {
                    Vector<Matrix4x4f> globals, palette;
                    frame._sample._pose.GetMatrixPalette(globals);
                    mesh->BuildSkinMatrixPalette(std::span<const Matrix4x4f>(globals.data(), globals.size()), palette);
                    Require(!palette.empty(), "not_ready", "Preview skin palette is empty.");
                    for (const auto &matrix : palette)
                        AABB::Encapsulate(framing, mesh->BoundBox()[0u] * matrix);
                }
                else
                {
                    const auto sprite = std::dynamic_pointer_cast<Render::Sprite>(job.Pin(frame._sample._sprite));
                    Require(sprite != nullptr && !sprite->TextureGuid().IsEmpty(), "not_ready", "Preview Sprite/texture identity unavailable.");
                    const auto texture = std::dynamic_pointer_cast<Render::Texture2D>(job.Pin(sprite->TextureGuid()));
                    Require(texture != nullptr && sprite->_texture.Get().get() == texture.get(), "not_ready", "Preview Sprite texture unavailable.");
                    const auto size = sprite->GetRenderSize();
                    Require(std::isfinite(size.x) && std::isfinite(size.y) && size.x > 0.0f && size.y > 0.0f,
                            "invalid_runtime_numeric", "Preview Sprite size invalid.");
                    AABB::Encapsulate(framing, Vector3f(-sprite->_pivot.x * size.x, -sprite->_pivot.y * size.y, 0.0f));
                    AABB::Encapsulate(framing, Vector3f((1.0f - sprite->_pivot.x) * size.x, (1.0f - sprite->_pivot.y) * size.y, 0.0f));
                }
                job._frames.push_back(std::move(frame));
            }
            for (const f32 value : {framing._min.x, framing._min.y, framing._min.z, framing._max.x, framing._max.y, framing._max.z})
                Require(std::isfinite(value) && std::abs(value) <= 100000.0f,
                        "preview_limit", "Preview framing exceeds the supported finite camera interval.");
            if (mesh != nullptr)
            {
                job._preview = MakeScope<AnimationClipPreview>();
                job._preview->SetViewportSize({static_cast<f32>(job._width), static_cast<f32>(job._height)});
                job._preview->SetShowGrid(false);
                job._preview->SetMesh(mesh.get());
                job._preview->SetFramingBounds(framing);
            }
            else
            {
                job._scene = MakeRef<SceneManagement::Scene>("AnimationSpritePreview", true);
                job._entity = job._scene->AddObject("SampledSprite");
                job._scene->GetRegister().AddComponent<ECS::SpriteRendererComponent>(job._entity);
                job._target = Render::RenderTexture::Create(job._width, job._height, "AnimationSpritePreview",
                                                          Render::ERenderTargetFormat::kDefault, false, true);
                Require(job._target != nullptr, "not_ready", "Sprite preview render target unavailable.");
                job._camera = MakeScope<Render::Camera>();
                job._camera->Type(Render::ECameraType::kOrthographic);
                job._camera->Near(0.01f);
                job._camera->Far(100.0f);
                const Vector3f center = framing.Center();
                job._camera->Position(center - Vector3f::kForward * 10.0f);
                job._camera->LookTo(Vector3f::kForward, Vector3f::kUp);
                const f32 aspect = static_cast<f32>(job._width) / job._height;
                job._camera->Size(std::max(framing.Size().x, framing.Size().y * aspect) * 1.2f);
                job._camera->OutputSize(static_cast<u16>(job._width), static_cast<u16>(job._height));
                job._camera->TargetTexture(job._target.get());
                job._camera->_anti_aliasing = Render::EAntiAliasing::kNone;
                job._camera->_is_scene_camera = false;
                job._camera->_is_render_sky_box = false;
                job._camera->ExposureMode(Render::EExposureMode::kLegacyManual);
                job._camera->MarkDirty();
                job._camera->RecalculateMatrix();
            }
            Require(job.Current(), "preview_stale", "Preview dependencies changed during preparation.");
        }

        void Prepare(Job &job)
        {
            auto &frame = job._frames[job._index];
            if (job._preview != nullptr)
            {
                const auto &clips = frame._sample._clips;
                job._preview->SetEvaluation(frame._sample._evaluation,
                    std::span<const AnimationPreviewClip>(clips.data(), clips.size()), frame._sample._seconds);
            }
            else
            {
                auto *renderer = job._scene->GetRegister().GetComponent<ECS::SpriteRendererComponent>(job._entity);
                renderer->SetSprite(frame._sample._sprite, std::dynamic_pointer_cast<Render::Sprite>(job.Pin(frame._sample._sprite)));
                job._scene->GetRegister().ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
                job._scene->PrepareForRender();
                job._camera->MarkTemporalHistoryReset();
            }
            job._prepared = true;
        }

        void Submit(Job &job)
        {
            AssetPreviewCameraSnapshot camera;
            if (job._preview != nullptr)
            {
                Require(job._preview->HasSkinningOutput(), "not_ready", "Native preview skin output unavailable; bind-pose capture is not a sampled result.");
                job._preview->RenderIfPending();
                if (!job._preview->ReadCamera(camera))
                    return;
                job._target = std::dynamic_pointer_cast<Render::RenderTexture>(job._preview->GetRenderTexture()->SharedFromThis());
            }
            else
            {
                camera._position = job._camera->Position();
                camera._target = camera._position + Vector3f::kForward * 10.0f;
                camera._forward = job._camera->Forward();
                camera._near_plane = job._camera->Near();
                camera._far_plane = job._camera->Far();
                camera._width = job._width;
                camera._height = job._height;
            }
            Require(job._target != nullptr, "not_ready", "Preview target unavailable.");
            Body camera_value{{"position", VectorValue(camera._position)}, {"target", VectorValue(camera._target)},
                {"forward", VectorValue(camera._forward)}, {"model_center", VectorValue(camera._model_center)},
                {"near", Value(camera._near_plane)}, {"far", Value(camera._far_plane)},
                {"projection", Value(job._preview != nullptr ? "perspective" : "orthographic")}};
            if (job._preview != nullptr)
                camera_value.emplace("vertical_fov_degrees", Value(camera._vertical_fov_degrees));
            else
                camera_value.emplace("orthographic_width", Value(job._camera->Size()));
            job._frames[job._index]._metadata.emplace("camera", Value(std::move(camera_value)));
            job._frames[job._index]._metadata.emplace("resolution", Value(Array{Value(camera._width), Value(camera._height)}));
            Render::ImageCaptureSequenceDesc capture;
            capture._output_directory = (job._directory / std::format("sample_{:02}", job._index)).wstring();
            Require(Within(job._directory, fs::path(capture._output_directory)), "path_not_allowed", "Sample escaped its request directory.");
            capture._output_format = Render::EImageCaptureOutputFormat::kPng;
            capture._file_prefix = "capture";
            capture._tone_map_hdr = false;
            capture._max_in_flight_bytes = 64ull * 1024ull * 1024ull;
            job._image_session = Render::ImageCaptureService::BeginSequence(capture);
            Require(job._image_session != 0u, "capture_start_failed", "ImageCaptureService rejected the preview.");
            const auto image_id = job._image_session;
            const Ref<Render::RenderTexture> target = job._target;
            const std::weak_ptr<std::atomic<bool>> weak_token(job._token);
            const auto current = [weak_token]()
            {
                const auto token = weak_token.lock();
                return token != nullptr && token->load(std::memory_order_acquire);
            };
            if (job._preview != nullptr)
            {
                auto commands = Render::CommandBufferPool::Get("AnimationPreviewCapture");
                Render::ImageCaptureTextureDesc texture;
                texture._debug_name = "AnimationPreview3D";
                texture._has_explicit_restore_state = true;
                texture._restore_state = Render::EResourceState::kAllShaderResource;
                // The native 3D preview renders before frame admission; keep this standalone diagnostic identity explicit.
                const u64 legacy_backend_progress = Render::GraphicsContext::Get().GetFrameCount();
                const bool accepted = Render::ImageCaptureService::TryCapture(image_id, *commands, target.get(), texture,
                    legacy_backend_progress, Render::EImageCaptureFrameDomain::kLegacyBackendProgress);
                if (accepted)
                {
                    job._render_frame->store(legacy_backend_progress, std::memory_order_release);
                    Render::GraphicsContext::Get().ExecuteCommandBuffer(commands);
                }
                Render::CommandBufferPool::Release(commands);
                Require(accepted, "capture_start_failed", "ImageCaptureService rejected the rendered preview texture.");
            }
            else
            {
                const auto render_frame = job._render_frame;
                auto settings = Render::MakeCameraRenderRequest();
                settings._enable_shadows = false;
                settings._force_deferred_lit = true;
                settings._override_background = true;
                settings._background_color = Color(0.04f, 0.04f, 0.04f, 1.0f);
                settings._override_exposure = true;
                settings._exposure_ev = 0.0f;
                const u64 sequence = Render::RenderPipeline::Instance()->SubmitCapture(
                    std::static_pointer_cast<const SceneManagement::Scene>(job._scene), *job._camera, settings,
                    [image_id, target, current, render_frame](Render::RDG::RenderGraph &graph, Render::RDG::RGHandle color,
                                                            Render::RenderPassContext &context)
                    {
                        if (!current())
                            return;
                        render_frame->store(context._frame._frame_index, std::memory_order_release);
                        if (!color.IsValid())
                        {
                            Render::ImageCaptureService::ReportError(image_id, "Sprite preview final color unavailable.");
                            return;
                        }
                        graph.AddPass("AnimationSpriteCapture", Render::RDG::PassDesc{Render::RDG::EPassType::kCopy},
                            [color](Render::RDG::RenderGraphBuilder &builder) { builder.Read(color, Render::EResourceUsage::kCopySrc); },
                            [image_id, target, current, color](Render::RDG::RenderGraph &render_graph, Render::CommandBuffer *commands,
                                                               const Render::RenderPassContext &data)
                            {
                                if (!current())
                                    return;
                                auto *texture = render_graph.Resolve<Render::Texture>(color);
                                Render::ImageCaptureTextureDesc description;
                                description._debug_name = "AnimationPreviewSprite";
                                description._has_explicit_restore_state = true;
                                description._restore_state = Render::EResourceState::kAllShaderResource;
                                if (texture == nullptr ||
                                    !Render::ImageCaptureService::TryCapture(image_id, *commands, texture, description, data._frame._frame_index))
                                    Render::ImageCaptureService::ReportError(image_id, "Sprite preview readback rejected.");
                            });
                    }, current);
                Require(sequence != 0u, "preview_render_rejected", "Independent Sprite view rejected.");
            }
            job._frames[job._index]._metadata["status"] = Value("capturing");
            job._status = "capturing";
            job._submitted = true;
        }
    }

    struct AutomationAnimationPreviewService::State
    {
        std::deque<std::unique_ptr<Job>> _jobs;
        bool _closed = false;
    };

    AutomationAnimationPreviewService::AutomationAnimationPreviewService() : _state(std::make_unique<State>()) {}
    AutomationAnimationPreviewService::~AutomationAnimationPreviewService() { Shutdown(); }

    void AutomationAnimationPreviewService::Register(EditorAutomationRegistry &registry)
    {
        const auto add = [&](const char *name, EAutomationPermission permission, AutomationHandler handler, bool start, bool read)
        {
            AutomationMethodDesc method;
            method._name = name;
            method._description = "Isolated native animation preview; bounded asynchronous render/capture with exact project/dependency identity.";
            method._permission = permission;
            method._input_schema.AddParam("project_guid", "Exact currently opened project GUID.", EAutomationValueType::kGuid, true);
            if (start)
            {
                method._input_schema.AddParam("asset_guid", "Ready Clip/Controller/BlendSpace GUID.", EAutomationValueType::kGuid, true);
                method._input_schema.AddParam("expected_revision", "Current source edit revision.", EAutomationValueType::kInteger, true);
                method._input_schema.AddParam("expected_snapshot_revision", "Current source published revision.", EAutomationValueType::kInteger, true);
                method._input_schema.AddParam("times", "1..8 finite native sample times.", EAutomationValueType::kArray, true);
                method._input_schema.AddParam("units", "s or normalized; Controller samples use state clock.", EAutomationValueType::kString, true);
                method._input_schema.AddParam("state", "Explicit Controller state, required for Controller.", EAutomationValueType::kString);
                method._input_schema.AddParam("parameters", "Typed Controller name/type/value array.", EAutomationValueType::kArray);
                method._input_schema.AddParam("blend_position", "Direct BlendSpace [x,y].", EAutomationValueType::kArray);
                method._input_schema.AddParam("loop", "Wrap policy; default false including the100% endpoint.", EAutomationValueType::kBool);
                method._input_schema.AddParam("skeleton_guid", "Optional exact matching Skeleton identity.", EAutomationValueType::kGuid);
                method._input_schema.AddParam("mesh_guid", "Optional ready matching preview SkeletonMesh.", EAutomationValueType::kGuid);
                method._input_schema.AddParam("resolution", "[width,height],32..1024, at most8M total pixels.", EAutomationValueType::kArray);
            }
            else
            {
                method._input_schema.AddParam("request_id", "Opaque ID from this service instance.", EAutomationValueType::kGuid, true);
                if (read)
                {
                    method._input_schema.AddParam("sample_index", "Completed sample index.", EAutomationValueType::kInteger, true);
                    method._input_schema.AddParam("max_bytes", "Optional read limit1..8MiB.", EAutomationValueType::kInteger);
                }
            }
            registry.Register(name, std::move(method), std::move(handler));
        };
        add("animation.preview", EAutomationPermission::kSafeWrite,
            [this](EditorAutomationContext &, const Body &arguments) { return Preview(arguments); }, true, false);
        add("animation.preview_status", EAutomationPermission::kReadOnly,
            [this](EditorAutomationContext &, const Body &arguments) { return Query(arguments, false, false); }, false, false);
        add("animation.preview_read", EAutomationPermission::kReadOnly,
            [this](EditorAutomationContext &, const Body &arguments) { return Query(arguments, true, false); }, false, true);
        add("animation.preview_cancel", EAutomationPermission::kSafeWrite,
            [this](EditorAutomationContext &, const Body &arguments) { return Query(arguments, false, true); }, false, false);
    }

    AutomationResult AutomationAnimationPreviewService::Preview(const Body &arguments)
    {
        try
        {
            Require(!_state->_closed, "preview_closed", "Preview owner is shut down.");
            Fields(arguments, {"project_guid", "asset_guid", "expected_revision", "expected_snapshot_revision", "times", "units", "state",
                               "parameters", "blend_position", "loop", "skeleton_guid", "mesh_guid", "resolution"});
            const auto options = Options(arguments);
            Require(Application::Instance() != nullptr && Application::IsMainThread(), "main_thread_required", "Preview requires the Editor owner thread.");
            Require(ProjectManager::Get().HasOpenedProject(), "project_not_open", "Preview requires an opened project.");
            const auto &project = ProjectManager::Get().CurrentProject();
            const Guid project_guid = GuidField(arguments, "project_guid");
            Require(project_guid == project.Descriptor()._project_guid, "preview_project_mismatch", "Preview project does not match the current project.");
            for (const auto &job : _state->_jobs)
                Require(!job->Active() && job->_resources_released, "preview_busy", "An animation preview is active or retiring.");
            Require(Render::RenderPipeline::Instance() != nullptr, "not_ready", "Preview rendering is not initialized.");
            auto job = std::make_unique<Job>();
            job->_id = Guid::Generate();
            job->_project = project_guid;
            job->_source = GuidField(arguments, "asset_guid");
            job->_root = fs::path(project.RootDirectory()).lexically_normal();
            job->_directory = job->_root / "Saved" / "Automation" / "AnimationPreview" / job->_id.ToString();
            Require(Within(job->_root, job->_directory), "path_not_allowed", "Preview output escaped its project.");
            Configure(*job, arguments, options);
            auto result = AutomationResult::Ok(Value(job->Status()));
            while (_state->_jobs.size() >= kMaxRetained)
                _state->_jobs.pop_front();
            _state->_jobs.push_back(std::move(job));
            return result;
        }
        catch (const PreviewError &error)
        {
            return AutomationResult::Fail(error._code, error.what());
        }
    }

    AutomationResult AutomationAnimationPreviewService::Query(const Body &arguments, bool read, bool cancel)
    {
        try
        {
            Require(!_state->_closed, "preview_closed", "Preview owner is shut down.");
            Require(Application::Instance() != nullptr && Application::IsMainThread(), "main_thread_required", "Preview requires the Editor owner thread.");
            if (read)
                Fields(arguments, {"project_guid", "request_id", "sample_index", "max_bytes"});
            else
                Fields(arguments, {"project_guid", "request_id"});
            const Guid id = GuidField(arguments, "request_id");
            const Guid project = GuidField(arguments, "project_guid");
            const auto found = std::find_if(_state->_jobs.begin(), _state->_jobs.end(), [&](const auto &job) { return job->_id == id; });
            Require(found != _state->_jobs.end(), "preview_not_found", "Preview request is absent or retired.");
            Job &job = **found;
            Require(job._project == project, "preview_project_mismatch", "Request belongs to another project.");
            if (cancel && job.Active())
            {
                job.Finish("cancelled", "cancelled", "Preview cancelled by its owner.");
                job.Release();
            }
            Require(job.Current(), "preview_stale", "Preview project or a dependency edit/published identity changed.");
            if (!read)
                return AutomationResult::Ok(Value(job.Status()));
            const auto &index = Required(arguments, "sample_index");
            Require(index.IsInt() && index.AsInt() >= 0 && index.AsUInt() < job._frames.size(), "invalid_argument", "Invalid sample_index.");
            const auto &frame = job._frames[static_cast<size_t>(index.AsUInt())];
            Require(job._status == "completed" && !frame._path.empty(), "capture_not_ready", "Preview is not completely captured.");
            u64 limit = kMaxReadBytes;
            if (const auto maximum = arguments.find("max_bytes"); maximum != arguments.end())
            {
                Require(maximum->second.IsInt() && maximum->second.AsInt() > 0 && maximum->second.AsUInt() <= kMaxReadBytes,
                        "invalid_argument", "max_bytes must be1..8MiB.");
                limit = maximum->second.AsUInt();
            }
            Require(Within(job._directory, frame._path) && Within(job._root, job._directory), "path_not_allowed", "Preview file escaped its project/request.");
            const auto bytes = ReadPng(frame._path, limit);
            Require(Build::RuntimeSuiteReader::Sha256File(frame._path.wstring()) == frame._sha256 && bytes.size() == frame._size,
                    "capture_image_changed", "Preview file changed after its receipt.");
            return AutomationResult::Ok(Value(Body{{"request_id", Value(id.ToString())}, {"sample_index", Value(index.AsUInt())},
                {"mime_type", Value("image/png")}, {"sha256", Value(frame._sha256)}, {"byte_count", Value(frame._size)},
                {"image_base64", Value(Base64(bytes))}}));
        }
        catch (const PreviewError &error)
        {
            return AutomationResult::Fail(error._code, error.what());
        }
    }

    void AutomationAnimationPreviewService::Tick()
    {
        if (_state->_closed)
            return;
        for (auto &owner : _state->_jobs)
        {
            Job &job = *owner;
            try
            {
                if (!job.Active())
                {
                    job.Release();
                    continue;
                }
                Require(job.Current(), "preview_stale", "Preview project or dependency changed before capture completion.");
                Require(std::chrono::steady_clock::now() - job._started < std::chrono::seconds(60), "preview_timeout", "Preview exceeded60 seconds.");
                if (!job._submitted)
                    continue;
                const auto status = Render::ImageCaptureService::GetStatus(job._image_session);
                Require(status._state != Render::EImageCaptureState::kFailed && status._state != Render::EImageCaptureState::kCancelled,
                        "capture_failed", status._error.empty() ? "Preview image capture failed/cancelled." : status._error.c_str());
                if (status._state != Render::EImageCaptureState::kCompleted)
                    continue;
                auto &frame = job._frames[job._index];
                frame._path = job._directory / std::format("sample_{:02}", job._index) /
                    std::format("session_{}", job._image_session) / "capture_0000.png";
                Require(Within(job._directory, frame._path), "path_not_allowed", "Completed preview escaped its request directory.");
                const auto bytes = ReadPng(frame._path, kMaxReadBytes);
                frame._size = bytes.size();
                frame._sha256 = Build::RuntimeSuiteReader::Sha256File(frame._path.wstring());
                Require(frame._sha256.size() == 64u, "capture_image_invalid", "Preview PNG hash unavailable.");
                frame._metadata["status"] = Value("completed");
                frame._metadata.emplace("image_session_id", Value(job._image_session));
                frame._metadata.emplace("render_frame", Value(job._render_frame->load(std::memory_order_acquire)));
                frame._metadata.emplace("image_path", Value(frame._path.generic_string()));
                frame._metadata.emplace("sha256", Value(frame._sha256));
                frame._metadata.emplace("byte_count", Value(frame._size));
                Render::ImageCaptureService::ReleaseSession(job._image_session);
                job._image_session = 0u;
                job._prepared = job._submitted = false;
                ++job._index;
                if (job._index == job._frames.size())
                    job.Finish("completed");
                job.Release();
            }
            catch (const PreviewError &error)
            {
                job.Finish("failed", error._code, error.what());
                job.Release();
            }
        }
    }

    void AutomationAnimationPreviewService::BeforeRender()
    {
        if (_state->_closed)
            return;
        for (auto &owner : _state->_jobs)
        {
            Job &job = *owner;
            if (!job.Active() || job._submitted)
                continue;
            try
            {
                Require(job.Current(), "preview_stale", "Preview dependency changed before rendering.");
                if (!job._prepared)
                    Prepare(job);
                Submit(job);
            }
            catch (const PreviewError &error)
            {
                job.Finish("failed", error._code, error.what());
                job.Release();
            }
        }
    }

    void AutomationAnimationPreviewService::Shutdown()
    {
        if (_state == nullptr || _state->_closed)
            return;
        _state->_closed = true;
        for (auto &job : _state->_jobs)
        {
            if (job->Active())
                job->Finish("cancelled", "preview_closed", "Editor preview owner shut down.");
            job->Release();
        }
        _state->_jobs.clear();
    }
}
