#include <optional>
#include <algorithm>
#include "Framework/Common/StringUtils.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Core/FnvHash.h"
#include "Framework/Script/ScriptSystem.h"
#include "Framework/Script/ScriptEntity.h"
#include "Framework/Script/ScriptScene.h"
#include "Framework/Script/ScriptDeclarations.h"
#include "ScriptSystemImpl.h"
#include "Framework/Math/MatrixMath.h"
#include "Framework/Math/Transform.h"
#include "Physics/2D/Physics2D.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Physics/2D/Physics2DSystem.h"

#include "Framework/Common/Log.h"
#include "Framework/Common/Application.h"
#include "Input/InputSystem.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/StringEncoding.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/StackTrace.h"
#include "Framework/Common/TimeMgr.h"
#include "Assets/ScriptAsset.h"
#include "Input/InputActionAsset.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Scene.h"
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/UIFramework.h"
#include "pch.h"
#include <cerrno>
#include <fstream>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#if AILU_ENABLE_LUA_SCRIPTING
#include <sol/utility/is_integer.hpp>
#endif

namespace Ailu
{
    namespace fs = std::filesystem;

#if AILU_ENABLE_LUA_SCRIPTING
    Vector<ScriptLuaBindingFunction> &ScriptLuaBindingRegister::GetFunctions()
    {
        static Vector<ScriptLuaBindingFunction> s_functions;
        return s_functions;
    }

    ScriptLuaBindingRegister::ScriptLuaBindingRegister(ScriptLuaBindingFunction function)
    {
        GetFunctions().emplace_back(function);
    }

    void ScriptLuaBindingRegister::RegisterAll(sol::state &lua)
    {
        for (const ScriptLuaBindingFunction function : GetFunctions())
            function(lua);
    }
#endif

    namespace
    {
        ScriptEntity MakeScriptEntity(SceneManagement::Scene *scene, ECS::Entity entity)
        {
            ScriptEntity result;
            result._scene = scene;
            result._entity = entity;
            return result;
        }

        ScriptScene MakeScriptScene(SceneManagement::Scene *scene)
        {
            ScriptScene result;
            result._scene = scene;
            return result;
        }

        ScriptAssetValue MakeScriptAssetValue(const Guid &guid, const String &asset_type)
        {
            ScriptAssetValue result;
            result._guid = guid;
            result._asset_type = asset_type;
            return result;
        }

        std::optional<ECS::EScriptPropertyType> ResolveScriptPropertyHint(const String &type_hint)
        {
            const String normalized_hint = StringUtils::ToLowerAscii(type_hint);
            if (normalized_hint == "bool" || normalized_hint == "boolean") return ECS::EScriptPropertyType::kBool;
            if (normalized_hint == "int" || normalized_hint == "integer") return ECS::EScriptPropertyType::kInt;
            if (normalized_hint == "float" || normalized_hint == "number") return ECS::EScriptPropertyType::kFloat;
            if (normalized_hint == "string") return ECS::EScriptPropertyType::kString;
            if (normalized_hint == "vec2" || normalized_hint == "vector2") return ECS::EScriptPropertyType::kVector2;
            if (normalized_hint == "vec3" || normalized_hint == "vector3") return ECS::EScriptPropertyType::kVector3;
            if (normalized_hint == "vec4" || normalized_hint == "vector4") return ECS::EScriptPropertyType::kVector4;
            if (normalized_hint == "color") return ECS::EScriptPropertyType::kColor;
            if (normalized_hint == "entity") return ECS::EScriptPropertyType::kEntity;
            if (normalized_hint == "asset") return ECS::EScriptPropertyType::kAsset;
            return std::nullopt;
        }

        bool ParseLiteralNumber(const String &source, f64 &value)
        {
            const String text = StringUtils::Trim(source);
            if (text.empty() || text.find('\0') != String::npos) return false;
            char *end = nullptr;
            errno = 0;
            value = std::strtod(text.c_str(), &end);
            return end == text.c_str() + text.size() && errno != ERANGE && std::isfinite(value);
        }

        bool MakeStaticProperty(const ScriptPropertyDeclaration &declaration, ECS::ScriptPropertyData &property)
        {
            property._name = declaration._name;
            property._is_override = false;
            if (declaration._is_asset)
            {
                property._type = ECS::EScriptPropertyType::kAsset;
                property._asset_type = declaration._asset_type;
                const auto value = ScriptAssetValue::FromReference(declaration._asset_type, declaration._reference);
                property._asset_type = value._asset_type;
                property._guid_value = value._guid;
                return true;
            }
            const auto type = ResolveScriptPropertyHint(declaration._type_hint);
            if (!type.has_value()) return false;
            property._type = *type;
            const String literal = StringUtils::Trim(declaration._default_value);
            if (literal.empty()) return false;
            if (*type == ECS::EScriptPropertyType::kBool)
            {
                if (literal != "true" && literal != "false") return false;
                property._bool_value = literal == "true";
                return true;
            }
            if (*type == ECS::EScriptPropertyType::kString)
            {
                if (!declaration._has_string_default) return false;
                property._string_value = declaration._string_default;
                return true;
            }
            if (*type == ECS::EScriptPropertyType::kInt || *type == ECS::EScriptPropertyType::kFloat)
            {
                f64 value = 0.0;
                if (!ParseLiteralNumber(literal, value)) return false;
                if (*type == ECS::EScriptPropertyType::kInt)
                {
                    if (value < std::numeric_limits<i32>::min() || value > std::numeric_limits<i32>::max()) return false;
                    property._int_value = static_cast<i32>(value);
                }
                else
                {
                    if (std::abs(value) > std::numeric_limits<f32>::max()) return false;
                    property._float_value = static_cast<f32>(value);
                }
                return true;
            }
            if (*type == ECS::EScriptPropertyType::kEntity) return true;
            const size_t open = literal.find('(');
            if (open == String::npos || !literal.ends_with(')')) return false;
            const String arguments = StringUtils::Trim(literal.substr(open + 1u, literal.size() - open - 2u));
            if (arguments.empty()) return true;
            const u32 dimension = *type == ECS::EScriptPropertyType::kVector2 ? 2u : *type == ECS::EScriptPropertyType::kVector3 ? 3u : 4u;
            size_t begin = 0u;
            for (u32 index = 0u; index < dimension; ++index)
            {
                const size_t end = arguments.find(',', begin);
                f64 value = 0.0;
                if (!ParseLiteralNumber(arguments.substr(begin, end == String::npos ? String::npos : end - begin), value) ||
                    std::abs(value) > std::numeric_limits<f32>::max() || (end == String::npos) != (index + 1u == dimension)) return false;
                property._vector_value[index] = static_cast<f32>(value);
                begin = end + 1u;
            }
            return true;
        }

#if AILU_ENABLE_LUA_SCRIPTING
        std::optional<ECS::EScriptPropertyType> ResolveScriptPropertyType(const sol::object &value, const String &type_hint)
        {
            if (const auto type = ResolveScriptPropertyHint(type_hint); type.has_value()) return type;
            if (value.is<ScriptAssetValue>()) return ECS::EScriptPropertyType::kAsset;
            if (value.is<bool>()) return ECS::EScriptPropertyType::kBool;
            if (value.is<String>()) return ECS::EScriptPropertyType::kString;
            if (value.is<Vector2f>()) return ECS::EScriptPropertyType::kVector2;
            if (value.is<Vector3f>()) return ECS::EScriptPropertyType::kVector3;
            if (value.is<Vector4f>()) return ECS::EScriptPropertyType::kVector4;
            if (value.is<Math::Color>()) return ECS::EScriptPropertyType::kColor;
            if (value.get_type() == sol::type::number)
                return sol::utility::is_integer(value) ? ECS::EScriptPropertyType::kInt : ECS::EScriptPropertyType::kFloat;
            return std::nullopt;
        }

#endif

        std::optional<fs::path> ResolveScriptPath(const String &path)
        {
            if (path.empty())
                return std::nullopt;

            Path direct_path;
            if (PathUtils::TryPathFromUtf8(path, direct_path))
            {
                if (fs::exists(direct_path))
                    return fs::weakly_canonical(direct_path);
                if (direct_path.is_absolute())
                    return std::nullopt;
            }

            WString wide_path;
            if (path.find('\0') != String::npos || !Utf8ToWide(path, wide_path))
                return std::nullopt;
            const Path resource_path(AssetSystem::GetResSysPath(path));
            if (fs::exists(resource_path))
                return fs::weakly_canonical(resource_path);

            return std::nullopt;
        }

        String NormalizeScriptKey(const fs::path &path)
        {
            String utf8_path;
            if (!PathUtils::TryPathToUtf8(path, utf8_path))
                throw std::invalid_argument("ScriptSystem: invalid native script path");
            return PathUtils::FormatFilePath(utf8_path);
        }

        String ScriptSourceHash(StringView source)
        {
            return std::format("{:016x}", Hash::Fnv1a64(source.data(), source.size(), 1469598103934665603ull));
        }

        bool ReadScriptSource(const Path &path, String &source, String *hash = nullptr)
        {
            constexpr std::streamoff kMaxScriptBytes = 4 * 1024 * 1024;
            std::ifstream file(path, std::ios::binary | std::ios::ate);
            if (!file)
                return false;
            const auto size = file.tellg();
            if (size < 0 || size > kMaxScriptBytes)
                return false;
            source.resize(static_cast<size_t>(size));
            file.seekg(0);
            if (!source.empty() && !file.read(source.data(), static_cast<std::streamsize>(source.size())))
                return false;
            if (hash)
                *hash = ScriptSourceHash(source);
            // Match Lua loadfile's UTF-8 BOM and leading interpreter-line handling.
            if (source.starts_with("\xEF\xBB\xBF"))
                source.erase(0, 3);
            if (!source.empty() && source.front() == '#')
            {
                const auto newline = source.find('\n');
                source.replace(0, newline == String::npos ? source.size() : newline, "");
            }
            return true;
        }

    }

        std::optional<fs::path> ResolveScriptAssetPath(const Guid &script_asset)
        {
            if (script_asset == Guid::EmptyGuid())
                return std::nullopt;
            if (const auto asset = AssetSystem::Get().GetHandle<ScriptAsset>(script_asset).ResolveMutableSnapshot())
                return ResolveScriptPath(asset->SourceFile());
            Ref<ScriptAsset> loaded_asset = AssetSystem::Get().LoadSnapshot<ScriptAsset>(script_asset);
            return loaded_asset == nullptr ? std::nullopt : ResolveScriptPath(loaded_asset->SourceFile());
        }

    namespace
    {
        ScriptSystem *s_script_system = nullptr;
    }

    ScriptSystem::ScriptSystem()
#if AILU_ENABLE_LUA_SCRIPTING
        : _impl(MakeScope<Impl>())
#endif
    {
        AL_ASSERT_MSG(s_script_system == nullptr, "ScriptSystem already initialized");
        s_script_system = this;
    }

    ScriptSystem::~ScriptSystem()
    {
        if (s_script_system == this)
            s_script_system = nullptr;
    }

    ScriptSystem &ScriptSystem::Get()
    {
        AL_ASSERT_MSG(s_script_system != nullptr, "ScriptSystem has not been initialized");
        return *s_script_system;
    }

    ScriptSystem *ScriptSystem::TryGet()
    {
        return s_script_system;
    }

    void ScriptSystem::Init()
    {
        if (s_script_system == nullptr)
            AL_NEW_TAG(EMemoryTag::kScript, ScriptSystem);
    }

    void ScriptSystem::Shutdown()
    {
        if (s_script_system != nullptr)
            AL_DELETE(s_script_system);
    }

    ScriptInput &ScriptSystem::GetInput()
    {
        return _input;
    }

#if AILU_ENABLE_LUA_SCRIPTING
    sol::state &ScriptSystem::GetState()
    {
        return _impl->_lua;
    }

    const sol::state &ScriptSystem::GetState() const
    {
        return _impl->_lua;
    }

    size_t ScriptSystem::ActiveSubscriptionCount() const
    {
        return _impl->_subscriptions.size();
    }
#endif

    int ScriptSystem::Initialize()
    {
        if (_is_initialized)
            return 0;

#if AILU_ENABLE_LUA_SCRIPTING
        _impl->_lua.open_libraries(sol::lib::base,
                            sol::lib::coroutine,
                            sol::lib::debug,
                            sol::lib::math,
                            sol::lib::os,
                            sol::lib::package,
                            sol::lib::string,
                            sol::lib::table);
        RegisterCoreBindings();
        _impl->_traceback = _impl->_lua["debug"]["traceback"];
        // Keep Lua's original require and record only paths that its searcher actually resolved.
        _impl->_lua.set_function("__ailu_script_directory", [this]() -> String
        {
            if (!_impl->_loading_script_directory.empty())
                return _impl->_loading_script_directory;
            const auto *instance = _impl->_currently_invoking_instance;
            if (!instance)
                return {};
            const auto path = _loaded_script_files.find(instance->_resolved_script_path);
            return path == _loaded_script_files.end() ? String{} : PathUtils::ToUtf8(path->second.parent_path());
        });
        _impl->_lua.set_function("__ailu_require_enter", [this](const String &name) -> bool
        {
            if (_impl->_require_stack.size() >= 64u || name.size() > 256u ||
                std::any_of(_impl->_require_stack.begin(), _impl->_require_stack.end(),
                    [&](const auto &frame) { return frame._name == name; }))
                return false;
            _impl->_require_stack.push_back({name, {}, {}});
            return true;
        });
        _impl->_lua.set_function("__ailu_require_resolved", [this](const String &path)
        {
            if (_impl->_require_stack.empty() || !AssetSystem::TryGet() || AssetSystem::ProjectRootPath().empty())
                return;
            Path native;
            std::error_code error;
            if (!PathUtils::TryPathFromUtf8(path, native))
                return;
            const auto canonical = fs::weakly_canonical(native, error);
            if (error)
                return;
            const auto root = fs::weakly_canonical(AssetSystem::ProjectRootPath(), error);
            if (error)
                return;
            const auto relative = fs::relative(canonical, root, error);
            if (!error && !relative.empty() && *relative.begin() != ".." && !relative.is_absolute() && canonical.extension() == ".lua")
                _impl->_require_stack.back()._path = NormalizeScriptKey(canonical);
        });
        _impl->_lua.set_function("__ailu_require_leave", [this](bool success, bool fresh)
        {
            if (_impl->_require_stack.empty())
                return;
            auto frame = std::move(_impl->_require_stack.back());
            _impl->_require_stack.pop_back();
            if (!success)
                return;
            if (fresh)
            {
                if (frame._path.empty())
                    _impl->_module_paths.erase(frame._name);
                else
                    _impl->_module_paths.insert_or_assign(frame._name, frame._path);
                _impl->_module_children.insert_or_assign(frame._name, std::move(frame._children));
            }
            if (!_impl->_require_stack.empty())
                _impl->_require_stack.back()._children.insert(frame._name);
            else if (!_impl->_loading_script_key.empty())
                _impl->_loading_modules.insert(frame._name);
            else if (_impl->_currently_invoking_instance)
                _impl->_script_modules[_impl->_currently_invoking_instance->_resolved_script_path].insert(frame._name);
        });
        _impl->_lua.script(R"lua(
            local globals = _G
            function __ailu_reload_environment()
                local env, active, wrote = {}, true, false
                rawset(env, "_G", env)
                setmetatable(env, {
                    __index = globals,
                    __newindex = function(_, key, value)
                        if active then
                            wrote = true
                            error("global writes require a script restart", 2)
                        end
                        rawset(globals, key, value)
                    end
                })
                return env, function()
                    active = false
                    for key, value in next, env do
                        if key ~= "_G" or value ~= env then wrote = true end
                    end
                    rawset(env, "_G", globals)
                    return wrote
                end
            end
            local original_require = require
            local lua_searcher = package.searchers[2]
            local pack, unpack = table.pack, table.unpack
            package.searchers[2] = function(name)
                local result = pack(lua_searcher(name))
                if type(result[1]) == "function" and type(result[2]) == "string" then
                    __ailu_require_resolved(result[2])
                end
                return unpack(result, 1, result.n)
            end
            function require(name)
                if type(name) ~= "string" then return original_require(name) end
                if not __ailu_require_enter(name) then
                    error("circular or excessive require: " .. tostring(name), 2)
                end
                local previous_path = package.path
                local directory = __ailu_script_directory()
                if directory ~= "" then
                    package.path = directory .. "/?.lua;" .. directory .. "/?/init.lua;" .. previous_path
                end
                local result = pack(pcall(original_require, name))
                __ailu_require_leave(result[1], result.n >= 3)
                package.path = previous_path
                if not result[1] then error(result[2], 2) end
                return unpack(result, 2, result.n)
            end
        )lua");
        if (auto *application = Application::Instance(); application != nullptr && application->GetInputSystemPtr() != nullptr)
        {
            _impl->_input_event_listener_id = application->GetInputSystem().AddActionEventListener(
                [this](const InputActionEvent &event) { DispatchInputEvent(event); });
        }
        LOG_INFO("ScriptSystem initialized with Lua backend");
#else
        LOG_WARNING("ScriptSystem initialized without Lua backend. Enable AILU_ENABLE_LUA_SCRIPTING and provide Lua/sol2 to activate scripting.");
#endif

        _is_initialized = true;
        return 0;
    }

    void ScriptSystem::Finalize()
    {
#if AILU_ENABLE_LUA_SCRIPTING
        if (_impl->_input_event_listener_id != 0u)
        {
            if (auto *application = Application::Instance(); application != nullptr && application->GetInputSystemPtr() != nullptr)
                application->GetInputSystem().RemoveActionEventListener(_impl->_input_event_listener_id);
            _impl->_input_event_listener_id = 0u;
        }
        for (auto &[key, instance] : _impl->_instances)
        {
            InvokeComponentMethod(instance, instance._on_destroy);
            ClearSubscriptions(instance);
        }
        _impl->_instances.clear();
        _impl->_prototypes.clear();
        _impl->_reload_results.clear();
        _impl->_script_modules.clear();
        _impl->_module_children.clear();
        _impl->_module_paths.clear();
        _impl->_require_stack.clear();
        _impl->_loading_script_key.clear();
        _impl->_loading_script_directory.clear();
        _impl->_subscriptions.clear();
        _impl->_collider_event_sources.clear();
        _impl->_animator_event_sources.clear();
        ClearPhysicsContactBridges();
        _impl->_currently_invoking_instance = nullptr;
        _impl->_next_subscription_id = 1u;
        _impl->_traceback = sol::protected_function();
        _impl->_lua = sol::state();
#endif
        _loaded_script_files.clear();
        _script_versions.clear();
        _pending_reload_assets.clear();
        while (!_reload_queue.empty())
            _reload_queue.pop();
        _last_delta_time = 0.0f;
        _last_fixed_delta_time = 0.0f;
        _last_render_alpha = 0.0f;
        _is_initialized = false;
    }

#if AILU_ENABLE_LUA_SCRIPTING
    std::optional<ScriptSystem::ScriptInstanceKey> ScriptSystem::FindInstanceKey(const ScriptInstance *instance) const
    {
        const auto iter = std::find_if(_impl->_instances.begin(), _impl->_instances.end(), [instance](const auto &pair)
        {
            return &pair.second == instance;
        });
        return iter != _impl->_instances.end() ? std::optional<ScriptInstanceKey>(iter->first) : std::nullopt;
    }

    ScriptSubscriptionHandle ScriptSystem::RegisterSubscription(const ScriptInstanceKey &owner, std::function<void()> unsubscribe)
    {
        const ScriptSubscriptionHandle subscription_id = _impl->_next_subscription_id++;
        _impl->_subscriptions.emplace(subscription_id, ScriptSubscription{std::move(unsubscribe)});
        auto instance_iter = _impl->_instances.find(owner);
        if (instance_iter != _impl->_instances.end())
            instance_iter->second._subscriptions.emplace_back(subscription_id);
        return subscription_id;
    }

    std::shared_ptr<void> ScriptSystem::CaptureCurrentCallbackContext(const sol::protected_function &callback) const
    {
        if (_impl->_currently_invoking_instance == nullptr || !callback.valid())
        {
            return {};
        }
        const auto owner = FindInstanceKey(_impl->_currently_invoking_instance);
        if (!owner.has_value())
        {
            return {};
        }
        const Weak<ScriptCallbackEpoch> epoch = _impl->_currently_invoking_instance->_callback_epoch;
        if (epoch.expired())
        {
            return {};
        }
        auto context = MakeRef<Impl::CallbackContext>();
        context->_owner = *owner;
        context->_epoch = epoch;
        return context;
    }

    ScriptSubscriptionHandle ScriptSystem::RegisterSubscription(const std::shared_ptr<void> &opaque_context,
                                                                  std::function<void()> unsubscribe)
    {
        if (!opaque_context)
        {
            return 0u;
        }
        const auto context = std::static_pointer_cast<Impl::CallbackContext>(opaque_context);
        const auto epoch = context->_epoch.lock();
        const auto instance = _impl->_instances.find(context->_owner);
        if (epoch == nullptr || instance == _impl->_instances.end() || instance->second._callback_epoch != epoch)
        {
            return 0u;
        }
        return RegisterSubscription(context->_owner, std::move(unsubscribe));
    }

    ScriptSystem::CallbackInvocationToken ScriptSystem::BeginExternalLuaCallback(const std::shared_ptr<void> &opaque_context,
                                                                                  sol::protected_function &callback)
    {
        if (!opaque_context)
        {
            return {};
        }
        const auto context = std::static_pointer_cast<Impl::CallbackContext>(opaque_context);
        auto epoch = context->_epoch.lock();
        const auto instance_iter = _impl->_instances.find(context->_owner);
        if (epoch == nullptr || instance_iter == _impl->_instances.end() || instance_iter->second._callback_epoch != epoch ||
            instance_iter->second._faulted || !instance_iter->second._is_enabled)
        {
            return {};
        }
        CallbackInvocationToken token;
        token._previous_instance = _impl->_currently_invoking_instance;
        token._active_epoch = std::move(epoch);
        token._is_valid = true;
        _impl->_currently_invoking_instance = &instance_iter->second;
        if (_impl->_traceback.valid())
        {
            callback.set_error_handler(_impl->_traceback);
        }
        return token;
    }

    void ScriptSystem::FinishExternalLuaCallback(const std::shared_ptr<void> &opaque_context,
                                                 sol::protected_function_result result,
                                                 const CallbackInvocationToken &token)
    {
        if (!token._is_valid)
        {
            return;
        }
        _impl->_currently_invoking_instance = token._previous_instance;
        if (result.valid())
        {
            return;
        }
        if (!opaque_context)
        {
            return;
        }
        const auto context = std::static_pointer_cast<Impl::CallbackContext>(opaque_context);
        const auto &epoch = token._active_epoch;
        const auto instance_iter = _impl->_instances.find(context->_owner);
        if (epoch == nullptr || instance_iter == _impl->_instances.end() || instance_iter->second._callback_epoch != epoch)
        {
            return;
        }
        sol::error error = result;
        ScriptInstance &instance = instance_iter->second;
        ReportError(instance._resolved_script_path.empty() ? instance._script_asset.ToString() : instance._resolved_script_path, error);
        instance._faulted = true;
        instance._last_error = error.what();
    }

    bool ScriptSystem::Unsubscribe(ScriptSubscriptionHandle subscription_id)
    {
        const auto subscription_iter = _impl->_subscriptions.find(subscription_id);
        if (subscription_iter == _impl->_subscriptions.end())
            return false;

        if (subscription_iter->second._unsubscribe)
            subscription_iter->second._unsubscribe();
        _impl->_subscriptions.erase(subscription_iter);
        for (auto &[key, instance] : _impl->_instances)
        {
            std::erase(instance._subscriptions, subscription_id);
        }
        return true;
    }

    void ScriptSystem::OwnWidget(UI::GameUIHandle widget)
    {
        if (_impl->_currently_invoking_instance != nullptr && widget.IsValid())
            _impl->_currently_invoking_instance->_owned_widgets.push_back(widget);
    }

    void ScriptSystem::OwnUIList(UI::GameUIListHandle list)
    {
        const auto owner = FindInstanceKey(_impl->_currently_invoking_instance);
        if (!owner.has_value())
            return;
        auto &instance = _impl->_instances.at(*owner);
        if (instance._callback_epoch == nullptr)
            return;
        auto *service = UI::GameUIService::Get();
        std::erase_if(instance._owned_ui_lists, [service](const auto &owned) { return service == nullptr || !service->IsListValid(owned); });
        if (service != nullptr && service->IsListValid(list) &&
            std::find(instance._owned_ui_lists.begin(), instance._owned_ui_lists.end(), list) == instance._owned_ui_lists.end())
        {
            instance._owned_ui_lists.push_back(list);
        }
    }

    void ScriptSystem::OwnUIAnimation(UI::GameUIElementHandle target, UI::UIAnimationHandle animation)
    {
        const auto owner = FindInstanceKey(_impl->_currently_invoking_instance);
        if (!owner.has_value())
            return;
        auto &instance = _impl->_instances.at(*owner);
        if (instance._callback_epoch == nullptr)
            return;
        auto *manager = UI::UIManager::Get();
        auto *service = UI::GameUIService::Get();
        std::erase_if(instance._owned_ui_animations, [manager](const auto &owned)
        {
            return manager == nullptr || !manager->Animations().IsPlaying(owned._animation);
        });
        if (manager == nullptr || service == nullptr || service->FindElement(target._widget, target._element) == nullptr ||
            !manager->Animations().IsPlaying(animation))
            return;
        const bool already_owned = std::any_of(instance._owned_ui_animations.begin(), instance._owned_ui_animations.end(), [&](const auto &owned)
        {
            return owned._animation._slot == animation._slot && owned._animation._generation == animation._generation;
        });
        if (!already_owned)
            instance._owned_ui_animations.push_back({target, animation});
    }

    void ScriptSystem::ClearSubscriptions(ScriptInstance &instance)
    {
        // Copied delegate callbacks must fail before any cleanup can re-enter the same Scene/entity key.
        instance._callback_epoch.reset();
        const auto subscriptions = std::move(instance._subscriptions);
        const auto animations = std::move(instance._owned_ui_animations);
        const auto lists = std::move(instance._owned_ui_lists);
        const auto widgets = std::move(instance._owned_widgets);
        instance._subscriptions.clear();
        instance._owned_ui_animations.clear();
        instance._owned_ui_lists.clear();
        instance._owned_widgets.clear();
        for (const ScriptSubscriptionHandle subscription_id : subscriptions)
            Unsubscribe(subscription_id);
        if (auto *manager = UI::UIManager::Get(); manager != nullptr)
        {
            for (const auto &owned : animations)
                manager->Animations().Cancel(owned._animation);
        }
        if (auto *service = UI::GameUIService::Get(); service != nullptr)
        {
            for (const auto list : lists)
                service->DestroyList(list);
            for (const auto widget : widgets)
                service->DestroyWidget(widget);
        }
    }

    void ScriptSystem::DispatchInputEvent(const InputActionEvent &event)
    {
        if (event._action == nullptr)
            return;
        if (event._type == EInputActionEventType::kPerformed)
            _input.NotifyPerformed(event._action->GetName());
        else if (event._type == EInputActionEventType::kValueChanged)
            _input.NotifyValueChanged(event._action->GetName(), event._value._value.x);
    }

#endif

    void ScriptSystem::Tick(f32 delta_time)
    {
        _last_delta_time = delta_time;
#if AILU_ENABLE_LUA_SCRIPTING
        PruneInvalidInstances();
#endif
        const auto *application = Application::Instance();
        while ((application == nullptr || application->_is_playing_mode) && !_reload_queue.empty())
        {
            const Guid script_asset = _reload_queue.front();
            _reload_queue.pop();
            _pending_reload_assets.erase(script_asset.ToString());
#if AILU_ENABLE_LUA_SCRIPTING
            ProcessReload(script_asset);
#endif
        }
#if AILU_ENABLE_LUA_SCRIPTING
#endif
    }

    bool ScriptSystem::RunFile(const String &path)
    {
        if (!_is_initialized)
        {
            Initialize();
        }

#if AILU_ENABLE_LUA_SCRIPTING
        auto resolved = ResolveScriptPath(path);
        if (!resolved.has_value())
        {
            LOG_ERROR("ScriptSystem::RunFile failed, script not found: {}", path);
            return false;
        }

        String source;
        const String path_key = NormalizeScriptKey(*resolved);
        if (!ReadScriptSource(*resolved, source))
            return false;
        sol::load_result chunk = _impl->_lua.load(source, "@" + path_key);
        if (!ExecuteChunk(std::move(chunk), path_key))
            return false;

        _loaded_script_files[NormalizeScriptKey(*resolved)] = *resolved;
        return true;
#else
        LOG_WARNING("ScriptSystem::RunFile ignored because Lua backend is disabled: {}", path);
        return false;
#endif
    }

    bool ScriptSystem::RunString(const String &code, const String &chunk_name)
    {
        if (!_is_initialized)
        {
            Initialize();
        }

#if AILU_ENABLE_LUA_SCRIPTING
        sol::load_result chunk = _impl->_lua.load(code, chunk_name);
        return ExecuteChunk(std::move(chunk), chunk_name);
#else
        LOG_WARNING("ScriptSystem::RunString ignored because Lua backend is disabled: {}", chunk_name);
        return false;
#endif
    }

    bool ScriptSystem::ValidateScriptSource(const String &source, const String &chunk_name, String &error)
    {
        error.clear();
        if (!_is_initialized)
            Initialize();

#if AILU_ENABLE_LUA_SCRIPTING
        sol::load_result chunk = _impl->_lua.load(source, "@" + chunk_name);
        if (!chunk.valid())
        {
            sol::error load_error = chunk;
            error = load_error.what();
            return false;
        }
        return true;
#else
        (void) source;
        (void) chunk_name;
        error = "Lua scripting is disabled";
        return false;
#endif
    }

    Vector<std::filesystem::path> ScriptSystem::GetTrackedSourceFiles() const
    {
        Vector<std::filesystem::path> paths;
#if AILU_ENABLE_LUA_SCRIPTING
        if (!_is_initialized)
            return paths;
        for (const auto &[key, path] : _loaded_script_files)
            paths.push_back(path);
        for (const auto &[name, path] : _impl->_module_paths)
        {
            Path native;
            if (PathUtils::TryPathFromUtf8(path, native))
                paths.push_back(std::move(native));
        }
#endif
        return paths;
    }

    ScriptReloadStatus ScriptSystem::GetScriptReloadStatus(const Guid &script_asset) const
    {
        ScriptReloadStatus status;
#if AILU_ENABLE_LUA_SCRIPTING
        if (!_is_initialized)
            return status;
        status._available = true;
        status._status = "not_loaded";
        const String key = script_asset.ToString();
        if (const auto path = ResolveScriptAssetPath(script_asset))
        {
            String source;
            if (!ReadScriptSource(*path, source, &status._source_hash))
            {
                status._status = "failed";
                status._message = "Script source could not be read";
            }
        }
        else
        {
            status._status = "failed";
            status._message = "Script asset or source could not be resolved";
        }
        if (const auto prototype = _impl->_prototypes.find(key); prototype != _impl->_prototypes.end())
        {
            status._active_hash = prototype->second._source_hash;
            status._generation = prototype->second._version;
            if (!status._source_hash.empty() && status._source_hash == status._active_hash)
                status._status = "ready";
            else if (!status._source_hash.empty())
            {
                status._status = "pending";
                status._message = "Source differs from the active prototype";
            }
        }
        if (const auto result = _impl->_reload_results.find(key); result != _impl->_reload_results.end())
        {
            status._status = result->second._status;
            status._message = result->second._message;
            status._line = result->second._line;
        }
        for (const auto &[instance_key, instance] : _impl->_instances)
        {
            if (instance._script_asset != script_asset)
                continue;
            ++status._instance_count;
            if (instance._faulted)
            {
                ++status._failed_count;
                if (status._message.empty())
                    status._message = instance._last_error;
                status._status = "restart_required";
            }
            else if (status._generation != 0u && instance._loaded_script_version == status._generation)
            {
                ++status._adopted_count;
                if (instance._observed_script_version == status._generation)
                    ++status._observed_count;
            }
        }
#else
        (void) script_asset;
#endif
        return status;
    }

    i32 ScriptSystem::GetGlobalInt(const String &name, i32 fallback) const
    {
#if AILU_ENABLE_LUA_SCRIPTING
        if (!_is_initialized)
            return fallback;
        return _impl->_lua[name].get_or(fallback);
#else
        (void) name;
        return fallback;
#endif
    }

    f64 ScriptSystem::GetGlobalNumber(const String &name, f64 fallback) const
    {
#if AILU_ENABLE_LUA_SCRIPTING
        if (!_is_initialized)
            return fallback;
        return _impl->_lua[name].get_or(fallback);
#else
        (void) name;
        return fallback;
#endif
    }

    bool ScriptSystem::GetGlobalBool(const String &name, bool fallback) const
    {
#if AILU_ENABLE_LUA_SCRIPTING
        if (!_is_initialized)
            return fallback;
        return _impl->_lua[name].get_or(fallback);
#else
        (void) name;
        return fallback;
#endif
    }

    void ScriptSystem::OnScriptFileChanged(const fs::path &path)
    {
        if (path.extension() != ".lua")
            return;

        std::optional<fs::path> resolved;
        std::error_code path_error;
        if (!path.is_absolute() || fs::exists(path, path_error))
            resolved = ResolveScriptPath(NormalizeScriptKey(path));
        // Watchers also report removal. Retain the tracked identity so recreation can trigger a later reload.
        const String path_key = NormalizeScriptKey(resolved ? *resolved : path);
#if AILU_ENABLE_LUA_SCRIPTING
        // Build reverse edges once. Each affected module is visited at most once in each traversal.
        HashMap<String, std::vector<String>> parents;
        for (const auto &[parent, children] : _impl->_module_children)
            for (const auto &child : children)
                parents[child].push_back(parent);
        std::unordered_set<String> affected;
        std::vector<String> pending;
        for (const auto &[name, module_path] : _impl->_module_paths)
            if (module_path == path_key && affected.insert(name).second)
                pending.push_back(name);
        for (size_t index = 0u; index < pending.size(); ++index)
            if (const auto found = parents.find(pending[index]); found != parents.end())
                for (const auto &parent : found->second)
                    if (affected.insert(parent).second)
                        pending.push_back(parent);
        for (const auto &[script_key, roots] : _impl->_script_modules)
        {
            std::unordered_set<String> invalid;
            std::vector<String> work(roots.begin(), roots.end());
            for (size_t index = 0u; index < work.size(); ++index)
            {
                const auto name = work[index];
                if (!affected.contains(name) || !invalid.insert(name).second)
                    continue;
                if (const auto children = _impl->_module_children.find(name); children != _impl->_module_children.end())
                    work.insert(work.end(), children->second.begin(), children->second.end());
            }
            if (!invalid.empty())
            {
                auto &status = _impl->_reload_results[script_key];
                status._status = "restart_required";
                status._message = "A loaded project Lua module changed; stop and restart the affected run";
                auto &pending_invalid = _impl->_invalid_modules[script_key];
                pending_invalid.insert(invalid.begin(), invalid.end());
            }
        }
#endif
        Vector<Guid> changed_assets;
        for (const auto &[script_asset_key, loaded_path] : _loaded_script_files)
        {
#if AILU_ENABLE_LUA_SCRIPTING
            // RunFile also tracks paths here; only asset-backed prototypes have a reloadable GUID.
            if (!_impl->_prototypes.contains(script_asset_key))
                continue;
#endif
            if (NormalizeScriptKey(loaded_path) != path_key)
                continue;
#if AILU_ENABLE_LUA_SCRIPTING
            if (!resolved)
            {
                auto &status = _impl->_reload_results[script_asset_key];
                status._status = "failed";
                status._message = "Script source was removed; the active prototype is retained";
                continue;
            }
#endif
            changed_assets.emplace_back(Guid(script_asset_key));
        }
        for (const Guid &script_asset : changed_assets)
        {
            const String asset_key = script_asset.ToString();
            if (!_pending_reload_assets.emplace(asset_key).second)
                continue;
            _reload_queue.emplace(script_asset);
        }
    }

    bool ScriptSystem::IsEnabled() const
    {
#if AILU_ENABLE_LUA_SCRIPTING
        return _is_initialized;
#else
        return false;
#endif
    }

    bool ScriptSystem::SynchronizeComponentProperties(ECS::ScriptComponent &component)
    {
        if (component._script_asset == Guid::EmptyGuid())
            return false;
        const auto resolved_path = ResolveScriptAssetPath(component._script_asset);
        if (!resolved_path.has_value())
            return false;
        String source;
        if (!ReadScriptSource(*resolved_path, source)) return false;
        const auto analysis = AnalyzeScriptDeclarations(source);
        for (auto &property : component._properties) property._is_orphan = true;
        for (const auto &declaration : analysis._properties)
        {
            ECS::ScriptPropertyData defaults;
            bool has_default = false;
            try { has_default = MakeStaticProperty(declaration, defaults); }
            catch (const std::invalid_argument &error) { LOG_WARNING("Script property {}: {}", declaration._name, error.what()); }
            if (!has_default)
            {
                // Complex expressions remain runtime defaults. Existing authored values stay visible without evaluating that expression.
                for (auto &property : component._properties)
                    if (property._name == declaration._name)
                    {
                        property._is_orphan = false;
                        if (property._type == ECS::EScriptPropertyType::kAsset && declaration._is_asset)
                            property._asset_type = declaration._asset_type;
                    }
                LOG_WARNING("Script property {} has no safe static default; existing Inspector values are retained", declaration._name);
                continue;
            }
            const auto existing = std::find_if(component._properties.begin(), component._properties.end(), [&defaults](const auto &property)
            {
                return property._name == defaults._name && property._type == defaults._type;
            });
            if (existing == component._properties.end()) component._properties.emplace_back(std::move(defaults));
            else if (!existing->_is_override) *existing = std::move(defaults);
            else
            {
                existing->_is_orphan = false;
                if (existing->_type == ECS::EScriptPropertyType::kAsset) existing->_asset_type = defaults._asset_type;
            }
        }
        return true;
    }

#if AILU_ENABLE_LUA_SCRIPTING
    void ScriptSystem::RegisterCoreBindings()
    {
        ScriptLuaBindingRegister::RegisterAll(_impl->_lua);
        sol::table asset_value = _impl->_lua["ScriptAssetValue"];
        const Vector<std::pair<String, String>> asset_factories = {
            {"Sprite", "sprite"}, {"Texture2D", "texture2d"}, {"Material", "material"}, {"Mesh", "mesh"},
            {"SkeletonMesh", "skeleton_mesh"}, {"AnimationClip", "animation_clip"}, {"AudioClip", "audio_clip"},
            {"Script", "script"}, {"Prefab", "prefab"}, {"Widget", "widget"}, {"InputAction", "input_action"}, {"VfxAsset", "vfx_asset"}};
        for (const auto &[global_name, factory_name] : asset_factories)
        {
            auto factory = [asset_type = global_name](sol::optional<String> reference)
            {
                return ScriptAssetValue::FromReference(asset_type, reference.value_or(String{}));
            };
            _impl->_lua.set_function(global_name, factory);
            asset_value.set_function(factory_name, factory);
        }
        _impl->_lua.new_usertype<Vector2f>("Vector2f", "x", &Vector2f::x, "y", &Vector2f::y);
        _impl->_lua.set_function("Vec2", sol::overload([]() { return Vector2f{}; }, [](f32 x, f32 y) { return Vector2f{x, y}; }));
        _impl->_lua.new_usertype<Vector3f>("Vector3f", "x", &Vector3f::x, "y", &Vector3f::y, "z", &Vector3f::z);
        _impl->_lua.set_function("Vec3", sol::overload([]() { return Vector3f{}; }, [](f32 x, f32 y, f32 z) { return Vector3f{x, y, z}; }));
        _impl->_lua.new_usertype<Vector4f>("Vector4f", "x", &Vector4f::x, "y", &Vector4f::y, "z", &Vector4f::z, "w", &Vector4f::w);
        _impl->_lua.set_function("Vec4", sol::overload([]() { return Vector4f{}; }, [](f32 x, f32 y, f32 z, f32 w) { return Vector4f{x, y, z, w}; }));
        _impl->_lua["Vector2"] = _impl->_lua["Vec2"];
        _impl->_lua["Vector3"] = _impl->_lua["Vec3"];
        _impl->_lua["Vector4"] = _impl->_lua["Vec4"];
        _impl->_lua.new_usertype<Math::Quaternion>("Quaternion", "x", &Math::Quaternion::x, "y", &Math::Quaternion::y,
                                             "z", &Math::Quaternion::z, "w", &Math::Quaternion::w);
        _impl->_lua.set_function("Quaternion", sol::overload([]() { return Math::Quaternion{}; },
                                                       [](f32 x, f32 y, f32 z, f32 w) { return Math::Quaternion{x, y, z, w}; }));
        _impl->_lua.new_usertype<Math::Color>("Color", "r", &Math::Color::r, "g", &Math::Color::g, "b", &Math::Color::b,
                                       "a", &Math::Color::a);
        _impl->_lua.set_function("Color", sol::overload([]() { return Math::Color{}; },
                                                   [](f32 r, f32 g, f32 b, f32 a) { return Math::Color{r, g, b, a}; }));
        sol::table gameplay = _impl->_lua.create_named_table("gameplay");
        gameplay.set_function("has_event_sink", [this]() { return static_cast<bool>(_gameplay_event_sink); });
        gameplay.set_function("emit_event", [this](const String &type, sol::optional<String> payload)
        {
            EmitGameplayEvent(type, payload.value_or(String{}));
        });
    }

    void ScriptSystem::EmitGameplayEvent(const String &type, const String &payload)
    {
        if (!_gameplay_event_sink || type.empty())
            return;

        String entity_guid;
        if (_impl->_currently_invoking_instance != nullptr)
        {
            const auto owner = FindInstanceKey(_impl->_currently_invoking_instance);
            if (owner.has_value() && owner->_scene != nullptr)
            {
                const Guid *guid = owner->_scene->FindEntityGuid(owner->_entity);
                if (guid != nullptr)
                    entity_guid = guid->ToString();
            }
        }
        _gameplay_event_sink(type, entity_guid, payload);
    }

    bool ScriptSystem::LoadComponentInstance(const ScriptInstanceKey &key, ECS::ScriptComponent &component, const ScriptEntity &entity)
    {
        const Guid &script_asset = component._script_asset;
        auto resolved = ResolveScriptAssetPath(script_asset);
        if (!resolved.has_value())
        {
            LOG_ERROR("ScriptSystem::LoadComponentInstance failed, ScriptAsset {} could not be resolved", script_asset.ToString());
            return false;
        }

        const String prototype_key = script_asset.ToString();
        if (const auto result = _impl->_reload_results.find(prototype_key); result != _impl->_reload_results.end())
        {
            if (result->second._status == "restart_required")
            {
                const bool still_running = std::any_of(_impl->_instances.begin(), _impl->_instances.end(),
                    [&](const auto &entry) { return entry.second._script_asset == script_asset; });
                if (still_running)
                    return false;
                if (const auto modules = _impl->_invalid_modules.find(prototype_key); modules != _impl->_invalid_modules.end())
                {
                    const auto names = modules->second;
                    for (const auto &name : names)
                        if (!_impl->_module_paths.contains(name))
                            return false;
                    for (const auto &name : names)
                    {
                        _impl->_lua["package"]["loaded"][name] = sol::nil;
                        _impl->_module_paths.erase(name);
                        _impl->_module_children.erase(name);
                        for (auto &[other_key, invalid] : _impl->_invalid_modules)
                            invalid.erase(name);
                    }
                    _impl->_invalid_modules.erase(prototype_key);
                }
                if (!ProcessReload(script_asset))
                    return false;
            }
            else if (result->second._status == "failed")
                return false;
        }
        auto prototype_iter = _impl->_prototypes.find(prototype_key);
        if (prototype_iter == _impl->_prototypes.end())
        {
            ScriptPrototype prototype;
            if (!LoadPrototype(script_asset, *resolved, prototype))
                return false;
            prototype_iter = _impl->_prototypes.find(prototype_key);
        }

        ScriptInstance instance;
        instance._script_asset = script_asset;
        instance._resolved_script_path = prototype_key;
        instance._loaded_script_version = prototype_iter->second._version;
        instance._instance = _impl->_lua.create_table();
        instance._instance["entity"] = MakeScriptEntity(key._scene, key._entity);
        instance._instance["scene"] = MakeScriptScene(key._scene);
        SynchronizeScriptProperties(component, prototype_iter->second);
        InjectScriptProperties(component, key._scene, instance._instance);
        sol::table metatable = _impl->_lua.create_table();
        metatable["__index"] = prototype_iter->second._prototype;
        instance._instance[sol::metatable_key] = metatable;
        CacheLifecycleFunctions(instance);
        instance._is_initialized = true;
        _loaded_script_files[instance._resolved_script_path] = *resolved;
        _impl->_instances.insert_or_assign(key, std::move(instance));
        LOG_INFO("ScriptComponent instance created for entity '{}' with script '{}'",
                 entity.GetName(), NormalizeScriptKey(*resolved));
        return true;
    }

    bool ScriptSystem::ExecuteChunk(sol::load_result &&chunk, const String &chunk_name)
    {
        if (!chunk.valid())
        {
            sol::error error = chunk;
            ReportError(chunk_name, error);
            return false;
        }

        sol::protected_function function = chunk;
        if (_impl->_traceback.valid())
        {
            function.set_error_handler(_impl->_traceback);
        }
        sol::protected_function_result result = function();
        if (!result.valid())
        {
            sol::error error = result;
            ReportError(chunk_name, error);
            return false;
        }
        return true;
    }

    void ScriptSystem::ReportError(const String &source, const sol::error &error) const
    {
        LOG_ERROR("Lua Error [{}]: {}", source, error.what());
        LOG_ERROR("{}", StackTrace::Capture());
    }

    bool ScriptSystem::EnsureComponentReady(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component)
    {
        if (scene == nullptr || component._script_asset == Guid::EmptyGuid())
            return false;

        EnsurePhysicsContactBridge(scene);

        const ScriptEntity handle = MakeScriptEntity(scene, entity);
        if (!handle.IsValid())
            return false;

        const ScriptInstanceKey key{scene, entity};
        const auto reload_status = _impl->_reload_results.find(component._script_asset.ToString());
        if (reload_status != _impl->_reload_results.end() && reload_status->second._status == "restart_required" &&
            _impl->_instances.contains(key) && _impl->_instances.at(key)._faulted)
            return false;
        auto instance_iter = _impl->_instances.find(key);
        const bool needs_reload = instance_iter != _impl->_instances.end() && !instance_iter->second._resolved_script_path.empty() &&
                                  _script_versions[instance_iter->second._resolved_script_path] > instance_iter->second._loaded_script_version;
        if (instance_iter == _impl->_instances.end() || needs_reload)
        {
            if (!LoadComponentInstance(key, component, handle))
                return false;

            instance_iter = _impl->_instances.find(key);
            if (!InvokeComponentMethod(instance_iter->second, instance_iter->second._on_create))
            {
                ClearSubscriptions(instance_iter->second);
                auto &status = _impl->_reload_results[component._script_asset.ToString()];
                status._status = "restart_required";
                status._message = instance_iter->second._last_error;
                return false;
            }
        }

        return SynchronizeComponentEnabledState(_impl->_instances.at(key),
                                                scene->GetRegister().IsComponentEnabled<ECS::ScriptComponent>(entity) &&
                                                    scene->IsEntityEnabled(entity));
    }

    bool ScriptSystem::SynchronizeComponentEnabledState(ScriptInstance &instance, bool is_enabled)
    {
        if (instance._faulted)
            return false;
        if (instance._is_enabled == is_enabled)
            return is_enabled;

        sol::protected_function &callback = is_enabled ? instance._on_enable : instance._on_disable;
        if (!InvokeComponentMethod(instance, callback))
            return false;
        instance._is_enabled = is_enabled;
        return is_enabled;
    }

    void ScriptSystem::SynchronizeScriptProperties(ECS::ScriptComponent &component, const ScriptPrototype &script_prototype)
    {
        for (ECS::ScriptPropertyData &property : component._properties)
            property._is_orphan = true;

        for (const ScriptPropertyDeclaration &declaration : script_prototype._property_declarations)
        {
            const String &name = declaration._name;
            const sol::object default_value = script_prototype._prototype[name];
            if (!default_value.valid())
                continue;
            const auto type = ResolveScriptPropertyType(default_value, declaration._type_hint);
            if (!type.has_value())
                continue;

            ECS::ScriptPropertyData property;
            property._name = name;
            property._type = type.value();
            property._is_override = false;
            if (property._type == ECS::EScriptPropertyType::kBool) property._bool_value = default_value.as<bool>();
            else if (property._type == ECS::EScriptPropertyType::kInt) property._int_value = default_value.as<i32>();
            else if (property._type == ECS::EScriptPropertyType::kFloat) property._float_value = default_value.as<f32>();
            else if (property._type == ECS::EScriptPropertyType::kString) property._string_value = default_value.as<String>();
            else if (property._type == ECS::EScriptPropertyType::kVector2) property._vector_value = default_value.as<Vector2f>();
            else if (property._type == ECS::EScriptPropertyType::kVector3) property._vector_value = default_value.as<Vector3f>();
            else if (property._type == ECS::EScriptPropertyType::kVector4 || property._type == ECS::EScriptPropertyType::kColor)
            {
                if (default_value.is<Math::Color>()) property._vector_value = default_value.as<Math::Color>();
                else property._vector_value = default_value.is<Vector4f>() ? default_value.as<Vector4f>() : Vector4f::kZero;
            }
            else if (property._type == ECS::EScriptPropertyType::kAsset)
            {
                const auto asset = default_value.as<ScriptAssetValue>();
                property._guid_value = asset._guid;
                property._asset_type = asset._asset_type;
            }
            const auto existing = std::find_if(component._properties.begin(), component._properties.end(), [&property](const auto &saved)
            {
                return saved._name == property._name && saved._type == property._type;
            });
            if (existing == component._properties.end()) component._properties.emplace_back(std::move(property));
            else if (!existing->_is_override) *existing = std::move(property);
            else
            {
                existing->_is_orphan = false;
                if (existing->_type == ECS::EScriptPropertyType::kAsset) existing->_asset_type = property._asset_type;
            }
        }
    }

    void ScriptSystem::InjectScriptProperties(const ECS::ScriptComponent &component, SceneManagement::Scene *scene,
                                              sol::table &instance) const
    {
        for (const ECS::ScriptPropertyData &property : component._properties)
        {
            if (property._is_orphan)
                continue;
            switch (property._type)
            {
            case ECS::EScriptPropertyType::kBool: instance[property._name] = property._bool_value; break;
            case ECS::EScriptPropertyType::kInt: instance[property._name] = property._int_value; break;
            case ECS::EScriptPropertyType::kFloat: instance[property._name] = property._float_value; break;
            case ECS::EScriptPropertyType::kString: instance[property._name] = property._string_value; break;
            case ECS::EScriptPropertyType::kVector2: instance[property._name] = Vector2f(property._vector_value.x, property._vector_value.y); break;
            case ECS::EScriptPropertyType::kVector3: instance[property._name] = Vector3f(property._vector_value.x, property._vector_value.y, property._vector_value.z); break;
            case ECS::EScriptPropertyType::kVector4:
            case ECS::EScriptPropertyType::kColor: instance[property._name] = property._vector_value; break;
            case ECS::EScriptPropertyType::kEntity: instance[property._name] = MakeScriptEntity(scene, scene->FindEntity(property._guid_value)); break;
            case ECS::EScriptPropertyType::kAsset: instance[property._name] = MakeScriptAssetValue(property._guid_value, property._asset_type); break;
            }
        }
    }

    void ScriptSystem::CacheLifecycleFunctions(ScriptInstance &instance)
    {
        auto cache_function = [&instance](const char *name, sol::protected_function &function)
        {
            sol::object object = instance._instance[name];
            function = sol::protected_function{};
            if (object.valid() && object.get_type() == sol::type::function)
                function = object.as<sol::protected_function>();
        };
        cache_function("on_create", instance._on_create);
        cache_function("on_enable", instance._on_enable);
        cache_function("on_disable", instance._on_disable);
        cache_function("on_fixed_update", instance._on_fixed_update);
        cache_function("on_update", instance._on_update);
        cache_function("on_late_update", instance._on_late_update);
        cache_function("on_destroy", instance._on_destroy);
        cache_function("on_reload", instance._on_reload);
    }

    ScriptCollider2D::EventViews ScriptSystem::GetColliderEventViews(SceneManagement::Scene *scene, ECS::Entity entity)
    {
        if (scene == nullptr || !scene->IsValidEntity(entity))
            return {};

        const ScriptInstanceKey key{scene, entity};
        auto event_source_iter = _impl->_collider_event_sources.find(key);
        if (event_source_iter == _impl->_collider_event_sources.end())
        {
            auto event_source = MakeScope<ScriptColliderEventSource>();
            event_source_iter = _impl->_collider_event_sources.emplace(key, std::move(event_source)).first;
        }

        ScriptColliderEventSource &event_source = *event_source_iter->second;
        return {event_source._on_collision_enter.GetEventView(), event_source._on_collision_exit.GetEventView(),
                event_source._on_trigger_enter.GetEventView(), event_source._on_trigger_exit.GetEventView()};
    }

    ScriptAnimator::AnimationEventRouter::EventView ScriptSystem::GetAnimatorEventView(SceneManagement::Scene *scene,
                                                                                        ECS::Entity entity)
    {
        if (scene == nullptr || !scene->IsValidEntity(entity))
            return {};

        const ScriptInstanceKey key{scene, entity};
        auto event_source_iter = _impl->_animator_event_sources.find(key);
        if (event_source_iter == _impl->_animator_event_sources.end())
        {
            auto event_source = MakeScope<ScriptAnimatorEventSource>();
            event_source_iter = _impl->_animator_event_sources.emplace(key, std::move(event_source)).first;
        }
        return event_source_iter->second->_on_event.GetEventView();
    }

    bool ScriptSystem::ProcessReload(const Guid &script_asset)
    {
        const auto resolved_path = ResolveScriptAssetPath(script_asset);
        if (!resolved_path.has_value())
        {
            LOG_ERROR("ScriptSystem hot reload failed, ScriptAsset {} could not be resolved", script_asset.ToString());
            return false;
        }

        const String prototype_key = script_asset.ToString();
        if (_impl->_invalid_modules.contains(prototype_key))
            return false;
        String source, source_hash;
        const auto old = _impl->_prototypes.find(prototype_key);
        if (old != _impl->_prototypes.end() && !_impl->_reload_results.contains(prototype_key) &&
            ReadScriptSource(*resolved_path, source, &source_hash) && source_hash == old->second._source_hash)
            return true; // Duplicate watcher and authoring notifications must not recreate subscriptions.

        std::optional<ScriptPrototype> previous;
        if (old != _impl->_prototypes.end())
            previous = old->second;
        const auto previous_modules = _impl->_script_modules.find(prototype_key) != _impl->_script_modules.end()
            ? _impl->_script_modules.at(prototype_key) : std::unordered_set<String>{};
        LOG_INFO("ScriptSystem hot reload: ScriptAsset {} ({})", script_asset.ToString(), NormalizeScriptKey(*resolved_path));
        ScriptPrototype prototype;
        if (!LoadPrototype(script_asset, *resolved_path, prototype))
        {
            const auto result = _impl->_reload_results.find(prototype_key);
            if (result != _impl->_reload_results.end() && result->second._status == "restart_required")
                for (auto &[instance_key, instance] : _impl->_instances)
                    if (instance._script_asset == script_asset)
                    {
                        instance._faulted = true;
                        ClearSubscriptions(instance);
                    }
            return false;
        }
        const bool has_instances = std::any_of(_impl->_instances.begin(), _impl->_instances.end(),
            [&](const auto &entry) { return entry.second._script_asset == script_asset; });
        if (previous && has_instances)
        {
            const auto &before = previous->_property_declarations;
            const auto &after = prototype._property_declarations;
            bool same = before.size() == after.size();
            for (size_t index = 0u; same && index < before.size(); ++index)
            {
                same = before[index]._name == after[index]._name && before[index]._type_hint == after[index]._type_hint &&
                       before[index]._is_asset == after[index]._is_asset && before[index]._asset_type == after[index]._asset_type;
            }
            if (!same)
            {
                _impl->_prototypes.insert_or_assign(prototype_key, *previous);
                _impl->_script_modules.insert_or_assign(prototype_key, previous_modules);
                auto &status = _impl->_reload_results[prototype_key];
                status._status = "restart_required";
                status._message = "Script property schema changed; restart the affected run";
                return false;
            }
        }
        _impl->_prototypes.at(prototype_key)._version = ++_script_versions[prototype_key];
        RebuildInstancesForPrototype(script_asset);
        return !_impl->_reload_results.contains(prototype_key);
    }

    void ScriptSystem::RebuildInstancesForPrototype(const Guid &script_asset)
    {
        Vector<ScriptInstanceKey> instance_keys;
        for (const auto &[key, instance] : _impl->_instances)
        {
            if (instance._script_asset == script_asset)
                instance_keys.emplace_back(key);
        }

        for (const ScriptInstanceKey &key : instance_keys)
        {
            if (key._scene == nullptr || !key._scene->IsValidEntity(key._entity))
                continue;
            auto *component = key._scene->GetRegister().GetComponent<ECS::ScriptComponent>(key._entity);
            if (component == nullptr || component->_script_asset != script_asset)
                continue;
            auto &instance = _impl->_instances.at(key);
            const auto &prototype = _impl->_prototypes.at(script_asset.ToString());
            sol::object reload = prototype._prototype["on_reload"];
            const bool use_reload = reload.valid() && reload.get_type() == sol::type::function;
            sol::object old_state = instance._instance.raw_get<sol::object>("state");
            sol::table state_copy = _impl->_lua.create_table();
            bool valid_state = true;
            if (use_reload && old_state.valid() && old_state.get_type() != sol::type::nil)
            {
                if (old_state.get_type() != sol::type::table)
                    valid_state = false;
                else
                {
                    const sol::table state = old_state.as<sol::table>();
                    sol::object metatable = state[sol::metatable_key];
                    valid_state = !metatable.valid() || metatable.get_type() == sol::type::nil;
                    size_t count = 0u;
                    for (const auto &entry : state)
                    {
                        const sol::object name = entry.first;
                        const sol::object value = entry.second;
                        if (++count > 64u || name.get_type() != sol::type::string || name.as<String>().size() > 128u)
                        {
                            valid_state = false;
                            break;
                        }
                        if (value.get_type() == sol::type::boolean)
                            state_copy[name.as<String>()] = value.as<bool>();
                        else if (value.get_type() == sol::type::number && std::isfinite(value.as<f64>()))
                        {
                            value.push();
                            const bool integer = lua_isinteger(value.lua_state(), -1) != 0;
                            lua_pop(value.lua_state(), 1);
                            if (integer)
                                state_copy[name.as<String>()] = value.as<lua_Integer>();
                            else
                                state_copy[name.as<String>()] = value.as<f64>();
                        }
                        else if (value.get_type() == sol::type::string && value.as<String>().size() <= 1024u)
                            state_copy[name.as<String>()] = value.as<String>();
                        else
                        {
                            valid_state = false;
                            break;
                        }
                    }
                }
            }
            ClearSubscriptions(instance);
            bool success = false;
            if (valid_state && LoadComponentInstance(key, *component, MakeScriptEntity(key._scene, key._entity)))
            {
                auto &replacement = _impl->_instances.at(key);
                if (use_reload)
                {
                    if (old_state.valid() && old_state.get_type() == sol::type::table)
                        replacement._instance["state"] = state_copy;
                    success = InvokeComponentMethod(replacement, replacement._on_reload);
                }
                else
                    success = InvokeComponentMethod(replacement, replacement._on_create);
            }
            if (!valid_state)
                instance._last_error = "self.state must be a plain table of bounded scalar values";
            if (!success)
            {
                auto &status = _impl->_reload_results[script_asset.ToString()];
                status._status = "restart_required";
                status._message = _impl->_instances.at(key)._last_error;
                if (status._message.empty())
                    status._message = "Script instance initialization failed";
                for (auto &[other_key, other] : _impl->_instances)
                {
                    if (other._script_asset == script_asset)
                    {
                        other._faulted = true;
                        ClearSubscriptions(other);
                    }
                }
                return;
            }
        }
    }

    bool ScriptSystem::LoadPrototype(const Guid &script_asset, const fs::path &resolved_path, ScriptPrototype &prototype)
    {
        String source, source_hash;
        const String path_key = NormalizeScriptKey(resolved_path);
        const String key = script_asset.ToString();
        const auto fail = [&](const String &message, bool restart)
        {
            auto &result_status = _impl->_reload_results[key];
            result_status._status = restart ? "restart_required" : "failed";
            result_status._message = message;
            result_status._line = 0u;
            for (size_t pos = 0u; pos < message.size(); ++pos)
            {
                if (message[pos] != ':')
                    continue;
                size_t end = pos + 1u;
                u32 line = 0u;
                while (end < message.size() && message[end] >= '0' && message[end] <= '9' && line < 1000000u)
                    line = line * 10u + static_cast<u32>(message[end++] - '0');
                if (end > pos + 1u && end < message.size() && message[end] == ':')
                {
                    result_status._line = line;
                    break;
                }
            }
            return false;
        };
        if (!ReadScriptSource(resolved_path, source, &source_hash))
            return fail("Script source could not be read", false);
        sol::load_result chunk = _impl->_lua.load(source, "@" + path_key);
        if (!chunk.valid())
        {
            sol::error error = chunk;
            ReportError(path_key, error);
            return fail(error.what(), false);
        }

        sol::protected_function function = chunk;
        if (_impl->_traceback.valid())
            function.set_error_handler(_impl->_traceback);
        // Reject direct global writes in a replacement chunk. Nested table and native side effects cannot be rolled back.
        sol::protected_function finish;
        if (_impl->_prototypes.contains(key))
        {
            sol::protected_function make_environment = _impl->_lua["__ailu_reload_environment"];
            auto environment_result = make_environment();
            if (!environment_result.valid())
                return fail("Cannot create reload environment", true);
            sol::environment environment = environment_result.get<sol::environment>(0);
            finish = environment_result.get<sol::protected_function>(1);
            if (!sol::set_environment(environment, function))
                return fail("Cannot bind reload environment", true);
        }
        const String previous_key = _impl->_loading_script_key;
        const String previous_directory = _impl->_loading_script_directory;
        auto previous_modules = std::move(_impl->_loading_modules);
        _impl->_loading_modules.clear();
        _impl->_loading_script_key = key;
        _impl->_loading_script_directory = PathUtils::ToUtf8(resolved_path.parent_path());
        sol::protected_function_result result = function();
        bool global_write = false;
        if (finish.valid())
        {
            auto finished = finish();
            global_write = !finished.valid() || finished.get<bool>();
        }
        _impl->_loading_script_key = previous_key;
        _impl->_loading_script_directory = previous_directory;
        auto candidate_modules = std::move(_impl->_loading_modules);
        _impl->_loading_modules = std::move(previous_modules);
        if (global_write)
            return fail("Reload attempted a global write; restart the affected run", true);
        if (!result.valid())
        {
            sol::error error = result;
            ReportError(path_key, error);
            return fail(error.what(), true);
        }

        sol::object object = result.get<sol::object>();
        if (!object.valid() || object.get_type() != sol::type::table)
        {
            LOG_ERROR("Lua script must return a table: {}", path_key);
            return fail("Lua script must return a table", true);
        }

        prototype._resolved_path = script_asset.ToString();
        prototype._source_hash = source_hash;
        if (!_script_versions.contains(prototype._resolved_path))
            _script_versions[prototype._resolved_path] = 1u;
        prototype._version = _script_versions[prototype._resolved_path];
        prototype._prototype = object.as<sol::table>();
        if (!source.empty())
        {
            prototype._property_declarations = AnalyzeScriptDeclarations(source)._properties;
        }
        _loaded_script_files[prototype._resolved_path] = resolved_path;
        _impl->_prototypes.insert_or_assign(prototype._resolved_path, prototype);
        _impl->_script_modules.insert_or_assign(key, std::move(candidate_modules));
        _impl->_reload_results.erase(key);
        return true;
    }

    void ScriptSystem::PruneInvalidInstances()
    {
        for (auto iter = _impl->_instances.begin(); iter != _impl->_instances.end();)
        {
            const ScriptInstanceKey &key = iter->first;
            const bool is_valid = key._scene != nullptr && key._scene->IsValidEntity(key._entity) &&
                                  key._scene->GetRegister().HasComponent<ECS::ScriptComponent>(key._entity);
            if (is_valid)
            {
                // External delegates can still be unwinding when they report a fault.
                if (iter->second._faulted && iter->second._callback_epoch && !_impl->_currently_invoking_instance)
                {
                    auto &status = _impl->_reload_results[iter->second._script_asset.ToString()];
                    status._status = "restart_required";
                    status._message = iter->second._last_error;
                    ClearSubscriptions(iter->second);
                }
                ++iter;
                continue;
            }

            InvokeComponentMethod(iter->second, iter->second._on_destroy);
            ClearSubscriptions(iter->second);
            iter = _impl->_instances.erase(iter);
        }
        for (auto iter = _impl->_collider_event_sources.begin(); iter != _impl->_collider_event_sources.end();)
        {
            const ScriptInstanceKey &key = iter->first;
            if (key._scene == nullptr || !key._scene->IsValidEntity(key._entity) ||
                !key._scene->GetRegister().HasComponent<ECS::Collider2DComponent>(key._entity))
                iter = _impl->_collider_event_sources.erase(iter);
            else
                ++iter;
        }
    }

    void ScriptSystem::EnsurePhysicsContactBridge(SceneManagement::Scene *scene)
    {
        if (scene == nullptr)
            return;
        auto *physics_system = scene->GetRegister().GetSystem<ECS::Physics2DSystem>();
        if (physics_system == nullptr)
            return;
        Physics2DWorld *world = &physics_system->World();
        if (_impl->_physics_contact_bridges.contains(world))
            return;

        const u32 handle = world->_OnContact.Subscribe([this, scene](const PhysicsContact2D &contact)
        {
            DispatchPhysicsContact(scene, contact);
        });
        _impl->_physics_contact_bridges.emplace(world, handle);
    }

    void ScriptSystem::ClearPhysicsContactBridges()
    {
        for (const auto &[world, handle] : _impl->_physics_contact_bridges)
        {
            if (world == nullptr)
                continue;
            world->_OnContact.Unsubscribe(handle);
        }
        _impl->_physics_contact_bridges.clear();
    }

    void ScriptSystem::OnSceneDestroyed(SceneManagement::Scene *scene)
    {
        if (scene == nullptr)
            return;
        for (auto iter = _impl->_instances.begin(); iter != _impl->_instances.end();)
        {
            if (iter->first._scene != scene)
            {
                ++iter;
                continue;
            }

            InvokeComponentMethod(iter->second, iter->second._on_destroy);
            ClearSubscriptions(iter->second);
            iter = _impl->_instances.erase(iter);
        }
        for (auto iter = _impl->_collider_event_sources.begin(); iter != _impl->_collider_event_sources.end();)
        {
            if (iter->first._scene == scene)
                iter = _impl->_collider_event_sources.erase(iter);
            else
                ++iter;
        }
        for (auto iter = _impl->_animator_event_sources.begin(); iter != _impl->_animator_event_sources.end();)
        {
            if (iter->first._scene == scene)
                iter = _impl->_animator_event_sources.erase(iter);
            else
                ++iter;
        }
        auto *physics_system = scene->GetRegister().GetSystem<ECS::Physics2DSystem>();
        if (physics_system == nullptr)
            return;
        Physics2DWorld *world = &physics_system->World();
        const auto bridge_iter = _impl->_physics_contact_bridges.find(world);
        if (bridge_iter == _impl->_physics_contact_bridges.end())
            return;
        world->_OnContact.Unsubscribe(bridge_iter->second);
        _impl->_physics_contact_bridges.erase(bridge_iter);
    }

    void ScriptSystem::DispatchPhysicsContact(SceneManagement::Scene *scene, const PhysicsContact2D &contact)
    {
        if (scene == nullptr || !scene->IsValidEntity(contact._entity_a) || !scene->IsValidEntity(contact._entity_b))
            return;

        const ScriptEntity other_a = MakeScriptEntity(scene, contact._entity_b);
        const ScriptEntity other_b = MakeScriptEntity(scene, contact._entity_a);
        const ScriptContact2D hit_a{contact._point, contact._normal, contact._shape_a, contact._shape_b,
                                    contact._object_type_b};
        const ScriptContact2D hit_b{contact._point, Vector2f{-contact._normal.x, -contact._normal.y}, contact._shape_b,
                                    contact._shape_a, contact._object_type_a};
        const ECollisionChannel2D target_channel_a =
            static_cast<ECollisionChannel2D>(static_cast<u8>(contact._object_type_b));
        const ECollisionChannel2D target_channel_b =
            static_cast<ECollisionChannel2D>(static_cast<u8>(contact._object_type_a));

        const auto event_source_a = _impl->_collider_event_sources.find({scene, contact._entity_a});
        const auto event_source_b = _impl->_collider_event_sources.find({scene, contact._entity_b});
        switch (contact._type)
        {
        case EPhysicsContact2DType::kCollisionBegin:
            if (event_source_a != _impl->_collider_event_sources.end())
                event_source_a->second->_on_collision_enter.Invoke(target_channel_a, other_a, hit_a);
            if (event_source_b != _impl->_collider_event_sources.end())
                event_source_b->second->_on_collision_enter.Invoke(target_channel_b, other_b, hit_b);
            break;
        case EPhysicsContact2DType::kCollisionEnd:
            if (event_source_a != _impl->_collider_event_sources.end())
                event_source_a->second->_on_collision_exit.Invoke(target_channel_a, other_a, hit_a);
            if (event_source_b != _impl->_collider_event_sources.end())
                event_source_b->second->_on_collision_exit.Invoke(target_channel_b, other_b, hit_b);
            break;
        case EPhysicsContact2DType::kTriggerBegin:
            if (event_source_a != _impl->_collider_event_sources.end())
                event_source_a->second->_on_trigger_enter.Invoke(target_channel_a, other_a, hit_a);
            if (event_source_b != _impl->_collider_event_sources.end())
                event_source_b->second->_on_trigger_enter.Invoke(target_channel_b, other_b, hit_b);
            break;
        case EPhysicsContact2DType::kTriggerEnd:
            if (event_source_a != _impl->_collider_event_sources.end())
                event_source_a->second->_on_trigger_exit.Invoke(target_channel_a, other_a, hit_a);
            if (event_source_b != _impl->_collider_event_sources.end())
                event_source_b->second->_on_trigger_exit.Invoke(target_channel_b, other_b, hit_b);
            break;
        default:
            break;
        }
    }
#endif

    void ScriptSystem::DispatchAnimationEvents(SceneManagement::Scene *scene,
                                               std::span<const AnimationEventMessage> events)
    {
#if AILU_ENABLE_LUA_SCRIPTING
        if (scene == nullptr)
            return;
        for (const AnimationEventMessage &event : events)
        {
            const auto source_iter = _impl->_animator_event_sources.find({scene, event._entity});
            if (source_iter != _impl->_animator_event_sources.end())
                source_iter->second->_on_event.Invoke(event._event_id, event._event_id);
        }
#else
        (void) scene;
        (void) events;
#endif
    }

#if !AILU_ENABLE_LUA_SCRIPTING
    void ScriptSystem::DispatchPhysicsContact(SceneManagement::Scene *, const PhysicsContact2D &)
    {
    }

    void ScriptSystem::OnSceneDestroyed(SceneManagement::Scene *)
    {
    }
#endif

    void ScriptSystem::FixedUpdateComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component, f32 fixed_delta_time)
    {
        _last_fixed_delta_time = fixed_delta_time;
        if (scene == nullptr || component._script_asset == Guid::EmptyGuid())
            return;

#if AILU_ENABLE_LUA_SCRIPTING
        if (!EnsureComponentReady(scene, entity, component))
            return;
        PROFILE_BLOCK_CPU("Script.FixedUpdate")
        auto instance_iter = _impl->_instances.find({scene, entity});
        auto &instance = instance_iter->second;
        if (instance._on_fixed_update.valid() && InvokeComponentMethod(instance, instance._on_fixed_update, fixed_delta_time))
            instance._observed_script_version = instance._loaded_script_version;
#else
        (void) scene;
        (void) entity;
        (void) component;
        (void) fixed_delta_time;
#endif
    }

    void ScriptSystem::UpdateComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component, f32 delta_time)
    {
        _last_delta_time = delta_time;
        if (scene == nullptr || component._script_asset == Guid::EmptyGuid())
            return;

#if AILU_ENABLE_LUA_SCRIPTING
        if (!EnsureComponentReady(scene, entity, component))
            return;
        PROFILE_BLOCK_CPU("Script.Update")
        auto instance_iter = _impl->_instances.find({scene, entity});
        auto &instance = instance_iter->second;
        if (instance._on_update.valid() && InvokeComponentMethod(instance, instance._on_update, delta_time))
            instance._observed_script_version = instance._loaded_script_version;
#else
        (void) scene;
        (void) entity;
        (void) component;
        (void) delta_time;
#endif
    }

    void ScriptSystem::LateUpdateComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component, f32 delta_time,
                                           f32 render_alpha)
    {
        _last_delta_time = delta_time;
        _last_render_alpha = render_alpha;
        if (scene == nullptr || component._script_asset == Guid::EmptyGuid())
            return;

#if AILU_ENABLE_LUA_SCRIPTING
        if (!EnsureComponentReady(scene, entity, component))
            return;
        PROFILE_BLOCK_CPU("Script.LateUpdate")
        auto instance_iter = _impl->_instances.find({scene, entity});
        auto &instance = instance_iter->second;
        if (instance._on_late_update.valid() && InvokeComponentMethod(instance, instance._on_late_update, delta_time, render_alpha))
            instance._observed_script_version = instance._loaded_script_version;
#else
        (void) scene;
        (void) entity;
        (void) component;
        (void) delta_time;
        (void) render_alpha;
#endif
    }

    void ScriptSystem::DestroyComponent(SceneManagement::Scene *scene, ECS::Entity entity, ECS::ScriptComponent &component)
    {
#if AILU_ENABLE_LUA_SCRIPTING
        (void) component;
        const auto iter = _impl->_instances.find({scene, entity});
        if (iter != _impl->_instances.end())
        {
            InvokeComponentMethod(iter->second, iter->second._on_destroy);
            ClearSubscriptions(iter->second);
            _impl->_instances.erase(iter);
        }
#else
        (void) scene;
        (void) entity;
        (void) component;
#endif
    }
}
