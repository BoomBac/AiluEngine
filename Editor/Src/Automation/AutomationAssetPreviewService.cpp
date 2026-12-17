#include "Automation/AutomationAssetPreviewService.h"
#include "Automation/AutomationAssetService.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Project/ProjectManager.h"
#include "Render/2D/Sprite.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/AssetPreviewGenerator.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <stdexcept>

namespace Ailu::Editor
{
    namespace
    {
        namespace fs = std::filesystem;
        using Value = AutomationValue;
        using Body = AutomationObject;
        constexpr u64 kMaxBytes = 8ull * 1024ull * 1024ull;
        constexpr size_t kRetained = 8u;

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
            Require(found != arguments.end(), "invalid_argument", "Required preview field missing.");
            return found->second;
        }

        Guid GuidField(const Body &arguments, const char *name)
        {
            const auto &value = Required(arguments, name);
            Require(value.IsString(), "invalid_argument", "Expected canonical GUID.");
            Guid guid(value.AsString());
            Require(guid.IsValid() && !guid.IsEmpty() && guid.ToString() == value.AsString(), "invalid_argument", "Expected canonical GUID.");
            return guid;
        }

        u64 Integer(const Value &value)
        {
            Require(value.IsInt() && value.AsInt(-1) >= 0, "invalid_argument", "Expected nonnegative integer.");
            return value.AsUInt();
        }

        void Fields(const Body &arguments, std::initializer_list<StringView> allowed)
        {
            for (const auto &[name, value] : arguments)
            {
                (void)value;
                Require(std::find(allowed.begin(), allowed.end(), StringView(name)) != allowed.end(), "invalid_argument", "Unknown preview field.");
            }
        }

        bool Within(const fs::path &root, const fs::path &path)
        {
            std::error_code error;
            const auto base = fs::weakly_canonical(root, error);
            if (error || base.empty() || base == base.root_path())
                return false;
            const auto target = fs::weakly_canonical(path, error);
            if (error)
                return false;
            const auto relative = target.lexically_relative(base);
            return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
        }

        Vector<u8> ReadPng(const fs::path &path, u64 limit)
        {
            std::error_code error;
            const u64 size = fs::file_size(path, error);
            Require(!error && size >= 8u && size <= limit, "capture_image_invalid", "PNG unavailable or too large.");
            Vector<u8> bytes(static_cast<size_t>(size));
            std::ifstream file(path, std::ios::binary);
            Require(file && static_cast<bool>(file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))),
                    "capture_image_invalid", "PNG read failed.");
            constexpr std::array<u8, 8u> kSignature{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
            Require(std::equal(kSignature.begin(), kSignature.end(), bytes.begin()), "capture_image_invalid", "Invalid PNG signature.");
            return bytes;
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

        struct Job
        {
            Guid _id, _project, _asset;
            fs::path _root, _directory, _path;
            String _source_hash, _sha256, _status = "pending", _error_code, _error;
            u64 _revision = 0u, _snapshot_revision = 0u, _size = 0u;
            u32 _resolution = 256u;
            bool _source_matches = false;
            AssetLoadTicket _load;
            Ref<Object> _object;
            Ref<Render::Sprite> _texture_preview;
            Ref<Render::RenderTexture> _target;
            Render::ImageCaptureSessionId _capture = 0u;
            std::chrono::steady_clock::time_point _started = std::chrono::steady_clock::now();

            bool Active() const { return _status == "pending" || _status == "capturing"; }

            bool Current(bool check_snapshot = true, bool check_source = true) const
            {
                auto &manager = ProjectManager::Get();
                if (!manager.HasOpenedProject() || manager.CurrentProject().Descriptor()._project_guid != _project ||
                    fs::path(manager.CurrentProject().RootDirectory()).lexically_normal() != _root)
                    return false;
                auto &resources = AssetSystem::Get();
                const auto record = resources.Database().Find(_asset);
                if (!record || resources.Authoring().EditState(_asset)._revision != _revision ||
                    (check_snapshot && resources.GetHandle<Object>(_asset).GetRevision() != _snapshot_revision))
                    return false;
                if (!check_source)
                    return true;
                const auto hash = AutomationAssetService::CatalogSourceHash(*record);
                return hash && *hash == _source_hash;
            }

            Body Status() const
            {
                return Body{{"request_id", Value(_id.ToString())}, {"asset_guid", Value(_asset.ToString())}, {"status", Value(_status)},
                    {"revision", Value(_revision)}, {"snapshot_revision", Value(_snapshot_revision)}, {"source_hash", Value(_source_hash)}, {"source_match", Value(_source_matches ? "matched" : "unknown")},
                    {"error_code", Value(_error_code)}, {"error", Value(_error)}};
            }

            void Finish(const char *status, String code = {}, String error = {})
            {
                _status = status;
                _error_code = std::move(code);
                _error = std::move(error);
                if (_capture != 0u)
                {
                    if (_status != "completed")
                        Render::ImageCaptureService::Cancel(_capture);
                    Render::ImageCaptureService::ReleaseSession(_capture);
                    _capture = 0u;
                }
                if (_load)
                {
                    AssetSystem::Get().ReleaseLoad(_load);
                    _load = {};
                }
                _target.reset();
                _texture_preview.reset();
                _object.reset();
            }
        };
    }

    struct AutomationAssetPreviewService::State
    {
        std::deque<std::unique_ptr<Job>> _jobs;
        bool _closed = false;
    };

    AutomationAssetPreviewService::AutomationAssetPreviewService() : _state(std::make_unique<State>()) {}
    AutomationAssetPreviewService::~AutomationAssetPreviewService() { Shutdown(); }

    void AutomationAssetPreviewService::Register(EditorAutomationRegistry &registry)
    {
        const auto add = [&](const char *name, EAutomationPermission permission, bool start, bool read, bool cancel)
        {
            AutomationMethodDesc method;
            method._name = name;
            method._description = "Bounded isolated native asset thumbnail with source and published revision proof.";
            method._permission = permission;
            method._input_schema.AddParam("project_guid", "Exact open project GUID.", EAutomationValueType::kGuid, true);
            if (start)
            {
                method._input_schema.AddParam("asset_guid", "Exact asset GUID.", EAutomationValueType::kGuid, true);
                method._input_schema.AddParam("expected_revision", "Current edit revision.", EAutomationValueType::kInteger, true);
                method._input_schema.AddParam("expected_snapshot_revision", "Current published revision.", EAutomationValueType::kInteger, true);
                method._input_schema.AddParam("resolution", "Square thumbnail size: 128 or 256.", EAutomationValueType::kInteger);
            }
            else
            {
                method._input_schema.AddParam("request_id", "Opaque preview request GUID.", EAutomationValueType::kGuid, true);
                if (read)
                    method._input_schema.AddParam("max_bytes", "Maximum PNG bytes, up to 8 MiB.", EAutomationValueType::kInteger);
            }
            registry.Register(name, std::move(method), [this, start, read, cancel](EditorAutomationContext &, const Body &arguments)
            {
                return start ? Request(arguments) : Query(arguments, read, cancel);
            });
        };
        add("asset.preview", EAutomationPermission::kSafeWrite, true, false, false);
        add("asset.preview_status", EAutomationPermission::kReadOnly, false, false, false);
        add("asset.preview_read", EAutomationPermission::kReadOnly, false, true, false);
        add("asset.preview_cancel", EAutomationPermission::kSafeWrite, false, false, true);
    }

    AutomationResult AutomationAssetPreviewService::Request(const Body &arguments)
    {
        try
        {
            Require(!_state->_closed && Application::Instance() != nullptr && Application::IsMainThread(),
                    "main_thread_required", "Preview requires the active Editor owner thread.");
            Fields(arguments, {"project_guid", "asset_guid", "expected_revision", "expected_snapshot_revision", "resolution"});
            auto &manager = ProjectManager::Get();
            const Guid project = GuidField(arguments, "project_guid");
            Require(manager.HasOpenedProject() && manager.CurrentProject().Descriptor()._project_guid == project,
                    "preview_project_mismatch", "Open project does not match.");
            auto job = std::make_unique<Job>();
            job->_id = Guid::Generate();
            job->_project = project;
            job->_asset = GuidField(arguments, "asset_guid");
            job->_revision = Integer(Required(arguments, "expected_revision"));
            job->_snapshot_revision = Integer(Required(arguments, "expected_snapshot_revision"));
            if (const auto resolution = arguments.find("resolution"); resolution != arguments.end())
            {
                const u64 size = Integer(resolution->second);
                Require(size == 128u || size == 256u, "invalid_argument", "Resolution must be 128 or 256.");
                job->_resolution = static_cast<u32>(size);
            }
            job->_root = fs::path(manager.CurrentProject().RootDirectory()).lexically_normal();
            job->_directory = job->_root / "Saved" / "Automation" / "AssetPreview" / job->_id.ToString();
            Require(Within(job->_root, job->_directory), "path_not_allowed", "Preview escaped project.");
            auto &resources = AssetSystem::Get();
            const auto record = resources.Database().Find(job->_asset);
            Require(record.has_value(), "asset_not_found", "Asset not found.");
            Require(record->_type == Render::Mesh::StaticType() || record->_type == Render::Material::StaticType() ||
                    record->_type == Render::Sprite::StaticType() || record->_type == Render::Texture2D::StaticType(),
                    "preview_unsupported", "Only Mesh, Material, Sprite and Texture2D have native previews.");
            const auto hash = AutomationAssetService::CatalogSourceHash(*record);
            Require(hash.has_value(), "preview_proof_unavailable", "Asset source proof is unavailable.");
            job->_source_hash = *hash;
            Require(job->Current(), "preview_stale", "Asset revision or source proof changed.");
            for (const auto &existing : _state->_jobs)
            {
                if (existing->_status == "completed" && existing->_project == project && existing->_asset == job->_asset &&
                    existing->_revision == job->_revision && existing->_snapshot_revision == job->_snapshot_revision &&
                    existing->_source_hash == job->_source_hash && existing->_resolution == job->_resolution)
                    return AutomationResult::Ok(Value(existing->Status()));
                Require(!existing->Active(), "preview_busy", "One asset preview is already active.");
            }
            while (_state->_jobs.size() >= kRetained)
                _state->_jobs.pop_front();
            job->_load = resources.RequestLoad(job->_asset, record->_type);
            Require(static_cast<bool>(job->_load), "asset_load_failed", "Asset load was rejected.");
            auto result = AutomationResult::Ok(Value(job->Status()));
            _state->_jobs.push_back(std::move(job));
            return result;
        }
        catch (const PreviewError &error)
        {
            return AutomationResult::Fail(error._code, error.what());
        }
    }

    AutomationResult AutomationAssetPreviewService::Query(const Body &arguments, bool read, bool cancel)
    {
        try
        {
            Require(!_state->_closed && Application::Instance() != nullptr && Application::IsMainThread(),
                    "main_thread_required", "Preview requires the active Editor owner thread.");
            if (read)
                Fields(arguments, {"project_guid", "request_id", "max_bytes"});
            else
                Fields(arguments, {"project_guid", "request_id"});
            const Guid project = GuidField(arguments, "project_guid"), id = GuidField(arguments, "request_id");
            const auto found = std::find_if(_state->_jobs.begin(), _state->_jobs.end(), [&](const auto &job) { return job->_id == id; });
            Require(found != _state->_jobs.end() && (*found)->_project == project, "preview_not_found", "Preview request not found.");
            Job &job = **found;
            if (cancel && job.Active())
                job.Finish("cancelled", "cancelled", "Preview cancelled.");
            if (!read)
                return AutomationResult::Ok(Value(job.Status()));
            Require(job.Current(), "preview_stale", "Asset source or revision changed.");
            Require(job._status == "completed" && Within(job._root, job._path) && Within(job._directory, job._path),
                    "capture_not_ready", "Preview is not completed.");
            u64 limit = kMaxBytes;
            if (const auto maximum = arguments.find("max_bytes"); maximum != arguments.end())
                limit = Integer(maximum->second);
            Require(limit > 0u && limit <= kMaxBytes, "invalid_argument", "max_bytes exceeds the allowed range.");
            const auto bytes = ReadPng(job._path, limit);
            Require(bytes.size() == job._size && Build::RuntimeSuiteReader::Sha256File(job._path.wstring()) == job._sha256,
                    "capture_image_changed", "Preview PNG changed.");
            return AutomationResult::Ok(Value(Body{{"request_id", Value(id.ToString())}, {"mime_type", Value("image/png")},
                {"sha256", Value(job._sha256)}, {"byte_count", Value(job._size)}, {"image_base64", Value(Base64(bytes))}}));
        }
        catch (const PreviewError &error)
        {
            return AutomationResult::Fail(error._code, error.what());
        }
    }

    void AutomationAssetPreviewService::Tick()
    {
        if (_state->_closed)
            return;
        for (auto &owner : _state->_jobs)
        {
            Job &job = *owner;
            if (!job.Active())
                continue;
            try
            {
                Require(std::chrono::steady_clock::now() - job._started < std::chrono::seconds(60), "preview_timeout", "Preview deadline exceeded.");
                Require(job.Current(false, false), "preview_stale", "Asset edit or project changed.");
                if (job._load && !job._object)
                {
                    const auto load = AssetSystem::Get().QueryLoad(job._load);
                    Require(load._state != EAssetRequestState::kFailed && load._state != EAssetRequestState::kCancelled,
                            "asset_load_failed", "Asset loading failed.");
                    if (load._state != EAssetRequestState::kReady)
                        continue;
                    auto &resources = AssetSystem::Get();
                    const auto handle = resources.GetHandle<Object>(job._asset);
                    // A previously unloaded asset gets its first published revision during this request.
                    if (job._snapshot_revision == 0u)
                        job._snapshot_revision = handle.GetRevision();
                    Require(job.Current() && handle.Resolve().get() == load._object.get(),
                            "preview_stale", "Loaded asset identity or source changed.");
                    job._object = load._object;
                    Require(job._object != nullptr, "asset_load_failed", "Loaded asset is missing.");
                    AssetSystem::Get().ReleaseLoad(job._load);
                    job._load = {};
                }
                if (job._capture == 0u)
                    continue;
                const auto status = Render::ImageCaptureService::GetStatus(job._capture);
                Require(status._state != Render::EImageCaptureState::kFailed && status._state != Render::EImageCaptureState::kCancelled,
                        "capture_failed", "Native capture failed.");
                if (status._state != Render::EImageCaptureState::kCompleted)
                    continue;
                Require(job.Current(), "preview_stale", "Asset source or revision changed during capture.");
                job._path = job._directory / std::format("session_{}", job._capture) / "preview_0000.png";
                Require(Within(job._directory, job._path), "path_not_allowed", "Preview escaped its request directory.");
                const auto bytes = ReadPng(job._path, kMaxBytes);
                job._size = bytes.size();
                job._sha256 = Build::RuntimeSuiteReader::Sha256File(job._path.wstring());
                Require(job._sha256.size() == 64u, "capture_image_invalid", "PNG hash unavailable.");
                const auto record = AssetSystem::Get().Database().Find(job._asset);
                job._source_matches = record && AutomationAssetService::CatalogSnapshotSourceMatches(*record);
                Require(job.Current(), "preview_stale", "Asset source changed during snapshot verification.");
                job.Finish("completed");
            }
            catch (const PreviewError &error)
            {
                job.Finish("failed", error._code, error.what());
            }
        }
    }

    void AutomationAssetPreviewService::BeforeRender()
    {
        if (_state->_closed)
            return;
        for (auto &owner : _state->_jobs)
        {
            Job &job = *owner;
            if (!job.Active() || !job._object || job._capture != 0u)
                continue;
            try
            {
                Require(job.Current(), "preview_stale", "Asset source or revision changed.");
                bool ready = false;
                if (auto mesh = std::dynamic_pointer_cast<Render::Mesh>(job._object))
                    ready = AssetPreviewGenerator::GeneratorMeshSnapshot(job._resolution, job._resolution, mesh.get(), job._target);
                else if (auto material = std::dynamic_pointer_cast<Render::Material>(job._object))
                    ready = AssetPreviewGenerator::GeneratorMaterialSnapshot(job._resolution, job._resolution, material.get(), job._target);
                else if (auto sprite = std::dynamic_pointer_cast<Render::Sprite>(job._object))
                    ready = AssetPreviewGenerator::GeneratorSpriteSnapshot(job._resolution, job._resolution, sprite.get(), job._target);
                else if (auto texture = std::dynamic_pointer_cast<Render::Texture2D>(job._object))
                {
                    if (!job._texture_preview)
                    {
                        job._texture_preview = MakeRef<Render::Sprite>("TexturePreview");
                        job._texture_preview->SetTexture(texture);
                    }
                    ready = AssetPreviewGenerator::GeneratorSpriteSnapshot(job._resolution, job._resolution,
                                                                            job._texture_preview.get(), job._target);
                }
                else
                    throw PreviewError("preview_unsupported", "Asset type cannot be rendered.");
                if (!ready || !job._target)
                    continue;
                Render::ImageCaptureSequenceDesc capture;
                capture._output_directory = job._directory.wstring();
                capture._output_format = Render::EImageCaptureOutputFormat::kPng;
                capture._file_prefix = "preview";
                capture._tone_map_hdr = false;
                capture._max_in_flight_bytes = 16ull * 1024ull * 1024ull;
                job._capture = Render::ImageCaptureService::BeginSequence(capture);
                Require(job._capture != 0u, "capture_start_failed", "Capture rejected.");
                auto commands = Render::CommandBufferPool::Get("AssetPreviewCapture");
                Render::ImageCaptureTextureDesc texture;
                texture._debug_name = "AssetPreview";
                texture._has_explicit_restore_state = true;
                texture._restore_state = Render::EResourceState::kAllShaderResource;
                const bool accepted = Render::ImageCaptureService::TryCapture(job._capture, *commands, job._target.get(), texture,
                    Render::GraphicsContext::Get().GetFrameCount(), Render::EImageCaptureFrameDomain::kLegacyBackendProgress);
                if (accepted)
                    Render::GraphicsContext::Get().ExecuteCommandBuffer(commands);
                Render::CommandBufferPool::Release(commands);
                Require(accepted, "capture_start_failed", "Capture readback rejected.");
                job._status = "capturing";
            }
            catch (const PreviewError &error)
            {
                job.Finish("failed", error._code, error.what());
            }
        }
    }

    void AutomationAssetPreviewService::Shutdown()
    {
        if (!_state || _state->_closed)
            return;
        _state->_closed = true;
        for (auto &job : _state->_jobs)
            if (job->Active())
                job->Finish("cancelled", "preview_closed", "Editor preview owner shut down.");
        _state->_jobs.clear();
    }
}
