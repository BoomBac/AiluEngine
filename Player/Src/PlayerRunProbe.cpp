#include "PlayerRunProbe.h"
#include "PlayerApp.h"

#include "Assets/AssetPersistence.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Script/ScriptSystem.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Terrain/TerrainRenderer.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Scene/Scene.h"

#include <document.h>
#include <stringbuffer.h>
#include <writer.h>
#include <Windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <fstream>
#include <format>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace Ailu
{
    namespace
    {
        namespace fs = std::filesystem;
        using Json = rapidjson::Document;
        using Clock = std::chrono::steady_clock;

        void AddString(Json &document, const char *key, StringView text)
        {
            auto &allocator = document.GetAllocator();
            rapidjson::Value value;
            const String copy(text);
            value.SetString(copy.c_str(), static_cast<rapidjson::SizeType>(copy.size()), allocator);
            document.AddMember(rapidjson::Value(key, allocator), value, allocator);
        }

        String JsonText(const Json &document)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            if (!document.Accept(writer) || !writer.IsComplete()) throw std::runtime_error("Probe JSON serialization failed");
            return String(buffer.GetString(), buffer.GetSize()) + "\n";
        }

        void WriteJson(const Path &path, const Json &document)
        {
            const String text = JsonText(document);
            // A polling reader can briefly deny ReplaceFile on Windows; persistent IO errors still fail the probe.
            for (u32 attempt = 0u; attempt < 5u; ++attempt)
            {
                if (SaveAssetTextAtomically(text, path)) return;
                if (attempt < 4u) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            throw std::runtime_error("Cannot atomically write probe evidence: " + PathUtils::ToUtf8(path));
        }

        bool ReadJson(const Path &path, Json &document)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            if (!input) return false;
            const auto size = input.tellg();
            if (size <= 0 || size > 1024 * 1024) return false;
            String text(static_cast<size_t>(size), '\0');
            input.seekg(0);
            if (!input.read(text.data(), static_cast<std::streamsize>(text.size()))) return false;
            document.Parse(text.data(), text.size());
            return !document.HasParseError() && document.IsObject();
        }

        bool SafeId(StringView value)
        {
            if (value.empty() || value.size() > 80u) return false;
            for (const unsigned char character : value)
                if (!((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                      (character >= '0' && character <= '9') || character == '_' || character == '-')) return false;
            String lower(value);
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            if (lower == "con" || lower == "prn" || lower == "aux" || lower == "nul") return false;
            return !(lower.size() == 4u && (lower.starts_with("com") || lower.starts_with("lpt")) && lower[3] >= '1' && lower[3] <= '9');
        }

        bool IsWithin(const Path &root, const Path &candidate)
        {
            auto current = candidate.begin();
            for (auto part = root.begin(); part != root.end(); ++part, ++current)
            {
                if (current == candidate.end()) return false;
                WString left = part->wstring(), right = current->wstring();
                std::transform(left.begin(), left.end(), left.begin(), std::towlower);
                std::transform(right.begin(), right.end(), right.begin(), std::towlower);
                if (left != right) return false;
            }
            return true;
        }

        Path ModulePath(HMODULE module)
        {
            WString text(32768u, L'\0');
            const DWORD count = GetModuleFileNameW(module, text.data(), static_cast<DWORD>(text.size()));
            if (count == 0u || count == text.size()) throw std::runtime_error("Cannot determine the loaded probe module path");
            text.resize(count);
            return fs::weakly_canonical(Path(text));
        }

        bool ValidPng(const Path &path, u32 width, u32 height)
        {
            std::ifstream input(path, std::ios::binary);
            std::array<unsigned char, 24u> header{};
            if (!input.read(reinterpret_cast<char *>(header.data()), header.size())) return false;
            constexpr std::array<unsigned char, 8u> kPngSignature{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
            if (!std::equal(kPngSignature.begin(), kPngSignature.end(), header.begin())) return false;
            const auto integer = [&header](u32 index)
            {
                return (static_cast<u32>(header[index]) << 24u) | (static_cast<u32>(header[index + 1u]) << 16u) |
                       (static_cast<u32>(header[index + 2u]) << 8u) | header[index + 3u];
            };
            return width != 0u && height != 0u && integer(16u) == width && integer(20u) == height;
        }

        void AddIdentity(Json &document, const char *key, const BuildIdentity &identity)
        {
            Json parsed;
            parsed.Parse(identity._identity_json);
            if (parsed.HasParseError() || !parsed.IsObject()) throw std::runtime_error("Invalid embedded component identity");
            rapidjson::Value value;
            value.CopyFrom(parsed, document.GetAllocator());
            document.AddMember(rapidjson::Value(key, document.GetAllocator()), value, document.GetAllocator());
        }
    }

    struct PlayerRunProbe::Impl
    {
        PlayerApp *_app = nullptr;
        String _run_id;
        Path _output;
        Path _package;
        Path _user_data;
        Path _exe;
        Path _engine;
        String _exe_hash;
        String _engine_hash;
        DWORD _pid = GetCurrentProcessId();
        Clock::time_point _started = Clock::now();
        Clock::time_point _last_snapshot{};
        Delegate<>::Handle _update_handle = Delegate<>::kInvalidHandle;
        bool _script_sink_bound = false;
        bool _initialized = false;
        bool _first_frame = false;
        bool _loop_exited = false;
        bool _finalized = false;
        bool _failed = false;
        bool _exit_requested = false;
        u64 _snapshot_sequence = 0u;
        String _failure;
        std::ofstream _events;
        std::mutex _event_mutex;
        std::unordered_set<String> _seen_captures;
        std::deque<String> _capture_queue;
        String _capture_id;
        Render::ImageCaptureSessionId _capture_session = 0u;

        Impl(PlayerApp &app, String run_id, Path output) : _app(&app), _run_id(std::move(run_id))
        {
            if (!SafeId(_run_id)) throw std::invalid_argument("Probe run_id must be a safe nonempty ASCII identifier of at most 80 characters");
            if (!output.is_absolute())
                throw std::invalid_argument("Probe output must be an absolute fresh directory outside the package");
            for (const auto &part : output) if (part == L"..") throw std::invalid_argument("Probe output cannot contain '..'");
            output = output.lexically_normal();
            if (!output.has_filename()) output = output.parent_path();
            _exe = ModulePath(nullptr);
            _package = _exe.parent_path();
            const Path lexical = output.lexically_normal();
            _output = fs::weakly_canonical(lexical);
            if (IsWithin(_package, lexical) || IsWithin(_package, _output) || fs::exists(_output))
                throw std::invalid_argument("Probe output must be fresh and outside the executable package directory");
            fs::create_directories(_output.parent_path());
            if (!fs::create_directory(_output)) throw std::invalid_argument("Probe output directory was already claimed");
            _output = fs::canonical(_output);
            if (IsWithin(_package, _output)) throw std::invalid_argument("Probe output resolves inside the package");
            _user_data = _output / "user-data";
            fs::create_directory(_user_data);
            fs::create_directory(_output / "cache");
            fs::create_directory(_output / "captures");
            HMODULE engine = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(GetEngineBuildIdentity()._identity_json), &engine))
                throw std::runtime_error("Cannot locate the actually loaded Engine module");
            _engine = ModulePath(engine);
            _exe_hash = Build::RuntimeSuiteReader::Sha256File(_exe.wstring());
            _engine_hash = Build::RuntimeSuiteReader::Sha256File(_engine.wstring());
            if (_exe_hash.empty() || _engine_hash.empty()) throw std::runtime_error("Cannot hash the loaded Player/Engine binaries");
            fs::current_path(_output);
            Application::SetAppCachePath((_output / "cache").wstring());
            _events.open(_output / "events.jsonl", std::ios::binary | std::ios::trunc);
            _events.flush();
            if (!_events.good()) throw std::runtime_error("Cannot open the probe event journal");
            WriteJson(_output / "started.json", Base("started"));
        }

        Json Base(const char *phase) const
        {
            Json document;
            document.SetObject();
            auto &allocator = document.GetAllocator();
            document.AddMember("schema_version", 1u, allocator);
            AddString(document, "run_id", _run_id);
            document.AddMember("pid", static_cast<u64>(_pid), allocator);
            AddString(document, "phase", phase);
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            document.AddMember("timestamp_unix_ms", static_cast<i64>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count()), allocator);
            const i64 elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - _started).count();
            document.AddMember("elapsed_ms", elapsed_ms, allocator);
            document.AddMember("steady_ms", elapsed_ms, allocator);
            AddString(document, "exe_path", PathUtils::ToUtf8(_exe));
            AddString(document, "engine_path", PathUtils::ToUtf8(_engine));
            AddString(document, "exe_sha256", _exe_hash);
            AddString(document, "engine_sha256", _engine_hash);
            AddString(document, "package_root", PathUtils::ToUtf8(_package));
            return document;
        }

        void AddScene(Json &document) const
        {
            auto &manager = SceneManagement::SceneMgr::Get();
            auto *scene = manager.ActiveScene();
            const Guid guid = scene != nullptr ? scene->AssetGuid() : Guid::EmptyGuid();
            AddString(document, "scene_guid", guid.ToString());
            AddString(document, "scene_uri", ResourceMgr::TryGet() != nullptr ? ResourceMgr::Get().GuidToAssetPath(guid) : String{});
            document.AddMember("playing", manager.IsPlaying(), document.GetAllocator());
        }

        void Failure(const String &stage, const String &message)
        {
            _failed = true;
            _failure = message;
            std::fprintf(stderr, "Player run probe [%s] %s\n", stage.c_str(), message.c_str());
            try
            {
                auto document = Base("failed");
                AddString(document, "stage", stage);
                AddString(document, "message", message);
                WriteJson(_output / "failed.json", document);
            }
            catch (const std::exception &error) { std::fprintf(stderr, "Probe failure evidence IO: %s\n", error.what()); }
            if (_app != nullptr && _initialized) _app->RequestExit();
        }

        bool Matches(const Json &request) const
        {
            return request.HasMember("run_id") && request["run_id"].IsString() &&
                   StringView(request["run_id"].GetString(), request["run_id"].GetStringLength()) == _run_id &&
                   request.HasMember("pid") && request["pid"].IsUint64() && request["pid"].GetUint64() == _pid;
        }

        void Event(StringView type, StringView entity_guid, StringView payload)
        {
            try
            {
                auto document = Base("gameplay-event");
                AddString(document, "type", type);
                AddString(document, "entity_guid", entity_guid);
                AddString(document, "payload", payload);
                document.AddMember("application_frame", _app != nullptr ? _app->GetFrameCount() : 0u, document.GetAllocator());
                AddString(document, "stage", _initialized ? "running" : "initialization");
                const String line = JsonText(document);
                std::lock_guard lock(_event_mutex);
                _events.write(line.data(), static_cast<std::streamsize>(line.size()));
                _events.flush();
                if (!_events.good()) throw std::runtime_error("Cannot flush the probe event journal");
            }
            catch (const std::exception &error) { Failure("events", error.what()); }
        }

        void Snapshot()
        {
            const auto now = Clock::now();
            if (now - _last_snapshot < std::chrono::milliseconds(250)) return;
            _last_snapshot = now;
            auto document = Base("snapshot");
            AddScene(document);
            auto &allocator = document.GetAllocator();
            document.AddMember("application_frame", _app->GetFrameCount(), allocator);
            document.AddMember("engine_frame", Render::GraphicsContext::Get().GetFrameCount(), allocator);
            document.AddMember("sequence", ++_snapshot_sequence, allocator);
            rapidjson::Value entities(rapidjson::kArrayType);
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene != nullptr)
                for (const ECS::Entity entity : scene->EntityView())
                {
                    Json item;
                    item.SetObject();
                    item.AddMember("entity_id", entity, item.GetAllocator());
                    AddString(item, "id", scene->GetEntityGuid(entity).ToString());
                    AddString(item, "guid", scene->GetEntityGuid(entity).ToString());
                    const auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                    AddString(item, "name", tag != nullptr ? tag->_name : String{});
                    AddString(item, "tag", tag != nullptr ? tag->_tag : String{});
                    const auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(entity);
                    rapidjson::Value position(rapidjson::kArrayType);
                    if (transform != nullptr)
                        for (u32 axis = 0u; axis < 3u; ++axis)
                        {
                            const f32 value = transform->_position[axis];
                            if (std::isfinite(value)) position.PushBack(value, item.GetAllocator());
                            else position.PushBack(rapidjson::Value(), item.GetAllocator());
                        }
                    item.AddMember("position", position, item.GetAllocator());
                    rapidjson::Value scale(rapidjson::kArrayType);
                    if (transform != nullptr)
                        for (u32 axis = 0u; axis < 3u; ++axis)
                        {
                            const f32 value = transform->_scale[axis];
                            if (std::isfinite(value)) scale.PushBack(value, item.GetAllocator());
                            else scale.PushBack(rapidjson::Value(), item.GetAllocator());
                        }
                    item.AddMember("scale", scale, item.GetAllocator());
                    item.AddMember("world_transform_dirty", transform != nullptr && transform->_world_dirty, item.GetAllocator());
                    auto *physics = scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
                    TerrainPhysicsStatus terrain;
                    if (physics && physics->ReadTerrainStatus(entity, terrain))
                    {
                        Json status;
                        status.SetObject();
                        AddString(status, "state", TerrainDerivedStateName(terrain._state));
                        AddString(status, "asset_guid", terrain._asset_guid.ToString());
                        AddString(status, "cpu_hash", std::format("{:016x}", terrain._cpu_hash));
                        AddString(status, "error", terrain._error);
                        status.AddMember("asset_revision", terrain._asset_revision, status.GetAllocator());
                        status.AddMember("applied_revision", terrain._applied_revision, status.GetAllocator());
                        status.AddMember("instance_epoch", terrain._instance_epoch, status.GetAllocator());
                        status.AddMember("applied_epoch", terrain._applied_epoch, status.GetAllocator());
                        status.AddMember("tiles", terrain._tiles._tile_count, status.GetAllocator());
                        status.AddMember("max_height_error", terrain._tiles._max_height_error, status.GetAllocator());
                        rapidjson::Value value;
                        value.CopyFrom(status, item.GetAllocator());
                        item.AddMember("terrain_collision", value, item.GetAllocator());
                    }
                    rapidjson::Value copied;
                    copied.CopyFrom(item, allocator);
                    entities.PushBack(copied, allocator);
                }
            document.AddMember("entities", entities, allocator);
            rapidjson::Value terrain_render(rapidjson::kArrayType);
            auto *pipeline = Render::RenderPipeline::Instance();
            auto *renderer = pipeline ? pipeline->GetRenderer() : nullptr;
            if (renderer)
                for (const auto &terrain : renderer->GetTerrainRuntimeStatuses())
                {
                    Json status;
                    status.SetObject();
                    AddString(status, "state", TerrainDerivedStateName(terrain._state));
                    AddString(status, "asset_guid", terrain._asset_guid.ToString());
                    AddString(status, "cpu_hash", std::format("{:016x}", terrain._cpu_hash));
                    AddString(status, "error", terrain._error);
                    status.AddMember("scene_identity", terrain._scene_identity, status.GetAllocator());
                    status.AddMember("entity", terrain._entity_identity, status.GetAllocator());
                    status.AddMember("asset_revision", terrain._asset_revision, status.GetAllocator());
                    status.AddMember("ready_revision", terrain._ready_revision, status.GetAllocator());
                    status.AddMember("recorded_revision", terrain._recorded_revision, status.GetAllocator());
                    status.AddMember("recorded_view", terrain._recorded_view_id, status.GetAllocator());
                    status.AddMember("patches", terrain._visible_patches, status.GetAllocator());
                    rapidjson::Value value;
                    value.CopyFrom(status, allocator);
                    terrain_render.PushBack(value, allocator);
                }
            document.AddMember("terrain_render", terrain_render, allocator);
            WriteJson(_output / "snapshot.json", document);
        }

        void StartCapture()
        {
            if (_capture_session != 0u || _capture_queue.empty()) return;
            _capture_id = std::move(_capture_queue.front());
            _capture_queue.pop_front();
            const Path directory = _output / "captures" / _capture_id;
            if (!fs::create_directory(directory)) throw std::runtime_error("Capture directory must be new: " + _capture_id);
            Render::ImageCaptureSequenceDesc sequence;
            sequence._frame_count = 1u;
            sequence._output_directory = directory.wstring();
            sequence._output_format = Render::EImageCaptureOutputFormat::kPng;
            sequence._file_prefix = _capture_id;
            sequence._tone_map_hdr = false;
            _capture_session = Render::ImageCaptureService::BeginSequence(sequence);
            if (_capture_session == 0u) throw std::runtime_error("Cannot begin a production window capture");
            Render::RenderPipeline::Get().RequestWindowCapture(_capture_session);
        }

        void PollCapture()
        {
            if (_capture_session == 0u) return;
            const auto status = Render::ImageCaptureService::GetStatus(_capture_session);
            if (status._state == Render::EImageCaptureState::kFailed || status._state == Render::EImageCaptureState::kCancelled)
                throw std::runtime_error("Window capture failed: " + status._error);
            if (status._state != Render::EImageCaptureState::kCompleted) return;
            const Path directory = _output / "captures" / _capture_id / ("session_" + std::to_string(_capture_session));
            const Path manifest_path = directory / "capture.json";
            Json manifest;
            if (!ReadJson(manifest_path, manifest) || !manifest.HasMember("state") || !manifest["state"].IsString() ||
                StringView(manifest["state"].GetString()) != "completed") return;
            if (!manifest.HasMember("frames") || !manifest["frames"].IsArray() || manifest["frames"].Size() != 1u ||
                !manifest.HasMember("width") || !manifest["width"].IsUint() || !manifest.HasMember("height") || !manifest["height"].IsUint())
                throw std::runtime_error("Completed capture manifest is structurally invalid");
            const auto &frame = manifest["frames"][0u];
            const String expected_png = _capture_id + "_0000.png";
            if (!frame.IsObject() || !frame.HasMember("file") || !frame["file"].IsString() || expected_png != frame["file"].GetString() ||
                !frame.HasMember("engine_frame") || !frame["engine_frame"].IsUint64())
                throw std::runtime_error("Completed capture does not identify this session's native PNG/frame");
            const u64 graphics_frame = Render::GraphicsContext::Get().GetFrameCount();
            if (graphics_frame <= frame["engine_frame"].GetUint64()) return;
            const Path png = directory / expected_png;
            if (!ValidPng(png, manifest["width"].GetUint(), manifest["height"].GetUint()))
                throw std::runtime_error("Completed capture PNG is missing or has mismatched dimensions");
            auto document = Base("capture-completed");
            auto &allocator = document.GetAllocator();
            AddScene(document);
            AddString(document, "capture_id", _capture_id);
            AddString(document, "state", "completed");
            AddString(document, "selector", "MainWindowUI");
            AddString(document, "manifest", PathUtils::ToUtf8(manifest_path));
            AddString(document, "png", PathUtils::ToUtf8(png));
            const String png_hash = Build::RuntimeSuiteReader::Sha256File(png.wstring());
            if (png_hash.empty()) throw std::runtime_error("Cannot hash the completed capture PNG");
            AddString(document, "png_sha256", png_hash);
            document.AddMember("session_id", _capture_session, allocator);
            document.AddMember("engine_frame", frame["engine_frame"].GetUint64(), allocator);
            document.AddMember("application_frame", _app->GetFrameCount(), allocator);
            document.AddMember("graphics_frame", graphics_frame, allocator);
            document.AddMember("cpu_fence", Render::GraphicsContext::Get().GetFenceValueCPU(), allocator);
            document.AddMember("gpu_completed_fence", Render::GraphicsContext::Get().GetFenceValueGPU(), allocator);
            document.AddMember("submitted_frame_count", status._submitted_frame_count, allocator);
            document.AddMember("completed_frame_count", status._completed_frame_count, allocator);
            document.AddMember("width", manifest["width"].GetUint(), allocator);
            document.AddMember("height", manifest["height"].GetUint(), allocator);
            WriteJson(_output / "captures" / (_capture_id + ".json"), document);
            if (_capture_id == "first")
            {
                document["phase"].SetString("first-frame", allocator);
                WriteJson(_output / "first-frame.json", document);
                _first_frame = true;
            }
            _capture_session = 0u;
            _capture_id.clear();
        }

        void Tick()
        {
            try
            {
                Render::ImageCaptureService::Tick();
                PollCapture();
                Json request;
                if (ReadJson(_output / "exit-request.json", request) && Matches(request))
                {
                    _exit_requested = true;
                    _app->RequestExit();
                    return;
                }
                if (ReadJson(_output / "capture-request.json", request) && Matches(request) &&
                    request.HasMember("capture_id") && request["capture_id"].IsString())
                {
                    const String id(request["capture_id"].GetString(), request["capture_id"].GetStringLength());
                    if (SafeId(id) && _seen_captures.emplace(id).second) _capture_queue.push_back(id);
                }
                StartCapture();
                Snapshot();
            }
            catch (const std::exception &error) { Failure("running", error.what()); }
        }
    };

    PlayerRunProbe::PlayerRunProbe(PlayerApp &app, String run_id, Path output_directory) :
        _impl(std::make_unique<Impl>(app, std::move(run_id), std::move(output_directory)))
    {
        app.SetRunProbe(this, _impl->_user_data);
    }

    PlayerRunProbe::~PlayerRunProbe() { Detach(); }
    const Path &PlayerRunProbe::UserDataRoot() const { return _impl->_user_data; }

    void PlayerRunProbe::BindScriptEvents()
    {
        if (_impl->_script_sink_bound) return;
        auto *scripts = ScriptSystem::TryGet();
        if (scripts == nullptr) throw std::runtime_error("Player probe cannot observe uninitialized script services");
        scripts->SetGameplayEventSink([this](StringView type, StringView entity, StringView payload) { _impl->Event(type, entity, payload); });
        _impl->_script_sink_bound = true;
    }

    void PlayerRunProbe::Initialized()
    {
        if (_impl->_failed) throw std::runtime_error(_impl->_failure);
        auto &app = *_impl->_app;
        auto document = _impl->Base("initialized");
        auto &allocator = document.GetAllocator();
        _impl->AddScene(document);
        AddString(document, "expected_scene_uri", app.StartupSceneUri());
        const auto window = reinterpret_cast<uintptr_t>(app.GetWindow().GetNativeWindowPtr());
        document.AddMember("hwnd", static_cast<u64>(window), allocator);
        document.AddMember("multi_thread_rendering", app._is_multi_thread_rendering.load(), allocator);
        document.AddMember("graphics_jobs", g_engine_config.enable_graphics_job, allocator);
        document.AddMember("job_worker_count", JobSystem::Get().GetWorkerCount(), allocator);
        AddString(document, "cache_root", PathUtils::ToUtf8(Path(Application::GetAppCachePath())));
        AddString(document, "user_data_root", PathUtils::ToUtf8(_impl->_user_data));
        AddIdentity(document, "component_identity", GetPlayerBuildIdentity());
        AddIdentity(document, "engine_identity", GetEngineBuildIdentity());
        WriteJson(_impl->_output / "initialized.json", document);
        _impl->_initialized = true;
        BindScriptEvents();
        _impl->_seen_captures.emplace("first");
        _impl->_capture_queue.emplace_back("first");
        _impl->StartCapture();
        _impl->_update_handle = app._before_update.Subscribe([this] { _impl->Tick(); });
    }

    void PlayerRunProbe::InitializationFailed(int code, const String &message)
    {
        Failed("initialization", "Initialize returned " + std::to_string(code) + ": " + message);
    }

    void PlayerRunProbe::LoopExited()
    {
        _impl->_loop_exited = true;
        auto document = _impl->Base("loop-exited");
        document.AddMember("exit_requested", _impl->_exit_requested, document.GetAllocator());
        document.AddMember("first_frame_completed", _impl->_first_frame, document.GetAllocator());
        document.AddMember("failed", _impl->_failed, document.GetAllocator());
        WriteJson(_impl->_output / "loop-exited.json", document);
    }

    void PlayerRunProbe::Failed(const String &stage, const String &message) { _impl->Failure(stage, message); }

    void PlayerRunProbe::Detach()
    {
        if (_impl->_app != nullptr)
        {
            _impl->_app->_before_update.Unsubscribe(_impl->_update_handle);
            _impl->_update_handle = Delegate<>::kInvalidHandle;
            _impl->_app->SetRunProbe(nullptr, {});
        }
        if (_impl->_script_sink_bound)
        {
            if (auto *scripts = ScriptSystem::TryGet(); scripts != nullptr) scripts->SetGameplayEventSink({});
            _impl->_script_sink_bound = false;
        }
        if (_impl->_capture_session != 0u)
        {
            if (auto *pipeline = Render::RenderPipeline::Instance(); pipeline != nullptr) pipeline->RequestWindowCapture(0u);
            Render::ImageCaptureService::Cancel(_impl->_capture_session);
            _impl->_capture_session = 0u;
        }
        _impl->_app = nullptr;
        if (_impl->_events.is_open()) { _impl->_events.flush(); _impl->_events.close(); }
    }

    void PlayerRunProbe::Finalized(bool succeeded)
    {
        _impl->_finalized = true;
        auto document = _impl->Base("finalized");
        document.AddMember("normal_exit", succeeded && _impl->_loop_exited && _impl->_exit_requested && !_impl->_failed, document.GetAllocator());
        document.AddMember("success", succeeded && Passed(), document.GetAllocator());
        document.AddMember("first_frame_completed", _impl->_first_frame, document.GetAllocator());
        document.AddMember("exit_requested", _impl->_exit_requested, document.GetAllocator());
        WriteJson(_impl->_output / "finalized.json", document);
    }

    bool PlayerRunProbe::Passed() const
    {
        return _impl->_initialized && _impl->_first_frame && _impl->_loop_exited && _impl->_finalized && _impl->_exit_requested && !_impl->_failed;
    }
}
