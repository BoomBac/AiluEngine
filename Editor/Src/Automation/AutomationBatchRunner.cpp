#include <chrono>
#include "Framework/Common/StringConversion.h"
#include "Objects/JsonArchive.h"
#include "Automation/AutomationBatchRunner.h"
#include "Assets/AssetDatabase.h"

#include "Automation/E2EGameAcceptance.h"

#include "Automation/AgentSessionClient.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "EditorApp.h"
#include "Framework/Common/Window.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/ScriptAsset.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/AssetSystem.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Render/2D/Sprite.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Plugin/PluginManager.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Texture.h"
#include "Render/Material.h"
#include "Render/AssetPreviewGenerator.h"
#include "Render/AssetPreviewMaterial.h"
#include "Project/ProjectManager.h"
#include "Scene/Scene.h"
#include "Automation/EditorPickingAcceptance.h"
#include "Animation/AssetPreviewViewport3D.h"
#include "Render/Mesh.h"
#include "Render/Renderer.h"
#include "Render/RenderPipeline.h"

#include "Assets/TextureImporter.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <format>
#include <unordered_set>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            using Clock = std::chrono::steady_clock;

            bool LoadCapturePixels(const std::filesystem::path &path, TextureArtifact &image)
            {
                return TextureImporter::DecodeRgba8(path.wstring(), image) && image._desc._width > 0u && image._desc._height > 0u &&
                    image._pixel_data.size() >= static_cast<u64>(image._desc._width) * image._desc._height * 4u;
            }

            u64 ElapsedMilliseconds(Clock::time_point start)
            {
                return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
            }

            AutomationValue MakeErrorValue(const AutomationBatchRunner::TestResult &result)
            {
                AutomationObject error;
                error.emplace("code", AutomationValue(result._error_code));
                error.emplace("message", AutomationValue(result._error_message));
                if (!result._expected.empty())
                    error.emplace("expected", AutomationValue(result._expected));
                if (!result._actual.empty())
                    error.emplace("actual", AutomationValue(result._actual));
                return AutomationValue(std::move(error));
            }

            String EscapeLine(StringView value)
            {
                String escaped;
                for (const char character : value)
                {
                    if (character == '\\' || character == '"')
                        escaped += '\\';
                    escaped += character;
                }
                return escaped;
            }

            SceneManagement::Scene *BatchScene()
            {
                return SceneManagement::SceneMgr::Get().ActiveScene();
            }

            AutomationResult InvokeRegistryMethod(EditorAutomationRegistry &registry, const char *method,
                                                  const AutomationObject &arguments, AutomationPermissionSet policy)
            {
                AutomationRequestContext request_context;
                request_context._caller = "m5-batch";
                request_context._interactive = false;
                EditorAutomationContext context;
                context._request = &request_context;
                context._policy = &policy;
                context._registry = &registry;
                return registry.Invoke(method, context, arguments);
            }

            bool FindTaggedEntity(SceneManagement::Scene *scene, Guid &guid, String &name)
            {
                if (scene == nullptr)
                    return false;
                for (const ECS::Entity entity : scene->EntityView())
                {
                    if (entity == scene->SceneRoot())
                        continue;
                    const Guid *entity_guid = scene->FindEntityGuid(entity);
                    const ECS::TagComponent *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                    if (entity_guid == nullptr || !entity_guid->IsValid() || tag == nullptr)
                        continue;
                    guid = *entity_guid;
                    name = tag->_name;
                    return true;
                }
                return false;
            }

            String EntityName(const Guid &guid)
            {
                SceneManagement::Scene *scene = BatchScene();
                if (scene == nullptr)
                    return {};
                const ECS::Entity entity = scene->FindEntity(guid);
                const ECS::TagComponent *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                return tag != nullptr ? tag->_name : String{};
            }

            bool FindTaggedEntityByTag(SceneManagement::Scene *scene, StringView tag, Guid &guid)
            {
                if (scene == nullptr)
                    return false;
                for (const ECS::Entity entity : scene->EntityView())
                {
                    if (entity == scene->SceneRoot())
                        continue;
                    const ECS::TagComponent *tag_component = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                    const Guid *entity_guid = scene->FindEntityGuid(entity);
                    if (tag_component != nullptr && entity_guid != nullptr && entity_guid->IsValid() &&
                        tag_component->_tag == tag)
                    {
                        guid = *entity_guid;
                        return true;
                    }
                }
                return false;
            }

            bool FindCameraEntityGuid(SceneManagement::Scene *scene, Guid &guid)
            {
                if (scene == nullptr)
                    return false;
                u32 index = 0u;
                for (const auto &camera : scene->GetRegister().View<ECS::CCamera>())
                {
                    (void) camera;
                    const ECS::Entity entity = scene->GetRegister().GetEntity<ECS::CCamera>(index++);
                    const Guid *entity_guid = scene->FindEntityGuid(entity);
                    if (entity_guid != nullptr && entity_guid->IsValid())
                    {
                        guid = *entity_guid;
                        return true;
                    }
                }
                return false;
            }

            Guid FindEntityGuidByName(SceneManagement::Scene *scene, StringView name)
            {
                if (scene == nullptr)
                    return Guid::EmptyGuid();
                for (const ECS::Entity entity : scene->EntityView())
                {
                    if (entity == scene->SceneRoot())
                        continue;
                    const auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                    const Guid *guid = scene->FindEntityGuid(entity);
                    if (tag != nullptr && guid != nullptr && tag->_name == name)
                        return *guid;
                }
                return Guid::EmptyGuid();
            }

            u32 CountSceneEntities(SceneManagement::Scene *scene)
            {
                if (scene == nullptr)
                    return 0u;
                u32 count = 0u;
                for (const ECS::Entity entity : scene->EntityView())
                    if (entity != scene->SceneRoot())
                        ++count;
                return count;
            }

            bool EntityHasComponentType(SceneManagement::Scene *scene, ECS::Entity entity, StringView stable_type)
            {
                if (scene == nullptr || entity == ECS::kInvalidEntity)
                    return false;
                for (const ECS::ComponentTypeId type_id : scene->GetRegister().GetEntityComponentTypes(entity))
                {
                    if (ComponentStableTypeName(type_id) == stable_type)
                        return true;
                }
                return false;
            }

            const char *kM4PlayerScript = R"(-- M4 fixture: deterministic movement driven by the Move action.
local script = {}

local k_move_speed = 6.0

function script:on_update(delta_time)
    local axis = input:get_float("Move")
    local position = self.entity.transform:get_position()
    position.x = position.x + axis * k_move_speed * delta_time
    self.entity.transform:set_position(position)
end

return script
)";

            const char *kM4PlayerScriptAltered = R"(-- M4 fixture: altered movement speed for conflict tests.
local script = {}

local k_move_speed = 9.0

function script:on_update(delta_time)
    local axis = input:get_float("Move")
    local position = self.entity.transform:get_position()
    position.x = position.x + axis * k_move_speed * delta_time
    self.entity.transform:set_position(position)
end

return script
)";

            AutomationObject MakeM4Recipe(StringView recipe_id, StringView player_name, bool altered_script)
            {
                AutomationObject recipe;
                recipe.emplace("id", AutomationValue(String(recipe_id)));
                recipe.emplace("version", AutomationValue(1));

                AutomationObject texture_ref;
                texture_ref.emplace("id", AutomationValue("player_texture"));
                texture_ref.emplace("path", AutomationValue("engine://Textures/T_Default_Material_Grid_M.alasset"));
                recipe.emplace("asset_refs", AutomationValue(AutomationArray{AutomationValue(std::move(texture_ref))}));

                AutomationObject script;
                script.emplace("id", AutomationValue("player_controller"));
                script.emplace("path", AutomationValue("project://Scripts/M4Player.alasset"));
                script.emplace("source", AutomationValue(altered_script ? kM4PlayerScriptAltered : kM4PlayerScript));
                recipe.emplace("scripts", AutomationValue(AutomationArray{AutomationValue(std::move(script))}));

                AutomationObject sprite;
                sprite.emplace("id", AutomationValue("player_sprite"));
                sprite.emplace("kind", AutomationValue("sprite"));
                sprite.emplace("path", AutomationValue("project://Sprites/M4Player.alasset"));
                sprite.emplace("texture_ref", AutomationValue("$player_texture"));
                sprite.emplace("size", AutomationValue(1.0));
                recipe.emplace("assets", AutomationValue(AutomationArray{AutomationValue(std::move(sprite))}));

                recipe.emplace("input_actions", AutomationValue(AutomationArray{
                    AutomationValue(AutomationObject{{"name", AutomationValue("Move")}, {"type", AutomationValue("axis1d")}}),
                    AutomationValue(AutomationObject{{"name", AutomationValue("Jump")}, {"type", AutomationValue("button")}})}));

                AutomationObject camera;
                camera.emplace("name", AutomationValue("M4 Main Camera"));
                camera.emplace("position", AutomationValue(AutomationArray{
                    AutomationValue(0.0), AutomationValue(0.0), AutomationValue(-10.0)}));
                camera.emplace("projection", AutomationValue("orthographic"));
                camera.emplace("size", AutomationValue(20.0));
                camera.emplace("near", AutomationValue(0.1));
                camera.emplace("far", AutomationValue(100.0));
                recipe.emplace("camera", AutomationValue(std::move(camera)));

                AutomationObject sprite_props;
                sprite_props.emplace("_sprite_guid", AutomationValue("$player_sprite"));
                sprite_props.emplace("_sorting_layer", AutomationValue(0));
                sprite_props.emplace("_visible", AutomationValue(true));
                AutomationObject script_props;
                script_props.emplace("_script_asset", AutomationValue("$player_controller"));
                AutomationObject player_components;
                player_components.emplace("Ailu.ECS.SpriteRendererComponent", AutomationValue(std::move(sprite_props)));
                player_components.emplace("Ailu.ECS.ScriptComponent", AutomationValue(std::move(script_props)));
                AutomationObject player;
                player.emplace("id", AutomationValue("player"));
                player.emplace("name", AutomationValue(String(player_name)));
                player.emplace("position", AutomationValue(AutomationArray{
                    AutomationValue(0.0), AutomationValue(0.0), AutomationValue(0.0)}));
                player.emplace("components", AutomationValue(std::move(player_components)));

                AutomationObject body;
                body.emplace("_type", AutomationValue("kStatic"));
                AutomationObject shape;
                shape.emplace("_type", AutomationValue("kBox"));
                shape.emplace("_size", AutomationValue(AutomationArray{AutomationValue(20.0), AutomationValue(1.0)}));
                AutomationObject collider;
                collider.emplace("_preset", AutomationValue("kWorldStatic"));
                collider.emplace("_shapes", AutomationValue(AutomationArray{AutomationValue(std::move(shape))}));
                AutomationObject ground_components;
                ground_components.emplace("Ailu.ECS.RigidBody2DComponent", AutomationValue(std::move(body)));
                ground_components.emplace("Ailu.ECS.Collider2DComponent", AutomationValue(std::move(collider)));
                AutomationObject ground;
                ground.emplace("id", AutomationValue("ground"));
                ground.emplace("name", AutomationValue("M4 Ground"));
                ground.emplace("position", AutomationValue(AutomationArray{
                    AutomationValue(0.0), AutomationValue(-2.0), AutomationValue(0.0)}));
                ground.emplace("components", AutomationValue(std::move(ground_components)));

                recipe.emplace("entities", AutomationValue(AutomationArray{
                    AutomationValue(std::move(player)), AutomationValue(std::move(ground))}));
                return recipe;
            }

            AutomationObject MakeM4RollbackRecipe()
            {
                AutomationObject recipe;
                recipe.emplace("id", AutomationValue("m4_rollback"));
                recipe.emplace("version", AutomationValue(1));

                AutomationObject texture_ref;
                texture_ref.emplace("id", AutomationValue("player_texture"));
                texture_ref.emplace("path", AutomationValue("engine://Textures/T_Default_Material_Grid_M.alasset"));
                recipe.emplace("asset_refs", AutomationValue(AutomationArray{AutomationValue(std::move(texture_ref))}));

                AutomationObject script;
                script.emplace("id", AutomationValue("rollback_controller"));
                script.emplace("path", AutomationValue("project://Scripts/M4Rollback.alasset"));
                recipe.emplace("scripts", AutomationValue(AutomationArray{AutomationValue(std::move(script))}));

                AutomationObject sprite;
                sprite.emplace("id", AutomationValue("blocked_sprite"));
                sprite.emplace("kind", AutomationValue("sprite"));
                sprite.emplace("path", AutomationValue("project://Sprites/M4Blocked.alasset"));
                sprite.emplace("texture_ref", AutomationValue("$player_texture"));
                recipe.emplace("assets", AutomationValue(AutomationArray{AutomationValue(std::move(sprite))}));

                AutomationObject sprite_props;
                sprite_props.emplace("_sprite_guid", AutomationValue("$blocked_sprite"));
                AutomationObject script_props;
                script_props.emplace("_script_asset", AutomationValue("$rollback_controller"));
                AutomationObject components;
                components.emplace("Ailu.ECS.SpriteRendererComponent", AutomationValue(std::move(sprite_props)));
                components.emplace("Ailu.ECS.ScriptComponent", AutomationValue(std::move(script_props)));
                AutomationObject entity;
                entity.emplace("id", AutomationValue("player"));
                entity.emplace("name", AutomationValue("Rollback Player"));
                entity.emplace("components", AutomationValue(std::move(components)));
                recipe.emplace("entities", AutomationValue(AutomationArray{AutomationValue(std::move(entity))}));
                return recipe;
            }

            bool ReadRecipeEntityResult(const AutomationObject &data, StringView id, String &guid, String &action)
            {
                const auto entities_it = data.find("entities");
                if (entities_it == data.end() || !entities_it->second.IsArray())
                    return false;
                for (const AutomationValue &entry : entities_it->second.AsArray())
                {
                    if (!entry.IsObject())
                        continue;
                    const AutomationObject &object = entry.AsObject();
                    const auto id_it = object.find("id");
                    if (id_it == object.end() || id_it->second.AsString() != id)
                        continue;
                    const auto guid_it = object.find("entity_guid");
                    const auto action_it = object.find("action");
                    guid = guid_it != object.end() ? guid_it->second.AsString() : String{};
                    action = action_it != object.end() ? action_it->second.AsString() : String{};
                    return true;
                }
                return false;
            }

            bool ReadRecipeAssetResult(const AutomationObject &data, StringView id, String &guid, String &action)
            {
                const auto assets_it = data.find("assets");
                if (assets_it == data.end() || !assets_it->second.IsArray())
                    return false;
                for (const AutomationValue &entry : assets_it->second.AsArray())
                {
                    if (!entry.IsObject())
                        continue;
                    const AutomationObject &object = entry.AsObject();
                    const auto id_it = object.find("id");
                    if (id_it == object.end() || id_it->second.AsString() != id)
                        continue;
                    const auto guid_it = object.find("asset_guid");
                    const auto action_it = object.find("action");
                    guid = guid_it != object.end() ? guid_it->second.AsString() : String{};
                    action = action_it != object.end() ? action_it->second.AsString() : String{};
                    return true;
                }
                return false;
            }

            bool RecipeHasConflictCode(const AutomationObject &data, StringView code)
            {
                const auto conflicts_it = data.find("conflicts");
                if (conflicts_it == data.end() || !conflicts_it->second.IsArray())
                    return false;
                for (const AutomationValue &entry : conflicts_it->second.AsArray())
                {
                    if (!entry.IsObject())
                        continue;
                    const auto code_it = entry.AsObject().find("code");
                    if (code_it != entry.AsObject().end() && code_it->second.AsString() == code)
                        return true;
                }
                return false;
            }

            bool ErrorDetailsHaveConflictCode(const AutomationResult &result, StringView code)
            {
                const auto details_it = result._error._details.find("conflicts");
                if (details_it == result._error._details.end() || !details_it->second.IsArray())
                    return false;
                for (const AutomationValue &entry : details_it->second.AsArray())
                {
                    if (!entry.IsObject())
                        continue;
                    const auto code_it = entry.AsObject().find("code");
                    if (code_it != entry.AsObject().end() && code_it->second.AsString() == code)
                        return true;
                }
                return false;
            }

            const wchar_t *BuildConfigDirectory()
            {
#if defined(_DEBUG)
                return L"debug";
#else
                return L"release";
#endif
            }

            std::filesystem::path FirstExistingFile(std::initializer_list<std::filesystem::path> candidates)
            {
                std::error_code error;
                for (const auto &candidate : candidates)
                {
                    if (!candidate.empty() && std::filesystem::is_regular_file(candidate, error))
                        return candidate;
                }
                return {};
            }

            std::filesystem::path ExecutableDirectory()
            {
                wchar_t module_path[MAX_PATH]{};
                const DWORD length = GetModuleFileNameW(nullptr, module_path, MAX_PATH);
                if (length == 0u || length >= MAX_PATH)
                    return {};
                return std::filesystem::path(module_path).parent_path();
            }

            // Batch fixtures are part of the build tree; resolve them by convention so the
            // Editor command line carries no M1/M5/M6 specific paths.
            std::filesystem::path ResolveM1ProbePluginPath()
            {
                const std::filesystem::path executable_directory = ExecutableDirectory();
                if (executable_directory.empty())
                    return {};
                const std::filesystem::path output_root =
                    executable_directory / ".." / ".." / ".." / "..";
                const std::filesystem::path config = BuildConfigDirectory();
                return FirstExistingFile({
                    output_root / "test" / "bin" / "x64" / config / "Plugins" / "AgentProbePlugin" /
                        "AiluPluginAgentProbe.dll",
                    output_root / "test" / "bin" / "x64" / config / "AiluPluginAgentProbe.dll",
                });
            }

            std::filesystem::path ResolveAgentPluginPath()
            {
#ifdef AILU_PROJECT_SOURCE_ROOT
                const std::filesystem::path source_root = AILU_PROJECT_SOURCE_ROOT;
                const std::filesystem::path config = BuildConfigDirectory();
                return FirstExistingFile({
                    source_root / "Plugins" / "AiluAgentPlugin" / "bin" / config / "AiluAgentPlugin.dll",
                });
#else
                return {};
#endif
            }
        }// namespace

        AutomationBatchRunner::AutomationBatchRunner(EditorApp &app, AutomationBatchOptions options)
            : _app(app), _options(std::move(options))
        {
            if (_m1_plugin_path.empty())
                _m1_plugin_path = ResolveM1ProbePluginPath().wstring();
            if (_m5_plugin_path.empty())
                _m5_plugin_path = ResolveAgentPluginPath().wstring();
            if (!_m1_plugin_path.empty())
                LOG_INFO("[Batch] M1 probe plugin: {}", ToChar(_m1_plugin_path));
            if (!_m5_plugin_path.empty())
                LOG_INFO("[Batch] M5 agent plugin: {}", ToChar(_m5_plugin_path));
        }

        Vector<AutomationBatchRunner::TestDesc> AutomationBatchRunner::BuildTests()
        {
            return {
                {"Automation.Ping", "Automation", "hidden-compat", ETestKind::kPing, 5u},
                {"Automation.ListMethods", "Automation", "hidden-compat", ETestKind::kListMethods, 5u},
                {"Automation.ProjectOpen", "Automation", "hidden-compat", ETestKind::kProjectOpen, 5u},
                {"M0.PermissionDeniedDestructive", "Automation", "hidden-compat", ETestKind::kM0PermissionDeniedDestructive, 10u},
                {"M0.TransactionRollback", "Automation", "hidden-compat", ETestKind::kM0TransactionRollback, 30u},
                {"M0.TransactionUndoRedo", "Automation", "hidden-compat", ETestKind::kM0TransactionUndoRedo, 30u},
                {"M1.PluginAutomation", "Automation", "hidden-compat", ETestKind::kM1PluginAutomation, 30u},
                {"M2.Observe", "Observation", "hidden-compat", ETestKind::kM2Observe, 30u},
                {"M2.ViewCaptureGame", "Observation", "hidden-compat", ETestKind::kM2ViewCaptureGame, 60u},
                {"M2.ViewCaptureScene", "Observation", "hidden-compat", ETestKind::kM2ViewCaptureScene, 60u},
                {"M2.ViewCaptureCamera", "Observation", "hidden-compat", ETestKind::kM2ViewCaptureCamera, 60u},
                {"M2.CaptureCancel", "Observation", "hidden-compat", ETestKind::kM2CaptureCancel, 30u},
                {"M2.Contract", "Observation", "hidden-compat", ETestKind::kM2Contract, 30u},
                {"M3.GameplayDeterminism", "Gameplay", "hidden-compat", ETestKind::kM3GameplayDeterminism, 60u},
                {"M3.GameplayControl", "Gameplay", "hidden-compat", ETestKind::kM3GameplayControl, 60u},
                {"M3.GameplayAssertions", "Gameplay", "hidden-compat", ETestKind::kM3GameplayAssertions, 60u},
                {"M3.GameplayCancel", "Gameplay", "hidden-compat", ETestKind::kM3GameplayCancel, 60u},
                {"M3.GameplayLongRun", "Gameplay", "hidden-compat", ETestKind::kM3GameplayLongRun, 90u},
                {"M4.ContentAuthoring", "Content", "hidden-compat", ETestKind::kM4ContentAuthoring, 90u},
                {"M4.Diagnostics", "Content", "hidden-compat", ETestKind::kM4Diagnostics, 30u},
                {"M4.Rollback", "Content", "hidden-compat", ETestKind::kM4Rollback, 30u},
                {"M4.Reload", "Content", "hidden-compat", ETestKind::kM4Reload, 90u},
                {"M5.AgentLifecycle", "Agent", "hidden-compat", ETestKind::kM5AgentLifecycle, 60u},
                {"M5.AgentApproval", "Agent", "hidden-compat", ETestKind::kM5AgentApproval, 60u},
                {"M5.Isolation", "Agent", "hidden-compat", ETestKind::kM5Isolation, 60u},
                {"M6.EndToEnd", "Acceptance", "hidden-compat", ETestKind::kM6EndToEnd, 180u},
                {"M6.DefectRepair", "Acceptance", "hidden-compat", ETestKind::kM6DefectRepair, 180u},
                {"M6.Reload", "Acceptance", "hidden-compat", ETestKind::kM6Reload, 120u},
                {"Cpu.AutomationCapabilities", "Automation", "none", ETestKind::kCpuCapabilities, 5u},
                {"Cpu.AssetDatabase", "Assets", "none", ETestKind::kCpuAssetDatabase, 10u},
                {"Cpu.SceneDocuments", "Serialization", "none", ETestKind::kCpuSceneDocuments, 30u},
                {"Cpu.GpuAccessRejected", "Automation", "none", ETestKind::kCpuGpuAccessRejected, 5u},
                {"Memory.AutomationTelemetry", "Automation", "none", ETestKind::kMemoryAutomationTelemetry, 5u},
                {"Rendering.OffscreenFrameSingle", "Rendering", "offscreen", ETestKind::kOffscreenFrameSingle, 10u},
                {"Rendering.PickingSceneSwitch", "Rendering", "hidden-compat", ETestKind::kPickingSceneSwitch, 90u},
                {"Rendering.TerrainPicking", "Rendering", "hidden-compat", ETestKind::kPickingSceneSwitch, 120u},
                {"Rendering.OffscreenFrameBoundary", "Rendering", "offscreen", ETestKind::kOffscreenFrameBoundary, 10u},
                {"Rendering.OffscreenFrameStress", "Rendering", "offscreen", ETestKind::kOffscreenFrameStress, 30u},
                {"Rendering.OffscreenCapture", "Rendering", "offscreen", ETestKind::kOffscreenCapture, 15u},
                {"Rendering.OffscreenCapturePending", "Rendering", "offscreen", ETestKind::kOffscreenCapturePending, 15u},
                {"Rendering.OffscreenSceneCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphFinalCapture, 45u},
                {"Rendering.PsoRecipeBudget", "Rendering", "offscreen", ETestKind::kPsoRecipeBudget, 60u},
                {"Rendering.PsoPreviewCapture", "Rendering", "offscreen", ETestKind::kPsoPreviewCapture, 60u},
                {"Rendering.MeshViewportPreviewCapture", "Rendering", "offscreen", ETestKind::kPsoPreviewCapture, 60u},
                {"Rendering.MeshSnapshotPreviewCapture", "Rendering", "offscreen", ETestKind::kPsoPreviewCapture, 60u},
                {"Rendering.PsoWireframePreviewCapture", "Rendering", "offscreen", ETestKind::kPsoPreviewCapture, 60u},
                {"Rendering.PsoHotReloadPreviewCapture", "Rendering", "offscreen", ETestKind::kPsoPreviewCapture, 60u},
                {"Rendering.ShaderUpdateQueuePreviewCapture", "Rendering", "offscreen", ETestKind::kPsoPreviewCapture, 60u},
                {"Rendering.OffscreenResize", "Rendering", "offscreen", ETestKind::kOffscreenResize, 45u},
                {"Rendering.OffscreenGraphCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphCapture, 45u},
                {"Rendering.WireframeSceneCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphFinalCapture, 60u},
                {"Rendering.LitWireframeSceneCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphFinalCapture, 60u},
                {"Rendering.PsoComputeCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphCapture, 45u},
                {"Rendering.TaaBaselineCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphCapture, 90u},
                {"Rendering.TaaBaselineRawCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphCapture, 90u},
                {"Rendering.TaaBaselineStableCapture", "Rendering", "offscreen", ETestKind::kOffscreenGraphCapture, 90u},
                {"Runner.DeliberateFailure", "Runner", "hidden-compat", ETestKind::kDeliberateFailure, 5u},
                {"Runner.DeliberateTimeout", "Runner", "hidden-compat", ETestKind::kDeliberateTimeout, 1u},
            };
        }

        bool AutomationBatchRunner::Matches(StringView value, StringView pattern)
        {
            size_t value_index = 0u;
            size_t pattern_index = 0u;
            size_t star_index = StringView::npos;
            size_t match_index = 0u;
            while (value_index < value.size())
            {
                if (pattern_index < pattern.size() &&
                    (pattern[pattern_index] == '?' || pattern[pattern_index] == value[value_index]))
                {
                    ++value_index;
                    ++pattern_index;
                    continue;
                }
                if (pattern_index < pattern.size() && pattern[pattern_index] == '*')
                {
                    star_index = pattern_index++;
                    match_index = value_index;
                    continue;
                }
                if (star_index == StringView::npos)
                    return false;
                pattern_index = star_index + 1u;
                value_index = ++match_index;
            }
            while (pattern_index < pattern.size() && pattern[pattern_index] == '*')
                ++pattern_index;
            return pattern_index == pattern.size();
        }

        AutomationRequest AutomationBatchRunner::MakeRequest(const char *method) const
        {
            AutomationRequest request;
            request._request_id = _request_id;
            request._method = method;
            request._context._caller = "batch-runner";
            request._context._interactive = false;
            return request;
        }

        void AutomationBatchRunner::SubmitAutomation(const char *method, AutomationPermissionSet policy,
                                                     AutomationObject arguments)
        {
            AutomationRequest request = MakeRequest(method);
            request._arguments = std::move(arguments);
            _pending_request = _app.GetAutomationService()->Submit(std::move(request), std::move(policy));
            ++_request_id;
        }

        std::filesystem::path AutomationBatchRunner::ResolveM6FixtureDirectory() const
        {
            // E2E fixtures carry downloaded/derived art, so they live outside the engine checkout.
            // AILU_E2E_FIXTURES points at the directory that contains "space-shooter" / other fixtures.
            if (const char *fixture_root = std::getenv("AILU_E2E_FIXTURES"); fixture_root != nullptr &&
                                                                           fixture_root[0] != '\0')
            {
                const std::filesystem::path candidate =
                    std::filesystem::path(ToWChar(String(fixture_root))) / "space-shooter";
                std::error_code error;
                if (std::filesystem::is_directory(candidate, error))
                    return candidate;
            }

            return {};
        }

        void AutomationBatchRunner::StartM6(ETestKind kind)
        {
            const TestDesc &test = _selected_tests[_current_index];
            TestResult result;
            result._name = test._name;
            const auto fail = [&](String code, String message)
            {
                result._status = "failed";
                result._error_code = std::move(code);
                result._error_message = std::move(message);
                FinishCurrentTest(std::move(result));
            };
            const std::filesystem::path fixture_directory = ResolveM6FixtureDirectory();
            if (fixture_directory.empty())
            {
                fail("m6_fixture_unavailable",
                     "no M6 fixture directory is configured; set AILU_E2E_FIXTURES to the directory that contains "
                     "'space-shooter'");
                return;
            }
            M6Fixture fixture;
            String error;
            if (!fixture.Load(fixture_directory, error))
            {
                fail("m6_fixture_unavailable", error);
                return;
            }
            const E2EGameAcceptance::EMode mode = kind == ETestKind::kM6EndToEnd
                ? E2EGameAcceptance::EMode::kAuthoring
                : (kind == ETestKind::kM6DefectRepair ? E2EGameAcceptance::EMode::kDefectRepair
                                                      : E2EGameAcceptance::EMode::kReload);
            _m6_run = MakeScope<E2EGameAcceptance>(_app, mode, std::move(fixture));
            _m6_run->Start();
            if (_m6_run->IsFinished())
                FinishM6(test);
        }

        void AutomationBatchRunner::TickM6(const TestDesc &test)
        {
            if (_m6_run == nullptr)
            {
                TestResult result;
                result._name = test._name;
                result._status = "failed";
                result._error_code = "m6_driver_missing";
                result._error_message = "the M6 acceptance driver was not started";
                FinishCurrentTest(std::move(result));
                return;
            }
            _m6_run->Tick();
            if (_m6_run->IsFinished())
                FinishM6(test);
        }

        void AutomationBatchRunner::FinishM6(const TestDesc &test)
        {
            TestResult result;
            result._name = test._name;
            if (_m6_run == nullptr)
            {
                result._status = "failed";
                result._error_code = "m6_driver_missing";
                result._error_message = "the M6 acceptance driver was not started";
            }
            else
            {
                result._status = _m6_run->Passed() ? "passed" : "failed";
                result._error_code = _m6_run->ErrorCode();
                result._error_message = _m6_run->ErrorMessage();
                result._actual = _m6_run->Actual();
                _m6_reports.emplace_back(_m6_run->BuildReport());
                const std::filesystem::path run_directory =
                    std::filesystem::path(_options._report_path).parent_path() / "m6" / test._name;
                _m6_run->WriteArtifacts(run_directory);
            }
            FinishCurrentTest(std::move(result));
        }

        bool AutomationBatchRunner::ValidateSceneCapturePng(const std::filesystem::path &path, String &error)
        {
            const String path_string = ToChar(path.wstring());
            TextureArtifact image;
            if (!LoadCapturePixels(path, image))
            {
                error = std::format("failed to decode capture PNG {}", path_string);
                return false;
            }
            const auto width = image._desc._width, height = image._desc._height;
            const auto *pixels = image._pixel_data.data();

            const u64 pixel_count = static_cast<u64>(width) * static_cast<u64>(height);
            u64 non_black_pixels = 0u;
            u8 min_channel = 255u;
            u8 max_channel = 0u;
            for (u64 pixel_index = 0u; pixel_index < pixel_count; ++pixel_index)
            {
                const u8 *pixel = pixels + pixel_index * 4u;
                const u8 max_rgb = std::max({pixel[0], pixel[1], pixel[2]});
                const u8 min_rgb = std::min({pixel[0], pixel[1], pixel[2]});
                if (max_rgb > 2u && pixel[3] > 2u)
                    ++non_black_pixels;
                min_channel = std::min(min_channel, min_rgb);
                max_channel = std::max(max_channel, max_rgb);
            }

            const f64 non_black_ratio = pixel_count == 0u ? 0.0 :
                static_cast<f64>(non_black_pixels) / static_cast<f64>(pixel_count);
            if (width <= 0 || height <= 0 || non_black_ratio < 0.001 || max_channel - min_channel < 2u)
            {
                error = std::format("scene capture is empty or uniform: {}x{}, non_black_ratio={:.6f}, channel_range={}..{}",
                    width, height, non_black_ratio, min_channel, max_channel);
                return false;
            }
            return true;
        }

        void AutomationBatchRunner::Prepare()
        {
            _is_prepared = true;
            _run_started = Clock::now();
            for (const TestDesc &test : BuildTests())
            {
                if (_options._list_tests || Matches(test._name, _options._test_filter))
                {
                    if (!_options._list_tests && test._kind == ETestKind::kM1PluginAutomation &&
                        _m1_plugin_path.empty())
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "skipped";
                        result._error_code = "plugin_not_configured";
                        result._error_message = "M1.PluginAutomation requires --m1-plugin <DLL>";
                        _results.push_back(std::move(result));
                        continue;
                    }
                    if (!_options._list_tests && test._required_graphics != _options._graphics_mode)
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "skipped";
                        result._error_code = "unsupported_capability";
                        result._error_message = std::format("test requires graphics mode '{}', active mode is '{}'",
                            test._required_graphics, _options._graphics_mode);
                        _results.push_back(std::move(result));
                        _has_unsupported_capability = true;
                    }
                    else
                        _selected_tests.push_back(test);
                }
            }

            if (!_options._list_tests && _selected_tests.empty())
            {
                if (!_has_unsupported_capability && !_results.empty())
                {
                    Complete("passed");
                    return;
                }
                Complete(_has_unsupported_capability ? "failed" : "error",
                    _has_unsupported_capability ? "unsupported_capability" : "no_tests_matched",
                    _has_unsupported_capability ? "all matched tests require unavailable capabilities" :
                                                   "the test filter matched no registered tests");
                return;
            }
            if (_options._list_tests)
            {
                Complete("passed");
                return;
            }
        }

        void AutomationBatchRunner::StartCurrentTest()
        {
            _current_started = true;
            _test_started = Clock::now();
            const TestDesc &test = _selected_tests[_current_index];
            switch (test._kind)
            {
                case ETestKind::kPing:
                    _pending_request = _app.GetAutomationService()->Submit(MakeRequest("automation.ping"),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    break;
                case ETestKind::kListMethods:
                    _pending_request = _app.GetAutomationService()->Submit(MakeRequest("automation.list_methods"),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    break;
                case ETestKind::kProjectOpen:
                {
                    TestResult result;
                    result._name = test._name;
                    result._status = ProjectManager::Get().HasOpenedProject() ? "passed" : "failed";
                    result._error_code = result._status == "passed" ? "" : "project_not_open";
                    result._error_message = result._status == "passed" ? "" : "the Editor did not open a project";
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kM0PermissionDeniedDestructive:
                {
                    AutomationRequest request = MakeRequest("scene.delete_entity");
                    request._arguments.emplace("entity_guid", AutomationValue("00000000-0000-0000-0000-000000000001"));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    break;
                }
                case ETestKind::kM0TransactionRollback:
                {
                    Guid entity_guid;
                    String entity_name;
                    if (!FindTaggedEntity(BatchScene(), entity_guid, entity_name))
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "scene_not_ready";
                        result._error_message = "no tagged entity is available for the rollback test";
                        FinishCurrentTest(std::move(result));
                        break;
                    }
                    _m0_entity_guid = entity_guid.ToString();
                    _m0_original_name = entity_name;
                    _m0_expected_revision = BatchScene()->EditRevision();

                    AutomationObject rename;
                    rename.emplace("entity_guid", AutomationValue(_m0_entity_guid));
                    rename.emplace("new_name", AutomationValue("M0_RollbackName"));
                    AutomationObject invalid_target;
                    invalid_target.emplace("kind", AutomationValue("component"));
                    invalid_target.emplace("entity_guid", AutomationValue("00000000-0000-0000-0000-000000000001"));
                    invalid_target.emplace("component_type", AutomationValue("Ailu.ECS.TransformComponent"));
                    AutomationObject property;
                    property.emplace("target", AutomationValue(std::move(invalid_target)));
                    property.emplace("property_path", AutomationValue("_local_transform._position"));
                    property.emplace("value", AutomationValue(AutomationArray{
                        AutomationValue(1.0), AutomationValue(2.0), AutomationValue(3.0)}));
                    AutomationArray operations{
                        AutomationValue(AutomationObject{{"operation", AutomationValue("scene.rename_entity")},
                                                         {"arguments", AutomationValue(std::move(rename))}}),
                        AutomationValue(AutomationObject{{"operation", AutomationValue("scene.set_property")},
                                                         {"arguments", AutomationValue(std::move(property))}})};
                    AutomationRequest request = MakeRequest("editor.apply_transaction");
                    request._arguments.emplace("operations", AutomationValue(std::move(operations)));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::All());
                    ++_request_id;
                    break;
                }
                case ETestKind::kM0TransactionUndoRedo:
                {
                    Guid entity_guid;
                    String entity_name;
                    if (!FindTaggedEntity(BatchScene(), entity_guid, entity_name))
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "scene_not_ready";
                        result._error_message = "no tagged entity is available for the undo/redo test";
                        FinishCurrentTest(std::move(result));
                        break;
                    }
                    _m0_stage = 0u;
                    _m0_entity_guid = entity_guid.ToString();
                    _m0_original_name = entity_name;
                    AutomationRequest request = MakeRequest("scene.rename_entity");
                    request._arguments.emplace("entity_guid", AutomationValue(_m0_entity_guid));
                    request._arguments.emplace("new_name", AutomationValue("M0_Renamed"));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    ++_request_id;
                    break;
                }
                case ETestKind::kM1PluginAutomation:
                {
                    PluginManager *manager = _app.GetPluginManager();
                    if (manager == nullptr || _m1_plugin_path.empty())
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "plugin_manager_unavailable";
                        result._error_message = "batch run needs an available PluginManager and --m1-plugin <DLL>";
                        FinishCurrentTest(std::move(result));
                        break;
                    }
                    _m1_stage = 0u;
                    _m1_revision_before = _app.GetAutomationService()->Registry().Revision();
                    if (!manager->LoadPlugin(_m1_plugin_path))
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "plugin_load_failed";
                        result._error_message = "the M1 plugin did not load";
                        FinishCurrentTest(std::move(result));
                        break;
                    }
                    AutomationRequest request = MakeRequest("agent_probe.echo");
                    request._arguments.emplace("message", AutomationValue("m1"));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    break;
                }
                case ETestKind::kM2Observe:
                {
                    _m2_stage = 0u;
                    AutomationRequest request = MakeRequest("editor.observe");
                    request._arguments.emplace("max_entities", AutomationValue(2));
                    request._arguments.emplace("max_logs", AutomationValue(2));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    break;
                }
                case ETestKind::kM2ViewCaptureGame:
                case ETestKind::kM2ViewCaptureScene:
                case ETestKind::kM2ViewCaptureCamera:
                {
                    _m2_stage = 0u;
                    _m2_view_kind = test._kind == ETestKind::kM2ViewCaptureGame ? "game" :
                        (test._kind == ETestKind::kM2ViewCaptureScene ? "scene" : "camera");
                    _m2_run_id = std::format("m2-{}", _m2_view_kind);
                    _m2_camera_guid.clear();
                    if (test._kind == ETestKind::kM2ViewCaptureCamera)
                    {
                        Guid camera_guid;
                        if (!FindCameraEntityGuid(BatchScene(), camera_guid))
                        {
                            TestResult result;
                            result._name = test._name;
                            result._status = "failed";
                            result._error_code = "camera_not_found";
                            result._error_message = "no camera entity is available for the view capture test";
                            FinishCurrentTest(std::move(result));
                            break;
                        }
                        _m2_camera_guid = camera_guid.ToString();
                    }
                    AutomationRequest request = MakeRequest("render.capture_view");
                    request._arguments.emplace("view_kind", AutomationValue(_m2_view_kind));
                    request._arguments.emplace("width", AutomationValue(test._kind == ETestKind::kM2ViewCaptureGame ? 320 : 160));
                    request._arguments.emplace("height", AutomationValue(test._kind == ETestKind::kM2ViewCaptureGame ? 180 : 90));
                    request._arguments.emplace("run_id", AutomationValue(_m2_run_id));
                    if (!_m2_camera_guid.empty())
                        request._arguments.emplace("camera_guid", AutomationValue(_m2_camera_guid));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::All());
                    ++_request_id;
                    break;
                }
                case ETestKind::kM2CaptureCancel:
                {
                    _m2_stage = 0u;
                    _m2_run_id = "m2-cancel";
                    AutomationRequest request = MakeRequest("render.capture_view");
                    request._arguments.emplace("view_kind", AutomationValue("game"));
                    request._arguments.emplace("width", AutomationValue(64));
                    request._arguments.emplace("height", AutomationValue(64));
                    request._arguments.emplace("run_id", AutomationValue(_m2_run_id));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::All());
                    ++_request_id;
                    break;
                }
                case ETestKind::kM2Contract:
                {
                    _m2_stage = 0u;
                    AutomationRequest request = MakeRequest("render.capture_view");
                    request._arguments.emplace("view_kind", AutomationValue("game"));
                    request._arguments.emplace("include_ui", AutomationValue(true));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::All());
                    ++_request_id;
                    break;
                }
                case ETestKind::kM3GameplayDeterminism:
                case ETestKind::kM3GameplayControl:
                case ETestKind::kM3GameplayAssertions:
                case ETestKind::kM3GameplayCancel:
                case ETestKind::kM3GameplayLongRun:
                {
                    _m3_stage = 1u;
                    _m3_run_index = 0u;
                    _m3_hashes.clear();
                    _m3_positions.clear();
                    _m3_source_revision = BatchScene() != nullptr ? BatchScene()->EditRevision() : 0u;
                    Guid probe_guid;
                    if (!FindTaggedEntityByTag(BatchScene(), "GameplayProbe", probe_guid))
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "gameplay_probe_missing";
                        result._error_message = "scene has no entity tagged GameplayProbe";
                        FinishCurrentTest(std::move(result));
                        break;
                    }
                    _m3_probe_guid = probe_guid.ToString();
                    _m3_run_id = std::format("m3-{}-{}", test._name, _m3_run_index);
                    AutomationObject arguments;
                    arguments.emplace("seed", AutomationValue(1234));
                    arguments.emplace("fixed_delta_time", AutomationValue(1.0 / 60.0));
                    arguments.emplace("max_steps", AutomationValue(6000));
                    arguments.emplace("run_id", AutomationValue(_m3_run_id));
                    SubmitAutomation("gameplay.start", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                    break;
                }
                case ETestKind::kM4ContentAuthoring:
                {
                    _m4_stage = 1u;
                    _m4_source_revision = BatchScene() != nullptr ? BatchScene()->EditRevision() : 0u;
                    _m4_entity_count = CountSceneEntities(BatchScene());
                    _m4_player_guid.clear();
                    _m4_camera_guid.clear();
                    _m4_script_guid.clear();
                    _m4_sprite_guid.clear();
                    AutomationObject arguments;
                    arguments.emplace("recipe", AutomationValue(MakeM4Recipe("m4_fixture", "M4 Player", false)));
                    SubmitAutomation("game.recipe.preview", AutomationPermissionSet::ReadOnly(), std::move(arguments));
                    break;
                }
                case ETestKind::kM4Diagnostics:
                {
                    _m4_stage = 1u;
                    AutomationObject arguments;
                    arguments.emplace("asset_path", AutomationValue("engine://Hack.alasset"));
                    arguments.emplace("kind", AutomationValue("script"));
                    SubmitAutomation("asset.create", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                    break;
                }
                case ETestKind::kM4Rollback:
                {
                    _m4_stage = 1u;
                    std::error_code directory_error;
                    std::filesystem::create_directories(
                        AssetSystem::GetResSysPath("project://Sprites/M4Blocked.alasset"), directory_error);
                    if (directory_error)
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "rollback_fixture_failed";
                        result._error_message = directory_error.message();
                        FinishCurrentTest(std::move(result));
                        break;
                    }
                    AutomationObject arguments;
                    arguments.emplace("recipe", AutomationValue(MakeM4RollbackRecipe()));
                    SubmitAutomation("game.recipe.apply", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                    break;
                }
                case ETestKind::kM4Reload:
                {
                    _m4_stage = 1u;
                    SceneManagement::Scene *scene = BatchScene();
                    TestResult result;
                    result._name = test._name;
                    const auto fail = [&](String code, String message)
                    {
                        result._status = "failed";
                        result._error_code = std::move(code);
                        result._error_message = std::move(message);
                        FinishCurrentTest(std::move(result));
                    };
                    if (scene == nullptr)
                    {
                        fail("scene_not_open", "no scene is open");
                        break;
                    }
                    const Guid player_guid = FindEntityGuidByName(scene, "M4 Player");
                    const Guid ground_guid = FindEntityGuidByName(scene, "M4 Ground");
                    Guid camera_guid;
                    if (!player_guid.IsValid())
                    {
                        fail("recipe_entity_missing", "persisted scene has no 'M4 Player' entity");
                        break;
                    }
                    if (!ground_guid.IsValid())
                    {
                        fail("recipe_entity_missing", "persisted scene has no 'M4 Ground' entity");
                        break;
                    }
                    if (!FindTaggedEntityByTag(scene, "MainCamera", camera_guid))
                    {
                        fail("recipe_camera_missing", "persisted scene has no MainCamera entity");
                        break;
                    }
                    ECS::Register &registries = scene->GetRegister();
                    const ECS::Entity player = scene->FindEntity(player_guid);
                    const auto *script = registries.GetComponent<ECS::ScriptComponent>(player);
                    const auto *sprite = registries.GetComponent<ECS::SpriteRendererComponent>(player);
                    if (script == nullptr || script->_script_asset.IsEmpty())
                    {
                        fail("script_reference_missing", "persisted player has no serialized script reference");
                        break;
                    }
                    Ref<ScriptAsset> script_asset = AssetSystem::Get().LoadSnapshot<ScriptAsset>(script->_script_asset);
                    if (script_asset == nullptr || script_asset->SourceFile().empty())
                    {
                        fail("script_asset_missing", "persisted script asset could not be loaded");
                        break;
                    }
                    const Path source_path = PathUtils::IsSystemPath(script_asset->SourceFile())
                                                 ? Path(script_asset->SourceFile())
                                                 : AssetSystem::GetResSysPath(script_asset->SourceFile());
                    String source;
                    if (!FileManager::Exist(source_path) || !FileManager::ReadFile(source_path, source) ||
                        source.find("k_move_speed") == String::npos)
                    {
                        fail("script_source_missing", "persisted script source is missing or stale");
                        break;
                    }
                    if (sprite == nullptr || sprite->_sprite_guid.IsEmpty() || sprite->SpriteSnapshot() == nullptr)
                    {
                        fail("sprite_reference_missing", "persisted sprite reference was not resolved");
                        break;
                    }
                    if (!EntityHasComponentType(scene, scene->FindEntity(ground_guid), "Ailu.ECS.RigidBody2DComponent") ||
                        !EntityHasComponentType(scene, scene->FindEntity(ground_guid), "Ailu.ECS.Collider2DComponent"))
                    {
                        fail("physics_components_missing", "persisted ground lost its 2D physics components");
                        break;
                    }
                    _m4_player_guid = player_guid.ToString();
                    _m4_camera_guid = camera_guid.ToString();
                    _m4_script_guid = script->_script_asset.ToString();
                    _m4_sprite_guid = sprite->_sprite_guid.ToString();
                    _m4_run_id = std::format("m4-reload-{}", _request_id);
                    AutomationObject arguments;
                    arguments.emplace("seed", AutomationValue(1234));
                    arguments.emplace("fixed_delta_time", AutomationValue(1.0 / 60.0));
                    arguments.emplace("max_steps", AutomationValue(6000));
                    arguments.emplace("run_id", AutomationValue(_m4_run_id));
                    arguments.emplace("input_actions", AutomationValue(AutomationArray{
                        AutomationValue(AutomationObject{{"name", AutomationValue("Move")}, {"type", AutomationValue("axis1d")}}),
                        AutomationValue(AutomationObject{{"name", AutomationValue("Jump")}, {"type", AutomationValue("button")}})}));
                    _m4_stage = 2u;
                    SubmitAutomation("gameplay.start", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                    break;
                }
                case ETestKind::kM5AgentLifecycle:
                {
                    TestResult result;
                    result._name = test._name;
                    const auto fail = [&](String code, String message)
                    {
                        result._status = "failed";
                        result._error_code = std::move(code);
                        result._error_message = std::move(message);
                        FinishCurrentTest(std::move(result));
                    };
                    PluginManager *manager = _app.GetPluginManager();
                    EditorAutomationService *automation = _app.GetAutomationService();
                    if (manager == nullptr || automation == nullptr || _m5_plugin_path.empty())
                    {
                        fail("agent_plugin_unavailable", "batch needs an available PluginManager and --m5-plugin <DLL>");
                        break;
                    }
                    EditorAutomationRegistry &registry = automation->Registry();
                    if (registry.Find("agent.session.state") != nullptr)
                    {
                        fail("agent_plugin_leaked", "agent.session.state already exists before the test");
                        break;
                    }
                    const u64 revision_before = registry.Revision();
                    if (!manager->LoadPlugin(_m5_plugin_path) || !manager->IsLoaded("com.ailu.agent") ||
                        registry.Find("agent.session.state") == nullptr || registry.Revision() <= revision_before)
                    {
                        fail("agent_plugin_load_failed", "the M5 plugin did not register its methods");
                        break;
                    }

                    AutomationObject begin_arguments;
                    begin_arguments.emplace("request", AutomationValue("M5 lifecycle session"));
                    begin_arguments.emplace("agent", AutomationValue("batch"));
                    AutomationResult begin = InvokeRegistryMethod(
                        registry, "agent.session.begin", begin_arguments,
                        AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    if (!begin._success || !begin._data.IsObject())
                    {
                        fail("agent_session_begin_failed", begin._error._message);
                        break;
                    }
                    const auto session_id_it = begin._data.AsObject().find("session_id");
                    const String session_id = session_id_it != begin._data.AsObject().end()
                                                  ? session_id_it->second.AsString() : String{};
                    AutomationObject rename_arguments;
                    rename_arguments.emplace("entity_guid", AutomationValue("00000000-0000-0000-0000-000000000001"));
                    rename_arguments.emplace("new_name", AutomationValue("M5 Never Applied"));
                    AutomationObject step;
                    step.emplace("operation", AutomationValue("scene.rename_entity"));
                    step.emplace("arguments", AutomationValue(std::move(rename_arguments)));
                    step.emplace("summary", AutomationValue("lifecycle probe"));
                    AutomationObject plan_arguments;
                    plan_arguments.emplace("session_id", AutomationValue(session_id));
                    plan_arguments.emplace("steps", AutomationValue(AutomationArray{AutomationValue(std::move(step))}));
                    const AutomationResult plan = InvokeRegistryMethod(
                        registry, "agent.session.plan", plan_arguments,
                        AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    AgentSessionClient client;
                    client.SetRegistry(&registry);
                    if (!plan._success || !client.Refresh() || !client.HasPendingApproval())
                    {
                        fail("agent_session_plan_failed", plan._error._message.empty()
                            ? "plan was not visible in agent.session.state" : plan._error._message);
                        break;
                    }

                    if (!manager->UnloadPlugin("com.ailu.agent") || manager->IsLoaded("com.ailu.agent") ||
                        registry.Find("agent.session.state") != nullptr)
                    {
                        fail("agent_plugin_unload_failed", "plugin methods survived unload");
                        break;
                    }
                    if (!manager->LoadPlugin(_m5_plugin_path) || !manager->IsLoaded("com.ailu.agent") ||
                        registry.Find("agent.session.state") == nullptr)
                    {
                        fail("agent_plugin_reload_failed", "plugin methods did not return after reload");
                        break;
                    }
                    AgentSessionClient reloaded_client;
                    reloaded_client.SetRegistry(&registry);
                    if (!reloaded_client.Refresh() || !reloaded_client.Sessions().empty())
                    {
                        fail("agent_plugin_state_leaked", "reloaded plugin retained sessions");
                        break;
                    }
                    if (!manager->UnloadPlugin("com.ailu.agent") || manager->IsLoaded("com.ailu.agent") ||
                        registry.Find("agent.session.state") != nullptr)
                    {
                        fail("agent_plugin_final_unload_failed", "final unload left methods or a loaded module");
                        break;
                    }
                    const AutomationResult ping = InvokeRegistryMethod(
                        registry, "automation.ping", AutomationObject{}, AutomationPermissionSet::ReadOnly());
                    if (!ping._success)
                    {
                        fail("core_automation_broken", ping._error._message);
                        break;
                    }
                    result._status = "passed";
                    result._actual = "load/plan/unload/reload/unload, methods removed, core ping ok";
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kM5AgentApproval:
                {
                    TestResult result;
                    result._name = test._name;
                    const auto fail = [&](String code, String message)
                    {
                        result._status = "failed";
                        result._error_code = std::move(code);
                        result._error_message = std::move(message);
                        FinishCurrentTest(std::move(result));
                    };
                    PluginManager *manager = _app.GetPluginManager();
                    EditorAutomationService *automation = _app.GetAutomationService();
                    SceneManagement::Scene *scene = BatchScene();
                    if (manager == nullptr || automation == nullptr || scene == nullptr ||
                        _m5_plugin_path.empty())
                    {
                        fail("agent_plugin_unavailable", "approval test needs a scene, PluginManager and --m5-plugin");
                        break;
                    }
                    Guid target_guid;
                    String target_name;
                    if (!FindTaggedEntity(scene, target_guid, target_name))
                    {
                        fail("scene_not_ready", "no tagged entity is available for approval tests");
                        break;
                    }
                    const ECS::Entity throwaway = scene->AddObject("M5 Throwaway");
                    const Guid throwaway_guid = scene->GetEntityGuid(throwaway);
                    const String original_name = target_name;
                    EditorAutomationRegistry &registry = automation->Registry();
                    if (!manager->LoadPlugin(_m5_plugin_path) || !manager->IsLoaded("com.ailu.agent"))
                    {
                        fail("agent_plugin_load_failed", "the M5 plugin did not load");
                        break;
                    }
                    const auto begin_session = [&](const char *request, String &session_id) -> bool
                    {
                        AutomationObject arguments;
                        arguments.emplace("request", AutomationValue(request));
                        arguments.emplace("agent", AutomationValue("batch-approval"));
                        const AutomationResult begin = InvokeRegistryMethod(
                            registry, "agent.session.begin", arguments,
                            AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                        if (!begin._success || !begin._data.IsObject())
                            return false;
                        const auto id_it = begin._data.AsObject().find("session_id");
                        if (id_it == begin._data.AsObject().end())
                            return false;
                        session_id = id_it->second.AsString();
                        return true;
                    };
                    const auto submit_plan = [&](const String &session_id, const AutomationArray &steps) -> bool
                    {
                        AutomationObject arguments;
                        arguments.emplace("session_id", AutomationValue(session_id));
                        arguments.emplace("steps", AutomationValue(steps));
                        const AutomationResult plan = InvokeRegistryMethod(
                            registry, "agent.session.plan", arguments,
                            AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                        return plan._success;
                    };

                    AutomationObject rename_step;
                    rename_step.emplace("operation", AutomationValue("scene.rename_entity"));
                    AutomationObject rename_arguments;
                    rename_arguments.emplace("entity_guid", AutomationValue(target_guid.ToString()));
                    rename_arguments.emplace("new_name", AutomationValue("M5 Rejected Rename"));
                    rename_step.emplace("arguments", AutomationValue(std::move(rename_arguments)));
                    rename_step.emplace("summary", AutomationValue("Rename the approval target"));
                    AutomationObject artifact;
                    artifact.emplace("kind", AutomationValue("capture"));
                    artifact.emplace("capture_id", AutomationValue(7));
                    artifact.emplace("run_id", AutomationValue("m5-approval"));
                    artifact.emplace("path", AutomationValue("F:\\AiluEngine\\TestArtifacts\\ai-native-engine\\m5\\mock-capture.png"));
                    rename_step.emplace("artifacts", AutomationValue(AutomationArray{AutomationValue(std::move(artifact))}));
                    AutomationObject delete_step;
                    delete_step.emplace("operation", AutomationValue("scene.delete_entity"));
                    AutomationObject delete_arguments;
                    delete_arguments.emplace("entity_guid", AutomationValue(throwaway_guid.ToString()));
                    delete_step.emplace("arguments", AutomationValue(std::move(delete_arguments)));
                    delete_step.emplace("summary", AutomationValue("Delete the throwaway entity"));

                    String session_id;
                    if (!begin_session("M5 destructive approval", session_id) ||
                        !submit_plan(session_id, AutomationArray{AutomationValue(rename_step),
                                                                 AutomationValue(delete_step)}))
                    {
                        fail("agent_plan_submit_failed", "destructive plan was not accepted");
                        break;
                    }
                    AgentSessionClient client;
                    client.SetRegistry(&registry);
                    if (!client.Refresh() || !client.Select(session_id) || !client.HasPendingApproval() ||
                        !client.HasDestructiveSteps())
                    {
                        fail("agent_plan_visibility_failed", "destructive plan was not visible or marked unsafe");
                        break;
                    }
                    const bool has_artifact = [&]()
                    {
                        const AgentSessionView *selected = client.Selected();
                        for (const AgentPlanStep &step : selected->_steps)
                            if (!step._artifact_paths.empty())
                                return true;
                        return false;
                    }();
                    if (!has_artifact)
                    {
                        fail("agent_artifact_parse_failed", "plan artifacts were not parsed for display");
                        break;
                    }
                    const AutomationResult blocked = client.Apply(false);
                    const ECS::Entity target_entity = scene->FindEntity(target_guid);
                    const auto *target_tag = scene->GetRegister().GetComponent<ECS::TagComponent>(target_entity);
                    const bool throwaway_alive = scene->FindEntity(throwaway_guid) != ECS::kInvalidEntity;
                    if (blocked._success || blocked._error._code != AutomationErrors::kApprovalRequired ||
                        (target_tag != nullptr && target_tag->_name != original_name) || !throwaway_alive)
                    {
                        fail("destructive_approval_missing", std::format(
                            "apply without approval changed the scene (code='{}')", blocked._error._code));
                        break;
                    }
                    const AutomationResult rejected = client.Reject("rejected by M5 batch");
                    if (!rejected._success || !client.Refresh() || client.HasPendingApproval())
                    {
                        fail("agent_reject_failed", "reject did not clear the pending plan");
                        break;
                    }
                    const auto *rejected_tag = scene->GetRegister().GetComponent<ECS::TagComponent>(
                        scene->FindEntity(target_guid));
                    if (rejected_tag == nullptr || rejected_tag->_name != original_name)
                    {
                        fail("reject_modified_scene", "reject changed the scene");
                        break;
                    }

                    String safe_session_id;
                    AutomationObject safe_step;
                    safe_step.emplace("operation", AutomationValue("scene.rename_entity"));
                    AutomationObject safe_arguments;
                    safe_arguments.emplace("entity_guid", AutomationValue(target_guid.ToString()));
                    safe_arguments.emplace("new_name", AutomationValue("M5 Applied Rename"));
                    safe_step.emplace("arguments", AutomationValue(std::move(safe_arguments)));
                    safe_step.emplace("summary", AutomationValue("Approved safe rename"));
                    if (!begin_session("M5 safe approval", safe_session_id) ||
                        !submit_plan(safe_session_id, AutomationArray{AutomationValue(std::move(safe_step))}) ||
                        !client.Refresh() || !client.Select(safe_session_id))
                    {
                        fail("agent_safe_plan_failed", "safe plan was not accepted");
                        break;
                    }
                    const AutomationResult applied = client.Apply(false);
                    const bool applied_ok = applied._success && applied._data.IsObject() &&
                                            applied._data.AsObject().contains("success") &&
                                            applied._data.AsObject().at("success").AsBool();
                    const auto *applied_tag = scene->GetRegister().GetComponent<ECS::TagComponent>(
                        scene->FindEntity(target_guid));
                    if (!applied_ok || applied_tag == nullptr || applied_tag->_name != "M5 Applied Rename")
                    {
                        fail("agent_safe_apply_failed", std::format(
                            "approved plan did not apply: code='{}' message='{}'", applied._error._code,
                            applied._error._message));
                        break;
                    }
                    scene->RenameEntity(target_entity, original_name);
                    if (manager->IsLoaded("com.ailu.agent") && !manager->UnloadPlugin("com.ailu.agent"))
                    {
                        fail("agent_plugin_unload_failed", "plugin did not unload after approval tests");
                        break;
                    }
                    if (registry.Find("agent.session.state") != nullptr)
                    {
                        fail("agent_plugin_methods_leaked", "agent methods survived unload");
                        break;
                    }
                    if (scene->FindEntity(throwaway_guid) != ECS::kInvalidEntity)
                        scene->RemoveObject(scene->FindEntity(throwaway_guid));
                    const AutomationResult ping = InvokeRegistryMethod(
                        registry, "automation.ping", AutomationObject{}, AutomationPermissionSet::ReadOnly());
                    if (!ping._success)
                    {
                        fail("core_automation_broken", ping._error._message);
                        break;
                    }
                    result._status = "passed";
                    result._actual = "destructive plan blocked/rejected, safe plan applied, artifacts parsed, unload clean";
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kM5Isolation:
                {
                    TestResult result;
                    result._name = test._name;
                    const auto fail = [&](String code, String message)
                    {
                        result._status = "failed";
                        result._error_code = std::move(code);
                        result._error_message = std::move(message);
                        FinishCurrentTest(std::move(result));
                    };
                    PluginManager *manager = _app.GetPluginManager();
                    EditorAutomationService *automation = _app.GetAutomationService();
                    if (manager == nullptr || automation == nullptr || _m5_plugin_path.empty())
                    {
                        fail("agent_plugin_unavailable", "isolation test needs a PluginManager and --m5-plugin");
                        break;
                    }
                    EditorAutomationRegistry &registry = automation->Registry();
                    const auto core_works = [&]()
                    {
                        const AutomationResult ping = InvokeRegistryMethod(
                            registry, "automation.ping", AutomationObject{}, AutomationPermissionSet::ReadOnly());
                        if (!ping._success)
                            return false;
                        if (SceneManagement::SceneMgr::Get().ActiveScene() == nullptr)
                            return true;
                        const AutomationResult query = InvokeRegistryMethod(
                            registry, "scene.query_entities", AutomationObject{}, AutomationPermissionSet::ReadOnly());
                        return query._success;
                    };
                    if (!core_works() || registry.Find("agent.session.state") != nullptr)
                    {
                        fail("agent_isolation_baseline", "core automation is unavailable before plugin load");
                        break;
                    }
                    for (u32 iteration = 0u; iteration < 3u; ++iteration)
                    {
                        if (!manager->LoadPlugin(_m5_plugin_path) || !manager->IsLoaded("com.ailu.agent") ||
                            registry.Find("agent.session.state") == nullptr)
                        {
                            fail("agent_isolation_load", std::format("load cycle {} failed", iteration));
                            break;
                        }
                        if (!manager->UnloadPlugin("com.ailu.agent") || manager->IsLoaded("com.ailu.agent") ||
                            registry.Find("agent.session.state") != nullptr)
                        {
                            fail("agent_isolation_unload", std::format("unload cycle {} failed", iteration));
                            break;
                        }
                        if (!core_works())
                        {
                            fail("agent_isolation_core", std::format("core broke after cycle {}", iteration));
                            break;
                        }
                    }
                    _putenv_s("AILU_AGENT_PLUGIN_FAIL_ON_LOAD", "1");
                    const bool failed_load = manager->LoadPlugin(_m5_plugin_path);
                    _putenv_s("AILU_AGENT_PLUGIN_FAIL_ON_LOAD", "");
                    if (failed_load || manager->IsLoaded("com.ailu.agent") ||
                        registry.Find("agent.session.state") != nullptr)
                    {
                        fail("agent_failed_load_leak", "failed OnLoad left a module or registered methods");
                        break;
                    }
                    if (!core_works())
                    {
                        fail("agent_failed_load_core", "core broke after failed plugin load");
                        break;
                    }
                    if (!manager->LoadPlugin(_m5_plugin_path) || !manager->IsLoaded("com.ailu.agent") ||
                        registry.Find("agent.session.state") == nullptr || !manager->UnloadPlugin("com.ailu.agent"))
                    {
                        fail("agent_recovery_failed", "plugin could not load after a failed attempt");
                        break;
                    }
                    result._status = "passed";
                    result._actual = "core ops before/after 3 load cycles, failed OnLoad rolled back, recovery ok";
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kM6EndToEnd:
                case ETestKind::kM6DefectRepair:
                case ETestKind::kM6Reload:
                    StartM6(test._kind);
                    break;
                case ETestKind::kCpuCapabilities:
                {
                    TestResult result;
                    result._name = test._name;
                    const bool passed = _app.IsCpuOnly() && _app.GetWindowPtr() == nullptr &&
                        Render::g_pGfxContext == nullptr && AssetSystem::Get().IsCpuOnly();
                    result._status = passed ? "passed" : "failed";
                    if (!passed)
                    {
                        result._error_code = "cpu_only_contract_failed";
                        result._error_message = "CPU-only mode created a window, graphics context, or GPU resource path";
                    }
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kCpuAssetDatabase:
                {
                    TestResult result;
                    result._name = test._name;
                    bool passed = AssetSystem::Get().IsCpuOnly() && AssetSystem::Get().AssetNum() > 0u;
                    u64 invalid_assets = 0u;
                    for (const AssetRecord &record : AssetSystem::Get().Database().Query())
                    {
                        if (!record._guid.IsValid() || (!record._sub_asset && record._uri.empty()) || record._type == nullptr)
                        {
                            ++invalid_assets;
                        }
                    }
                    passed = passed && invalid_assets == 0u;
                    result._status = passed ? "passed" : "failed";
                    if (!passed)
                    {
                        result._error_code = "asset_database_invalid";
                        result._error_message = std::format("asset_count={}, invalid_assets={}",
                            AssetSystem::Get().AssetNum(), invalid_assets);
                    }
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kCpuSceneDocuments:
                {
                    TestResult result;
                    result._name = test._name;
                    bool passed = AssetSystem::Get().IsCpuOnly();
                    u64 scene_count = 0u;
                    String failure;
                    for (const AssetRecord &record : AssetSystem::Get().Database().Query())
                    {
                        if (!passed)
                        {
                            break;
                        }
                        if (record._sub_asset || record._type != SceneAssetDocument::StaticType())
                        {
                            continue;
                        }
                        ++scene_count;
                        JsonArchive archive;
                        archive.Load(AssetSystem::Get().GetResSysPath(record._uri));
                        if (!archive.IsLoaded())
                        {
                            passed = false;
                            failure = std::format("failed to load scene document '{}'", record._uri);
                            break;
                        }
                        SceneAssetDocument document;
                        document.Deserialize(archive);
                        if (Guid(document._header._guid) != record._guid)
                        {
                            passed = false;
                            failure = std::format("scene document GUID mismatch for '{}'", record._uri);
                            break;
                        }
                        const bool requires_entity_guids = document._scene_format_version >=
                            SceneAssetDocument::kEntityGuidSceneFormatVersion;
                        std::unordered_set<Guid, GuidHasher> entity_guids;
                        for (const auto &entity : document._entities)
                        {
                            if ((!entity._entity_guid.IsEmpty() && !entity_guids.insert(entity._entity_guid).second) ||
                                (requires_entity_guids && entity._entity_guid.IsEmpty()))
                            {
                                passed = false;
                                failure = std::format("missing or duplicate entity GUID in '{}'",
                                    record._uri);
                                break;
                            }
                        }
                        if (!passed)
                            break;
                        for (const auto &entity : document._entities)
                        {
                            const Guid parent_guid = entity._hierarchy_component._parent_guid;
                            if (entity._has_hierarchy_component && !parent_guid.IsEmpty() &&
                                !entity_guids.contains(parent_guid))
                            {
                                passed = false;
                                failure = std::format("broken parent GUID in '{}'", record._uri);
                                break;
                            }
                        }
                    }
                    passed = passed && scene_count > 0u;
                    result._status = passed ? "passed" : "failed";
                    if (!passed)
                    {
                        result._error_code = "scene_document_invalid";
                        result._error_message = failure.empty() ? "no scene documents found" : failure;
                    }
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kCpuGpuAccessRejected:
                {
                    TestResult result;
                    result._name = test._name;
                    const auto shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/default_ui.alasset");
                    const bool passed = AssetSystem::Get().IsCpuOnly() && shader == nullptr &&
                        Render::g_pGfxContext == nullptr;
                    result._status = passed ? "passed" : "failed";
                    if (!passed)
                    {
                        result._error_code = "gpu_access_not_rejected";
                        result._error_message = "CPU-only ResourceMgr allowed a GPU-backed shader load";
                    }
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kMemoryAutomationTelemetry:
                {
                    TestResult result;
                    result._name = test._name;
                    const auto fail = [&](String code, String message)
                    {
                        result._status = "failed";
                        result._error_code = std::move(code);
                        result._error_message = std::move(message);
                        FinishCurrentTest(std::move(result));
                    };
                    EditorAutomationService *automation = _app.GetAutomationService();
                    if (automation == nullptr)
                    {
                        fail("automation_unavailable", "EditorAutomationService unavailable");
                        break;
                    }
                    EditorAutomationRegistry &registry = automation->Registry();
                    for (const char *name : {"memory.stats", "memory.snapshot", "memory.inventory"})
                    {
                        const AutomationMethodDesc *desc = registry.Find(name);
                        if (desc == nullptr || desc->_permission != EAutomationPermission::kReadOnly)
                        {
                            fail("memory_method_missing", std::format("automation method '{}' missing or not read_only", name));
                            break;
                        }
                    }
                    if (result._status == "failed")
                        break;

                    const bool track_before = MemoryDebugService::Get().IsTrackLeaksEnabled();
                    const AutomationResult stats_res = InvokeRegistryMethod(
                        registry, "memory.stats", {{"include_gpu", AutomationValue(false)}},
                        AutomationPermissionSet::ReadOnly());
                    if (!stats_res._success || !stats_res._data.IsObject() ||
                        !stats_res._data.AsObject().contains("freshness") ||
                        !stats_res._data.AsObject().contains("scope") ||
                        !stats_res._data.AsObject().contains("availability"))
                    {
                        fail("memory_status_failed", stats_res._error._message);
                        break;
                    }
                    if (MemoryDebugService::Get().IsTrackLeaksEnabled() != track_before)
                    {
                        fail("side_effect_detected", "memory.stats mutated IsTrackLeaksEnabled");
                        break;
                    }

                    const AutomationResult snap_res = InvokeRegistryMethod(
                        registry, "memory.snapshot", {{"include_gpu", AutomationValue(false)}},
                        AutomationPermissionSet::ReadOnly());
                    if (!snap_res._success || !snap_res._data.IsObject() ||
                        !snap_res._data.AsObject().contains("snapshot_id") ||
                        !snap_res._data.AsObject().contains("sampling_interval"))
                    {
                        fail("memory_snapshot_failed", snap_res._error._message);
                        break;
                    }
                    const String snap_id = snap_res._data.AsObject().at("snapshot_id").AsString();

                    const AutomationResult inv_page = InvokeRegistryMethod(
                        registry, "memory.inventory",
                        {{"snapshot_id", AutomationValue(snap_id)}, {"domain", AutomationValue("pool")}, {"max_entries", AutomationValue(4)}, {"offset", AutomationValue(0)}},
                        AutomationPermissionSet::ReadOnly());
                    if (!inv_page._success || !inv_page._data.IsObject() ||
                        inv_page._data.AsObject().at("snapshot_id").AsString() != snap_id)
                    {
                        fail("memory_inventory_page_failed", inv_page._error._message);
                        break;
                    }

                    const AutomationResult bad_offset = InvokeRegistryMethod(
                        registry, "memory.inventory", {{"offset", AutomationValue(1)}, {"max_entries", AutomationValue(4)}},
                        AutomationPermissionSet::ReadOnly());
                    if (bad_offset._success || bad_offset._error._code != AutomationErrors::kInvalidArgument)
                    {
                        fail("missing_snapshot_id_guard", "offset > 0 without snapshot_id should fail with invalid_argument");
                        break;
                    }

                    const AutomationResult bad_limit = InvokeRegistryMethod(
                        registry, "memory.inventory", {{"max_entries", AutomationValue(0)}},
                        AutomationPermissionSet::ReadOnly());
                    if (bad_limit._success || bad_limit._error._code != AutomationErrors::kInvalidArgument)
                    {
                        fail("unbounded_limit_guard", "max_entries = 0 should fail with invalid_argument");
                        break;
                    }

                    const AutomationResult unknown_snap = InvokeRegistryMethod(
                        registry, "memory.inventory", {{"snapshot_id", AutomationValue("mem_snap_nonexistent")}},
                        AutomationPermissionSet::ReadOnly());
                    if (unknown_snap._success || unknown_snap._error._code != AutomationErrors::kCaptureNotFound)
                    {
                        fail("unknown_snapshot_guard", "unknown snapshot_id should fail with capture_not_found");
                        break;
                    }

                    const AutomationResult traversal = InvokeRegistryMethod(
                        registry, "memory.inventory", {{"output_path", AutomationValue("../escape.json")}},
                        AutomationPermissionSet::ReadOnly());
                    if (traversal._success || traversal._error._code != AutomationErrors::kPathNotAllowed)
                    {
                        fail("path_traversal_guard", "output_path with .. should fail with path_not_allowed");
                        break;
                    }

                    const AutomationResult outside = InvokeRegistryMethod(
                        registry, "memory.inventory", {{"output_path", AutomationValue("C:/Windows/Temp/ailu_forbidden.json")}},
                        AutomationPermissionSet::ReadOnly());
                    if (outside._success || outside._error._code != AutomationErrors::kPathNotAllowed)
                    {
                        fail("outside_root_guard", "absolute output_path outside artifact root should fail with path_not_allowed");
                        break;
                    }

                    const String rel_export = std::format("batch_probe_{}.json", std::chrono::steady_clock::now().time_since_epoch().count());
                    const AutomationResult export_ok = InvokeRegistryMethod(
                        registry, "memory.inventory", {{"snapshot_id", AutomationValue(snap_id)}, {"output_path", AutomationValue(rel_export)}},
                        AutomationPermissionSet::ReadOnly());
                    if (!export_ok._success || !export_ok._data.IsObject())
                    {
                        fail("controlled_export_failed", export_ok._error._message);
                        break;
                    }
                    const String exported_file = export_ok._data.AsObject().at("output_path").AsString();

                    const AutomationResult overwrite = InvokeRegistryMethod(
                        registry, "memory.inventory", {{"snapshot_id", AutomationValue(snap_id)}, {"output_path", AutomationValue(rel_export)}},
                        AutomationPermissionSet::ReadOnly());
                    std::error_code rm_ec;
                    std::filesystem::remove(exported_file, rm_ec);
                    if (overwrite._success || overwrite._error._code != AutomationErrors::kPathNotAllowed)
                    {
                        fail("overwrite_guard", "re-exporting to same path should fail with path_not_allowed");
                        break;
                    }

                    result._status = "passed";
                    result._actual = "memory.stats/status/snapshot/inventory discovery, paging, path-safety and negative guards verified";
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kDeliberateFailure:
                {
                    TestResult result;
                    result._name = test._name;
                    result._status = "failed";
                    result._error_code = "assertion_failed";
                    result._error_message = "deliberate runner failure";
                    result._expected = "pass";
                    result._actual = "fail";
                    FinishCurrentTest(std::move(result));
                    break;
                }
                case ETestKind::kDeliberateTimeout:
                    break;
                case ETestKind::kOffscreenGraphFinalCapture:
                    if (test._name == "Rendering.WireframeSceneCapture" || test._name == "Rendering.LitWireframeSceneCapture")
                    {
                        // The isolated batch starts in Lit; restore it in FinishCurrentTest on success, failure or timeout.
                        Render::RenderPipeline::Get().GetRenderer()->SetShadingMode(test._name == "Rendering.WireframeSceneCapture"
                            ? Render::EShadingMode::kWireframe : Render::EShadingMode::kLitWireframe);
                        _graph_mode_ready_frame = _app.GetFrameCount() + 30u;
                    }
                    break;
                case ETestKind::kOffscreenGraphCapture:
                case ETestKind::kPsoPreviewCapture:
                case ETestKind::kPsoRecipeBudget:
                case ETestKind::kPickingSceneSwitch:
                    break;
            }
        }

        void AutomationBatchRunner::FinishCurrentTest(TestResult result)
        {
            _picking_acceptance.reset();
            _pso_preview_target.reset();
            _pso_reload_material.reset();
            _pso_reload_shader.reset();
            _asset_preview_viewport.reset();
            _preview_mesh.reset();
            _pso_reload_stage = 0;
            _m6_run.reset();
            result._duration_ms = ElapsedMilliseconds(_test_started);
            _results.push_back(std::move(result));
            _pending_request.reset();
            if (_current_index < _selected_tests.size())
            {
                const ETestKind kind = _selected_tests[_current_index]._kind;
                if (kind == ETestKind::kM0PermissionDeniedDestructive ||
                    kind == ETestKind::kM0TransactionRollback || kind == ETestKind::kM0TransactionUndoRedo)
                {
                    _m0_stage = 0u;
                    _m0_expected_revision = 0u;
                    _m0_entity_guid.clear();
                    _m0_original_name.clear();
                }
                if (kind == ETestKind::kM1PluginAutomation)
                {
                    _m1_stage = 0u;
                    _m1_revision_before = 0u;
                }
                if (kind == ETestKind::kM2Observe || kind == ETestKind::kM2ViewCaptureGame ||
                    kind == ETestKind::kM2ViewCaptureScene || kind == ETestKind::kM2ViewCaptureCamera ||
                    kind == ETestKind::kM2CaptureCancel || kind == ETestKind::kM2Contract)
                {
                    _m2_stage = 0u;
                    _m2_capture_id = 0u;
                    _m2_scene_revision = 0u;
                    _m2_view_kind.clear();
                    _m2_camera_guid.clear();
                    _m2_run_id.clear();
                }
                if (kind == ETestKind::kM3GameplayDeterminism || kind == ETestKind::kM3GameplayControl ||
                    kind == ETestKind::kM3GameplayAssertions || kind == ETestKind::kM3GameplayCancel ||
                    kind == ETestKind::kM3GameplayLongRun)
                {
                    _m3_stage = 0u;
                    _m3_run_index = 0u;
                    _m3_source_revision = 0u;
                    _m3_paused_step = 0u;
                    _m3_probe_guid.clear();
                    _m3_run_id.clear();
                    _m3_hashes.clear();
                    _m3_positions.clear();
                }
                if (kind == ETestKind::kOffscreenCapture ||
                    kind == ETestKind::kOffscreenCapturePending ||
                    kind == ETestKind::kPsoPreviewCapture)
                {
                    _capture_session = 0u;
                    _capture_output_path.clear();
                    _capture_saw_pending = false;
                }
                if (kind == ETestKind::kOffscreenGraphCapture || kind == ETestKind::kOffscreenGraphFinalCapture)
                {
                    if (_graph_mode_ready_frame != 0u)
                        Render::RenderPipeline::Get().GetRenderer()->SetShadingMode(Render::EShadingMode::kLit);
                    _graph_mode_ready_frame = 0u;
                    _graph_capture_session = 0u;
                    _graph_capture_output_directory.clear();
                }
                if (kind == ETestKind::kOffscreenResize)
                {
                    _offscreen_resize_stage = 0u;
                    _offscreen_resize_wait_frame = 0u;
                }
            }
            _current_started = false;
            ++_current_index;
            if (_current_index >= _selected_tests.size())
            {
                String final_status = _has_unsupported_capability ? "failed" : "passed";
                String final_error_code = _has_unsupported_capability ? "unsupported_capability" : String{};
                String final_error_message = _has_unsupported_capability ?
                    "one or more matched tests require unavailable capabilities" : String{};
                for (const TestResult &item : _results)
                {
                    if (item._status == "timeout")
                    {
                        final_status = "timeout";
                        final_error_code.clear();
                        final_error_message.clear();
                        break;
                    }
                    if (item._status != "passed")
                        final_status = "failed";
                }
                Complete(final_status, final_error_code, final_error_message);
            }
        }

        void AutomationBatchRunner::Tick()
        {
            if (_is_finished)
                return;
            if (!_is_prepared)
            {
                Prepare();
                if (_is_finished)
                    return;
            }

            if (ElapsedMilliseconds(_run_started) >= static_cast<u64>(_options._timeout_seconds) * 1000u)
            {
                if (_current_started)
                {
                    TestResult result;
                    result._name = _selected_tests[_current_index]._name;
                    result._status = "timeout";
                    result._error_code = "overall_timeout";
                    result._error_message = "batch deadline exceeded";
                    FinishCurrentTest(std::move(result));
                }
                Complete("timeout", "overall_timeout", "batch deadline exceeded");
                return;
            }

            if (!_current_started)
            {
                if (_current_index >= _selected_tests.size())
                    return;
                StartCurrentTest();
                if (!_current_started)
                    return;
            }

            const TestDesc &test = _selected_tests[_current_index];
            if (ElapsedMilliseconds(_test_started) >= static_cast<u64>(test._timeout_seconds) * 1000u)
            {
                TestResult result;
                result._name = test._name;
                result._status = "timeout";
                result._error_code = "test_timeout";
                result._error_message = "test deadline exceeded";
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kPickingSceneSwitch)
            {
                if (!_picking_acceptance)
                    _picking_acceptance = MakeRef<EditorPickingAcceptance>(test._name == "Rendering.TerrainPicking");
                String error, details;
                if (!_picking_acceptance->Tick(error, details))
                    return;
                TestResult result;
                result._name = test._name;
                result._status = error.empty() ? "passed" : "failed";
                result._error_code = error.empty() ? String{} : "picking_scene_identity";
                result._error_message = error;
                result._actual = details;
                LOG_INFO("[PickingAcceptance] status={} details={} error={}", result._status, details, error);
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kM6EndToEnd || test._kind == ETestKind::kM6DefectRepair ||
                test._kind == ETestKind::kM6Reload)
            {
                TickM6(test);
                return;
            }

            if (test._kind == ETestKind::kPsoRecipeBudget)
            {
                const auto stats = Render::GraphicsPipelineStateMgr::Get().GetPrewarmStats();
                const auto delta = stats._queued_count - _pso_recipe_processed;
                _pso_recipe_processed = stats._queued_count;
                const bool invalid = stats._seen_count < 1000u ||
                    delta > g_engine_config._max_prewarm_records_per_frame || stats._failed_count != 0u;
                if (!invalid && stats._queued_count < stats._seen_count) return;
                TestResult result;
                result._name = test._name;
                result._status = invalid ? "failed" : "passed";
                const auto runtime = Render::GraphicsPipelineStateMgr::Get().GetRuntimeStats();
                result._actual = std::format("native_create_peak={} runtime_producers={}",
                    runtime._max_concurrent_native_create_count, runtime._native_create_count);
                if (invalid)
                {
                    result._error_code = "recipe_budget_invalid";
                    result._error_message = "requires 1000 recipes, bounded per-frame progress and no failed creates";
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kPsoPreviewCapture)
            {
                if (_app.GetFrameCount() < 12u) return;
                const bool reload_queue = test._name == "Rendering.ShaderUpdateQueuePreviewCapture";
                const bool reload = test._name == "Rendering.PsoHotReloadPreviewCapture" || reload_queue;
                const bool mesh_viewport = test._name == "Rendering.MeshViewportPreviewCapture";
                const bool mesh_snapshot = test._name == "Rendering.MeshSnapshotPreviewCapture";
                if (reload_queue && _pso_reload_stage == 1u && _capture_session == 0u)
                {
                    // Let one normal RenderPipeline frame boundary consume the queued shader update before capturing blue.
                    _pso_reload_stage = 2u;
                    return;
                }
                const auto fixture = std::filesystem::path(_options._report_path).parent_path() / "pso_reload.hlsl";
                const auto write_fixture = [&](bool blue)
                {
                    std::error_code directory_error;
                    std::filesystem::create_directories(fixture.parent_path(), directory_error);
                    if (directory_error) return false;
                    std::ofstream file(fixture, std::ios::binary | std::ios::trunc);
                    file << "//info begin\n//pass begin::\n//name: Reload\n//vert: VS\n//pixel: PS\n"
                            "//pass end::\n//info end\n"
                            "float4 VS(float3 p:POSITION):SV_POSITION{return float4(p*.6,1);}\n"
                            "float4 PS():SV_TARGET{return " << (blue ? "float4(0,0,1,1)" : "float4(1,0,0,1)") << ";}\n";
                    return file.good();
                };
                if (_capture_session == 0u)
                {
                    const bool wireframe = test._name == "Rendering.PsoWireframePreviewCapture";
                    auto material = wireframe ? CreatePerObjectPreviewWireframeMaterial() :
                        Render::Material::s_standard_forward_lit.lock();
                    if (reload)
                    {
                        if (_pso_reload_shader == nullptr)
                        {
                            if (!write_fixture(false)) return;
                            _pso_reload_shader = Render::Shader::Create(fixture.wstring());
                            if (_pso_reload_shader == nullptr) return;
                            _pso_reload_material =
                                MakeRef<Render::Material>(_pso_reload_shader.get(), "PsoReloadPreview");
                            _pso_reload_material->SetCullMode(Render::ECullMode::kNone);
                        }
                        material = _pso_reload_material;
                    }
                    Render::RenderTexture *capture_target = nullptr;
                    if (mesh_viewport || mesh_snapshot)
                    {
                        if (_preview_mesh == nullptr && BatchScene() != nullptr)
                        {
                            // A supplied scene fixture owns the asset; keep the most detailed mesh alive for both preview paths.
                            for (const auto &component : BatchScene()->GetRegister().View<ECS::StaticMeshComponent>())
                                if (component._p_mesh != nullptr && (_preview_mesh == nullptr ||
                                    component._p_mesh->GetVertexCount() > _preview_mesh->GetVertexCount()))
                                    _preview_mesh = component._p_mesh;
                        }
                        if (_preview_mesh == nullptr) return;
                        if (mesh_viewport)
                        {
                            if (_asset_preview_viewport == nullptr)
                            {
                                _asset_preview_viewport = MakeRef<AssetPreviewViewport3D>();
                                _asset_preview_viewport->SetViewportSize({256.0f, 256.0f});
                                _asset_preview_viewport->SetShowGrid(false);
                                _asset_preview_viewport->SetMesh(_preview_mesh.get());
                            }
                            _asset_preview_viewport->Render();
                            if (_asset_preview_viewport->IsRenderPending()) return;
                            capture_target = _asset_preview_viewport->GetRenderTexture();
                        }
                        else
                        {
                            if (!AssetPreviewGenerator::GeneratorMeshSnapshot(256, 256, _preview_mesh.get(), _pso_preview_target)) return;
                            capture_target = _pso_preview_target.get();
                        }
                    }
                    else
                    {
                        if (material == nullptr || !AssetPreviewGenerator::GeneratorMaterialSnapshot(
                            256, 256, material.get(), _pso_preview_target)) return;
                        capture_target = _pso_preview_target.get();
                    }
                    Render::ImageCaptureSequenceDesc capture;
                    capture._output_format = Render::EImageCaptureOutputFormat::kPng;
                    capture._output_directory = (std::filesystem::path(_options._report_path).parent_path() /
                        test._name).wstring();
                    capture._file_prefix = reload ? (_pso_reload_stage == 0 ? "red" : "blue") : "preview";
                    auto cmd = Render::CommandBufferPool::Get("PsoPreviewCapture");
                    Render::ImageCaptureTextureDesc source;
                    source._debug_name = test._name;
                    _capture_session = Render::ImageCaptureService::CaptureOnce(
                        *cmd, capture_target, source, capture);
                    _capture_output_path = std::filesystem::path(capture._output_directory) /
                        std::format("session_{}", _capture_session) / (capture._file_prefix + "_0000.png");
                    Render::g_pGfxContext->ExecuteCommandBuffer(cmd);
                    Render::CommandBufferPool::Release(cmd);
                    return;
                }
                const auto status = Render::ImageCaptureService::GetStatus(_capture_session);
                if (status._state != Render::EImageCaptureState::kCompleted &&
                    status._state != Render::EImageCaptureState::kFailed) return;
                TestResult result;
                result._name = test._name;
                String error;
                bool valid = status._state == Render::EImageCaptureState::kCompleted &&
                    ValidateSceneCapturePng(_capture_output_path, error);
                if (status._state == Render::EImageCaptureState::kCompleted && (mesh_viewport || mesh_snapshot))
                {
                    TextureArtifact image;
                    valid = LoadCapturePixels(_capture_output_path, image);
                    u64 lit_pixels = 0u;
                    const u64 pixel_count = static_cast<u64>(image._desc._width) * image._desc._height;
                    for (u64 pixel = 0u; valid && pixel < pixel_count; ++pixel)
                        if (std::max({image._pixel_data[pixel * 4u], image._pixel_data[pixel * 4u + 1u],
                                      image._pixel_data[pixel * 4u + 2u]}) > 12u)
                            ++lit_pixels;
                    const f64 lit_ratio = pixel_count == 0u ? 0.0 : static_cast<f64>(lit_pixels) / pixel_count;
                    valid = valid && lit_ratio > 0.02;
                    auto material = Render::Material::s_standard_forward_lit.lock();
                    const Vector4f albedo = material == nullptr ? Vector4f::kZero : material->GetVector("_AlbedoValue");
                    result._actual = std::format("mesh={} lit_ratio={:.6f} source_albedo={},{},{},{}",
                        _preview_mesh->Name(), lit_ratio, albedo.x, albedo.y, albedo.z, albedo.w);
                    if (!valid) error = "default mesh preview is black or contains only sparse highlights: " + result._actual;
                }
                if (valid && reload)
                {
                    TextureArtifact image;
                    valid = LoadCapturePixels(_capture_output_path, image);
                    const auto width = image._desc._width, height = image._desc._height;
                    const u64 center = (static_cast<u64>(height / 2u) * width + width / 2u) * 4u;
                    const bool blue = _pso_reload_stage != 0;
                    // HDR preview PNG conversion maps unit radiance below 255; require strong channel dominance.
                    valid = valid && image._pixel_data[center + (blue ? 2 : 0)] > 128 && image._pixel_data[center + (blue ? 0 : 2)] < 16;
                    if (!valid) error = "hot-reload preview pixel did not match the active shader payload";
                    if (valid && !blue)
                    {
                        valid = write_fixture(true);
                        if (valid && reload_queue)
                            Render::GraphicsContext::Get().SubmitShaderUpdate(_pso_reload_shader.get());
                        else if (valid)
                            valid = _pso_reload_shader->PreProcessShader() &&
                                _pso_reload_shader->Compile(0, 0, Render::EShaderCompilePolicy::kForceCompile);
                        if (valid)
                        {
                            _pso_reload_stage = 1;
                            _capture_session = 0;
                            return;
                        }
                        error = "hot-reload fixture failed to compile";
                    }
                }
                if (reload_queue)
                {
                    result._actual = std::format(
                        "shader_update_route=SubmitShaderUpdate(red->blue) queued={} render_boundary=ProcessPendingShaderUpdates "
                        "frame_barrier=1 is_multi_thread_rendering={} enable_graphics_job={}",
                        _pso_reload_stage != 0u, _app._is_multi_thread_rendering.load(), g_engine_config.enable_graphics_job);
                }
                result._status = valid ? "passed" : "failed";
                if (!valid)
                {
                    result._error_code = "preview_capture_invalid";
                    result._error_message = error.empty() ? status._error : error;
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kOffscreenFrameSingle ||
                test._kind == ETestKind::kOffscreenFrameBoundary ||
                test._kind == ETestKind::kOffscreenFrameStress)
            {
                const u64 required_frames = test._kind == ETestKind::kOffscreenFrameStress ? 128u :
                    test._kind == ETestKind::kOffscreenFrameSingle ? 1u : 8u;
                if (_app.GetFrameCount() < required_frames)
                    return;
                TestResult result;
                result._name = test._name;
                const bool has_target = _app.GetOffscreenTarget() != nullptr;
                const bool no_window = _app.GetWindowPtr() == nullptr;
                const bool no_swapchain = Render::g_pGfxContext != nullptr &&
                    Render::g_pGfxContext->GetSwapchainCount() == 0u;
                const bool no_present = Render::g_pGfxContext != nullptr &&
                    Render::g_pGfxContext->GetPresentCount() == 0u;
                if (_app.IsOffscreen() && has_target && no_window && no_swapchain && no_present)
                    result._status = "passed";
                else
                {
                    result._status = "failed";
                    result._error_code = "offscreen_contract_failed";
                    result._error_message = std::format("window={}, swapchain={}, present={}, target={}",
                        no_window ? 0 : 1, no_swapchain ? 0 : 1, no_present ? 0 : 1, has_target ? 1 : 0);
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kOffscreenGraphCapture ||
                test._kind == ETestKind::kOffscreenGraphFinalCapture)
            {
                const bool taa_tonemap_capture = test._name == "Rendering.TaaBaselineCapture";
                const bool taa_raw_capture = test._name == "Rendering.TaaBaselineRawCapture";
                const bool taa_stable_capture = test._name == "Rendering.TaaBaselineStableCapture";
                const bool taa_capture = taa_tonemap_capture || taa_raw_capture || taa_stable_capture;
                if (taa_capture)
                {
                    if (auto *camera = Render::Camera::sCurrent; camera != nullptr && camera->_anti_aliasing != Render::EAntiAliasing::kTAA)
                    {
                        camera->_anti_aliasing = Render::EAntiAliasing::kTAA;
                        return;
                    }
                    if (_app.GetFrameCount() < 16u)
                        return;
                }
                if (_app.GetFrameCount() < std::max<u64>(8u, _graph_mode_ready_frame))
                    return;
                if (!_pending_request.has_value())
                {
                    AutomationRequest request = MakeRequest(_graph_capture_session == 0u
                        ? "render.capture_pass" : "render.capture_status");
                    // Capture tests are an explicit trusted automation grant,
                    // not a default for every batch request.
                    const AutomationPermissionSet policy = _graph_capture_session == 0u
                        ? AutomationPermissionSet::All() : AutomationPermissionSet::ReadOnly();
                    if (_graph_capture_session == 0u)
                    {
                        const bool final_capture = test._kind == ETestKind::kOffscreenGraphFinalCapture;
                        const bool compute_capture = test._name == "Rendering.PsoComputeCapture";
                        const bool taa_tonemap_capture = test._name == "Rendering.TaaBaselineCapture";
                        const bool taa_raw_capture = test._name == "Rendering.TaaBaselineRawCapture";
                        const bool taa_stable_capture = test._name == "Rendering.TaaBaselineStableCapture";
                        const bool taa_capture = taa_tonemap_capture || taa_raw_capture || taa_stable_capture;
                        const bool wireframe_capture = _graph_mode_ready_frame != 0u;
                        if (taa_capture)
                        {
                            if (auto *camera = Render::Camera::sCurrent; camera != nullptr)
                                camera->_anti_aliasing = Render::EAntiAliasing::kTAA;
                        }
                        const char *pass_name = wireframe_capture ? "WireFramePass" :
                            compute_capture ? "SSAO Final" :
                            taa_raw_capture ? "TemporalAA" :
                            taa_stable_capture ? "TemporalAAStabilize" :
                            final_capture ? "FinalBlit" : "ToneMapping";
                        const char *file_prefix = compute_capture ? "pso_compute" :
                            taa_tonemap_capture ? "taa_baseline_tonemap" :
                            taa_raw_capture ? "taa_baseline_raw" :
                            taa_stable_capture ? "taa_baseline_stable" :
                            final_capture ? "offscreen_graph_final" : "offscreen_graph";
                        const String subdir = taa_capture ? test._name :
                            (wireframe_capture ? test._name : String("graph_capture"));
                        request._arguments.emplace("pass_name", AutomationValue(pass_name));
                        request._arguments.emplace("capture_output", AutomationValue(true));
                        request._arguments.emplace("access_index", AutomationValue(0));
                        request._arguments.emplace("frame_count", AutomationValue(taa_capture ? 16 : 1));
                        request._arguments.emplace("file_prefix", AutomationValue(file_prefix));
                        const auto output_directory = std::filesystem::path(_options._report_path).parent_path() / subdir;
                        _graph_capture_output_directory = output_directory.wstring();
                        request._arguments.emplace("output_directory", AutomationValue(output_directory.string()));
                        request._arguments.emplace("output_format",
                                                   AutomationValue((compute_capture || taa_raw_capture || taa_stable_capture) ? "dds_native" : "png"));
                    }
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request), policy);
                    ++_request_id;
                    return;
                }
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;

                const AutomationResult automation_result = _pending_request->get();
                if (!automation_result._success)
                {
                    TestResult result;
                    result._name = test._name;
                    result._status = "failed";
                    result._error_code = automation_result._error._code;
                    result._error_message = automation_result._error._message;
                    FinishCurrentTest(std::move(result));
                    return;
                }
                const auto &data = automation_result._data.AsObject();
                const auto session_it = data.find("session_id");
                if (_graph_capture_session == 0u)
                {
                    _graph_capture_session = session_it != data.end() ? session_it->second.AsUInt() : 0u;
                    if (_graph_capture_session == 0u)
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "graph_capture_not_armed";
                        result._error_message = "render.capture_pass returned no session id";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    _pending_request.reset();
                    return;
                }

                const auto state_it = data.find("state");
                const String state = state_it != data.end() ? state_it->second.AsString() : "unknown";
                if (state != "completed" && state != "failed" && state != "cancelled")
                {
                    _pending_request.reset();
                    return;
                }
                TestResult result;
                result._name = test._name;
                result._status = state == "completed" ? "passed" : "failed";
                if (result._status != "passed")
                {
                    result._error_code = "graph_capture_failed";
                    const auto error_it = data.find("error");
                    result._error_message = error_it != data.end() ? error_it->second.AsString() : state;
                }
                else
                {
                    const auto files_it = data.find("files");
                    result._actual = files_it != data.end() ? files_it->second.Dump() :
                        ToChar(_graph_capture_output_directory);
                    if (_graph_mode_ready_frame != 0u)
                    {
                        u64 wire_pixels = 0u;
                        u64 lit_pixels = 0u;
                        if (files_it != data.end())
                        {
                            for (const auto &file : files_it->second.AsArray())
                            {
                                TextureArtifact image;
                                if (!LoadCapturePixels(std::filesystem::path(file.AsString()), image)) continue;
                                const u64 pixel_count = static_cast<u64>(image._desc._width) * image._desc._height;
                                for (u64 pixel = 0u; pixel < pixel_count; ++pixel)
                                {
                                    const u8 *rgb = image._pixel_data.data() + pixel * 4u;
                                    const u8 lowest = std::min({rgb[0], rgb[1], rgb[2]});
                                    const u8 highest = std::max({rgb[0], rgb[1], rgb[2]});
                                    if (lowest > 128u && highest - lowest < 8u) ++wire_pixels;
                                    if (highest > 32u && highest - lowest > 16u) ++lit_pixels;
                                }
                            }
                        }
                        result._actual += std::format(" wire_pixels={} lit_pixels={}", wire_pixels, lit_pixels);
                        if (wire_pixels < 32u)
                        {
                            result._status = "failed";
                            result._error_code = "wireframe_output_empty";
                            result._error_message = "production WireFramePass captured no visible white geometry; inspect the supplied scene fixture";
                        }
                        else if (test._name == "Rendering.LitWireframeSceneCapture" && lit_pixels < 32u)
                        {
                            result._status = "failed";
                            result._error_code = "wireframe_lit_background_empty";
                            result._error_message = "production LitWireframe output lost the colored Lit scene beneath the white geometry";
                        }
                    }
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kOffscreenResize)
            {
                constexpr u32 kResizeSizes[][2] = {{640u, 360u}, {1280u, 720u}, {896u, 512u}, {1491u, 902u}};
                constexpr size_t kResizeCount = sizeof(kResizeSizes) / sizeof(kResizeSizes[0]);
                if (_app.GetFrameCount() < 8u)
                    return;
                if (_offscreen_resize_stage < kResizeCount)
                {
                    const u32 width = kResizeSizes[_offscreen_resize_stage][0];
                    const u32 height = kResizeSizes[_offscreen_resize_stage][1];
                    if (!_app.ResizeOffscreenTarget(width, height))
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "offscreen_resize_failed";
                        result._error_message = std::format("failed to recreate offscreen target {}x{}", width, height);
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    ++_offscreen_resize_stage;
                    _offscreen_resize_wait_frame = _app.GetFrameCount() + 2u;
                    return;
                }
                if (_app.GetFrameCount() < _offscreen_resize_wait_frame)
                    return;
                auto *target = _app.GetOffscreenTarget();
                TestResult result;
                result._name = test._name;
                const bool no_window = _app.GetWindowPtr() == nullptr;
                const bool no_swapchain = Render::g_pGfxContext != nullptr &&
                    Render::g_pGfxContext->GetSwapchainCount() == 0u;
                const bool no_present = Render::g_pGfxContext != nullptr &&
                    Render::g_pGfxContext->GetPresentCount() == 0u;
                const bool size_matches = target != nullptr && target->Width() == 1491u && target->Height() == 902u;
                if (_app.IsOffscreen() && no_window && no_swapchain && no_present && size_matches)
                {
                    result._status = "passed";
                    result._actual = "640x360,1280x720,896x512,1491x902";
                }
                else
                {
                    result._status = "failed";
                    result._error_code = "offscreen_resize_contract_failed";
                    result._error_message = std::format("window={}, swapchain={}, present={}, target={}x{}",
                        no_window ? 0 : 1, no_swapchain ? 0 : 1, no_present ? 0 : 1,
                        target != nullptr ? target->Width() : 0u, target != nullptr ? target->Height() : 0u);
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kOffscreenCapture ||
                test._kind == ETestKind::kOffscreenCapturePending)
            {
                if (_capture_session == 0u)
                {
                    if (_app.GetFrameCount() < 2u) return;
                    if (!_app.IsOffscreen() || _app.GetOffscreenTarget() == nullptr || Render::g_pGfxContext == nullptr)
                    {
                        TestResult result;
                        result._name = test._name;
                        result._status = "failed";
                        result._error_code = "offscreen_contract_failed";
                        result._error_message = "offscreen target or graphics context is unavailable";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    Render::ImageCaptureSequenceDesc capture_desc;
                    capture_desc._output_format = Render::EImageCaptureOutputFormat::kPng;
                    capture_desc._output_directory = std::filesystem::path(_options._report_path).parent_path().wstring() + L"/captures";
                    capture_desc._file_prefix = "offscreen";
                    _capture_output_path = std::filesystem::path(capture_desc._output_directory) / L"session_1" /
                        L"offscreen_0000.png";
                    auto cmd = Render::CommandBufferPool::Get("OffscreenCapture");
                    Render::ImageCaptureTextureDesc source;
                    source._debug_name = "OffscreenOutput";
                    cmd->SetRenderTarget(_app.GetOffscreenTarget());
                    cmd->ClearRenderTarget(Colors::kCyan);
                    _capture_session = Render::ImageCaptureService::CaptureOnce(*cmd, _app.GetOffscreenTarget(), source,
                                                                                 capture_desc);
                    Render::g_pGfxContext->ExecuteCommandBuffer(cmd);
                    Render::CommandBufferPool::Release(cmd);
                    return;
                }

                const auto status = Render::ImageCaptureService::GetStatus(_capture_session);
                if (status._state != Render::EImageCaptureState::kCompleted &&
                    status._state != Render::EImageCaptureState::kFailed)
                    _capture_saw_pending = true;
                if (status._state != Render::EImageCaptureState::kCompleted &&
                    status._state != Render::EImageCaptureState::kFailed)
                    return;
                TestResult result;
                result._name = test._name;
                result._status = status._state == Render::EImageCaptureState::kCompleted ? "passed" : "failed";
                if (test._kind == ETestKind::kOffscreenCapturePending && !_capture_saw_pending)
                {
                    result._status = "failed";
                    result._error_code = "capture_pending_not_observed";
                    result._error_message = "capture reached a terminal state before the runner observed pending";
                }
                if (result._status != "passed")
                {
                    if (result._error_code.empty())
                    {
                        result._error_code = "capture_failed";
                        result._error_message = status._error;
                    }
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kM0PermissionDeniedDestructive ||
                test._kind == ETestKind::kM0TransactionRollback ||
                test._kind == ETestKind::kM0TransactionUndoRedo)
            {
                if (!_pending_request.has_value())
                    return;
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;
                const AutomationResult automation_result = _pending_request->get();
                TestResult result;
                result._name = test._name;

                if (test._kind == ETestKind::kM0PermissionDeniedDestructive)
                {
                    if (automation_result._success ||
                        automation_result._error._code != AutomationErrors::kPermissionDenied)
                    {
                        result._status = "failed";
                        result._error_code = automation_result._success ? "permission_not_enforced" :
                            automation_result._error._code;
                        result._error_message = automation_result._error._message;
                    }
                    else
                        result._status = "passed";
                    FinishCurrentTest(std::move(result));
                    return;
                }

                if (test._kind == ETestKind::kM0TransactionRollback)
                {
                    const bool restored = EntityName(Guid(_m0_entity_guid)) == _m0_original_name &&
                                          BatchScene() != nullptr &&
                                          BatchScene()->EditRevision() == _m0_expected_revision;
                    if (automation_result._success || !restored)
                    {
                        result._status = "failed";
                        result._error_code = automation_result._success ? "transaction_not_rejected" :
                            "transaction_rollback_incomplete";
                        result._error_message = std::format("success={}, restored={}, code={}",
                            automation_result._success, restored, automation_result._error._code);
                    }
                    else
                    {
                        result._status = "passed";
                        result._actual = "rollback_error=" + automation_result._error._code;
                    }
                    FinishCurrentTest(std::move(result));
                    return;
                }

                if (!automation_result._success)
                {
                    result._status = "error";
                    result._error_code = automation_result._error._code;
                    result._error_message = automation_result._error._message;
                    FinishCurrentTest(std::move(result));
                    return;
                }
                const String current_name = EntityName(Guid(_m0_entity_guid));
                if (_m0_stage == 0u && current_name == "M0_Renamed")
                {
                    _m0_stage = 1u;
                    _pending_request = _app.GetAutomationService()->Submit(
                        MakeRequest("editor.undo"), AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    ++_request_id;
                    return;
                }
                if (_m0_stage == 1u && current_name == _m0_original_name)
                {
                    _m0_stage = 2u;
                    _pending_request = _app.GetAutomationService()->Submit(
                        MakeRequest("editor.redo"), AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    ++_request_id;
                    return;
                }
                if (_m0_stage == 2u && current_name == "M0_Renamed")
                {
                    _m0_stage = 3u;
                    _pending_request = _app.GetAutomationService()->Submit(
                        MakeRequest("editor.undo"), AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    ++_request_id;
                    return;
                }
                if (_m0_stage == 3u && current_name == _m0_original_name)
                {
                    result._status = "passed";
                    result._actual = "rename, undo, redo, undo";
                    FinishCurrentTest(std::move(result));
                    return;
                }
                result._status = "failed";
                result._error_code = "undo_redo_state_mismatch";
                result._error_message = std::format("stage={}, name='{}'", _m0_stage, current_name);
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kM1PluginAutomation)
            {
                if (!_pending_request.has_value())
                    return;
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;
                const AutomationResult automation_result = _pending_request->get();
                TestResult result;
                result._name = test._name;
                if (_m1_stage == 0u)
                {
                    bool echoed = false;
                    if (automation_result._success && automation_result._data.IsObject())
                    {
                        const auto &data = automation_result._data.AsObject();
                        const auto message = data.find("message");
                        echoed = message != data.end() && message->second.AsString() == "m1";
                    }
                    if (!echoed)
                    {
                        result._status = "failed";
                        result._error_code = automation_result._success ? "plugin_echo_mismatch" :
                            automation_result._error._code;
                        result._error_message = automation_result._error._message;
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    _m1_stage = 1u;
                    _pending_request = _app.GetAutomationService()->Submit(
                        MakeRequest("automation.list_methods"), AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }
                if (_m1_stage == 1u)
                {
                    bool has_method = false;
                    u64 registry_revision = 0u;
                    if (automation_result._success)
                    {
                        const auto &data = automation_result._data.AsObject();
                        const auto revision = data.find("registry_revision");
                        registry_revision = revision != data.end() ? revision->second.AsUInt() : 0u;
                        const auto methods = data.find("methods");
                        has_method = methods != data.end() && methods->second.IsArray() &&
                            std::any_of(methods->second.AsArray().begin(), methods->second.AsArray().end(),
                                        [](const AutomationValue &value)
                                        {
                                            if (!value.IsObject())
                                                return false;
                                            const auto &method = value.AsObject();
                                            const auto name = method.find("name");
                                            return name != method.end() && name->second.AsString() == "agent_probe.echo";
                                        });
                    }
                    PluginManager *manager = _app.GetPluginManager();
                    if (!automation_result._success || !has_method || registry_revision <= _m1_revision_before ||
                        manager == nullptr || !manager->UnloadPlugin("com.ailu.agent.probe"))
                    {
                        result._status = "failed";
                        result._error_code = "plugin_discovery_failed";
                        result._error_message = std::format("has_method={}, revision={}, error={}", has_method,
                            registry_revision, automation_result._error._code);
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    _m1_stage = 2u;
                    AutomationRequest request = MakeRequest("agent_probe.echo");
                    request._arguments.emplace("message", AutomationValue("after-unload"));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }
                if (!automation_result._success &&
                    automation_result._error._code == AutomationErrors::kActionNotFound)
                {
                    PluginManager *manager = _app.GetPluginManager();
                    if (manager != nullptr && manager->IsLoaded("com.ailu.agent.probe"))
                    {
                        result._status = "failed";
                        result._error_code = "plugin_still_loaded";
                        result._error_message = "plugin remains loaded after unload";
                    }
                    else
                    {
                        result._status = "passed";
                        result._actual = "registered, discovered, called, unloaded, action_not_found";
                    }
                    FinishCurrentTest(std::move(result));
                    return;
                }
                result._status = "failed";
                result._error_code = automation_result._success ? "stale_plugin_method" :
                    automation_result._error._code;
                result._error_message = automation_result._error._message;
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kM2Contract)
            {
                if (!_pending_request.has_value())
                    return;
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;
                const AutomationResult automation_result = _pending_request->get();
                TestResult result;
                result._name = test._name;
                if (_m2_stage == 0u || _m2_stage == 1u)
                {
                    if (automation_result._success ||
                        automation_result._error._code != AutomationErrors::kInvalidArgument)
                    {
                        result._status = "failed";
                        result._error_code = "invalid_capture_argument_accepted";
                        result._error_message = automation_result._error._code;
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    if (_m2_stage == 0u)
                    {
                        _m2_stage = 1u;
                        AutomationRequest request = MakeRequest("render.capture_view");
                        request._arguments.emplace("view_kind", AutomationValue("camera"));
                        _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                              AutomationPermissionSet::All());
                        ++_request_id;
                        return;
                    }
                    _m2_stage = 2u;
                    AutomationRequest request = MakeRequest("render.capture_view_read");
                    request._arguments.emplace("capture_id", AutomationValue(999999));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }
                if (_m2_stage == 2u)
                {
                    if (automation_result._success ||
                        automation_result._error._code != AutomationErrors::kCaptureNotFound)
                    {
                        result._status = "failed";
                        result._error_code = "missing_capture_not_rejected";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    _m2_stage = 3u;
                    AutomationRequest request = MakeRequest("editor.observe");
                    request._arguments.emplace("max_entities", AutomationValue(1000));
                    request._arguments.emplace("max_logs", AutomationValue(1000));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }
                if (!automation_result._success)
                {
                    result._status = "failed";
                    result._error_code = automation_result._error._code;
                    result._error_message = automation_result._error._message;
                    FinishCurrentTest(std::move(result));
                    return;
                }
                const auto &data = automation_result._data.AsObject();
                const auto entities_it = data.find("entities");
                const auto logs_it = data.find("logs");
                const size_t entity_count = entities_it != data.end() && entities_it->second.IsArray()
                    ? entities_it->second.AsArray().size() : 0u;
                const size_t log_count = logs_it != data.end() && logs_it->second.IsArray()
                    ? logs_it->second.AsArray().size() : 0u;
                if (entity_count > 128u || log_count > 50u)
                {
                    result._status = "failed";
                    result._error_code = "observe_limit_not_enforced";
                    result._error_message = std::format("entities={}, logs={}", entity_count, log_count);
                }
                else
                {
                    result._status = "passed";
                    result._actual = std::format("invalid capture args rejected; observe clamped to {} entities/{} logs",
                        entity_count, log_count);
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kM2Observe)
            {
                if (!_pending_request.has_value())
                    return;
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;
                const AutomationResult automation_result = _pending_request->get();
                TestResult result;
                result._name = test._name;
                if (!automation_result._success)
                {
                    result._status = "failed";
                    result._error_code = automation_result._error._code;
                    result._error_message = automation_result._error._message;
                    FinishCurrentTest(std::move(result));
                    return;
                }
                const auto &data = automation_result._data.AsObject();
                const auto scene_it = data.find("scene");
                const auto entities_it = data.find("entities");
                const auto logs_it = data.find("logs");
                u64 revision = 0u;
                if (scene_it != data.end() && scene_it->second.IsObject())
                {
                    const auto &scene = scene_it->second.AsObject();
                    if (const auto revision_it = scene.find("edit_revision"); revision_it != scene.end())
                        revision = revision_it->second.AsUInt();
                }
                const size_t entity_count = entities_it != data.end() && entities_it->second.IsArray()
                    ? entities_it->second.AsArray().size() : 0u;
                const size_t log_count = logs_it != data.end() && logs_it->second.IsArray()
                    ? logs_it->second.AsArray().size() : 0u;
                if (_m2_stage == 0u)
                {
                    if (revision == 0u || entity_count > 2u || log_count > 2u)
                    {
                        result._status = "failed";
                        result._error_code = "observe_bounds_invalid";
                        result._error_message = std::format("revision={}, entities={}, logs={}", revision,
                            entity_count, log_count);
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    _m2_scene_revision = revision;
                    _m2_stage = 1u;
                    AutomationRequest request = MakeRequest("editor.observe");
                    request._arguments.emplace("since_revision", AutomationValue(static_cast<u64>(revision)));
                    request._arguments.emplace("max_entities", AutomationValue(2));
                    request._arguments.emplace("max_logs", AutomationValue(0));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }
                const auto changed_it = data.find("scene_changed");
                const bool changed = changed_it != data.end() && changed_it->second.AsBool();
                if (changed || entity_count != 0u || log_count != 0u ||
                    revision != _m2_scene_revision)
                {
                    result._status = "failed";
                    result._error_code = "observe_incremental_invalid";
                    result._error_message = std::format("changed={}, entities={}, logs={}, revision={}",
                        changed, entity_count, log_count, revision);
                }
                else
                {
                    result._status = "passed";
                    result._actual = std::format("revision={}, entities<=2, logs<=2, unchanged path verified", revision);
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kM2ViewCaptureGame || test._kind == ETestKind::kM2ViewCaptureScene ||
                test._kind == ETestKind::kM2ViewCaptureCamera || test._kind == ETestKind::kM2CaptureCancel)
            {
                if (!_pending_request.has_value())
                    return;
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;
                const AutomationResult automation_result = _pending_request->get();
                TestResult result;
                result._name = test._name;
                if (!automation_result._success)
                {
                    result._status = "failed";
                    result._error_code = automation_result._error._code;
                    result._error_message = automation_result._error._message;
                    FinishCurrentTest(std::move(result));
                    return;
                }
                const auto &data = automation_result._data.AsObject();
                const auto capture_it = data.find("capture_id");
                const auto state_it = data.find("state");
                const u64 capture_id = capture_it != data.end() ? capture_it->second.AsUInt() : 0u;
                const String state = state_it != data.end() ? state_it->second.AsString() : String{};

                if (test._kind == ETestKind::kM2CaptureCancel)
                {
                    if (_m2_stage == 0u)
                    {
                        _m2_capture_id = capture_id;
                        _m2_stage = 1u;
                        AutomationRequest request = MakeRequest("render.capture_view_cancel");
                        request._arguments.emplace("capture_id", AutomationValue(capture_id));
                        _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                              AutomationPermissionSet::ReadOnly());
                        ++_request_id;
                        return;
                    }
                    if (state != "cancelled")
                    {
                        result._status = "failed";
                        result._error_code = "capture_cancel_not_effective";
                        result._error_message = "state=" + state;
                    }
                    else
                    {
                        result._status = "passed";
                        result._actual = "cancelled before render";
                    }
                    FinishCurrentTest(std::move(result));
                    return;
                }

                if (_m2_stage == 3u)
                {
                    const auto available_it = data.find("image_available");
                    const auto image_error_it = data.find("image_error");
                    const bool available = available_it == data.end() || available_it->second.AsBool();
                    const String image_error = image_error_it != data.end() ? image_error_it->second.AsString() : String{};
                    if (available || image_error != AutomationErrors::kArtifactTooLarge)
                    {
                        result._status = "failed";
                        result._error_code = "read_limit_not_enforced";
                        result._error_message = std::format("available={}, error={}", available, image_error);
                    }
                    else
                    {
                        result._status = "passed";
                        result._actual = "image read limit returns artifact_too_large";
                    }
                    FinishCurrentTest(std::move(result));
                    return;
                }
                if (_m2_stage == 0u)
                {
                    _m2_capture_id = capture_id;
                    if (capture_id == 0u)
                    {
                        result._status = "failed";
                        result._error_code = "capture_id_missing";
                        result._error_message = "render.capture_view returned no capture id";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    _m2_stage = 1u;
                    AutomationRequest request = MakeRequest("render.capture_view_status");
                    request._arguments.emplace("capture_id", AutomationValue(capture_id));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }
                if (_m2_stage == 1u)
                {
                    if (state == "completed")
                    {
                        _m2_stage = 2u;
                        AutomationRequest request = MakeRequest("render.capture_view_read");
                        request._arguments.emplace("capture_id", AutomationValue(capture_id));
                        _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                              AutomationPermissionSet::ReadOnly());
                        ++_request_id;
                        return;
                    }
                    if (state == "failed" || state == "cancelled")
                    {
                        result._status = "failed";
                        result._error_code = "capture_" + state;
                        result._error_message = "view capture reached terminal state " + state;
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    AutomationRequest request = MakeRequest("render.capture_view_status");
                    request._arguments.emplace("capture_id", AutomationValue(capture_id));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }

                const auto image_it = data.find("image_base64");
                const auto view_kind_it = data.find("view_kind");
                const auto camera_guid_it = data.find("camera_guid");
                const auto camera_name_it = data.find("camera_name");
                const auto width_it = data.find("width");
                const auto height_it = data.find("height");
                const auto frame_it = data.find("frame_index");
                const auto revision_it = data.find("scene_revision");
                const auto files_it = data.find("files");
                const String image_base64 = image_it != data.end() ? image_it->second.AsString() : String{};
                const String view_kind = view_kind_it != data.end() ? view_kind_it->second.AsString() : String{};
                const String camera_guid = camera_guid_it != data.end() ? camera_guid_it->second.AsString() : String{};
                const String camera_name = camera_name_it != data.end() ? camera_name_it->second.AsString() : String{};
                const u64 width = width_it != data.end() ? width_it->second.AsUInt() : 0u;
                const u64 height = height_it != data.end() ? height_it->second.AsUInt() : 0u;
                const u64 frame_index = frame_it != data.end() ? frame_it->second.AsUInt() : 0u;
                const u64 scene_revision = revision_it != data.end() ? revision_it->second.AsUInt() : 0u;
                String validation_error;
                bool valid = image_base64.starts_with("iVBORw0KGgo") && view_kind == _m2_view_kind &&
                    !camera_name.empty() && width > 0u && height > 0u && frame_index > 0u &&
                    scene_revision != 0u;
                if (valid)
                {
                    if (files_it == data.end() || !files_it->second.IsArray() || files_it->second.AsArray().empty())
                        valid = false;
                    else
                        valid = ValidateSceneCapturePng(
                            std::filesystem::path(files_it->second.AsArray()[0].AsString()), validation_error);
                }
                if (valid && _m2_view_kind == "camera" && camera_guid != _m2_camera_guid)
                {
                    valid = false;
                    validation_error = "camera guid mismatch";
                }
                if (valid && test._kind == ETestKind::kM2ViewCaptureGame)
                {
                    _m2_stage = 3u;
                    AutomationRequest request = MakeRequest("render.capture_view_read");
                    request._arguments.emplace("capture_id", AutomationValue(capture_id));
                    request._arguments.emplace("max_bytes", AutomationValue(1));
                    _pending_request = _app.GetAutomationService()->Submit(std::move(request),
                                                                          AutomationPermissionSet::ReadOnly());
                    ++_request_id;
                    return;
                }
                result._status = valid ? "passed" : "failed";
                if (valid)
                {
                    result._actual = std::format("view={} camera='{}' {}x{} frame={} revision={} image={}B",
                        view_kind, camera_name, width, height, frame_index, scene_revision, image_base64.size());
                }
                else
                {
                    result._error_code = "view_capture_invalid";
                    result._error_message = validation_error.empty()
                        ? std::format("view={}, camera='{}', {}x{}, frame={}, revision={}, base64={}",
                            view_kind, camera_name, width, height, frame_index, scene_revision, image_base64.size())
                        : validation_error;
                }
                FinishCurrentTest(std::move(result));
                return;
            }

            if (test._kind == ETestKind::kM4ContentAuthoring || test._kind == ETestKind::kM4Diagnostics ||
                test._kind == ETestKind::kM4Rollback || test._kind == ETestKind::kM4Reload)
            {
                if (!_pending_request.has_value())
                    return;
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;
                const AutomationResult automation_result = _pending_request->get();
                TestResult result;
                result._name = test._name;
                const auto fail = [&](String code, String message)
                {
                    result._status = "failed";
                    result._error_code = std::move(code);
                    result._error_message = std::move(message);
                    FinishCurrentTest(std::move(result));
                };
                const auto submit_status = [&]
                {
                    SubmitAutomation("gameplay.status", AutomationPermissionSet::ReadOnly());
                };
                const auto submit_move = [&]
                {
                    AutomationObject arguments;
                    arguments.emplace("action", AutomationValue("Move"));
                    arguments.emplace("value", AutomationValue(AutomationObject{
                        {"type", AutomationValue("axis1d")}, {"value", AutomationValue(1.0)}}));
                    arguments.emplace("step", AutomationValue(1));
                    arguments.emplace("hold_steps", AutomationValue(60));
                    SubmitAutomation("gameplay.input", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                };
                const auto submit_steps = [&](u32 steps)
                {
                    AutomationObject arguments;
                    arguments.emplace("steps", AutomationValue(steps));
                    SubmitAutomation("gameplay.step", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                };
                const auto submit_snapshot = [&]
                {
                    AutomationObject arguments;
                    arguments.emplace("max_entities", AutomationValue(4));
                    arguments.emplace("entity_guids", AutomationValue(AutomationArray{
                        AutomationValue(_m4_player_guid)}));
                    arguments.emplace("max_events", AutomationValue(16));
                    SubmitAutomation("gameplay.snapshot", AutomationPermissionSet::ReadOnly(), std::move(arguments));
                };
                const auto submit_assert = [&]
                {
                    AutomationArray assertions;
                    AutomationObject position;
                    position.emplace("type", AutomationValue("position_near"));
                    position.emplace("entity_guid", AutomationValue(_m4_player_guid));
                    position.emplace("position", AutomationValue(AutomationArray{
                        AutomationValue(6.0), AutomationValue(0.0), AutomationValue(0.0)}));
                    position.emplace("tolerance", AutomationValue(0.25));
                    assertions.emplace_back(AutomationValue(std::move(position)));
                    AutomationObject steps;
                    steps.emplace("type", AutomationValue("value_within"));
                    steps.emplace("field", AutomationValue("steps_completed"));
                    steps.emplace("value", AutomationValue(60));
                    steps.emplace("tolerance", AutomationValue(0));
                    assertions.emplace_back(AutomationValue(std::move(steps)));
                    AutomationObject arguments;
                    arguments.emplace("assertions", AutomationValue(std::move(assertions)));
                    SubmitAutomation("gameplay.assert", AutomationPermissionSet::ReadOnly(), std::move(arguments));
                };
                const auto submit_stop = [&]
                {
                    AutomationObject arguments;
                    arguments.emplace("cancel", AutomationValue(false));
                    SubmitAutomation("gameplay.stop", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                };
                const auto find_player_x = [&](const AutomationObject &data, f32 &x) -> bool
                {
                    const auto entities_it = data.find("entities");
                    if (entities_it == data.end() || !entities_it->second.IsArray())
                        return false;
                    for (const AutomationValue &entity : entities_it->second.AsArray())
                    {
                        if (!entity.IsObject())
                            continue;
                        const AutomationObject &object = entity.AsObject();
                        const auto guid_it = object.find("entity_guid");
                        if (guid_it == object.end() || guid_it->second.AsString() != _m4_player_guid)
                            continue;
                        const auto position_it = object.find("position");
                        if (position_it == object.end() || !position_it->second.IsArray() ||
                            position_it->second.AsArray().size() != 3u)
                            return false;
                        x = static_cast<f32>(position_it->second.AsArray()[0].AsFloat());
                        return true;
                    }
                    return false;
                };

                if (test._kind == ETestKind::kM4Diagnostics)
                {
                    if (_m4_stage == 1u)
                    {
                        if (automation_result._success || automation_result._error._code != AutomationErrors::kPathNotAllowed)
                        {
                            fail("path_guard_missing", std::format("asset.create engine:// result: code='{}' message='{}'",
                                automation_result._error._code, automation_result._error._message));
                            return;
                        }
                        AutomationObject arguments;
                        arguments.emplace("asset_path", AutomationValue("project://Sprites/M4Missing.alasset"));
                        arguments.emplace("kind", AutomationValue("sprite"));
                        arguments.emplace("texture_path", AutomationValue("project://Textures/DoesNotExist.alasset"));
                        SubmitAutomation("asset.create", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                         std::move(arguments));
                        _m4_stage = 2u;
                        return;
                    }
                    if (_m4_stage == 2u)
                    {
                        if (automation_result._success ||
                            automation_result._error._code != AutomationErrors::kAssetReferenceMissing)
                        {
                            fail("texture_guard_missing", std::format("sprite create result: code='{}' message='{}'",
                                automation_result._error._code, automation_result._error._message));
                            return;
                        }
                        AutomationObject arguments;
                        arguments.emplace("asset_path", AutomationValue("project://Scripts/M4Bad.alasset"));
                        arguments.emplace("kind", AutomationValue("script"));
                        arguments.emplace("source", AutomationValue("function broken("));
                        SubmitAutomation("asset.create", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                         std::move(arguments));
                        _m4_stage = 3u;
                        return;
                    }
                    if (_m4_stage == 3u)
                    {
                        if (automation_result._success ||
                            automation_result._error._code != AutomationErrors::kScriptCompileFailed)
                        {
                            fail("script_validation_missing", std::format("bad script result: code='{}' message='{}'",
                                automation_result._error._code, automation_result._error._message));
                            return;
                        }
                        AutomationObject arguments;
                        arguments.emplace("name", AutomationValue("Diag Player"));
                        SubmitAutomation("scene.create_entity", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                         std::move(arguments));
                        _m4_stage = 4u;
                        return;
                    }
                    if (_m4_stage == 4u)
                    {
                        if (!automation_result._success)
                        {
                            fail(automation_result._error._code, automation_result._error._message);
                            return;
                        }
                        if (!FindEntityGuidByName(BatchScene(), "Diag Player").IsValid())
                        {
                            fail("diag_entity_missing", "diagnostic entity was not created");
                            return;
                        }
                        AutomationObject arguments;
                        arguments.emplace("recipe", AutomationValue(MakeM4Recipe("m4_diag", "Diag Player", false)));
                        SubmitAutomation("game.recipe.apply", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                         std::move(arguments));
                        _m4_stage = 5u;
                        return;
                    }
                    if (_m4_stage == 5u)
                    {
                        if (automation_result._success ||
                            automation_result._error._code != AutomationErrors::kRecipeConflict ||
                            !ErrorDetailsHaveConflictCode(automation_result, "entity_name_conflict"))
                        {
                            fail("recipe_conflict_missing", std::format(
                                "diag apply result: code='{}' message='{}'", automation_result._error._code,
                                automation_result._error._message));
                            return;
                        }
                        result._status = "passed";
                        result._actual = "path guard, texture reference guard, Lua compile guard, name conflict";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    fail("m4_stage_invalid", std::format("diagnostics stage={}", _m4_stage));
                    return;
                }

                if (test._kind == ETestKind::kM4Rollback)
                {
                    if (automation_result._success ||
                        automation_result._error._code != AutomationErrors::kContentWriteFailed)
                    {
                        fail("rollback_not_triggered", std::format("rollback apply result: code='{}' message='{}'",
                            automation_result._error._code, automation_result._error._message));
                        return;
                    }
                    const Path script_asset_path =
                        AssetSystem::GetResSysPath("project://Scripts/M4Rollback.alasset");
                    const Path script_source_path =
                        AssetSystem::GetResSysPath("project://Scripts/M4Rollback.lua");
                    const Path blocked_path =
                        AssetSystem::GetResSysPath("project://Sprites/M4Blocked.alasset");
                    const bool leaked_asset = std::filesystem::exists(script_asset_path) ||
                                              std::filesystem::exists(script_source_path) ||
                                              AssetSystem::Get().Database().Find("project://Scripts/M4Rollback.alasset").has_value();
                    const bool leaked_entity =
                        FindEntityGuidByName(BatchScene(), "Rollback Player").IsValid();
                    const bool blocked_preserved = std::filesystem::is_directory(blocked_path);
                    if (leaked_asset || leaked_entity || !blocked_preserved)
                    {
                        fail("rollback_incomplete", std::format(
                            "asset_leak={} entity_leak={} blocked_preserved={}", leaked_asset, leaked_entity,
                            blocked_preserved));
                        return;
                    }
                    result._status = "passed";
                    result._actual = "partial asset creation rolled back; no scene mutation; failed target preserved";
                    FinishCurrentTest(std::move(result));
                    return;
                }

                if (test._kind == ETestKind::kM4Reload)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    if (_m4_stage == 2u)
                    {
                        submit_move();
                        _m4_stage = 3u;
                        return;
                    }
                    if (_m4_stage == 3u)
                    {
                        submit_steps(60u);
                        _m4_stage = 4u;
                        return;
                    }
                    if (_m4_stage == 4u)
                    {
                        submit_status();
                        _m4_stage = 5u;
                        return;
                    }
                    if (_m4_stage == 5u)
                    {
                        const auto &data = automation_result._data.AsObject();
                        const auto state_it = data.find("state");
                        const auto step_it = data.find("steps_completed");
                        const auto target_it = data.find("target_steps");
                        const String state = state_it != data.end() ? state_it->second.AsString() : String{};
                        const u64 step = step_it != data.end() ? step_it->second.AsUInt() : 0u;
                        const u64 target = target_it != data.end() ? target_it->second.AsUInt() : 0u;
                        if (state == "failed")
                        {
                            fail("gameplay_run_failed", "reloaded gameplay run failed");
                            return;
                        }
                        if (step < target)
                        {
                            submit_status();
                            return;
                        }
                        submit_snapshot();
                        _m4_stage = 6u;
                        return;
                    }
                    if (_m4_stage == 6u)
                    {
                        const auto &data = automation_result._data.AsObject();
                        f32 x = 0.0f;
                        if (!find_player_x(data, x) || x < 5.8f || x > 6.2f)
                        {
                            fail("reloaded_gameplay_position", std::format("x={} expected ~6.0", x));
                            return;
                        }
                        _m4_player_x = x;
                        submit_assert();
                        _m4_stage = 7u;
                        return;
                    }
                    if (_m4_stage == 7u)
                    {
                        const auto &data = automation_result._data.AsObject();
                        const auto passed_it = data.find("passed");
                        if (passed_it == data.end() || !passed_it->second.AsBool())
                        {
                            fail("reloaded_assertion_failed", "position assertion failed after reload");
                            return;
                        }
                        submit_stop();
                        _m4_stage = 8u;
                        return;
                    }
                    if (_m4_stage == 8u)
                    {
                        const auto &data = automation_result._data.AsObject();
                        const auto active_it = data.find("active");
                        const auto play_mode_it = data.find("play_mode");
                        if ((active_it != data.end() && active_it->second.AsBool()) ||
                            (play_mode_it != data.end() && play_mode_it->second.AsBool()))
                        {
                            fail("gameplay_stop_not_clean", "reloaded run did not restore play mode");
                            return;
                        }
                        result._status = "passed";
                        result._actual = std::format(
                            "reloaded scene refs resolved (script={}, sprite={}), lua x={}", _m4_script_guid,
                            _m4_sprite_guid, _m4_player_x);
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    fail("m4_stage_invalid", std::format("reload stage={}", _m4_stage));
                    return;
                }

                if (_m4_stage == 1u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    const auto &data = automation_result._data.AsObject();
                    const auto valid_it = data.find("valid");
                    if (valid_it == data.end() || !valid_it->second.AsBool())
                    {
                        const auto conflicts_it = data.find("conflicts");
                        fail("recipe_preview_invalid", "recipe preview reported conflicts: " +
                            (conflicts_it != data.end() ? conflicts_it->second.Dump() : String{"<missing>"}));
                        return;
                    }
                    AutomationObject arguments;
                    arguments.emplace("recipe", AutomationValue(MakeM4Recipe("m4_fixture", "M4 Player", false)));
                    SubmitAutomation("game.recipe.apply", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                    _m4_stage = 2u;
                    return;
                }
                if (_m4_stage == 2u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    const auto &data = automation_result._data.AsObject();
                    String player_guid;
                    String player_action;
                    String ground_guid;
                    String ground_action;
                    String camera_guid;
                    String camera_action;
                    String script_guid;
                    String script_action;
                    String sprite_guid;
                    String sprite_action;
                    if (!ReadRecipeEntityResult(data, "player", player_guid, player_action) ||
                        !ReadRecipeEntityResult(data, "ground", ground_guid, ground_action) ||
                        !ReadRecipeEntityResult(data, "main_camera", camera_guid, camera_action) ||
                        !ReadRecipeAssetResult(data, "player_controller", script_guid, script_action) ||
                        !ReadRecipeAssetResult(data, "player_sprite", sprite_guid, sprite_action))
                    {
                        fail("recipe_result_missing", "recipe result did not map all entities/assets");
                        return;
                    }
                    if (player_guid.empty() || ground_guid.empty() || camera_guid.empty() ||
                        script_guid.empty() || sprite_guid.empty() || player_action != "created" ||
                        script_action != "create" || sprite_action != "create")
                    {
                        fail("recipe_result_invalid", std::format(
                            "player={}/{} script={}/{} sprite={}/{}", player_guid, player_action, script_guid,
                            script_action, sprite_guid, sprite_action));
                        return;
                    }
                    if (CountSceneEntities(BatchScene()) != _m4_entity_count + 3u)
                    {
                        fail("recipe_entity_count", std::format("entities={} expected={}",
                            CountSceneEntities(BatchScene()), _m4_entity_count + 3u));
                        return;
                    }
                    _m4_player_guid = player_guid;
                    _m4_camera_guid = camera_guid;
                    _m4_script_guid = script_guid;
                    _m4_sprite_guid = sprite_guid;
                    SubmitAutomation("scene.save", AutomationPermissionSet::All());
                    _m4_stage = 3u;
                    return;
                }
                if (_m4_stage == 3u)
                {
                    if (!automation_result._success)
                    {
                        fail("scene_save_failed", automation_result._error._message);
                        return;
                    }
                    AutomationObject arguments;
                    arguments.emplace("recipe", AutomationValue(MakeM4Recipe("m4_fixture", "M4 Player", false)));
                    SubmitAutomation("game.recipe.apply", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                    _m4_stage = 4u;
                    return;
                }
                if (_m4_stage == 4u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    const auto &data = automation_result._data.AsObject();
                    String player_guid;
                    String player_action;
                    String script_guid;
                    String script_action;
                    String sprite_guid;
                    String sprite_action;
                    if (!ReadRecipeEntityResult(data, "player", player_guid, player_action) ||
                        !ReadRecipeAssetResult(data, "player_controller", script_guid, script_action) ||
                        !ReadRecipeAssetResult(data, "player_sprite", sprite_guid, sprite_action))
                    {
                        fail("recipe_rerun_result_missing", "second apply did not return mapped ids");
                        return;
                    }
                    if (player_action != "updated" || script_action != "reused" || sprite_action != "reused")
                    {
                        fail("recipe_rerun_not_idempotent", std::format(
                            "player={} script={} sprite={}", player_action, script_action, sprite_action));
                        return;
                    }
                    if (player_guid != _m4_player_guid || script_guid != _m4_script_guid ||
                        sprite_guid != _m4_sprite_guid)
                    {
                        fail("recipe_rerun_guid_changed", "re-applying the recipe changed stable guids");
                        return;
                    }
                    if (CountSceneEntities(BatchScene()) != _m4_entity_count + 3u)
                    {
                        fail("recipe_duplicate_entities", std::format("entities={} expected={}",
                            CountSceneEntities(BatchScene()), _m4_entity_count + 3u));
                        return;
                    }
                    AutomationObject prefab_arguments;
                    prefab_arguments.emplace("asset_path", AutomationValue("project://Prefabs/M4Player.alasset"));
                    prefab_arguments.emplace("kind", AutomationValue("prefab"));
                    prefab_arguments.emplace("entity_guid", AutomationValue(_m4_player_guid));
                    SubmitAutomation("asset.create", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(prefab_arguments));
                    _m4_stage = 41u;
                    return;
                }
                if (_m4_stage == 41u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    const auto &data = automation_result._data.AsObject();
                    const auto guid_it = data.find("asset_guid");
                    const auto type_it = data.find("type");
                    const String type = type_it != data.end() ? type_it->second.AsString() : String{};
                    if (guid_it == data.end() || guid_it->second.AsString().empty() ||
                        type.find("PrefabAssetDocument") == String::npos)
                    {
                        fail("prefab_create_invalid", std::format("prefab type='{}'", type));
                        return;
                    }
                    AutomationObject arguments;
                    arguments.emplace("recipe", AutomationValue(MakeM4Recipe("m4_fixture", "M4 Player", true)));
                    SubmitAutomation("game.recipe.preview", AutomationPermissionSet::ReadOnly(), std::move(arguments));
                    _m4_stage = 5u;
                    return;
                }
                if (_m4_stage == 5u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    const auto &data = automation_result._data.AsObject();
                    const auto valid_it = data.find("valid");
                    if (valid_it == data.end() || valid_it->second.AsBool() ||
                        !RecipeHasConflictCode(data, "script_content_conflict"))
                    {
                        fail("recipe_script_conflict_missing", "altered script preview did not report a conflict");
                        return;
                    }
                    _m4_run_id = std::format("m4-content-{}", _request_id);
                    AutomationObject arguments;
                    arguments.emplace("seed", AutomationValue(1234));
                    arguments.emplace("fixed_delta_time", AutomationValue(1.0 / 60.0));
                    arguments.emplace("max_steps", AutomationValue(6000));
                    arguments.emplace("run_id", AutomationValue(_m4_run_id));
                    arguments.emplace("input_actions", AutomationValue(AutomationArray{
                        AutomationValue(AutomationObject{{"name", AutomationValue("Move")}, {"type", AutomationValue("axis1d")}}),
                        AutomationValue(AutomationObject{{"name", AutomationValue("Jump")}, {"type", AutomationValue("button")}})}));
                    SubmitAutomation("gameplay.start", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                    _m4_stage = 6u;
                    return;
                }
                if (_m4_stage == 6u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    submit_move();
                    _m4_stage = 7u;
                    return;
                }
                if (_m4_stage == 7u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    submit_steps(60u);
                    _m4_stage = 8u;
                    return;
                }
                if (_m4_stage == 8u)
                {
                    if (!automation_result._success)
                    {
                        fail(automation_result._error._code, automation_result._error._message);
                        return;
                    }
                    submit_status();
                    _m4_stage = 9u;
                    return;
                }
                if (_m4_stage == 9u)
                {
                    const auto &data = automation_result._data.AsObject();
                    const auto state_it = data.find("state");
                    const auto step_it = data.find("steps_completed");
                    const auto target_it = data.find("target_steps");
                    const String state = state_it != data.end() ? state_it->second.AsString() : String{};
                    const u64 step = step_it != data.end() ? step_it->second.AsUInt() : 0u;
                    const u64 target = target_it != data.end() ? target_it->second.AsUInt() : 0u;
                    if (state == "failed")
                    {
                        fail("gameplay_run_failed", "scripted gameplay run failed");
                        return;
                    }
                    if (step < target)
                    {
                        submit_status();
                        return;
                    }
                    submit_snapshot();
                    _m4_stage = 10u;
                    return;
                }
                if (_m4_stage == 10u)
                {
                    const auto &data = automation_result._data.AsObject();
                    f32 x = 0.0f;
                    if (!find_player_x(data, x) || x < 5.8f || x > 6.2f)
                    {
                        fail("scripted_gameplay_position", std::format("x={} expected ~6.0", x));
                        return;
                    }
                    _m4_player_x = x;
                    const auto hash_it = data.find("state_hash");
                    _m4_snapshot_hash = hash_it != data.end() ? hash_it->second.AsUInt() : 0u;
                    submit_assert();
                    _m4_stage = 11u;
                    return;
                }
                if (_m4_stage == 11u)
                {
                    const auto &data = automation_result._data.AsObject();
                    const auto passed_it = data.find("passed");
                    if (passed_it == data.end() || !passed_it->second.AsBool())
                    {
                        fail("scripted_assertion_failed", "generated content position assertion failed");
                        return;
                    }
                    submit_stop();
                    _m4_stage = 12u;
                    return;
                }
                if (_m4_stage == 12u)
                {
                    const auto &data = automation_result._data.AsObject();
                    const auto active_it = data.find("active");
                    const auto play_mode_it = data.find("play_mode");
                    if ((active_it != data.end() && active_it->second.AsBool()) ||
                        (play_mode_it != data.end() && play_mode_it->second.AsBool()))
                    {
                        fail("gameplay_stop_not_clean", "generated-content run did not restore play mode");
                        return;
                    }
                    result._status = "passed";
                    result._actual = std::format(
                        "asset+3 entities created, idempotent rerun, scene saved, lua x={}, hash={}",
                        _m4_player_x, _m4_snapshot_hash);
                    FinishCurrentTest(std::move(result));
                    return;
                }
                fail("m4_stage_invalid", std::format("content stage={}", _m4_stage));
                return;
            }

            if (test._kind == ETestKind::kM3GameplayDeterminism || test._kind == ETestKind::kM3GameplayControl ||
                test._kind == ETestKind::kM3GameplayAssertions || test._kind == ETestKind::kM3GameplayCancel ||
                test._kind == ETestKind::kM3GameplayLongRun)
            {
                if (!_pending_request.has_value())
                    return;
                if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                    return;
                const AutomationResult automation_result = _pending_request->get();
                TestResult result;
                result._name = test._name;
                const auto fail = [&](String code, String message)
                {
                    result._status = "failed";
                    result._error_code = std::move(code);
                    result._error_message = std::move(message);
                    FinishCurrentTest(std::move(result));
                };
                const auto submit_status = [&]
                {
                    SubmitAutomation("gameplay.status", AutomationPermissionSet::ReadOnly());
                };
                const auto submit_move = [&]
                {
                    AutomationObject arguments;
                    arguments.emplace("action", AutomationValue("HarnessMove"));
                    AutomationObject value;
                    value.emplace("type", AutomationValue("axis1d"));
                    value.emplace("value", AutomationValue(1.0));
                    arguments.emplace("value", AutomationValue(std::move(value)));
                    arguments.emplace("step", AutomationValue(1));
                    arguments.emplace("hold_steps", AutomationValue(600));
                    SubmitAutomation("gameplay.input", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                };
                const auto submit_steps = [&](u32 steps)
                {
                    AutomationObject arguments;
                    arguments.emplace("steps", AutomationValue(steps));
                    SubmitAutomation("gameplay.step", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                };
                const auto submit_snapshot = [&]
                {
                    AutomationObject arguments;
                    arguments.emplace("max_entities", AutomationValue(1));
                    AutomationArray guids{AutomationValue(_m3_probe_guid)};
                    arguments.emplace("entity_guids", AutomationValue(std::move(guids)));
                    arguments.emplace("max_events", AutomationValue(32));
                    SubmitAutomation("gameplay.snapshot", AutomationPermissionSet::ReadOnly(), std::move(arguments));
                };
                const auto submit_stop = [&](bool cancel)
                {
                    AutomationObject arguments;
                    arguments.emplace("cancel", AutomationValue(cancel));
                    SubmitAutomation("gameplay.stop", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                };
                const auto start_next_run = [&]()
                {
                    _m3_stage = 1u;
                    _m3_run_id = std::format("m3-{}-{}", test._name, _m3_run_index);
                    AutomationObject arguments;
                    arguments.emplace("seed", AutomationValue(1234));
                    arguments.emplace("fixed_delta_time", AutomationValue(1.0 / 60.0));
                    arguments.emplace("max_steps", AutomationValue(6000));
                    arguments.emplace("run_id", AutomationValue(_m3_run_id));
                    SubmitAutomation("gameplay.start", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                     std::move(arguments));
                };
                const auto read_probe_from_snapshot = [&](u64 &hash, f64 &x) -> bool
                {
                    if (!automation_result._success)
                        return false;
                    const auto &data = automation_result._data.AsObject();
                    const auto hash_it = data.find("state_hash");
                    hash = hash_it != data.end() ? hash_it->second.AsUInt() : 0u;
                    const auto entities_it = data.find("entities");
                    if (entities_it == data.end() || !entities_it->second.IsArray())
                        return false;
                    for (const AutomationValue &entity : entities_it->second.AsArray())
                    {
                        if (!entity.IsObject())
                            continue;
                        const auto &object = entity.AsObject();
                        const auto guid_it = object.find("entity_guid");
                        if (guid_it == object.end() || guid_it->second.AsString() != _m3_probe_guid)
                            continue;
                        const auto position_it = object.find("position");
                        if (position_it == object.end() || !position_it->second.IsArray() ||
                            position_it->second.AsArray().size() != 3u)
                            return false;
                        x = position_it->second.AsArray()[0].AsFloat();
                        return true;
                    }
                    return false;
                };

                if (!automation_result._success)
                {
                    fail(automation_result._error._code, automation_result._error._message);
                    return;
                }
                if (_m3_stage == 1u)
                {
                    submit_move();
                    _m3_stage = 2u;
                    return;
                }
                if (_m3_stage == 2u)
                {
                    if (test._kind == ETestKind::kM3GameplayAssertions)
                    {
                        AutomationObject arguments;
                        arguments.emplace("action", AutomationValue("HarnessJump"));
                        AutomationObject value;
                        value.emplace("type", AutomationValue("button"));
                        value.emplace("value", AutomationValue(true));
                        arguments.emplace("value", AutomationValue(std::move(value)));
                        arguments.emplace("step", AutomationValue(1));
                        arguments.emplace("hold_steps", AutomationValue(1));
                        SubmitAutomation("gameplay.input", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite),
                                         std::move(arguments));
                        _m3_stage = 7u;
                        return;
                    }
                    submit_steps(test._kind == ETestKind::kM3GameplayControl ? 60u :
                        (test._kind == ETestKind::kM3GameplayLongRun ? 600u : 60u));
                    _m3_stage = 3u;
                    return;
                }
                if (_m3_stage == 7u)
                {
                    submit_steps(60u);
                    _m3_stage = 3u;
                    return;
                }
                if (_m3_stage == 3u)
                {
                    if (test._kind == ETestKind::kM3GameplayCancel)
                    {
                        submit_stop(true);
                        _m3_stage = 8u;
                        return;
                    }
                    submit_status();
                    _m3_stage = 4u;
                    return;
                }
                if (_m3_stage == 4u)
                {
                    const auto &data = automation_result._data.AsObject();
                    const auto state_it = data.find("state");
                    const auto step_it = data.find("steps_completed");
                    const auto target_it = data.find("target_steps");
                    const String state = state_it != data.end() ? state_it->second.AsString() : String{};
                    const u64 step = step_it != data.end() ? step_it->second.AsUInt() : 0u;
                    const u64 target = target_it != data.end() ? target_it->second.AsUInt() : 0u;
                    if (state == "failed")
                    {
                        fail("gameplay_run_failed", "run failed while polling status");
                        return;
                    }
                    if (test._kind == ETestKind::kM3GameplayControl && _m3_run_index == 0u && step >= 60u && target >= 60u)
                    {
                        SubmitAutomation("gameplay.pause", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                        _m3_stage = 9u;
                        return;
                    }
                    if (step < target)
                    {
                        submit_status();
                        return;
                    }
                    submit_snapshot();
                    _m3_stage = 5u;
                    return;
                }
                if (_m3_stage == 5u)
                {
                    u64 hash = 0u;
                    f64 x = 0.0;
                    if (!read_probe_from_snapshot(hash, x))
                    {
                        fail("gameplay_snapshot_invalid", "snapshot did not contain the gameplay probe");
                        return;
                    }
                    _m3_hashes.emplace_back(hash);
                    _m3_positions.emplace_back(static_cast<f32>(x));
                    if (test._kind == ETestKind::kM3GameplayAssertions)
                    {
                        AutomationArray assertions;
                        AutomationObject exists;
                        exists.emplace("type", AutomationValue("entity_exists"));
                        exists.emplace("entity_guid", AutomationValue(_m3_probe_guid));
                        assertions.emplace_back(AutomationValue(std::move(exists)));
                        AutomationObject position;
                        position.emplace("type", AutomationValue("position_near"));
                        position.emplace("entity_guid", AutomationValue(_m3_probe_guid));
                        position.emplace("position", AutomationValue(AutomationArray{AutomationValue(6.0), AutomationValue(0.0), AutomationValue(0.0)}));
                        position.emplace("tolerance", AutomationValue(0.25));
                        assertions.emplace_back(AutomationValue(std::move(position)));
                        AutomationObject steps;
                        steps.emplace("type", AutomationValue("value_within"));
                        steps.emplace("field", AutomationValue("steps_completed"));
                        steps.emplace("value", AutomationValue(60));
                        steps.emplace("tolerance", AutomationValue(0));
                        assertions.emplace_back(AutomationValue(std::move(steps)));
                        AutomationObject event;
                        event.emplace("type", AutomationValue("event_occurred"));
                        event.emplace("event_type", AutomationValue("jump"));
                        assertions.emplace_back(AutomationValue(std::move(event)));
                        AutomationObject score;
                        score.emplace("type", AutomationValue("event_occurred"));
                        score.emplace("event_type", AutomationValue("score"));
                        assertions.emplace_back(AutomationValue(std::move(score)));
                        AutomationObject arguments;
                        arguments.emplace("assertions", AutomationValue(std::move(assertions)));
                        SubmitAutomation("gameplay.assert", AutomationPermissionSet::ReadOnly(), std::move(arguments));
                        _m3_stage = 6u;
                        return;
                    }
                    submit_stop(false);
                    _m3_stage = 6u;
                    return;
                }
                if (_m3_stage == 6u)
                {
                    if (test._kind == ETestKind::kM3GameplayAssertions)
                    {
                        const auto &data = automation_result._data.AsObject();
                        const auto passed_it = data.find("passed");
                        if (passed_it == data.end() || !passed_it->second.AsBool())
                        {
                            const auto failures_it = data.find("failures");
                            fail("gameplay_assertion_failed", failures_it != data.end()
                                ? failures_it->second.Dump() : "assertion failures");
                            return;
                        }
                        submit_stop(false);
                        _m3_stage = 8u;
                        return;
                    }
                    const auto &status_data = automation_result._data.AsObject();
                    const auto active_it = status_data.find("active");
                    const auto play_mode_it = status_data.find("play_mode");
                    if ((active_it != status_data.end() && active_it->second.AsBool()) ||
                        (play_mode_it != status_data.end() && play_mode_it->second.AsBool()))
                    {
                        fail("gameplay_stop_not_clean", "run is still active or play mode is still on");
                        return;
                    }
                    if (BatchScene() == nullptr || BatchScene()->EditRevision() != _m3_source_revision)
                    {
                        fail("gameplay_scene_not_restored", "source scene edit revision changed after stop");
                        return;
                    }
                    if (test._kind == ETestKind::kM3GameplayDeterminism)
                    {
                        if (_m3_run_index + 1u < 3u)
                        {
                            ++_m3_run_index;
                            start_next_run();
                            return;
                        }
                        if (_m3_hashes.size() != 3u || _m3_positions.size() != 3u)
                        {
                            fail("gameplay_determinism_missing", "repeat runs did not produce three snapshots");
                            return;
                        }
                        for (size_t index = 1u; index < _m3_hashes.size(); ++index)
                        {
                            if (_m3_hashes[index] != _m3_hashes[0] ||
                                std::abs(_m3_positions[index] - _m3_positions[0]) > 0.01f)
                            {
                                fail("gameplay_nondeterministic", std::format(
                                    "hash[0]={} hash[{}]={}, x[0]={}, x[{}]={}",
                                    _m3_hashes[0], index, _m3_hashes[index], _m3_positions[0], index,
                                    _m3_positions[index]));
                                return;
                            }
                        }
                        result._status = "passed";
                        result._actual = std::format("3 runs hash={} x={}", _m3_hashes[0], _m3_positions[0]);
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    if (test._kind == ETestKind::kM3GameplayControl)
                    {
                        if (_m3_positions.size() != 1u || std::abs(_m3_positions[0] - 12.0f) > 0.5f)
                        {
                            fail("gameplay_position_mismatch", std::format("x={} expected 12.0", _m3_positions.empty() ? 0.0f : _m3_positions[0]));
                            return;
                        }
                        result._status = "passed";
                        result._actual = "pause/resume 120 steps, x=12.0, scene restored";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    if (test._kind == ETestKind::kM3GameplayLongRun)
                    {
                        if (_m3_positions.size() != 1u || std::abs(_m3_positions[0] - 60.0f) > 0.5f)
                        {
                            fail("gameplay_long_run_position", std::format("x={} expected 60.0",
                                _m3_positions.empty() ? 0.0f : _m3_positions[0]));
                            return;
                        }
                        result._status = "passed";
                        result._actual = "600 fixed steps, x=60.0, scene restored";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                }
                if (_m3_stage == 8u)
                {
                    const auto &status_data = automation_result._data.AsObject();
                    const auto active_it = status_data.find("active");
                    const auto play_mode_it = status_data.find("play_mode");
                    if ((active_it != status_data.end() && active_it->second.AsBool()) ||
                        (play_mode_it != status_data.end() && play_mode_it->second.AsBool()))
                    {
                        fail("gameplay_stop_not_clean", "run is still active or play mode is still on");
                        return;
                    }
                    if (BatchScene() == nullptr || BatchScene()->EditRevision() != _m3_source_revision)
                    {
                        fail("gameplay_scene_not_restored", "source scene edit revision changed after stop");
                        return;
                    }
                    if (test._kind == ETestKind::kM3GameplayCancel)
                    {
                        const auto &data = automation_result._data.AsObject();
                        const auto state_it = data.find("state");
                        const String state = state_it != data.end() ? state_it->second.AsString() : String{};
                        if (state != "cancelled")
                        {
                            fail("gameplay_cancel_failed", "state=" + state);
                            return;
                        }
                        result._status = "passed";
                        result._actual = "cancelled before steps completed; scene restored";
                        FinishCurrentTest(std::move(result));
                        return;
                    }
                    result._status = "passed";
                    result._actual = "run stopped; scene restored";
                    FinishCurrentTest(std::move(result));
                    return;
                }
                if (_m3_stage == 9u)
                {
                    submit_status();
                    _m3_stage = 10u;
                    return;
                }
                if (_m3_stage == 10u)
                {
                    const auto &data = automation_result._data.AsObject();
                    const auto state_it = data.find("state");
                    const auto step_it = data.find("steps_completed");
                    const String state = state_it != data.end() ? state_it->second.AsString() : String{};
                    const u64 step = step_it != data.end() ? step_it->second.AsUInt() : 0u;
                    if (state != "paused")
                    {
                        fail("gameplay_pause_failed", "state=" + state);
                        return;
                    }
                    _m3_paused_step = step;
                    SubmitAutomation("gameplay.resume", AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
                    _m3_stage = 11u;
                    return;
                }
                if (_m3_stage == 11u)
                {
                    submit_steps(60u);
                    _m3_stage = 12u;
                    return;
                }
                if (_m3_stage == 12u)
                {
                    submit_status();
                    _m3_stage = 13u;
                    return;
                }
                if (_m3_stage == 13u)
                {
                    const auto &data = automation_result._data.AsObject();
                    const auto step_it = data.find("steps_completed");
                    const auto target_it = data.find("target_steps");
                    const u64 step = step_it != data.end() ? step_it->second.AsUInt() : 0u;
                    const u64 target = target_it != data.end() ? target_it->second.AsUInt() : 0u;
                    if (step < target)
                    {
                        submit_status();
                        return;
                    }
                    submit_snapshot();
                    _m3_stage = 5u;
                    return;
                }
                fail("gameplay_stage_invalid", std::format("stage={}", _m3_stage));
                return;
            }

            if (!_pending_request.has_value())
                return;
            if (_pending_request->wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                return;

            const AutomationResult automation_result = _pending_request->get();
            TestResult result;
            result._name = test._name;
            if (!automation_result._success)
            {
                result._status = "error";
                result._error_code = automation_result._error._code;
                result._error_message = automation_result._error._message;
                FinishCurrentTest(std::move(result));
                return;
            }
            if (test._kind == ETestKind::kPing)
            {
                const auto &data = automation_result._data.AsObject();
                const auto pong = data.find("pong");
                if (pong == data.end() || !pong->second.AsBool())
                {
                    result._status = "failed";
                    result._error_code = "assertion_failed";
                    result._error_message = "automation.ping did not return pong=true";
                }
                else
                    result._status = "passed";
            }
            else
            {
                const auto &data = automation_result._data.AsObject();
                const auto methods = data.find("methods");
                if (methods == data.end() || !methods->second.IsArray() || methods->second.AsArray().empty())
                {
                    result._status = "failed";
                    result._error_code = "assertion_failed";
                    result._error_message = "automation.list_methods returned no methods";
                }
                else
                    result._status = "passed";
            }
            FinishCurrentTest(std::move(result));
        }

        bool AutomationBatchRunner::WriteAuxiliaryFiles(const std::filesystem::path &run_directory)
        {
            std::ofstream events(run_directory / "events.jsonl", std::ios::out | std::ios::trunc);
            std::ofstream log(run_directory / "engine.log", std::ios::out | std::ios::trunc);
            if (!events || !log)
                return false;
            if (!_m6_reports.empty())
            {
                std::ofstream m6(run_directory / "m6-report.json", std::ios::out | std::ios::trunc);
                if (!m6)
                    return false;
                AutomationArray reports;
                for (const AutomationValue &entry : _m6_reports)
                    reports.emplace_back(entry);
                m6 << AutomationJson::Write(AutomationValue(std::move(reports)));
                m6.flush();
                if (!m6.good())
                    return false;
            }
            events << "{\"run_id\":\"" << EscapeLine(ToChar(_options._run_id)) << "\",\"event\":\"completed\"}\n";
            for (const TestResult &result : _results)
            {
                events << "{\"run_id\":\"" << EscapeLine(ToChar(_options._run_id))
                       << "\",\"event\":\"test_completed\",\"test\":\""
                       << EscapeLine(result._name) << "\",\"status\":\""
                       << EscapeLine(result._status) << "\"}\n";
                log << result._name << ": " << result._status << "\n";
            }
            log << "batch run " << ToChar(_options._run_id) << " completed with " << _results.size() << " test result(s)\n";
            events.flush();
            log.flush();
            return events.good() && log.good();
        }

        bool AutomationBatchRunner::WriteReport(const String &status, const String &error_code, const String &error_message)
        {
            const std::filesystem::path report_path(_options._report_path);
            std::error_code filesystem_error;
            std::filesystem::create_directories(report_path.parent_path(), filesystem_error);
            if (filesystem_error)
                return false;

            u32 passed = 0u;
            u32 failed = 0u;
            u32 skipped = 0u;
            u32 errors = 0u;
            u32 timeouts = 0u;
            AutomationArray tests;
            for (const TestDesc &test : BuildTests())
            {
                if (!_options._list_tests && !Matches(test._name, _options._test_filter))
                    continue;
                AutomationObject entry;
                entry.emplace("name", AutomationValue(test._name));
                entry.emplace("category", AutomationValue(test._category));
                entry.emplace("required_graphics", AutomationValue(test._required_graphics));
                if (_options._list_tests)
                {
                    entry.emplace("status", AutomationValue("listed"));
                    tests.emplace_back(AutomationValue(std::move(entry)));
                    continue;
                }
                const auto result = std::find_if(_results.begin(), _results.end(), [&](const TestResult &item)
                {
                    return item._name == test._name;
                });
                if (result == _results.end())
                    continue;
                entry.emplace("status", AutomationValue(result->_status));
                entry.emplace("duration_ms", AutomationValue(result->_duration_ms));
                if (result->_name == "Rendering.ShaderUpdateQueuePreviewCapture" && !result->_actual.empty())
                    entry.emplace("actual", AutomationValue(result->_actual));
                if (!result->_error_code.empty())
                    entry.emplace("error", MakeErrorValue(*result));
                tests.emplace_back(AutomationValue(std::move(entry)));
                if (result->_status == "passed") ++passed;
                else if (result->_status == "failed") ++failed;
                else if (result->_status == "skipped") ++skipped;
                else if (result->_status == "timeout") ++timeouts;
                else ++errors;
            }

            AutomationObject summary;
            summary.emplace("passed", AutomationValue(passed));
            summary.emplace("failed", AutomationValue(failed));
            summary.emplace("skipped", AutomationValue(skipped));
            summary.emplace("error", AutomationValue(errors));
            summary.emplace("timeout", AutomationValue(timeouts));
            AutomationObject report;
            report.emplace("schema_version", AutomationValue(1));
            report.emplace("run_id", AutomationValue(ToChar(_options._run_id)));
            report.emplace("requested_tests", AutomationValue(_options._list_tests ? "list" : _options._test_filter));
            report.emplace("graphics_mode", AutomationValue(_options._graphics_mode));
            AutomationObject capabilities;
            capabilities.emplace("window_bound", AutomationValue(_app.GetWindowPtr() != nullptr));
            capabilities.emplace("gpu_device_count", AutomationValue(Render::g_pGfxContext != nullptr ? 1 : 0));
            capabilities.emplace("swapchain_count", AutomationValue(Render::g_pGfxContext != nullptr ?
                Render::g_pGfxContext->GetSwapchainCount() : 0));
            capabilities.emplace("present_count", AutomationValue(Render::g_pGfxContext != nullptr ?
                Render::g_pGfxContext->GetPresentCount() : 0));
            capabilities.emplace("frame_count", AutomationValue(_app.GetFrameCount()));
            if (Render::g_pGfxContext != nullptr)
            {
                capabilities.emplace("gpu_frame_count", AutomationValue(Render::g_pGfxContext->GetFrameCount()));
            }
            else
                capabilities.emplace("gpu_frame_count", AutomationValue(0));
            report.emplace("capabilities", AutomationValue(std::move(capabilities)));
            report.emplace("status", AutomationValue(status));
            report.emplace("duration_ms", AutomationValue(ElapsedMilliseconds(_run_started)));
            report.emplace("summary", AutomationValue(std::move(summary)));
            report.emplace("tests", AutomationValue(std::move(tests)));
            if (!error_code.empty())
            {
                AutomationObject error;
                error.emplace("code", AutomationValue(error_code));
                error.emplace("message", AutomationValue(error_message));
                report.emplace("error", AutomationValue(std::move(error)));
            }
            AutomationArray artifacts;
            artifacts.emplace_back(AutomationValue("events.jsonl"));
            artifacts.emplace_back(AutomationValue("engine.log"));
            if (!_m6_reports.empty())
                artifacts.emplace_back(AutomationValue("m6-report.json"));
            report.emplace("artifacts", AutomationValue(std::move(artifacts)));
            if (!_m6_reports.empty())
            {
                AutomationArray m6;
                for (const AutomationValue &entry : _m6_reports)
                    m6.emplace_back(entry);
                report.emplace("m6", AutomationValue(std::move(m6)));
            }

            const std::filesystem::path temp_path = report_path.wstring() + L".tmp";
            std::ofstream output(temp_path, std::ios::out | std::ios::trunc);
            if (!output)
                return false;
            output << AutomationJson::Write(AutomationValue(std::move(report)));
            output.flush();
            output.close();
            if (!output.good())
                return false;
            std::filesystem::remove(report_path, filesystem_error);
            filesystem_error.clear();
            std::filesystem::rename(temp_path, report_path, filesystem_error);
            if (filesystem_error)
                return false;
            return WriteAuxiliaryFiles(report_path.parent_path());
        }

        void AutomationBatchRunner::Complete(String status, String error_code, String error_message)
        {
            if (_is_finished)
                return;
            if (status == "passed")
                _exit_code = 0;
            else if (status == "failed" || status == "timeout")
                _exit_code = 1;
            else
                _exit_code = 2;
            if (!WriteReport(status, error_code, error_message))
                _exit_code = 3;
            _is_finished = true;
            LOG_INFO("[Batch] completed status={} exit_code={} tests={}", status, _exit_code, _results.size());
            if (_app.GetWindowPtr() != nullptr)
                _app.GetWindow().RequestClose();
            else
                _app.RequestExit();
        }
    }// namespace Editor
}// namespace Ailu
