#include "Render/Terrain/TerrainRenderStatus.h"
#include "PlayerRunProbe.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetRegistry.h"
#include "PlayerApp.h"
#include "Framework/Common/Window.h"

#include "Assets/AssetPersistence.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Script/ScriptSystem.h"
#include "Render/GraphicsContext.h"
#include "Render/GpuCommandWorker.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Vfx/VfxSystem.h"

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

        constexpr u32 kVfxRootLimit = 16u;
        constexpr u32 kVfxChildLimit = 128u;
        constexpr u32 kVfxParameterLimit = 128u;
        constexpr u32 kVfxAssetLimit = 256u;
        constexpr u64 kVfxRecordLimit = 16384u;
        constexpr u64 kVfxJournalByteLimit = 64u * 1024u * 1024u;

        void AddObject(Json &document, const char *key, const Json &object)
        {
            rapidjson::Value copy;
            copy.CopyFrom(object, document.GetAllocator());
            document.AddMember(rapidjson::Value(key, document.GetAllocator()), copy, document.GetAllocator());
        }

        void PushObject(rapidjson::Value &array, const Json &object, Json &document)
        {
            rapidjson::Value copy;
            copy.CopyFrom(object, document.GetAllocator());
            array.PushBack(copy, document.GetAllocator());
        }

        const char *VfxStateName(EVfxInstanceState state)
        {
            switch (state)
            {
                case EVfxInstanceState::kStopped: return "stopped";
                case EVfxInstanceState::kPlaying: return "playing";
                case EVfxInstanceState::kPaused: return "paused";
                case EVfxInstanceState::kDraining: return "draining";
                case EVfxInstanceState::kFinished: return "finished";
            }
            return "unknown";
        }

        Json VfxDiagnostics(const VfxSimulationDiagnostics &diagnostics)
        {
            Json item(rapidjson::kObjectType);
            auto &allocator = item.GetAllocator();
            item.AddMember("tick", diagnostics._tick, allocator);
            item.AddMember("alive", diagnostics._alive, allocator);
            item.AddMember("spawned", diagnostics._spawned, allocator);
            item.AddMember("died", diagnostics._died, allocator);
            item.AddMember("dropped_spawn", diagnostics._dropped_spawn, allocator);
            item.AddMember("invalid_particles", diagnostics._invalid_particles, allocator);
            item.AddMember("particle_stride", diagnostics._particle_stride, allocator);
            item.AddMember("cpu_reserved_particle_payload_bytes", diagnostics._allocated_bytes, allocator);
            item.AddMember("particle_capacity_available", diagnostics._particle_stride != 0u, allocator);
            if (diagnostics._particle_stride != 0u)
                item.AddMember("cpu_particle_capacity", diagnostics._allocated_bytes / diagnostics._particle_stride, allocator);
            item.AddMember("trail_points", diagnostics._trail_points, allocator);
            item.AddMember("trail_capacity", diagnostics._trail_capacity, allocator);
            item.AddMember("cpu_reserved_trail_payload_bytes", diagnostics._trail_allocated_bytes, allocator);
            item.AddMember("dropped_events", diagnostics._dropped_events, allocator);
            return item;
        }

        Json VfxParameterValueJson(const VfxParameterValue &value)
        {
            Json item(rapidjson::kObjectType);
            auto &allocator = item.GetAllocator();
            const char *type = "unknown";
            u32 axis_count = 0u;
            switch (value._type)
            {
                case EVfxParameterType::kFloat: type = "float"; axis_count = 1u; break;
                case EVfxParameterType::kVector: type = "vector"; axis_count = 3u; break;
                case EVfxParameterType::kColor: type = "color"; axis_count = 4u; break;
                case EVfxParameterType::kBool: type = "bool"; break;
            }
            AddString(item, "type", type);
            bool finite = true;
            if (value._type == EVfxParameterType::kBool)
                item.AddMember("value", value._bool_value, allocator);
            else
            {
                rapidjson::Value axes(rapidjson::kArrayType);
                for (u32 axis = 0u; axis < axis_count; ++axis)
                {
                    const bool valid = std::isfinite(value._value[axis]);
                    finite &= valid;
                    if (valid)
                        axes.PushBack(value._value[axis], allocator);
                    else
                        axes.PushBack(rapidjson::Value(), allocator);
                }
                item.AddMember("value", axes, allocator);
            }
            item.AddMember("finite", finite && StringView(type) != "unknown", allocator);
            return item;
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
        Delegate<>::Handle _vfx_update_handle = Delegate<>::kInvalidHandle;
        std::ofstream _vfx_journal;
        Json _last_vfx_summary;
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _vfx_scene;
        Vector<Guid> _vfx_asset_guids;
        Clock::time_point _last_vfx_record_time{};
        u64 _last_vfx_frame = ~u64(0);
        u64 _vfx_scene_epoch = 0u;
        u64 _vfx_records = 0u;
        u64 _vfx_journal_bytes = 0u;
        u64 _vfx_omitted_frames = 0u;
        u64 _vfx_empty_frames = 0u;
        bool _vfx_had_components = false;
        bool _vfx_truncated = false;
        bool _vfx_asset_watch_truncated = false;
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
            _vfx_journal.open(_output / "vfx-summaries.jsonl", std::ios::binary | std::ios::trunc);
            if (!_vfx_journal.good())
                throw std::runtime_error("Cannot open the native VFX probe journal");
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
            AddString(document, "scene_uri", AssetSystem::TryGet() != nullptr ? AssetSystem::Get().GuidToAssetPath(guid) : String{});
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

        void AddVfxCoverage(Json &document) const
        {
            Json coverage(rapidjson::kObjectType);
            auto &allocator = coverage.GetAllocator();
            coverage.AddMember("version", 1u, allocator);
            AddString(coverage, "sample_phase", "after_update_cpu_only");
            coverage.AddMember("records", _vfx_records, allocator);
            coverage.AddMember("summary_payload_bytes", _vfx_journal_bytes, allocator);
            coverage.AddMember("record_limit", kVfxRecordLimit, allocator);
            coverage.AddMember("summary_payload_byte_limit", kVfxJournalByteLimit, allocator);
            coverage.AddMember("journal_truncated", _vfx_truncated, allocator);
            coverage.AddMember("omitted_frames_after_limit", _vfx_omitted_frames, allocator);
            coverage.AddMember("empty_frames_without_heartbeat", _vfx_empty_frames, allocator);
            coverage.AddMember("root_limit", kVfxRootLimit, allocator);
            coverage.AddMember("child_limit", kVfxChildLimit, allocator);
            coverage.AddMember("root_parameter_limit", kVfxParameterLimit, allocator);
            coverage.AddMember("asset_watch_limit", kVfxAssetLimit, allocator);
            AddString(coverage, "empty_heartbeat", "one_second_or_scene_change");
            AddString(coverage, "residency_scope", "global_counts_for_observed_root_and_spawned_child_guids");
            AddObject(document, "vfx_observer", coverage);
        }

        void WatchVfxAsset(Guid guid)
        {
            if (guid == Guid::EmptyGuid() || std::find(_vfx_asset_guids.begin(), _vfx_asset_guids.end(), guid) != _vfx_asset_guids.end())
                return;
            if (_vfx_asset_guids.size() < kVfxAssetLimit)
                _vfx_asset_guids.push_back(guid);
            else
                _vfx_asset_watch_truncated = true;
        }

        void VfxAfterUpdate()
        {
            try
            {
                if (_app == nullptr || !Application::IsMainThread())
                    throw std::runtime_error("Native VFX observer requires its owning Application main thread");
                const u64 frame = _app->GetFrameCount();
                if (frame == _last_vfx_frame)
                    return;
                _last_vfx_frame = frame;
                if (_vfx_truncated)
                {
                    ++_vfx_omitted_frames;
                    return;
                }
                // EndFrame follows Scene::EndUpdate/FlushDestroy. This reads CPU values, never GPU completion or render packets.
                auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                const auto lifetime = scene != nullptr ? scene->LifetimeReference() : std::weak_ptr<SceneManagement::SceneLifetimeReference>{};
                const bool scene_changed = lifetime.owner_before(_vfx_scene) || _vfx_scene.owner_before(lifetime);
                if (scene_changed)
                {
                    ++_vfx_scene_epoch;
                    _vfx_scene = lifetime;
                }
                const auto guard = lifetime.lock();
                const bool scene_available = scene != nullptr && guard != nullptr && guard->_scene == scene;
                auto *registry = scene_available ? &scene->GetRegister() : nullptr;
                auto *system = registry != nullptr ? registry->GetSystem<ECS::VfxSystem>() : nullptr;
                const bool has_components = registry != nullptr && registry->GetComponentMgr<ECS::VfxComponent>() != nullptr;
                const u64 component_count = has_components ? registry->View<ECS::VfxComponent>().size() : 0u;
                const auto now = Clock::now();
                if (component_count == 0u && !_vfx_had_components && !scene_changed && _last_vfx_summary.IsObject() &&
                    now - _last_vfx_record_time < std::chrono::seconds(1))
                {
                    ++_vfx_empty_frames;
                    return;
                }
                _vfx_had_components = component_count != 0u;
                auto document = Base("vfx-summary");
                AddScene(document);
                auto &allocator = document.GetAllocator();
                document.AddMember("vfx_summary_version", 1u, allocator);
                document.AddMember("application_frame", frame, allocator);
                document.AddMember("sequence", _vfx_records + 1u, allocator);
                document.AddMember("scene_epoch", _vfx_scene_epoch, allocator);
                document.AddMember("scene_available", scene_available, allocator);
                document.AddMember("system_available", system != nullptr, allocator);
                document.AddMember("component_count", component_count, allocator);
                if (system != nullptr)
                {
                    document.AddMember("reserved_particles", system->ReservedParticleCount(), allocator);
                    document.AddMember("reserved_trail_points", system->ReservedTrailPointCount(), allocator);
                    document.AddMember("particle_reservation_budget", system->ReservedParticleBudget(), allocator);
                    document.AddMember("trail_reservation_budget", system->ReservedTrailPointBudget(), allocator);
                }
                rapidjson::Value roots(rapidjson::kArrayType);
                u32 child_count = 0u, parameter_count = 0u;
                u64 alive = 0u, root_alive = 0u, trail_points = 0u;
                bool complete = scene_available && system != nullptr && component_count <= kVfxRootLimit;
                if (registry != nullptr)
                    for (u64 index = 0u; index < std::min<u64>(component_count, kVfxRootLimit); ++index)
                    {
                        const ECS::Entity entity = registry->GetEntity<ECS::VfxComponent>(index);
                        Json root(rapidjson::kObjectType);
                        auto &root_allocator = root.GetAllocator();
                        AddString(root, "entity_id", std::to_string(entity));
                        AddString(root, "entity_guid", scene->GetEntityGuid(entity).ToString());
                        const auto *tag = registry->GetComponent<ECS::TagComponent>(entity);
                        AddString(root, "name", tag != nullptr ? StringView(tag->_name).substr(0u, 256u) : StringView{});
                        root.AddMember("pending_delete", scene->IsEntityPendingDelete(entity), root_allocator);
                        ECS::VfxRuntimeSnapshot state;
                        String error;
                        const bool inspected = system != nullptr && !scene->IsEntityPendingDelete(entity) &&
                                               system->Inspect(*registry, entity, state, error);
                        root.AddMember("inspect_succeeded", inspected, root_allocator);
                        root.AddMember("available", inspected && state._available, root_allocator);
                        root.AddMember("component_enabled", state._component_enabled, root_allocator);
                        AddString(root, "error", StringView(error.empty() ? state._error_code : error).substr(0u, 512u));
                        complete &= inspected && state._available;
                        if (inspected)
                        {
                            WatchVfxAsset(state._asset_guid);
                            AddString(root, "asset_guid", state._asset_guid.ToString());
                            AddString(root, "asset_revision", std::to_string(state._asset_revision));
                            AddString(root, "snapshot_revision", std::to_string(state._snapshot_revision));
                        }
                        if (inspected && state._available)
                        {
                            alive += state._diagnostics._alive;
                            root_alive += state._root_diagnostics._alive;
                            trail_points += state._diagnostics._trail_points;
                            AddString(root, "state", VfxStateName(state._state));
                            AddString(root, "root_state", VfxStateName(state._root_state));
                            root.AddMember("root_active", state._root_state == EVfxInstanceState::kPlaying ||
                                           state._root_state == EVfxInstanceState::kDraining || state._root_state == EVfxInstanceState::kPaused,
                                           root_allocator);
                            root.AddMember("composition_tick", state._composition_tick, root_allocator);
                            root.AddMember("composition_time", state._composition_time, root_allocator);
                            root.AddMember("root_simulation_time", state._root_simulation_time, root_allocator);
                            root.AddMember("pending_events", state._pending_events, root_allocator);
                            root.AddMember("dispatch_enabled", state._dispatch_enabled, root_allocator);
                            root.AddMember("children_spawned", state._children_spawned, root_allocator);
                            root.AddMember("children_retired", state._children_retired, root_allocator);
                            root.AddMember("dropped_events", state._dropped_events, root_allocator);
                            AddString(root, "last_event_error_code", state._last_event_error_code);
                            AddObject(root, "aggregate", VfxDiagnostics(state._diagnostics));
                            AddObject(root, "root", VfxDiagnostics(state._root_diagnostics));
                            u64 root_capacity = 0u;
                            for (const auto &emitter : state._emitters)
                                root_capacity += emitter._capacity;
                            root.AddMember("root_emitter_capacity", root_capacity, root_allocator);
                            rapidjson::Value children(rapidjson::kArrayType);
                            for (const auto &child : state._children)
                            {
                                WatchVfxAsset(child._asset_guid);
                                if (child_count >= kVfxChildLimit)
                                    continue;
                                ++child_count;
                                Json item(rapidjson::kObjectType);
                                auto &child_allocator = item.GetAllocator();
                                AddString(item, "instance_serial", std::to_string(child._instance_serial));
                                AddString(item, "parent_serial", std::to_string(child._parent_serial));
                                item.AddMember("depth", child._depth, child_allocator);
                                AddString(item, "asset_guid", child._asset_guid.ToString());
                                AddString(item, "source_event_id", child._source_event_id.ToString());
                                AddString(item, "source_emitter_id", child._source_emitter_id.ToString());
                                AddString(item, "root_source_emitter_id", child._root_source_emitter_id.ToString());
                                AddString(item, "state", VfxStateName(child._state));
                                item.AddMember("simulation_time", child._simulation_time, child_allocator);
                                AddObject(item, "diagnostics", VfxDiagnostics(child._diagnostics));
                                PushObject(children, item, root);
                            }
                            root.AddMember("children_total", static_cast<u64>(state._children.size()), root_allocator);
                            root.AddMember("children_returned", children.Size(), root_allocator);
                            root.AddMember("children_truncated", children.Size() != state._children.size(), root_allocator);
                            root.AddMember("children", children, root_allocator);
                            rapidjson::Value parameters(rapidjson::kArrayType);
                            for (const auto &parameter : state._parameters)
                            {
                                if (parameter_count >= kVfxParameterLimit)
                                    break;
                                ++parameter_count;
                                Json item(rapidjson::kObjectType);
                                AddString(item, "parameter_id", parameter._parameter_id.ToString());
                                item.AddMember("has_pending", parameter._has_pending, item.GetAllocator());
                                item.AddMember("overridden", parameter._overridden, item.GetAllocator());
                                AddObject(item, "active", VfxParameterValueJson(parameter._value));
                                if (parameter._has_pending)
                                    AddObject(item, "pending", VfxParameterValueJson(parameter._pending_value));
                                PushObject(parameters, item, root);
                            }
                            root.AddMember("root_parameters_total", static_cast<u64>(state._parameters.size()), root_allocator);
                            root.AddMember("root_parameters_returned", parameters.Size(), root_allocator);
                            root.AddMember("root_parameters_truncated", parameters.Size() != state._parameters.size(), root_allocator);
                            root.AddMember("root_parameters", parameters, root_allocator);
                        }
                        PushObject(roots, root, document);
                    }
                document.AddMember("components_returned", roots.Size(), allocator);
                document.AddMember("components_truncated", roots.Size() != component_count, allocator);
                document.AddMember("scene_totals_available", complete, allocator);
                document.AddMember("observed_aggregate_alive", alive, allocator);
                document.AddMember("observed_root_alive", root_alive, allocator);
                document.AddMember("observed_trail_points", trail_points, allocator);
                document.AddMember("components", roots, allocator);
                rapidjson::Value residency(rapidjson::kArrayType);
                auto *resources = AssetSystem::TryGet();
                for (const auto &guid : _vfx_asset_guids)
                {
                    Json item(rapidjson::kObjectType);
                    AddString(item, "asset_guid", guid.ToString());
                    const auto handle = resources != nullptr ? resources->GetAssetRegistry().FindHandle(guid) : AssetHandleBase{};
                    const bool available = handle.IsValid();
                    item.AddMember("available", available, item.GetAllocator());
                    if (available)
                    {
                        const auto state = resources->GetAssetRegistry().QueryResidency(handle);
                        item.AddMember("active", state._active, item.GetAllocator());
                        item.AddMember("pin_count", state._pin_count, item.GetAllocator());
                        const auto consumer = static_cast<size_t>(EAssetPinReason::kConsumer);
                        item.AddMember("consumer_count", state._counts[consumer], item.GetAllocator());
                    }
                    PushObject(residency, item, document);
                }
                document.AddMember("asset_watch_truncated", _vfx_asset_watch_truncated, allocator);
                document.AddMember("observed_asset_residency", residency, allocator);
                AddVfxCoverage(document);
                const String line = JsonText(document);
                if (_vfx_records >= kVfxRecordLimit || _vfx_journal_bytes + line.size() > kVfxJournalByteLimit)
                {
                    _vfx_truncated = true;
                    ++_vfx_omitted_frames;
                    // At most one small terminal marker is additional to the payload record/byte budgets.
                    auto marker = Base("vfx-summary-truncated");
                    marker.AddMember("application_frame", frame, marker.GetAllocator());
                    AddVfxCoverage(marker);
                    const String marker_line = JsonText(marker);
                    _vfx_journal.write(marker_line.data(), static_cast<std::streamsize>(marker_line.size()));
                    _vfx_journal.flush();
                }
                else
                {
                    _vfx_journal.write(line.data(), static_cast<std::streamsize>(line.size()));
                    // This diagnostic-only stream is bounded. Flush in small batches; Detach flushes the final partial batch.
                    ++_vfx_records;
                    _vfx_journal_bytes += line.size();
                    _last_vfx_summary = std::move(document);
                    _last_vfx_record_time = now;
                    if (_vfx_records % 16u == 0u || component_count == 0u)
                        _vfx_journal.flush();
                }
                if (!_vfx_journal.good())
                    throw std::runtime_error("Cannot write the native VFX probe journal");
            }
            catch (const std::exception &error)
            {
                Failure("vfx-observer", error.what());
            }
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
            const auto mode = Render::GraphicsContext::Get().CaptureSubmissionModeState();
            const auto protocol = Render::GraphicsContext::Get().CaptureSubmissionProtocolSnapshot();
            document.AddMember("requested_submission_capacity", mode._requested_capacity, allocator);
            document.AddMember("effective_submission_capacity", mode._effective_capacity, allocator);
            document.AddMember("submission_compatibility_reason", static_cast<u32>(mode._serialization_reason), allocator);
            document.AddMember("reserved_submission_frames", protocol._reserved_frames, allocator);
            document.AddMember("admitted_submission_frames", protocol._admitted_frames, allocator);
            document.AddMember("last_admitted_source_frame", protocol._last_admitted_frame_id, allocator);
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
            AddVfxCoverage(document);
            if (_last_vfx_summary.IsObject())
                AddObject(document, "last_vfx_summary", _last_vfx_summary);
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
            // kCompleted already proves readback/encoding completion; backend progress and source submission IDs are different domains.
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
            AddString(document, "engine_frame_domain", manifest.HasMember("engine_frame_domain") && manifest["engine_frame_domain"].IsString()
                ? manifest["engine_frame_domain"].GetString() : "legacy_backend_progress");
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
        const auto mode = Render::GraphicsContext::Get().CaptureSubmissionModeState();
        document.AddMember("requested_submission_capacity", mode._requested_capacity, allocator);
        document.AddMember("effective_submission_capacity", mode._effective_capacity, allocator);
        document.AddMember("submission_compatibility_reason", static_cast<u32>(mode._serialization_reason), allocator);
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
        _impl->_vfx_update_handle = app._after_update.Subscribe([this] { _impl->VfxAfterUpdate(); });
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
            _impl->_app->_after_update.Unsubscribe(_impl->_vfx_update_handle);
            _impl->_vfx_update_handle = Delegate<>::kInvalidHandle;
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
        if (_impl->_vfx_journal.is_open())
        {
            _impl->_vfx_journal.flush();
            if (!_impl->_vfx_journal.good())
                _impl->Failure("vfx-observer", "Cannot flush the final native VFX probe journal");
            _impl->_vfx_journal.close();
        }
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
        _impl->AddVfxCoverage(document);
        WriteJson(_impl->_output / "finalized.json", document);
    }

    bool PlayerRunProbe::Passed() const
    {
        return _impl->_initialized && _impl->_first_frame && _impl->_loop_exited && _impl->_finalized && _impl->_exit_requested && !_impl->_failed;
    }
}
