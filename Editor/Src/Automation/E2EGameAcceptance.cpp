#include "Framework/Common/Log.h"
#include <chrono>
#include "Framework/Core/FnvHash.h"
#include "Assets/AssetDatabase.h"
#include "Automation/E2EGameAcceptance.h"

#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Assets/ScriptAsset.h"
#include "EditorApp.h"
#include "Framework/Common/AssetSystem.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Render/2D/Sprite.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>
#include <utility>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            using namespace SceneManagement;

            constexpr u64 kFnvOffset = 1469598103934665603ull;
            constexpr u64 kMaxCaptureBytes = 8ull * 1024ull * 1024ull;

            // Immutable M6 baseline. Changing the fixture requires an explicit
            // baseline update here (and in Test/RunE2EGameMcpSmoke.ps1), so an
            // agent cannot silently weaken acceptance thresholds before a run.
            constexpr const char *kLockedPromptHash = "3e1453f77b37d4dc";
            constexpr const char *kLockedRecipeHash = "07cd83016bb4efcf";
            constexpr const char *kLockedReplayHash = "d5f2c5588c0272dd";
            constexpr const char *kLockedAcceptanceHash = "323d980b0c1396a7";
            constexpr const char *kLockedDefectHash = "35af87e06d4a2ead";
            constexpr const char *kLockedProjectAssetsHash = "9a25e93e63349184";
            constexpr const char *kLockedScriptHash = "0c1b8916b5b60647";

            String HashHex(StringView text)
            {
                // Git may check the fixture out with CRLF; normalize line endings
                // so the baseline lock is stable across working-tree settings.
                String normalized;
                normalized.reserve(text.size());
                for (const char character : text)
                    if (character != '\r')
                        normalized += character;
                const u64 hash = Hash::Fnv1a64(normalized.data(), normalized.size(), kFnvOffset);
                return std::format("{:016x}", hash);
            }

            Scene *BatchScene()
            {
                return SceneMgr::Get().ActiveScene();
            }

            String StringsJoin(const Vector<String> &values)
            {
                String result;
                for (const String &value : values)
                    result += (result.empty() ? "" : "; ") + value;
                return result;
            }

            const AutomationObject &AsObjectOrEmpty(const AutomationValue *value)
            {
                static const AutomationObject kEmpty;
                return value != nullptr && value->IsObject() ? value->AsObject() : kEmpty;
            }

            bool ReadTextFile(const std::filesystem::path &path, String &out)
            {
                std::ifstream input(path, std::ios::binary);
                if (!input)
                    return false;
                std::ostringstream stream;
                stream << input.rdbuf();
                out = stream.str();
                return !out.empty() || input.good();
            }

            bool ResolveFixtureReferences(AutomationValue &value, const std::filesystem::path &directory,
                                          String &error)
            {
                if (value.IsString())
                {
                    String text = value.AsString();
                    constexpr StringView kPrefix = "@fixture:";
                    if (!text.starts_with(kPrefix))
                        return true;
                    const std::filesystem::path path = directory / text.substr(kPrefix.size());
                    if (!ReadTextFile(path, text))
                    {
                        error = std::format("fixture reference '{}' could not be read", path.string());
                        return false;
                    }
                    value = AutomationValue(std::move(text));
                    return true;
                }
                if (value.IsArray())
                {
                    for (AutomationValue &entry : value.Array())
                        if (!ResolveFixtureReferences(entry, directory, error))
                            return false;
                    return true;
                }
                if (value.IsObject())
                {
                    for (auto &[key, entry] : value.Object())
                    {
                        (void) key;
                        if (!ResolveFixtureReferences(entry, directory, error))
                            return false;
                    }
                }
                return true;
            }

            const AutomationValue *GetField(const AutomationObject &object, const char *key)
            {
                const auto it = object.find(String(key));
                return it != object.end() ? &it->second : nullptr;
            }

            String GetString(const AutomationObject &object, const char *key, StringView fallback = {})
            {
                const AutomationValue *value = GetField(object, key);
                return value != nullptr && value->IsString() ? value->AsString() : String(fallback);
            }

            bool GetBool(const AutomationObject &object, const char *key, bool fallback = false)
            {
                const AutomationValue *value = GetField(object, key);
                return value != nullptr && value->IsBool() ? value->AsBool() : fallback;
            }

            f64 GetNumber(const AutomationObject &object, const char *key, f64 fallback = 0.0)
            {
                const AutomationValue *value = GetField(object, key);
                return value != nullptr && value->IsNumber() ? value->AsFloat() : fallback;
            }

            u32 GetUInt(const AutomationObject &object, const char *key, u32 fallback = 0u)
            {
                const AutomationValue *value = GetField(object, key);
                return value != nullptr && value->IsNumber() ? static_cast<u32>(std::max<i64>(0, value->AsInt())) : fallback;
            }

            Vector3f GetVector3(const AutomationObject &object, const char *key, const Vector3f &fallback = Vector3f::kZero)
            {
                const AutomationValue *value = GetField(object, key);
                if (value == nullptr || !value->IsArray() || value->AsArray().size() != 3u)
                    return fallback;
                return Vector3f(static_cast<f32>(value->AsArray()[0].AsFloat()),
                                static_cast<f32>(value->AsArray()[1].AsFloat()),
                                static_cast<f32>(value->AsArray()[2].AsFloat()));
            }

            const char *ModeName(E2EGameAcceptance::EMode mode)
            {
                switch (mode)
                {
                    case E2EGameAcceptance::EMode::kAuthoring: return "authoring";
                    case E2EGameAcceptance::EMode::kDefectRepair: return "defect_repair";
                    case E2EGameAcceptance::EMode::kReload: return "reload";
                }
                return "unknown";
            }

            bool LooksLikePng(const std::filesystem::path &path)
            {
                std::ifstream input(path, std::ios::binary);
                if (!input)
                    return false;
                u8 signature[8] = {};
                input.read(reinterpret_cast<char *>(signature), sizeof(signature));
                return input.gcount() == static_cast<std::streamsize>(sizeof(signature)) &&
                       signature[0] == 0x89 && signature[1] == 'P' && signature[2] == 'N' && signature[3] == 'G';
            }

            AutomationValue NumberValue(f64 value)
            {
                return AutomationValue(value);
            }

            AutomationValue StringsValue(const Vector<String> &values)
            {
                AutomationArray array;
                for (const String &value : values)
                    array.emplace_back(AutomationValue(value));
                return AutomationValue(std::move(array));
            }
        }// namespace

        bool M6Fixture::Load(const std::filesystem::path &directory, String &error)
        {
            _directory = directory;
            const auto read_and_hash = [&](const char *name, String &text, String &hash) -> bool
            {
                const std::filesystem::path path = directory / name;
                if (!ReadTextFile(path, text))
                {
                    error = std::format("M6 fixture '{}' is missing", path.string());
                    return false;
                }
                hash = HashHex(text);
                return true;
            };
            if (!read_and_hash("prompt.md", _prompt, _prompt_hash))
                return false;
            String recipe_text;
            String replay_text;
            String acceptance_text;
            String defect_text;
            String project_assets_text;
            if (!read_and_hash("game.recipe.json", recipe_text, _recipe_hash) ||
                !read_and_hash("replay.json", replay_text, _replay_hash) ||
                !read_and_hash("acceptance.json", acceptance_text, _acceptance_hash) ||
                !read_and_hash("defect.json", defect_text, _defect_hash) ||
                !read_and_hash("project_assets.json", project_assets_text, _project_assets_hash))
                return false;
            {
                String script_text;
                if (!ReadTextFile(directory / "scripts" / "player_controller.lua", script_text))
                {
                    error = "M6 fixture scripts/player_controller.lua is missing";
                    return false;
                }
                _script_hash = HashHex(script_text);
            }
            const auto check_lock = [&](const char *name, const String &actual, const char *expected) -> bool
            {
                if (actual == expected)
                    return true;
                error = std::format("M6 fixture '{}' hash {} does not match the locked baseline {}; "
                                    "the acceptance fixture must be changed explicitly, not weakened",
                                    name, actual, expected);
                return false;
            };
            if (!check_lock("prompt.md", _prompt_hash, kLockedPromptHash) ||
                !check_lock("game.recipe.json", _recipe_hash, kLockedRecipeHash) ||
                !check_lock("replay.json", _replay_hash, kLockedReplayHash) ||
                !check_lock("acceptance.json", _acceptance_hash, kLockedAcceptanceHash) ||
                !check_lock("defect.json", _defect_hash, kLockedDefectHash) ||
                !check_lock("project_assets.json", _project_assets_hash, kLockedProjectAssetsHash) ||
                !check_lock("scripts/player_controller.lua", _script_hash, kLockedScriptHash))
                return false;
            if (!AutomationJson::Read(recipe_text, _recipe) || !_recipe.IsObject())
            {
                error = "game.recipe.json is not a JSON object";
                return false;
            }
            if (!AutomationJson::Read(replay_text, _replay) || !_replay.IsObject())
            {
                error = "replay.json is not a JSON object";
                return false;
            }
            if (!AutomationJson::Read(acceptance_text, _acceptance) || !_acceptance.IsObject())
            {
                error = "acceptance.json is not a JSON object";
                return false;
            }
            if (!AutomationJson::Read(defect_text, _defect) || !_defect.IsObject())
            {
                error = "defect.json is not a JSON object";
                return false;
            }
            if (!AutomationJson::Read(project_assets_text, _project_assets) || !_project_assets.IsObject())
            {
                error = "project_assets.json is not a JSON object";
                return false;
            }
            if (!ResolveFixtureReferences(_recipe, directory, error) ||
                !ResolveFixtureReferences(_defect, directory, error))
                return false;
            return true;
        }

        E2EGameAcceptance::E2EGameAcceptance(EditorApp &app, EMode mode, M6Fixture fixture)
            : _app(app), _mode(mode), _fixture(std::move(fixture))
        {
            _test_started = std::chrono::steady_clock::now();
            _stage_started = _test_started;
        }

        E2EGameAcceptance::~E2EGameAcceptance()
        {
            Cleanup();
        }

        void E2EGameAcceptance::Start()
        {
            const AutomationObject &acceptance = _fixture._acceptance.AsObject();
            const AutomationObject &tracked = AsObjectOrEmpty(GetField(acceptance, "tracked"));
            if (GetField(acceptance, "tracked") == nullptr)
            {
                Fail("fixture_invalid", "acceptance.json has no tracked object");
                return;
            }
            const AutomationValue *entity_ids = GetField(tracked, "entity_ids");
            const AutomationValue *asset_ids = GetField(tracked, "asset_ids");
            const AutomationValue *events = GetField(tracked, "events");
            if (entity_ids == nullptr || !entity_ids->IsObject() || asset_ids == nullptr || !asset_ids->IsObject() ||
                events == nullptr || !events->IsObject())
            {
                Fail("fixture_invalid", "acceptance.json tracked object is incomplete");
                return;
            }
            _tracked._player = GetString(tracked, "player");
            _tracked._enemy = GetString(tracked, "enemy");
            _tracked._camera = GetString(tracked, "camera");
            _tracked._score_bar = GetString(tracked, "score_bar");
            _tracked._projectile = GetString(tracked, "projectile");
            _tracked._player_id = GetString(entity_ids->AsObject(), "player");
            _tracked._enemy_id = GetString(entity_ids->AsObject(), "enemy");
            _tracked._score_bar_id = GetString(entity_ids->AsObject(), "score_bar");
            _tracked._camera_id = GetString(entity_ids->AsObject(), "camera");
            _tracked._script_asset_id = GetString(asset_ids->AsObject(), "script");
            _tracked._sprite_asset_id = GetString(asset_ids->AsObject(), "sprite");
            _tracked._shot_event = GetString(events->AsObject(), "shot");
            _tracked._kill_event = GetString(events->AsObject(), "kill");
            _tracked._score_event = GetString(events->AsObject(), "score");
            _tracked._game_over_event = GetString(events->AsObject(), "game_over");
            if (_tracked._player.empty() || _tracked._enemy.empty() || _tracked._score_bar.empty() ||
                _tracked._shot_event.empty() || _tracked._kill_event.empty() || _tracked._score_event.empty() ||
                _tracked._game_over_event.empty())
            {
                Fail("fixture_invalid", "acceptance.json tracked names are incomplete");
                return;
            }

            if (const AutomationValue *checkpoints = GetField(acceptance, "checkpoints");
                checkpoints != nullptr && checkpoints->IsArray())
            {
                for (const AutomationValue &entry : checkpoints->AsArray())
                {
                    if (!entry.IsObject())
                    {
                        Fail("fixture_invalid", "acceptance checkpoint must be an object");
                        return;
                    }
                    const AutomationObject &object = entry.AsObject();
                    CheckpointExpectation expectation;
                    expectation._step = GetUInt(object, "step");
                    expectation._capture = GetString(object, "capture");
                    expectation._has_player = GetField(object, "player_x") != nullptr;
                    expectation._player_x = GetNumber(object, "player_x");
                    expectation._player_tolerance = GetNumber(object, "player_tolerance");
                    expectation._has_shots = GetField(object, "shots") != nullptr;
                    expectation._shots = GetUInt(object, "shots");
                    expectation._has_kills = GetField(object, "kills") != nullptr;
                    expectation._kills = GetUInt(object, "kills");
                    expectation._has_score = GetField(object, "score") != nullptr;
                    expectation._score = GetUInt(object, "score");
                    expectation._has_bar = GetField(object, "bar_scale") != nullptr;
                    expectation._bar_scale = GetNumber(object, "bar_scale");
                    expectation._bar_tolerance = GetNumber(object, "bar_tolerance");
                    if (expectation._step == 0u)
                    {
                        Fail("fixture_invalid", "acceptance checkpoint step must be positive");
                        return;
                    }
                    _checkpoints.emplace_back(std::move(expectation));
                }
            }
            std::sort(_checkpoints.begin(), _checkpoints.end(),
                      [](const CheckpointExpectation &lhs, const CheckpointExpectation &rhs)
                      { return lhs._step < rhs._step; });
            if (_checkpoints.empty())
            {
                Fail("fixture_invalid", "acceptance.json has no checkpoints");
                return;
            }

            const auto read_final = [](const AutomationObject &object, FinalExpectation &out)
            {
                out._step = GetUInt(object, "step");
                out._has_bar = GetField(object, "bar_scale") != nullptr;
                out._bar_scale = GetNumber(object, "bar_scale");
                out._bar_tolerance = GetNumber(object, "bar_tolerance");
                out._has_game_over = GetField(object, "game_over") != nullptr;
                out._game_over = GetBool(object, "game_over");
                out._has_projectiles = GetField(object, "projectiles") != nullptr;
                out._projectiles = GetUInt(object, "projectiles");
                out._shots = GetUInt(object, "shots");
                out._kills = GetUInt(object, "kills");
                out._score = GetUInt(object, "score");
                out._max_log_errors = GetUInt(object, "max_log_errors");
            };
            if (const AutomationValue *final_value = GetField(acceptance, "final");
                final_value != nullptr && final_value->IsObject())
                read_final(final_value->AsObject(), _final);
            else
            {
                Fail("fixture_invalid", "acceptance.json has no final object");
                return;
            }
            if (const AutomationValue *defect_value = GetField(acceptance, "defect");
                defect_value != nullptr && defect_value->IsObject())
                read_final(defect_value->AsObject(), _defect_expectation);
            else
            {
                Fail("fixture_invalid", "acceptance.json has no defect object");
                return;
            }

            const AutomationObject &replay = _fixture._replay.AsObject();
            const auto replay_checkpoints = GetField(replay, "checkpoints");
            if (replay_checkpoints == nullptr || !replay_checkpoints->IsArray() ||
                replay_checkpoints->AsArray().size() != _checkpoints.size())
            {
                Fail("fixture_invalid", "replay.json and acceptance.json checkpoint lists differ");
                return;
            }
            for (size_t index = 0u; index < _checkpoints.size(); ++index)
            {
                if (!replay_checkpoints->AsArray()[index].IsNumber() ||
                    static_cast<u64>(replay_checkpoints->AsArray()[index].AsInt()) != _checkpoints[index]._step)
                {
                    Fail("fixture_invalid", "replay.json and acceptance.json checkpoint steps differ");
                    return;
                }
            }

            switch (_mode)
            {
                case EMode::kAuthoring:
                {
                    _next_project_asset = 0u;
                    _phase = EPhase::kAwaitProjectAsset;
                    SubmitNextProjectAsset();
                    break;
                }
                case EMode::kDefectRepair:
                {
                    String error;
                    if (!VerifyPersistedScene(error))
                    {
                        Fail("scene_not_ready", error);
                        return;
                    }
                    _scene_revision_before_defect = BatchScene() != nullptr ? BatchScene()->EditRevision() : 0u;
                    _phase = EPhase::kAwaitInspectBefore;
                    SubmitInspect(_entity_guids.at(_tracked._enemy_id));
                    break;
                }
                case EMode::kReload:
                {
                    String error;
                    if (!VerifyPersistedScene(error))
                    {
                        Fail("scene_not_ready", error);
                        return;
                    }
                    _purpose = ERunPurpose::kReload;
                    StartRun(ERunPurpose::kReload);
                    _phase = EPhase::kRun;
                    break;
                }
            }
        }

        void E2EGameAcceptance::Tick()
        {
            if (_phase == EPhase::kFinished)
                return;
            if (_pending.has_value())
            {
                AutomationResult result;
                if (!PollPending(result))
                    return;
                if (_phase == EPhase::kRun)
                    HandleReplayResult(std::move(result));
                else
                    HandlePhaseResult(std::move(result));
                return;
            }
            if (_phase == EPhase::kRun)
                TickReplay();
        }

        void E2EGameAcceptance::Cleanup()
        {
            if (!_run_active)
                return;
            _run_active = false;
            EditorAutomationService *service = _app.GetAutomationService();
            if (service == nullptr)
                return;
            EditorAutomationContext context;
            AutomationPermissionSet policy = AutomationPermissionSet::All();
            context._policy = &policy;
            context._registry = &service->Registry();
            AutomationObject arguments;
            arguments.emplace("cancel", AutomationValue(true));
            service->Registry().Invoke("gameplay.stop", context, arguments);
        }

        void E2EGameAcceptance::Submit(StringView method, AutomationObject arguments, AutomationPermissionSet policy)
        {
            EditorAutomationService *service = _app.GetAutomationService();
            if (service == nullptr)
            {
                Fail("automation_unavailable", "Editor automation service is unavailable");
                return;
            }
            AutomationRequest request;
            request._request_id = _request_id++;
            request._method = String(method);
            request._arguments = std::move(arguments);
            request._context._caller = "m6-e2e";
            request._context._interactive = false;
            _pending = service->Submit(std::move(request), std::move(policy));
        }

        bool E2EGameAcceptance::PollPending(AutomationResult &out)
        {
            if (!_pending.has_value())
                return false;
            if (_pending->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                return false;
            out = _pending->get();
            _pending.reset();
            return true;
        }

        void E2EGameAcceptance::Fail(String code, String message)
        {
            if (_phase == EPhase::kFinished)
                return;
            LOG_ERROR("[M6] {} failed: {} ({})", ModeName(_mode), code, message);
            Cleanup();
            _error_code = std::move(code);
            _error_message = std::move(message);
            _passed = false;
            _completed = true;
            _phase = EPhase::kFinished;
        }

        void E2EGameAcceptance::Succeed(String message)
        {
            if (_phase == EPhase::kFinished)
                return;
            String integrity_error;
            _fixture_integrity_ok = VerifyFixtureUnchanged(integrity_error);
            if (!_fixture_integrity_ok)
            {
                Fail("fixture_modified", integrity_error);
                return;
            }
            _actual = std::move(message);
            _passed = true;
            _completed = true;
            _phase = EPhase::kFinished;
            RecordTiming("total", std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - _test_started));
        }

        bool E2EGameAcceptance::VerifyFixtureUnchanged(String &error) const
        {
            const auto check = [&](const char *name, const String &expected) -> bool
            {
                String text;
                if (!ReadTextFile(_fixture._directory / name, text))
                {
                    error = std::format("fixture '{}' disappeared during the run", name);
                    return false;
                }
                if (HashHex(text) != expected)
                {
                    error = std::format("fixture '{}' was modified during the run", name);
                    return false;
                }
                return true;
            };
            return check("prompt.md", _fixture._prompt_hash) &&
                   check("game.recipe.json", _fixture._recipe_hash) &&
                   check("replay.json", _fixture._replay_hash) &&
                   check("acceptance.json", _fixture._acceptance_hash) &&
                   check("defect.json", _fixture._defect_hash) &&
                   check("project_assets.json", _fixture._project_assets_hash) &&
                   check("scripts/player_controller.lua", _fixture._script_hash);
        }

        void E2EGameAcceptance::HandlePhaseResult(AutomationResult result)
        {
            switch (_phase)
            {
                case EPhase::kAwaitProjectAsset:
                {
                    if (!result._success)
                    {
                        Fail(result._error._code, result._error._message);
                        return;
                    }
                    SubmitNextProjectAsset();
                    return;
                }
                case EPhase::kAwaitPreview:
                {
                    if (!result._success)
                    {
                        Fail(result._error._code, result._error._message);
                        return;
                    }
                    const AutomationObject &data = result._data.AsObject();
                    if (!GetBool(data, "valid"))
                    {
                        const AutomationValue *conflicts = GetField(data, "conflicts");
                        Fail("recipe_preview_invalid", conflicts != nullptr ? conflicts->Dump() : "recipe preview rejected");
                        return;
                    }
                    AutomationObject arguments;
                    arguments.emplace("recipe", _fixture._recipe);
                    Submit("game.recipe.apply", std::move(arguments),
                           AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    _phase = EPhase::kAwaitApply;
                    return;
                }
                case EPhase::kAwaitApply:
                {
                    if (!result._success)
                    {
                        Fail(result._error._code, result._error._message);
                        return;
                    }
                    _build_result = AutomationArray{result._data};
                    String error;
                    if (!VerifyBuiltScene(true, error))
                    {
                        Fail("build_invalid", error);
                        return;
                    }
                    Submit("scene.save", {}, AutomationPermissionSet::All());
                    _phase = EPhase::kAwaitSave;
                    return;
                }
                case EPhase::kAwaitSave:
                {
                    if (!result._success)
                    {
                        Fail("scene_save_failed", result._error._message);
                        return;
                    }
                    StartRun(ERunPurpose::kAcceptance);
                    _phase = EPhase::kRun;
                    return;
                }
                case EPhase::kAwaitInspectBefore:
                {
                    String preset;
                    String error;
                    if (!result._success || !ReadColliderPreset(result, preset, error))
                    {
                        Fail("defect_inspect_failed", result._success ? error : result._error._message);
                        return;
                    }
                    _inspect_preset_before = preset;
                    const AutomationObject &defect = _fixture._defect.AsObject();
                    const AutomationObject &target = AsObjectOrEmpty(GetField(defect, "target"));
                    const String component = GetString(target, "component_type");
                    const String property = GetString(target, "property_path");
                    const String bad_value = GetString(defect, "bad_value");
                    if (component.empty() || property.empty() || bad_value.empty())
                    {
                        Fail("fixture_invalid", "defect.json target is incomplete");
                        return;
                    }
                    String transaction_error;
                    SubmitTransaction(_entity_guids.at(_tracked._enemy_id), component, property, bad_value,
                                      transaction_error);
                    if (!transaction_error.empty())
                    {
                        Fail("defect_inject_failed", transaction_error);
                        return;
                    }
                    _phase = EPhase::kAwaitInject;
                    return;
                }
                case EPhase::kAwaitInject:
                {
                    if (!result._success)
                    {
                        Fail("defect_inject_failed", result._error._message);
                        return;
                    }
                    _scene_revision_after_inject = BatchScene() != nullptr ? BatchScene()->EditRevision() : 0u;
                    SubmitInspect(_entity_guids.at(_tracked._enemy_id));
                    _phase = EPhase::kAwaitInspectInjected;
                    return;
                }
                case EPhase::kAwaitInspectInjected:
                {
                    String preset;
                    String error;
                    if (!result._success || !ReadColliderPreset(result, preset, error))
                    {
                        Fail("defect_inject_verify_failed", result._success ? error : result._error._message);
                        return;
                    }
                    const AutomationObject &defect = _fixture._defect.AsObject();
                    if (preset != GetString(defect, "bad_value"))
                    {
                        Fail("defect_inject_verify_failed", std::format("preset={} expected={}", preset,
                            GetString(defect, "bad_value")));
                        return;
                    }
                    _inspect_preset_injected = preset;
                    StartRun(ERunPurpose::kDefect);
                    _phase = EPhase::kRun;
                    return;
                }
                case EPhase::kAwaitRepairTransaction:
                {
                    if (!result._success)
                    {
                        Fail("defect_repair_failed", result._error._message);
                        return;
                    }
                    SubmitInspect(_entity_guids.at(_tracked._enemy_id));
                    _phase = EPhase::kAwaitInspectRepair;
                    return;
                }
                case EPhase::kAwaitInspectRepair:
                {
                    String preset;
                    String error;
                    if (!result._success || !ReadColliderPreset(result, preset, error))
                    {
                        Fail("defect_repair_verify_failed", result._success ? error : result._error._message);
                        return;
                    }
                    _inspect_preset_after_repair = preset;
                    if (preset != GetString(_fixture._defect.AsObject(), "good_value"))
                    {
                        Fail("defect_repair_verify_failed", std::format("preset={} expected={}", preset,
                            GetString(_fixture._defect.AsObject(), "good_value")));
                        return;
                    }
                    _repaired = true;
                    StartRun(ERunPurpose::kRepair);
                    _phase = EPhase::kRun;
                    return;
                }
                case EPhase::kAwaitRepairSave:
                {
                    if (!result._success)
                    {
                        Fail("repair_save_failed", result._error._message);
                        return;
                    }
                    const RunMetrics &metrics = _final_metrics;
                    Succeed(std::format(
                        "repaired collision preset, replay passed: player_x={:.2f}, shots={}, kills={}, score={}, game_over={}",
                        metrics._player_x, metrics._shots, metrics._kills, metrics._score, metrics._game_over));
                    return;
                }
                default:
                    Fail("e2e_phase_invalid", "unexpected automation result for the current phase");
                    return;
            }
        }

        void E2EGameAcceptance::StartRun(ERunPurpose purpose)
        {
            _purpose = purpose;
            if (purpose == ERunPurpose::kDefect)
                _defect_checkpoint_results.clear();
            else
                _checkpoint_results.clear();
            _replay_stage = EReplayStage::kAwaitStart;
            _current_step = 0u;
            _next_action = 0u;
            _next_checkpoint = 0u;
            _replay_gate_passed = true;
            _native_assert_passed = false;
            _native_assert_recorded = false;
            _native_assert_result = AutomationValue();
            _stop_clean = false;
            _run_active = false;
            _scene_revision_before_run = BatchScene() != nullptr ? BatchScene()->EditRevision() : 0u;
            _stage_started = std::chrono::steady_clock::now();

            const AutomationObject &replay = _fixture._replay.AsObject();
            _run_id = std::format("{}-{}-{}", GetString(replay, "run_id", "m6"), PurposeName(purpose), _run_serial++);
            AutomationObject arguments;
            arguments.emplace("seed", AutomationValue(static_cast<u64>(GetNumber(replay, "seed"))));
            arguments.emplace("fixed_delta_time", NumberValue(GetNumber(replay, "fixed_delta_time", 1.0 / 60.0)));
            arguments.emplace("max_steps", AutomationValue(GetUInt(replay, "max_steps", 36000u)));
            arguments.emplace("run_id", AutomationValue(_run_id));
            if (const AutomationValue *actions = GetField(replay, "input_actions");
                actions != nullptr && actions->IsArray())
                arguments.emplace("input_actions", *actions);
            Submit("gameplay.start", std::move(arguments),
                   AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
        }

        void E2EGameAcceptance::TickReplay()
        {
            if (_replay_stage != EReplayStage::kQueueInputs && _replay_stage != EReplayStage::kStep &&
                _replay_stage != EReplayStage::kAwaitStep)
                return;
            const AutomationObject &replay = _fixture._replay.AsObject();
            if (_replay_stage == EReplayStage::kQueueInputs)
            {
                const AutomationValue *actions = GetField(replay, "actions");
                const AutomationArray empty;
                const AutomationArray &list = actions != nullptr && actions->IsArray() ? actions->AsArray() : empty;
                if (_next_action < list.size())
                {
                    if (!list[_next_action].IsObject())
                    {
                        Fail("replay_invalid", "replay action must be an object");
                        return;
                    }
                    const AutomationObject &action = list[_next_action].AsObject();
                    AutomationObject arguments;
                    arguments.emplace("action", AutomationValue(GetString(action, "action")));
                    const AutomationValue *value = GetField(action, "value");
                    if (value == nullptr)
                    {
                        Fail("replay_invalid", "replay action has no value");
                        return;
                    }
                    arguments.emplace("value", *value);
                    arguments.emplace("step", AutomationValue(static_cast<u64>(GetUInt(action, "step", 1u))));
                    arguments.emplace("hold_steps", AutomationValue(GetUInt(action, "hold_steps", 1u)));
                    ++_next_action;
                    Submit("gameplay.input", std::move(arguments),
                           AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    return;
                }
                _replay_stage = EReplayStage::kStep;
            }

            if (_replay_stage == EReplayStage::kAwaitStep)
            {
                Submit("gameplay.status", {}, AutomationPermissionSet::ReadOnly());
                return;
            }

            if (_replay_stage != EReplayStage::kStep)
                return;

            if (_next_checkpoint >= _checkpoints.size())
            {
                AutomationArray assertions;
                BuildNativeAssertions(assertions);
                AutomationObject arguments;
                arguments.emplace("assertions", AutomationValue(std::move(assertions)));
                Submit("gameplay.assert", std::move(arguments), AutomationPermissionSet::ReadOnly());
                _replay_stage = EReplayStage::kAssert;
                return;
            }

            const u64 target = _checkpoints[_next_checkpoint]._step;
            if (_current_step < target)
            {
                AutomationObject arguments;
                arguments.emplace("steps", AutomationValue(static_cast<u64>(target - _current_step)));
                Submit("gameplay.step", std::move(arguments),
                       AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                _target_step = target;
                _replay_stage = EReplayStage::kAwaitStep;
                return;
            }

            AutomationObject arguments;
            arguments.emplace("max_entities", AutomationValue(128));
            arguments.emplace("max_events", AutomationValue(128));
            Submit("gameplay.snapshot", std::move(arguments), AutomationPermissionSet::ReadOnly());
            _replay_stage = EReplayStage::kSnapshot;
        }

        void E2EGameAcceptance::HandleReplayResult(AutomationResult result)
        {
            switch (_replay_stage)
            {
                case EReplayStage::kAwaitStart:
                {
                    if (!result._success)
                    {
                        Fail("gameplay_start_failed", result._error._message);
                        return;
                    }
                    _run_active = true;
                    _replay_stage = EReplayStage::kQueueInputs;
                    return;
                }
                case EReplayStage::kQueueInputs:
                {
                    if (!result._success)
                    {
                        Fail("replay_input_failed", result._error._message);
                        return;
                    }
                    return;
                }
                case EReplayStage::kAwaitStep:
                {
                    if (!result._success)
                    {
                        Fail("gameplay_step_failed", result._error._message);
                        return;
                    }
                    const AutomationObject &data = result._data.AsObject();
                    const String state = GetString(data, "state");
                    const u64 step = GetUInt(data, "steps_completed");
                    if (state == "failed")
                    {
                        Fail("gameplay_run_failed", GetString(data, "error_message", "run failed"));
                        return;
                    }
                    if (step < _target_step)
                    {
                        Submit("gameplay.status", {}, AutomationPermissionSet::ReadOnly());
                        return;
                    }
                    _current_step = step;
                    AutomationObject arguments;
                    arguments.emplace("max_entities", AutomationValue(128));
                    arguments.emplace("max_events", AutomationValue(128));
                    Submit("gameplay.snapshot", std::move(arguments), AutomationPermissionSet::ReadOnly());
                    _replay_stage = EReplayStage::kSnapshot;
                    return;
                }
                case EReplayStage::kSnapshot:
                {
                    if (!result._success)
                    {
                        Fail("gameplay_snapshot_failed", result._error._message);
                        return;
                    }
                    CheckpointResult record;
                    record._expectation = _checkpoints[_next_checkpoint];
                    record._snapshot = result._data;
                    RecordMetricsFromSnapshot(result._data);
                    record._metrics = _current_metrics;
                    EvaluateCheckpoint(record._expectation, record._metrics, record._failures);
                    if (!record._failures.empty() && _purpose != ERunPurpose::kDefect)
                        _replay_gate_passed = false;
                    if (!record._failures.empty() && _purpose == ERunPurpose::kDefect)
                        _replay_gate_passed = false;
                    if (_purpose == ERunPurpose::kDefect)
                        _defect_checkpoint_results.emplace_back(std::move(record));
                    else
                        _checkpoint_results.emplace_back(std::move(record));

                    if (!_checkpoints[_next_checkpoint]._capture.empty())
                    {
                        _capture_label = std::format("{}-{}", PurposeName(_purpose), _checkpoints[_next_checkpoint]._capture);
                        _capture_step = _checkpoints[_next_checkpoint]._step;
                        _capture_id = 0u;
                        AutomationObject arguments;
                        arguments.emplace("view_kind", AutomationValue("game"));
                        arguments.emplace("width", AutomationValue(480));
                        arguments.emplace("height", AutomationValue(270));
                        Submit("gameplay.capture", std::move(arguments),
                               AutomationPermissionSet::With(EAutomationPermission::kExternalEffect));
                        _replay_stage = EReplayStage::kCaptureStatus;
                        return;
                    }
                    ++_next_checkpoint;
                    _replay_stage = EReplayStage::kStep;
                    return;
                }
                case EReplayStage::kCaptureStatus:
                {
                    if (!result._success)
                    {
                        Fail("gameplay_capture_failed", result._error._message);
                        return;
                    }
                    const AutomationObject &data = result._data.AsObject();
                    if (_capture_id == 0u)
                    {
                        _capture_id = GetUInt(data, "capture_id");
                        if (_capture_id == 0u)
                        {
                            Fail("gameplay_capture_failed", "capture request returned no capture_id");
                            return;
                        }
                    }
                    const String state = GetString(data, "state");
                    if (state == "failed" || state == "cancelled")
                    {
                        Fail("gameplay_capture_" + state, GetString(data, "error_message", state));
                        return;
                    }
                    if (state != "completed")
                    {
                        AutomationObject arguments;
                        arguments.emplace("capture_id", AutomationValue(_capture_id));
                        Submit("render.capture_view_status", std::move(arguments), AutomationPermissionSet::ReadOnly());
                        return;
                    }
                    const String run_id = GetString(data, "run_id");
                    const u64 step = GetUInt(data, "gameplay_step");
                    const AutomationValue *files = GetField(data, "files");
                    if (run_id != _run_id || step != _capture_step || files == nullptr || !files->IsArray() ||
                        files->AsArray().empty())
                    {
                        Fail("gameplay_capture_binding", std::format("run={} step={} files={}", run_id, step,
                            files != nullptr ? static_cast<u64>(files->AsArray().size()) : 0ull));
                        return;
                    }
                    _capture_path = files->AsArray()[0].AsString();
                    AutomationObject arguments;
                    arguments.emplace("capture_id", AutomationValue(_capture_id));
                    arguments.emplace("max_bytes", AutomationValue(kMaxCaptureBytes));
                    Submit("render.capture_view_read", std::move(arguments), AutomationPermissionSet::ReadOnly());
                    _replay_stage = EReplayStage::kCaptureRead;
                    return;
                }
                case EReplayStage::kCaptureRead:
                {
                    if (!result._success)
                    {
                        Fail("gameplay_capture_read_failed", result._error._message);
                        return;
                    }
                    const AutomationObject &data = result._data.AsObject();
                    const String image = GetString(data, "image_base64");
                    CaptureEvidence evidence;
                    evidence._label = _capture_label;
                    evidence._run_id = _run_id;
                    evidence._step = _capture_step;
                    evidence._capture_id = _capture_id;
                    evidence._path = _capture_path;
                    evidence._camera_name = GetString(data, "camera_name");
                    evidence._camera_position = GetVector3(data, "camera_position");
                    evidence._camera_forward = GetVector3(data, "camera_forward", Vector3f::kForward);
                    evidence._camera_orthographic = GetBool(data, "camera_orthographic");
                    evidence._camera_size = static_cast<f32>(GetNumber(data, "camera_size"));
                    evidence._camera_near = static_cast<f32>(GetNumber(data, "camera_near"));
                    evidence._camera_far = static_cast<f32>(GetNumber(data, "camera_far"));
                    evidence._width = GetUInt(data, "width");
                    evidence._height = GetUInt(data, "height");
                    evidence._frame_index = GetUInt(data, "frame_index");
                    evidence._image_ok = image.starts_with("iVBORw0KGgo") && LooksLikePng(std::filesystem::path(_capture_path));
                    std::error_code size_error;
                    evidence._bytes = std::filesystem::file_size(evidence._path, size_error);
                    if (size_error)
                        evidence._bytes = 0u;
                    if (!evidence._image_ok || evidence._bytes == 0u)
                    {
                        Fail("gameplay_capture_invalid", "capture image is missing or not a PNG");
                        return;
                    }
                    _captures.emplace_back(std::move(evidence));
                    ++_next_checkpoint;
                    _replay_stage = EReplayStage::kStep;
                    return;
                }
                case EReplayStage::kAssert:
                {
                    if (!result._success)
                    {
                        Fail("gameplay_assert_failed", result._error._message);
                        return;
                    }
                    _native_assert_result = result._data;
                    _native_assert_passed = GetBool(result._data.AsObject(), "passed");
                    _native_assert_recorded = true;
                    if (_purpose == ERunPurpose::kDefect)
                        _defect_native_assert_result = result._data;
                    AutomationObject arguments;
                    arguments.emplace("cancel", AutomationValue(false));
                    Submit("gameplay.stop", std::move(arguments),
                           AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    _replay_stage = EReplayStage::kStop;
                    return;
                }
                case EReplayStage::kStop:
                {
                    if (!result._success)
                    {
                        Fail("gameplay_stop_failed", result._error._message);
                        return;
                    }
                    const AutomationObject &data = result._data.AsObject();
                    _stop_clean = !GetBool(data, "active") && !GetBool(data, "play_mode");
                    _run_active = false;
                    CompleteReplay();
                    return;
                }
                default:
                    Fail("replay_phase_invalid", "unexpected automation result during replay");
                    return;
            }
        }

        void E2EGameAcceptance::CompleteReplay()
        {
            RecordTiming(PurposeName(_purpose), std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - _stage_started));
            if (!_stop_clean)
            {
                Fail("gameplay_stop_not_clean", "run is still active or Play mode was not restored");
                return;
            }
            const Scene *scene = BatchScene();
            if (scene == nullptr || scene->EditRevision() != _scene_revision_before_run)
            {
                Fail("scene_modified_by_run", std::format("revision {} -> {}", _scene_revision_before_run,
                    scene != nullptr ? scene->EditRevision() : 0u));
                return;
            }

            const RunMetrics &metrics = !_defect_checkpoint_results.empty() && _purpose == ERunPurpose::kDefect
                ? _defect_checkpoint_results.back()._metrics
                : (!_checkpoint_results.empty() ? _checkpoint_results.back()._metrics : _current_metrics);

            if (_purpose == ERunPurpose::kDefect)
            {
                Vector<String> defect_failures;
                EvaluateFinal(_defect_expectation, metrics, defect_failures);
                if (!defect_failures.empty())
                {
                    Fail("defect_metrics_mismatch", StringsJoin(defect_failures));
                    return;
                }
                Vector<String> normal_failures;
                const bool normal_accepted = EvaluateFinal(_final, metrics, normal_failures);
                if (normal_accepted)
                {
                    Fail("defect_not_reproduced", "the injected defect did not change observable gameplay");
                    return;
                }
                if (_replay_gate_passed && _native_assert_passed)
                {
                    Fail("defect_not_detected", "checkpoint and native assertions passed with the defect active");
                    return;
                }
                _defect_metrics = metrics;
                _defect_failure_observed = true;
                _diagnosis = std::format(
                    "enemy collider preset '{}' prevents projectile contact; observed shots={}, kills={}, score={}, "
                    "game_over={} while acceptance expects kills={} and score={}",
                    _inspect_preset_injected, metrics._shots, metrics._kills, metrics._score, metrics._game_over,
                    _final._kills, _final._score);
                const AutomationObject &defect = _fixture._defect.AsObject();
                const AutomationObject &target = AsObjectOrEmpty(GetField(defect, "target"));
                String transaction_error;
                SubmitTransaction(_entity_guids.at(_tracked._enemy_id), GetString(target, "component_type"),
                                  GetString(target, "property_path"), GetString(defect, "good_value"),
                                  transaction_error);
                if (!transaction_error.empty())
                {
                    Fail("defect_repair_failed", transaction_error);
                    return;
                }
                _phase = EPhase::kAwaitRepairTransaction;
                return;
            }

            if (!_replay_gate_passed)
            {
                String details;
                for (const CheckpointResult &checkpoint : _checkpoint_results)
                    for (const String &failure : checkpoint._failures)
                        details += (details.empty() ? "" : "; ") + failure;
                Fail("acceptance_checkpoint_failed", std::move(details));
                return;
            }
            if (!_native_assert_passed)
            {
                const AutomationValue *failures = GetField(_native_assert_result.AsObject(), "failures");
                Fail("acceptance_assert_failed", failures != nullptr ? failures->Dump() : "native assertion failed");
                return;
            }
            _final_metrics = metrics;

            if (_purpose == ERunPurpose::kRepair)
            {
                Submit("scene.save", {}, AutomationPermissionSet::All());
                _phase = EPhase::kAwaitRepairSave;
                return;
            }
            Succeed(std::format("replay passed: player_x={:.2f}, shots={}, kills={}, score={}, game_over={}",
                metrics._player_x, metrics._shots, metrics._kills, metrics._score, metrics._game_over));
        }

        bool E2EGameAcceptance::CopyFixtureTexture(StringView source_uri, String &error)
        {
            const std::filesystem::path source_file =
                _fixture._directory / "textures" / std::filesystem::path(String(source_uri)).filename();
            const Path target_file = AssetSystem::GetResSysPath(String(source_uri));
            std::error_code filesystem_error;
            if (!std::filesystem::is_regular_file(source_file, filesystem_error))
            {
                error = std::format("fixture texture '{}' is missing", source_file.string());
                return false;
            }
            std::filesystem::create_directories(target_file.parent_path(), filesystem_error);
            if (filesystem_error)
            {
                error = std::format("failed to create texture directory '{}': {}", target_file.parent_path().string(),
                                    filesystem_error.message());
                return false;
            }
            if (!std::filesystem::exists(target_file, filesystem_error))
                std::filesystem::copy_file(source_file, target_file, std::filesystem::copy_options::none,
                                           filesystem_error);
            if (filesystem_error)
            {
                error = std::format("failed to copy texture '{}': {}", target_file.string(),
                                    filesystem_error.message());
                return false;
            }
            return true;
        }

        void E2EGameAcceptance::SubmitNextProjectAsset()
        {
            const AutomationValue *assets_value = GetField(_fixture._project_assets.AsObject(), "assets");
            if (assets_value == nullptr || !assets_value->IsArray())
            {
                Fail("fixture_invalid", "project_assets.json has no assets array");
                return;
            }
            const AutomationArray &assets = assets_value->AsArray();
            while (_next_project_asset < assets.size())
            {
                const AutomationValue &entry = assets[_next_project_asset];
                if (!entry.IsObject())
                {
                    Fail("fixture_invalid", "project_assets entry must be an object");
                    return;
                }
                const AutomationObject &object = entry.AsObject();
                const String kind = GetString(object, "kind");
                const String asset_path = GetString(object, "asset_path");
                if (asset_path.empty())
                {
                    Fail("fixture_invalid", "project_assets entry has no asset_path");
                    return;
                }
                if (kind == "texture")
                {
                    String error;
                    if (!CopyFixtureTexture(GetString(object, "source_path"), error))
                    {
                        Fail("project_asset_prepare_failed", error);
                        return;
                    }
                }
                ++_next_project_asset;
                if (AssetSystem::Get().Database().Find(asset_path).has_value())
                    continue;
                _phase = EPhase::kAwaitProjectAsset;
                Submit("asset.create", object,
                       AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                return;
            }

            AutomationObject arguments;
            arguments.emplace("recipe", _fixture._recipe);
            _phase = EPhase::kAwaitPreview;
            Submit("game.recipe.preview", std::move(arguments), AutomationPermissionSet::ReadOnly());
        }

        void E2EGameAcceptance::SubmitInspect(const String &entity_guid)
        {            AutomationObject arguments;
            arguments.emplace("entity_guid", AutomationValue(entity_guid));
            AutomationObject component;
            component.emplace("type", AutomationValue("Ailu.ECS.Collider2DComponent"));
            component.emplace("property_paths", AutomationValue(AutomationArray{AutomationValue("_preset")}));
            arguments.emplace("components", AutomationValue(AutomationArray{AutomationValue(std::move(component))}));
            Submit("scene.inspect_entity", std::move(arguments), AutomationPermissionSet::ReadOnly());
        }

        void E2EGameAcceptance::SubmitTransaction(const String &entity_guid, StringView component_type,
                                                  StringView property_path, const String &value, String &error)
        {
            if (component_type.empty() || property_path.empty() || value.empty())
            {
                error = "transaction target is incomplete";
                return;
            }
            AutomationObject target;
            target.emplace("kind", AutomationValue("component"));
            target.emplace("entity_guid", AutomationValue(entity_guid));
            target.emplace("component_type", AutomationValue(String(component_type)));
            AutomationObject property;
            property.emplace("target", AutomationValue(std::move(target)));
            property.emplace("property_path", AutomationValue(String(property_path)));
            property.emplace("value", AutomationValue(value));
            AutomationObject operation;
            operation.emplace("operation", AutomationValue("scene.set_property"));
            operation.emplace("arguments", AutomationValue(std::move(property)));
            AutomationObject arguments;
            arguments.emplace("operations", AutomationValue(AutomationArray{AutomationValue(std::move(operation))}));
            Submit("editor.apply_transaction", std::move(arguments),
                   AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
        }

        bool E2EGameAcceptance::ReadColliderPreset(const AutomationResult &inspect, String &preset, String &error) const
        {
            preset.clear();
            if (!inspect._success || !inspect._data.IsObject())
            {
                error = "inspect result is not an object";
                return false;
            }
            const AutomationValue *components = GetField(inspect._data.AsObject(), "components");
            if (components == nullptr || !components->IsArray())
            {
                error = "inspect result has no components";
                return false;
            }
            for (const AutomationValue &entry : components->AsArray())
            {
                if (!entry.IsObject())
                    continue;
                const AutomationObject &component = entry.AsObject();
                if (GetString(component, "type") != "Ailu.ECS.Collider2DComponent")
                    continue;
                const AutomationValue *properties = GetField(component, "properties");
                if (properties != nullptr && properties->IsObject())
                {
                    preset = GetString(properties->AsObject(), "_preset");
                    if (!preset.empty())
                        return true;
                }
                error = "collider preset property is missing";
                return false;
            }
            error = "entity has no Collider2DComponent";
            return false;
        }

        bool E2EGameAcceptance::ResolveMappedEntity(const AutomationObject &data, StringView id, String &guid,
                                                    String &action) const
        {
            const AutomationValue *entities = GetField(data, "entities");
            if (entities == nullptr || !entities->IsArray())
                return false;
            for (const AutomationValue &entry : entities->AsArray())
            {
                if (!entry.IsObject())
                    continue;
                const AutomationObject &object = entry.AsObject();
                if (GetString(object, "id") != id)
                    continue;
                guid = GetString(object, "entity_guid");
                action = GetString(object, "action");
                return true;
            }
            return false;
        }

        bool E2EGameAcceptance::ResolveMappedAsset(const AutomationObject &data, StringView id, String &guid,
                                                   String &action) const
        {
            const AutomationValue *assets = GetField(data, "assets");
            if (assets == nullptr || !assets->IsArray())
                return false;
            for (const AutomationValue &entry : assets->AsArray())
            {
                if (!entry.IsObject())
                    continue;
                const AutomationObject &object = entry.AsObject();
                if (GetString(object, "id") != id)
                    continue;
                guid = GetString(object, "asset_guid");
                action = GetString(object, "action");
                return true;
            }
            return false;
        }

        bool E2EGameAcceptance::VerifyBuiltScene(bool require_asset_refs, String &error)
        {
            if (_build_result.empty() || !_build_result[0].IsObject())
            {
                error = "recipe apply result is missing";
                return false;
            }
            const AutomationObject &data = _build_result[0].AsObject();
            const String entity_ids[] = { _tracked._player_id, _tracked._enemy_id, _tracked._score_bar_id,
                                          _tracked._camera_id };
            for (const String &id : entity_ids)
            {
                String guid;
                String action;
                if (id.empty() || !ResolveMappedEntity(data, id, guid, action) || guid.empty() ||
                    (action != "created" && action != "updated"))
                {
                    error = std::format("recipe did not map entity '{}'", id);
                    return false;
                }
                _entity_guids[id] = guid;
            }
            const String asset_ids[] = { _tracked._script_asset_id, _tracked._sprite_asset_id };
            for (const String &id : asset_ids)
            {
                String guid;
                String action;
                if (id.empty() || !ResolveMappedAsset(data, id, guid, action) || guid.empty() ||
                    (action != "create" && action != "reuse"))
                {
                    error = std::format("recipe did not map asset '{}'", id);
                    return false;
                }
                _asset_guids[id] = guid;
            }
            if (!require_asset_refs)
                return true;

            Scene *scene = BatchScene();
            if (scene == nullptr)
            {
                error = "no active scene";
                return false;
            }
            const auto entity_by_id = [&](StringView id) -> ECS::Entity
            {
                const auto it = _entity_guids.find(String(id));
                return it != _entity_guids.end() ? scene->FindEntity(Guid(it->second)) : ECS::kInvalidEntity;
            };
            ECS::Register &registry = scene->GetRegister();
            const ECS::Entity player = entity_by_id(_tracked._player_id);
            const ECS::Entity enemy = entity_by_id(_tracked._enemy_id);
            const ECS::Entity score_bar = entity_by_id(_tracked._score_bar_id);
            if (player == ECS::kInvalidEntity || enemy == ECS::kInvalidEntity || score_bar == ECS::kInvalidEntity)
            {
                error = "recipe entities are missing from the scene";
                return false;
            }
            const auto *player_script = registry.GetComponent<ECS::ScriptComponent>(player);
            const auto *player_sprite = registry.GetComponent<ECS::SpriteRendererComponent>(player);
            const auto *enemy_body = registry.GetComponent<ECS::RigidBody2DComponent>(enemy);
            const auto *enemy_collider = registry.GetComponent<ECS::Collider2DComponent>(enemy);
            const auto *bar_sprite = registry.GetComponent<ECS::SpriteRendererComponent>(score_bar);
            if (player_script == nullptr || player_script->_script_asset.ToString() != _asset_guids.at(_tracked._script_asset_id))
            {
                error = "player script reference was not applied";
                return false;
            }
            if (player_sprite == nullptr || player_sprite->SpriteSnapshot() == nullptr ||
                player_sprite->_sprite_guid.ToString() != _asset_guids.at(_tracked._sprite_asset_id))
            {
                error = "player sprite reference was not resolved";
                return false;
            }
            if (enemy_body == nullptr || enemy_body->_type != ECS::EBody2DType::kStatic || enemy_collider == nullptr ||
                enemy_collider->_preset != ECS::ECollisionPreset2D::kEnemy || enemy_collider->_shapes.empty())
            {
                error = "enemy 2D physics components were not applied";
                return false;
            }
            if (bar_sprite == nullptr || bar_sprite->SpriteSnapshot() == nullptr)
            {
                error = "score bar sprite reference was not resolved";
                return false;
            }
            if (AssetSystem::Get().LoadSnapshot<ScriptAsset>(Guid(_asset_guids.at(_tracked._script_asset_id))) == nullptr)
            {
                error = "generated script asset could not be loaded";
                return false;
            }
            return true;
        }

        bool E2EGameAcceptance::VerifyPersistedScene(String &error)
        {
            Scene *scene = BatchScene();
            if (scene == nullptr)
            {
                error = "no active scene";
                return false;
            }
            if (!AssetSystem::Get().Database().Find("project://Input/M6InputActions.alasset"))
            {
                error = "persisted project is missing project://Input/M6InputActions.alasset (play-mode input)";
                return false;
            }
            const auto find_by_name = [scene](StringView name) -> std::pair<Guid, ECS::Entity>
            {
                for (const ECS::Entity entity : scene->EntityView())
                {
                    if (entity == scene->SceneRoot())
                        continue;
                    const auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                    const Guid *guid = scene->FindEntityGuid(entity);
                    if (tag != nullptr && guid != nullptr && tag->_name == name)
                        return {*guid, entity};
                }
                return {Guid::EmptyGuid(), ECS::kInvalidEntity};
            };
            const auto [player_guid, player] = find_by_name(_tracked._player);
            const auto [enemy_guid, enemy] = find_by_name(_tracked._enemy);
            const auto [bar_guid, score_bar] = find_by_name(_tracked._score_bar);
            if (!player_guid.IsValid() || !enemy_guid.IsValid() || !bar_guid.IsValid())
            {
                error = "persisted scene is missing generated entities";
                return false;
            }
            if (const auto [camera_guid, camera] = find_by_name(_tracked._camera); !camera_guid.IsValid() ||
                camera == ECS::kInvalidEntity)
            {
                error = "persisted scene is missing the generated camera";
                return false;
            }
            _entity_guids[_tracked._player_id] = player_guid.ToString();
            _entity_guids[_tracked._enemy_id] = enemy_guid.ToString();
            _entity_guids[_tracked._score_bar_id] = bar_guid.ToString();
            if (const auto [camera_guid, camera] = find_by_name(_tracked._camera); camera_guid.IsValid())
                _entity_guids[_tracked._camera_id] = camera_guid.ToString();

            ECS::Register &registry = scene->GetRegister();
            const auto *player_script = registry.GetComponent<ECS::ScriptComponent>(player);
            const auto *player_sprite = registry.GetComponent<ECS::SpriteRendererComponent>(player);
            const auto *enemy_collider = registry.GetComponent<ECS::Collider2DComponent>(enemy);
            const auto *bar_sprite = registry.GetComponent<ECS::SpriteRendererComponent>(score_bar);
            if (player_script == nullptr || player_script->_script_asset.IsEmpty() ||
                AssetSystem::Get().LoadSnapshot<ScriptAsset>(player_script->_script_asset) == nullptr)
            {
                error = "persisted player script reference was not resolved";
                return false;
            }
            if (player_sprite == nullptr || player_sprite->SpriteSnapshot() == nullptr || player_sprite->_sprite_guid.IsEmpty())
            {
                error = "persisted player sprite reference was not resolved";
                return false;
            }
            if (enemy_collider == nullptr || enemy_collider->_preset != ECS::ECollisionPreset2D::kEnemy)
            {
                error = std::format("persisted enemy collider preset is not kEnemy (defect active?)");
                return false;
            }
            if (bar_sprite == nullptr || bar_sprite->SpriteSnapshot() == nullptr)
            {
                error = "persisted score bar sprite reference was not resolved";
                return false;
            }
            _asset_guids[_tracked._script_asset_id] = player_script->_script_asset.ToString();
            _asset_guids[_tracked._sprite_asset_id] = player_sprite->_sprite_guid.ToString();
            return true;
        }

        void E2EGameAcceptance::RecordMetricsFromSnapshot(const AutomationValue &snapshot)
        {
            _current_metrics = {};
            if (!snapshot.IsObject())
                return;
            _current_metrics._valid = true;
            const AutomationObject &data = snapshot.AsObject();
            if (const AutomationValue *status = GetField(data, "status"); status != nullptr && status->IsObject())
                _current_metrics._step = GetUInt(status->AsObject(), "steps_completed");
            if (const AutomationValue *hash = GetField(data, "state_hash"); hash != nullptr && hash->IsNumber())
                _current_metrics._state_hash = std::format("{:016x}", hash->AsUInt());
            if (const AutomationValue *entities = GetField(data, "entities"); entities != nullptr && entities->IsArray())
            {
                for (const AutomationValue &entry : entities->AsArray())
                {
                    if (!entry.IsObject())
                        continue;
                    const AutomationObject &entity = entry.AsObject();
                    const String name = GetString(entity, "name");
                    if (name == _tracked._player)
                    {
                        if (const AutomationValue *position = GetField(entity, "position");
                            position != nullptr && position->IsArray() && !position->AsArray().empty())
                            _current_metrics._player_x = position->AsArray()[0].AsFloat();
                    }
                    else if (name == _tracked._score_bar)
                    {
                        if (const AutomationValue *scale = GetField(entity, "scale");
                            scale != nullptr && scale->IsArray() && !scale->AsArray().empty())
                            _current_metrics._bar_scale = scale->AsArray()[0].AsFloat();
                    }
                    else if (name == _tracked._projectile)
                        ++_current_metrics._projectiles;
                }
            }
            if (const AutomationValue *events = GetField(data, "events"); events != nullptr && events->IsArray())
            {
                for (const AutomationValue &entry : events->AsArray())
                {
                    if (!entry.IsObject())
                        continue;
                    const String type = GetString(entry.AsObject(), "type");
                    if (type == _tracked._shot_event) ++_current_metrics._shots;
                    else if (type == _tracked._kill_event) ++_current_metrics._kills;
                    else if (type == _tracked._score_event) ++_current_metrics._score;
                    else if (type == _tracked._game_over_event) ++_current_metrics._game_over;
                }
            }
        }

        bool E2EGameAcceptance::EvaluateCheckpoint(const CheckpointExpectation &expectation,
                                                   const RunMetrics &metrics, Vector<String> &failures) const
        {
            const auto fail = [&](String message)
            {
                failures.emplace_back(std::move(message));
            };
            if (!metrics._valid)
            {
                fail("snapshot metrics are invalid");
                return false;
            }
            if (expectation._has_player &&
                std::abs(metrics._player_x - expectation._player_x) > expectation._player_tolerance)
                fail(std::format("step {}: player_x={} expected={} tol={}", expectation._step,
                    metrics._player_x, expectation._player_x, expectation._player_tolerance));
            if (expectation._has_shots && metrics._shots != expectation._shots)
                fail(std::format("step {}: shots={} expected={}", expectation._step, metrics._shots,
                    expectation._shots));
            if (expectation._has_kills && metrics._kills != expectation._kills)
                fail(std::format("step {}: kills={} expected={}", expectation._step, metrics._kills,
                    expectation._kills));
            if (expectation._has_score && metrics._score != expectation._score)
                fail(std::format("step {}: score={} expected={}", expectation._step, metrics._score,
                    expectation._score));
            if (expectation._has_bar && std::abs(metrics._bar_scale - expectation._bar_scale) > expectation._bar_tolerance)
                fail(std::format("step {}: bar_scale={} expected={} tol={}", expectation._step,
                    metrics._bar_scale, expectation._bar_scale, expectation._bar_tolerance));
            return failures.empty();
        }

        bool E2EGameAcceptance::EvaluateFinal(const FinalExpectation &expectation, const RunMetrics &metrics,
                                              Vector<String> &failures) const
        {
            const auto fail = [&](String message)
            {
                failures.emplace_back(std::move(message));
            };
            if (!metrics._valid)
            {
                fail("final snapshot metrics are invalid");
                return false;
            }
            if (metrics._shots != expectation._shots)
                fail(std::format("final shots={} expected={}", metrics._shots, expectation._shots));
            if (metrics._kills != expectation._kills)
                fail(std::format("final kills={} expected={}", metrics._kills, expectation._kills));
            if (metrics._score != expectation._score)
                fail(std::format("final score={} expected={}", metrics._score, expectation._score));
            if (expectation._has_game_over && (metrics._game_over > 0u) != expectation._game_over)
                fail(std::format("final game_over events={} expected={}", metrics._game_over, expectation._game_over));
            if (expectation._has_bar &&
                std::abs(metrics._bar_scale - expectation._bar_scale) > expectation._bar_tolerance)
                fail(std::format("final bar_scale={} expected={} tol={}", metrics._bar_scale,
                    expectation._bar_scale, expectation._bar_tolerance));
            if (expectation._has_projectiles && metrics._projectiles != expectation._projectiles)
                fail(std::format("final projectiles={} expected={}", metrics._projectiles,
                    expectation._projectiles));
            return failures.empty();
        }

        void E2EGameAcceptance::BuildNativeAssertions(AutomationArray &assertions) const
        {
            AutomationObject steps;
            steps.emplace("type", AutomationValue("value_within"));
            steps.emplace("field", AutomationValue("steps_completed"));
            steps.emplace("value", AutomationValue(_final._step));
            steps.emplace("tolerance", AutomationValue(0));
            assertions.emplace_back(AutomationValue(std::move(steps)));
            const auto event = [&assertions](const String &type)
            {
                AutomationObject entry;
                entry.emplace("type", AutomationValue("event_occurred"));
                entry.emplace("event_type", AutomationValue(type));
                assertions.emplace_back(AutomationValue(std::move(entry)));
            };
            event(_tracked._shot_event);
            event(_tracked._kill_event);
            event(_tracked._score_event);
            if (_final._game_over)
                event(_tracked._game_over_event);
            AutomationObject errors;
            errors.emplace("type", AutomationValue("scene_error_count"));
            errors.emplace("max", AutomationValue(_final._max_log_errors));
            assertions.emplace_back(AutomationValue(std::move(errors)));
        }

        void E2EGameAcceptance::RecordTiming(StringView name, std::chrono::milliseconds duration)
        {
            _timings.emplace(String(name), AutomationValue(static_cast<u64>(duration.count())));
        }

        const char *E2EGameAcceptance::PurposeName(ERunPurpose purpose)
        {
            switch (purpose)
            {
                case ERunPurpose::kAcceptance: return "acceptance";
                case ERunPurpose::kDefect: return "defect";
                case ERunPurpose::kRepair: return "repair";
                case ERunPurpose::kReload: return "reload";
            }
            return "unknown";
        }

        AutomationValue E2EGameAcceptance::MetricsValue(const RunMetrics &metrics) const
        {
            AutomationObject object;
            object.emplace("valid", AutomationValue(metrics._valid));
            object.emplace("step", AutomationValue(metrics._step));
            object.emplace("player_x", NumberValue(metrics._player_x));
            object.emplace("bar_scale", NumberValue(metrics._bar_scale));
            object.emplace("shots", AutomationValue(metrics._shots));
            object.emplace("kills", AutomationValue(metrics._kills));
            object.emplace("score", AutomationValue(metrics._score));
            object.emplace("game_over", AutomationValue(metrics._game_over));
            object.emplace("projectiles", AutomationValue(metrics._projectiles));
            object.emplace("state_hash", AutomationValue(metrics._state_hash));
            return AutomationValue(std::move(object));
        }

        AutomationValue E2EGameAcceptance::MakeCheckpointReport(const CheckpointResult &result) const
        {
            AutomationObject object;
            object.emplace("step", AutomationValue(result._expectation._step));
            object.emplace("capture", AutomationValue(result._expectation._capture));
            object.emplace("status", AutomationValue(result._failures.empty() ? "passed" : "failed"));
            object.emplace("metrics", MetricsValue(result._metrics));
            object.emplace("failures", StringsValue(result._failures));
            object.emplace("snapshot", result._snapshot);
            return AutomationValue(std::move(object));
        }

        AutomationValue E2EGameAcceptance::BuildReport() const
        {
            AutomationObject report;
            report.emplace("schema_version", AutomationValue(1));
            report.emplace("mode", AutomationValue(ModeName(_mode)));
            report.emplace("status", AutomationValue(_passed ? "passed" : "failed"));
            report.emplace("run_id", AutomationValue(_run_id));
            if (!_error_code.empty())
            {
                AutomationObject error;
                error.emplace("code", AutomationValue(_error_code));
                error.emplace("message", AutomationValue(_error_message));
                report.emplace("error", AutomationValue(std::move(error)));
            }
            if (!_actual.empty())
                report.emplace("actual", AutomationValue(_actual));

            AutomationObject fixture;
            fixture.emplace("directory", AutomationValue(_fixture._directory.string()));
            AutomationObject hashes;
            hashes.emplace("prompt", AutomationValue(_fixture._prompt_hash));
            hashes.emplace("recipe", AutomationValue(_fixture._recipe_hash));
            hashes.emplace("replay", AutomationValue(_fixture._replay_hash));
            hashes.emplace("acceptance", AutomationValue(_fixture._acceptance_hash));
            hashes.emplace("defect", AutomationValue(_fixture._defect_hash));
            hashes.emplace("project_assets", AutomationValue(_fixture._project_assets_hash));
            hashes.emplace("script", AutomationValue(_fixture._script_hash));
            fixture.emplace("hashes", AutomationValue(std::move(hashes)));
            fixture.emplace("integrity", AutomationValue(_fixture_integrity_ok));
            report.emplace("fixture", AutomationValue(std::move(fixture)));

            AutomationObject tracked;
            tracked.emplace("player", AutomationValue(_tracked._player));
            tracked.emplace("enemy", AutomationValue(_tracked._enemy));
            tracked.emplace("score_bar", AutomationValue(_tracked._score_bar));
            tracked.emplace("projectile", AutomationValue(_tracked._projectile));
            report.emplace("tracked", AutomationValue(std::move(tracked)));

            if (!_build_result.empty())
                report.emplace("build", _build_result[0]);

            AutomationArray checkpoints;
            for (const CheckpointResult &checkpoint : _checkpoint_results)
                checkpoints.emplace_back(MakeCheckpointReport(checkpoint));
            report.emplace("checkpoints", AutomationValue(std::move(checkpoints)));

            AutomationArray defect_checkpoints;
            for (const CheckpointResult &checkpoint : _defect_checkpoint_results)
                defect_checkpoints.emplace_back(MakeCheckpointReport(checkpoint));
            report.emplace("defect_checkpoints", AutomationValue(std::move(defect_checkpoints)));

            report.emplace("final_metrics", MetricsValue(_final_metrics));
            report.emplace("defect_metrics", MetricsValue(_defect_metrics));
            report.emplace("native_assert", _native_assert_result);
            report.emplace("defect_native_assert", _defect_native_assert_result);

            AutomationArray captures;
            for (const CaptureEvidence &capture : _captures)
            {
                AutomationObject entry;
                entry.emplace("label", AutomationValue(capture._label));
                entry.emplace("run_id", AutomationValue(capture._run_id));
                entry.emplace("step", AutomationValue(capture._step));
                entry.emplace("capture_id", AutomationValue(capture._capture_id));
                entry.emplace("path", AutomationValue(capture._path));
                entry.emplace("camera_name", AutomationValue(capture._camera_name));
                entry.emplace("camera_position", AutomationValue(AutomationArray{
                    AutomationValue(static_cast<f64>(capture._camera_position.x)),
                    AutomationValue(static_cast<f64>(capture._camera_position.y)),
                    AutomationValue(static_cast<f64>(capture._camera_position.z))}));
                entry.emplace("camera_forward", AutomationValue(AutomationArray{
                    AutomationValue(static_cast<f64>(capture._camera_forward.x)),
                    AutomationValue(static_cast<f64>(capture._camera_forward.y)),
                    AutomationValue(static_cast<f64>(capture._camera_forward.z))}));
                entry.emplace("camera_orthographic", AutomationValue(capture._camera_orthographic));
                entry.emplace("camera_size", AutomationValue(static_cast<f64>(capture._camera_size)));
                entry.emplace("camera_near", AutomationValue(static_cast<f64>(capture._camera_near)));
                entry.emplace("camera_far", AutomationValue(static_cast<f64>(capture._camera_far)));
                entry.emplace("width", AutomationValue(capture._width));
                entry.emplace("height", AutomationValue(capture._height));
                entry.emplace("frame_index", AutomationValue(capture._frame_index));
                entry.emplace("bytes", AutomationValue(capture._bytes));
                entry.emplace("image_ok", AutomationValue(capture._image_ok));
                captures.emplace_back(AutomationValue(std::move(entry)));
            }
            report.emplace("captures", AutomationValue(std::move(captures)));

            AutomationObject defect;
            defect.emplace("preset_before", AutomationValue(_inspect_preset_before));
            defect.emplace("preset_injected", AutomationValue(_inspect_preset_injected));
            defect.emplace("preset_after_repair", AutomationValue(_inspect_preset_after_repair));
            defect.emplace("scene_revision_before", AutomationValue(_scene_revision_before_defect));
            defect.emplace("scene_revision_after_inject", AutomationValue(_scene_revision_after_inject));
            defect.emplace("failure_observed", AutomationValue(_defect_failure_observed));
            defect.emplace("repaired", AutomationValue(_repaired));
            defect.emplace("diagnosis", AutomationValue(_diagnosis));
            defect.emplace("native_failures", _defect_native_assert_result);
            report.emplace("defect", AutomationValue(std::move(defect)));
            report.emplace("timings", AutomationValue(_timings));
            return AutomationValue(std::move(report));
        }

        void E2EGameAcceptance::WriteArtifacts(const std::filesystem::path &directory) const
        {
            std::error_code error;
            std::filesystem::create_directories(directory / "fixtures", error);
            std::filesystem::create_directories(directory / "captures", error);
            if (error)
                return;
            const auto copy_if_exists = [](const std::filesystem::path &source, const std::filesystem::path &target)
            {
                std::error_code copy_error;
                if (!std::filesystem::is_regular_file(source, copy_error))
                    return;
                std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing,
                                           copy_error);
            };
            for (const char *name : {"prompt.md", "game.recipe.json", "replay.json", "acceptance.json", "defect.json",
                                     "project_assets.json", "ASSET_LICENSE.md"})
                copy_if_exists(_fixture._directory / name, directory / "fixtures" / name);
            copy_if_exists(_fixture._directory / "scripts" / "player_controller.lua",
                           directory / "fixtures" / "player_controller.lua");
            std::filesystem::create_directories(directory / "fixtures" / "textures", error);
            if (!error)
            {
                for (const auto &entry : std::filesystem::directory_iterator(_fixture._directory / "textures", error))
                    if (!error && entry.is_regular_file())
                        copy_if_exists(entry.path(), directory / "fixtures" / "textures" / entry.path().filename());
            }
            for (const CaptureEvidence &capture : _captures)
                if (!capture._path.empty())
                    copy_if_exists(std::filesystem::path(capture._path),
                                   directory / "captures" / std::filesystem::path(capture._path).filename());
            std::ofstream output(directory / "report.json", std::ios::out | std::ios::trunc);
            if (output)
                output << AutomationJson::Write(BuildReport());
        }
    }// namespace Editor
}// namespace Ailu
