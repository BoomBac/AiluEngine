#include "Framework/Common/Log.h"
#include <optional>
#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "Widgets/AssetBrowserOperations.h"
#include "Assets/AssetEditor.h"
#include "Terrain/TerrainAsset.h"
#include "Inspector/ComponentEditorHelpers.h"

#include "Assets/AssetDatabase.h"
#include "Widgets/AssetBrowserContent.h"

#include "Assets/PrefabAsset.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAuthoring.h"
#include "Assets/VfxAuthoring.h"
#include "Vfx/VfxAsset.h"
#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"
#include "Common/EditorPopup.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/FileWatcher.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Graph/GraphAsset.h"
#include "Graph/GraphDocument.h"
#include "Input/InputActionAsset.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Scene/PrefabSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Assets/Documents/SceneDocuments.h"
#include "UI/Basic.h"
#include "UI/Container.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            bool HasInvalidFileNameChars(const String &value)
            {
                static const String kInvalidChars = "\\/:*?\"<>|";
                return value.find_first_of(kInvalidChars) != String::npos;
            }

            bool RewriteAssetHeaderName(const Path &sys_path, const String &new_name)
            {
                String content;
                if (!FileManager::ReadFile(sys_path, content))
                    return false;

                auto lines = StringUtils::Split(content, "\n");
                const String key = "\"_asset_name\"";
                const String value = new_name;
                bool replaced = false;
                for (auto &line: lines)
                {
                    const size_t key_pos = line.find(key);
                    if (key_pos == String::npos)
                        continue;
                    const size_t colon_pos = line.find(':', key_pos + key.size());
                    const size_t value_begin =
                            colon_pos == String::npos ? String::npos : line.find('"', colon_pos + 1u);
                    const size_t value_end =
                            value_begin == String::npos ? String::npos : line.find('"', value_begin + 1u);
                    if (value_end == String::npos)
                        continue;
                    line.replace(value_begin + 1u, value_end - value_begin - 1u, value);
                    replaced = true;
                    break;
                }
                if (!replaced)
                    return false;

                std::stringstream buffer;
                for (size_t i = 0; i < lines.size(); ++i)
                {
                    if (!lines[i].empty() && lines[i].back() == '\r')
                        lines[i].pop_back();
                    buffer << lines[i];
                    if (i + 1u < lines.size())
                        buffer << '\n';
                }
                return FileManager::WriteFile(sys_path, false, buffer.str());
            }

            bool RewriteAssetHeaderGuid(const Path &sys_path, const Guid &guid)
            {
                String content;
                if (!FileManager::ReadFile(sys_path, content))
                    return false;

                auto lines = StringUtils::Split(content, "\n");
                const String key = "\"_guid\"";
                const String value = guid.ToString();
                bool replaced = false;
                for (auto &line: lines)
                {
                    const size_t key_pos = line.find(key);
                    if (key_pos == String::npos)
                        continue;
                    const size_t colon_pos = line.find(':', key_pos + key.size());
                    const size_t value_begin =
                            colon_pos == String::npos ? String::npos : line.find('"', colon_pos + 1u);
                    const size_t value_end =
                            value_begin == String::npos ? String::npos : line.find('"', value_begin + 1u);
                    if (value_end == String::npos)
                        continue;
                    line.replace(value_begin + 1u, value_end - value_begin - 1u, value);
                    replaced = true;
                    break;
                }
                if (!replaced)
                    return false;

                std::stringstream buffer;
                for (size_t i = 0; i < lines.size(); ++i)
                {
                    if (!lines[i].empty() && lines[i].back() == '\r')
                        lines[i].pop_back();
                    buffer << lines[i];
                    if (i + 1u < lines.size())
                        buffer << '\n';
                }
                return FileManager::WriteFile(sys_path, false, buffer.str());
            }

            fs::path MakeUniqueTransferPath(const fs::path &directory, const fs::path &source_path)
            {
                AssetBrowserContent content;
                const String asset_directory = content.GetAssetDirectory(directory);
                const String stem = PathUtils::ToUtf8(source_path.stem());
                const String extension = PathUtils::ToUtf8(source_path.extension());
                auto is_available = [&](const String &name)
                {
                    const fs::path candidate = directory / PathUtils::FromUtf8(name + extension);
                    const String logical_path =
                            AppendChildAssetPath(asset_directory, PathUtils::ToUtf8(candidate.filename()));
                    return !fs::exists(candidate) && !AssetSystem::Get().Database().Find(logical_path);
                };

                if (is_available(stem))
                    return directory / PathUtils::FromUtf8(stem + extension);

                for (u32 suffix = 1u;; ++suffix)
                {
                    const String candidate_name = std::format("{}({})", stem, suffix);
                    if (is_available(candidate_name))
                        return directory / PathUtils::FromUtf8(candidate_name + extension);
                }
            }

            String GetAssetPathForSystemPath(const fs::path &path)
            {
                AssetBrowserContent content;
                return AssetSystem::GetAssetUri(path);
            }

            Ref<Render::Shader> EnsureDefaultMaterialShader()
            {
                auto shader = Render::Shader::s_p_defered_standart_lit.lock();
                if (!shader)
                {
                    shader = AssetSystem::Get().LoadSnapshot<Render::Shader>("Shaders/hlsl/defered_standard_lit.alasset");
                    Render::Shader::s_p_defered_standart_lit = shader;
                }
                return shader;
            }

            WidgetAuthoring::Result AuthorWidgetAsset(const fs::path &directory, const String &input, bool register_existing)
            {
                const String name = TrimNameCopy(input);
                WidgetAuthoring::Result result;
                if (const auto error = ValidateEntryName(name); error.has_value())
                {
                    result._code = "widget_name_invalid";
                    result._message = *error;
                    return result;
                }
                AssetBrowserContent content;
                const String file_name = register_existing ? name : name + ".alasset";
                const String asset_path = AppendChildAssetPath(content.GetAssetDirectory(directory), file_name);
                if (!register_existing && (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path))))
                {
                    result._code = "widget_path_conflict";
                    result._message = "Widget Asset already exists: " + asset_path;
                    return result;
                }
                return register_existing ? WidgetAuthoring::RegisterExisting(asset_path) : WidgetAuthoring::Create(asset_path);
            }

            String WidgetAuthoringError(const WidgetAuthoring::Result &result)
            {
                String message = result._message;
                LOG_ERROR("Widget authoring failed [{}]: {}", result._code, message);
                for (const auto &diagnostic : result._diagnostics)
                {
                    LOG_ERROR("Widget [{}] {} {}: actual={} expected={}; {}", diagnostic._code, ToChar(diagnostic._asset_path),
                              diagnostic._element_path, diagnostic._actual_type, diagnostic._expected_type, diagnostic._message);
                }
                if (!result._diagnostics.empty())
                {
                    const auto &diagnostic = result._diagnostics.front();
                    message += std::format(" [{} {}: actual={} expected={}]", ToChar(diagnostic._asset_path), diagnostic._element_path,
                                           diagnostic._actual_type, diagnostic._expected_type);
                }
                return message;
            }
        }// namespace

        String TrimNameCopy(const String &value)
        {
            return StringUtils::Trim(value);
        }

        std::optional<String> ValidateEntryName(const String &value)
        {
            const String trimmed = TrimNameCopy(value);
            if (trimmed.empty())
                return String("Name cannot be empty.");
            if (trimmed == "." || trimmed == "..")
                return String("Name is reserved.");
            if (HasInvalidFileNameChars(trimmed))
                return String("Name contains invalid characters.");
            return std::nullopt;
        }

        Vector<Ref<Render::Shader>> CollectMaterialShaders()
        {
            Vector<Ref<Render::Shader>> shaders;
            auto default_shader = EnsureDefaultMaterialShader();
            if (default_shader)
                shaders.push_back(default_shader);

            AssetQuery query;
            query._type = Render::Shader::StaticType();
            for (const auto &record : AssetSystem::Get().Database().Query(query))
            {
                auto shader = AssetSystem::Get().LoadSnapshot<Render::Shader>(record._guid);
                if (!shader)
                    continue;
                const bool already_added = std::any_of(shaders.begin(), shaders.end(), [shader](const Ref<Render::Shader> &item)
                {
                    return item.get() == shader.get();
                });
                if (!already_added)
                    shaders.push_back(shader);
            }
            return shaders;
        }

        struct MaterialShaderOption
        {
            Guid _guid = Guid::EmptyGuid();
            String _name;
            Ref<Render::Shader> _loaded;
        };

        Vector<MaterialShaderOption> CollectMaterialShaderOptions()
        {
            Vector<MaterialShaderOption> options;
            auto default_shader = EnsureDefaultMaterialShader();
            Guid default_guid = Guid::EmptyGuid();
            if (default_shader)
            {
                default_guid = AssetSystem::Get().GetAssetGuid(default_shader.get());
                options.push_back({default_guid, default_shader->Name(), default_shader});
            }

            AssetQuery query;
            query._type = Render::Shader::StaticType();
            for (const auto &record : AssetSystem::Get().Database().Query(query))
            {
                if (record._sub_asset)
                    continue;
                auto loaded = AssetSystem::Get().GetHandle<Render::Shader>(record._guid).ResolveMutableSnapshot();
                if (default_shader && (record._guid == default_guid || loaded.get() == default_shader.get()))
                    continue;
                const bool duplicate = std::any_of(options.begin(), options.end(), [&](const MaterialShaderOption &item)
                {
                    return (!record._guid.IsEmpty() && item._guid == record._guid) ||
                           (loaded && item._loaded.get() == loaded.get());
                });
                if (!duplicate)
                    options.push_back({record._guid, loaded ? loaded->Name() : record._name, std::move(loaded)});
            }
            return options;
        }

        void ShowCreateMaterialDialog(Vector2f popup_pos, const fs::path &target_sys_path,
                                      std::function<void()> on_created)
        {
            AssetBrowserOperations operations;
            auto material_name = std::make_shared<String>(
                    operations.MakeUniqueEntryName(target_sys_path, "NewMaterial", ".alasset", false));
            auto shader_options = std::make_shared<Vector<MaterialShaderOption>>(CollectMaterialShaderOptions());
            auto shader_names = std::make_shared<Vector<String>>();
            shader_names->reserve(shader_options->size());
            for (const auto &option : *shader_options)
                shader_names->push_back(!option._name.empty() ? option._name : String("null shader"));
            if (shader_names->empty())
                shader_names->push_back("Missing Shader");

            auto selected_shader_index = std::make_shared<i32>(shader_options->empty() ? -1 : 0);
            UI::InputBlock *name_input = nullptr;
            UI::Dropdown *shader_dropdown = nullptr;

            EditorPopup::ShowDialogAt(popup_pos, "AssetBrowserMaterialCreatePrompt", "Create Material", {300.0f, 134.0f},
                                      [material_name, shader_names, selected_shader_index, &name_input, &shader_dropdown](UI::VerticalBox *content, UI::Text *)
                                      {
                                          UI::HorizontalBox *value_box = nullptr;
                                          auto *name_row = EditorPopup::AddPropertyRow(content, "name:", &value_box);
                                          name_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({280.0f, 24.0f});
                                          name_input = value_box->AddChild<UI::InputBlock>();
                                          name_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
                                          name_input->_on_content_changed += [material_name](String value)
                                          {
                                              *material_name = std::move(value);
                                          };
                                          name_input->SetContent(*material_name, false);

                                          auto *shader_row = EditorPopup::AddPropertyRow(content, "shader:", &value_box);
                                          shader_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({280.0f, 24.0f});
                                          shader_dropdown = value_box->AddChild<UI::Dropdown>(*shader_names);
                                          shader_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
                                          shader_dropdown->_on_selected_changed += [selected_shader_index](i32 index)
                                          {
                                              *selected_shader_index = index;
                                          };
                                          shader_dropdown->SetSelectedIndex(*selected_shader_index);
                                      },
                                      {
                                              {"OK", [target_sys_path, material_name, shader_options, selected_shader_index, name_input,
                                                       on_created]() -> std::optional<String>
                                               {
                                                   const String name = TrimNameCopy(*material_name);
                                                   if (auto error = ValidateEntryName(name); error.has_value())
                                                   {
                                                       if (name_input != nullptr)
                                                           name_input->RequestFocus();
                                                       return error;
                                                   }
                                                   if (*selected_shader_index < 0 ||
                                                       *selected_shader_index >= static_cast<i32>(shader_options->size()))
                                                       return String("Shader is required.");
                                                   auto &option = (*shader_options)[*selected_shader_index];
                                                   if (!option._loaded && !option._guid.IsEmpty())
                                                       option._loaded = AssetSystem::Get().LoadSnapshot<Render::Shader>(option._guid);
                                                   if (option._loaded == nullptr)
                                                       return String("Shader is required.");

                                                   if (!CreateMaterialAsset(target_sys_path, name, option._loaded.get()))
                                                       return String("Material already exists.");
                                                   if (on_created)
                                                       on_created();
                                                   return std::nullopt;
                                               }},
                                              {"Cancel", []() -> std::optional<String> { return std::nullopt; }}
                                      },
                                      [name_input]()
                                      {
                                          if (name_input != nullptr)
                                              name_input->RequestFocus();
                                      });
        }

        void ShowCreateTerrainDialog(Vector2f popup_pos, const fs::path &target_directory, std::function<void()> on_created)
        {
            struct Creation
            {
                String _name = "NewTerrain";
                u32 _resolution = 1025u;
                f32 _width = 1024.0f;
                f32 _depth = 1024.0f;
            };
            auto values = std::make_shared<Creation>();
            EditorPopup::ShowDialogAt(popup_pos, "Terrain.Create", "Create Terrain Asset", {400.0f, 240.0f},
                [values](UI::VerticalBox *content, UI::Text *)
                {
                    AddTextInputRow(content, "Name", values->_name, [values](const String &value) { values->_name = value; })->Name("Terrain.Create.Name");
                    auto *resolution = AddDropdownRow(content, "Resolution", {"129", "257", "513", "1025", "2049"});
                    resolution->Name("Terrain.Create.Resolution");
                    resolution->SetSelectedIndex(3, false);
                    resolution->_on_selected_changed += [values](i32 index)
                    {
                        constexpr u32 kResolutions[]{129u, 257u, 513u, 1025u, 2049u};
                        if (index >= 0 && index < 5)
                            values->_resolution = kResolutions[index];
                    };
                    AddFloatInputRow(content, "Width (m)", "1024", [values](f32 value) { values->_width = value; })->Name("Terrain.Create.Width");
                    AddFloatInputRow(content, "Depth (m)", "1024", [values](f32 value) { values->_depth = value; })->Name("Terrain.Create.Depth");
                    ApplyEditorPropertyStyles(content);
                },
                {{"Create", [values, target_directory, on_created]() -> std::optional<String>
                    {
                        const String name = TrimNameCopy(values->_name);
                        if (const auto error = ValidateEntryName(name))
                            return error;
                        AssetBrowserContent content;
                        const String uri = AppendChildAssetPath(content.GetAssetDirectory(target_directory), name + ".alasset");
                        if (AssetSystem::Get().Database().Find(uri))
                            return "Asset already exists";
                        TerrainData data;
                        String error;
                        if (!CreateFlatTerrain({values->_resolution, values->_resolution}, {values->_width, values->_depth}, 0.0f, data, &error))
                            return error;
                        auto terrain = MakeRef<TerrainAsset>(name);
                        if (!terrain->SetData(std::move(data), &error))
                            return error;
                        const auto result = AssetSystem::Get().Authoring().CreateAndSave(uri, terrain, false);
                        if (!result)
                            return result._message;
                        if (on_created)
                            on_created();
                        return std::nullopt;
                    }},
                 {"Cancel", []() -> std::optional<String> { return std::nullopt; }}});
        }
        bool CreateSceneAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path =
                    AppendChildAssetPath(content.GetAssetDirectory(directory), trimmed_name + String(".almap"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto scene = MakeRef<SceneAssetDocument>();
            scene->Name(trimmed_name);
            scene->_scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
            if (!scene)
                return false;

            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, scene)._success;
        }

        bool CreateSpriteAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path =
                    AppendChildAssetPath(content.GetAssetDirectory(directory), trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto sprite = MakeRef<Render::Sprite>(trimmed_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, sprite)._success;
        }

        bool CreateSpriteAtlasAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path = AppendChildAssetPath(content.GetAssetDirectory(directory),
                                                            trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto atlas = MakeRef<Render::SpriteAtlas>(trimmed_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, atlas)._success;
        }

        bool CreateMaterialAsset(const fs::path &directory, const String &name, Render::Shader *shader)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path =
                    AppendChildAssetPath(content.GetAssetDirectory(directory), trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            if (!shader)
                return false;

            Ref<Render::Material> material = nullptr;
            if (shader == Render::Shader::s_p_defered_standart_lit.lock().get() || shader->Name() == "defered_standard_lit")
                material = Render::Material::CreateStandard(trimmed_name);
            else
                material = MakeRef<Render::Material>(shader, trimmed_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, material)._success;
        }

        bool CreatePrefabAsset(ECS::Entity entity, const fs::path &target_directory)
        {
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr || !scene->IsValidEntity(entity) || !fs::is_directory(target_directory))
                return false;

            const auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
            const String prefab_name = TrimNameCopy(tag != nullptr ? tag->_name : String{});
            if (prefab_name.empty())
                return false;

            const String file_name = prefab_name + String(".alasset");
            AssetBrowserContent content;
            const String asset_path = AppendChildAssetPath(content.GetAssetDirectory(target_directory), file_name);
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
            {
                LOG_WARNING("AssetBrowser: Prefab asset {} already exists.", asset_path);
                return false;
            }

            Ref<PrefabAssetDocument> prefab = SceneManagement::PrefabSystem::CreatePrefabDocument(*scene, entity);
            if (prefab == nullptr)
                return false;

            prefab->Name(prefab_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, prefab)._success;
        }

        bool CreateInputActionAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path =
                    AppendChildAssetPath(content.GetAssetDirectory(directory), trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto input_asset = MakeRef<InputActionAsset>(trimmed_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, input_asset)._success;
        }

        bool CreateAnimationClipAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path = AppendChildAssetPath(content.GetAssetDirectory(directory),
                                                            trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto clip = MakeRef<AnimationClip>();
            clip->Name(trimmed_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, clip)._success;
        }

        bool CreateAnimationControllerAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path = AppendChildAssetPath(content.GetAssetDirectory(directory),
                                                            trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto controller = MakeRef<AnimationControllerAsset>(trimmed_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, controller)._success;
        }

        bool CreateBlendSpaceAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path = AppendChildAssetPath(content.GetAssetDirectory(directory),
                                                            trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto blend_space = MakeRef<BlendSpaceAsset>(trimmed_name);
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, blend_space)._success;
        }

        bool CreateVfxAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (ValidateEntryName(trimmed_name).has_value())
            {
                return false;
            }
            AssetBrowserContent content;
            const String requested_path = AppendChildAssetPath(content.GetAssetDirectory(directory), trimmed_name + ".alasset");
            auto &resources = AssetSystem::Get();
            String uri;
            Path system_path;
            String error;
            if (!resources.Authoring().ResolveWritablePath(requested_path, uri, system_path, error) || !uri.starts_with("project://") ||
                resources.Database().Find(uri).has_value() || fs::exists(system_path))
            {
                LOG_ERROR("Cannot create VFX asset at {}: {}", requested_path, error.empty() ? "path is unavailable or already exists" : error);
                return false;
            }
            VfxEffectDesc description;
            if (!VfxAuthoring::CreateTemplate("blank", description))
            {
                LOG_ERROR("Cannot create VFX asset: shared blank template is unavailable");
                return false;
            }
            auto asset = MakeRef<VfxAsset>(trimmed_name);
            asset->SetDescription(std::move(description));
            const auto result = resources.Authoring().CreateAndSave(uri, std::static_pointer_cast<Object>(asset));
            if (!result._success)
            {
                LOG_ERROR("VFX asset creation failed [{}]: {}", result._code, result._message);
            }
            return result._success;
        }

        bool CreateWidgetAsset(const fs::path &directory, const String &name)
        {
            const auto result = AuthorWidgetAsset(directory, name, false);
            if (!result._success)
                WidgetAuthoringError(result);
            return result._success;
        }

        void ShowWidgetAssetDialog(Vector2f popup_pos, const fs::path &target_directory, bool register_existing,
                                   std::function<void()> on_created)
        {
            AssetBrowserOperations operations;
            const String initial_value = register_existing ? "Existing.alasset" :
                operations.MakeUniqueEntryName(target_directory, "NewWidget", ".alasset", false);
            EditorPopup::ShowTextInputAt(popup_pos, register_existing ? "Register Existing Widget (.alasset)" : "Create Widget Asset", initial_value,
                                        [target_directory, register_existing, on_created](const String &input) -> std::optional<String>
                                        {
                                            const auto result = AuthorWidgetAsset(target_directory, input, register_existing);
                                            if (!result._success)
                                                return WidgetAuthoringError(result);
                                            if (on_created)
                                                on_created();
                                            return std::nullopt;
                                        });
        }

        bool CreateFlowGraphAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String asset_path =
                    AppendChildAssetPath(content.GetAssetDirectory(directory), trimmed_name + String(".alasset"));
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)))
                return false;

            auto graph = MakeRef<GraphAsset>(trimmed_name);
            graph->SchemaType("FlowGraphSchema");
            GraphDocument document;
            if (!document.Open(graph.get()))
                return false;
            document.AddNode("Flow.Entry", {80.0f, 120.0f});
            document.Apply();
            return AssetSystem::Get().Authoring().CreateAndSave(asset_path, graph)._success;
        }

        bool CreateScriptAsset(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            AssetBrowserContent content;
            const String lua_file_name = trimmed_name + String(".lua");
            const String asset_file_name = trimmed_name + String(".alasset");
            const String lua_asset_path = AppendChildAssetPath(content.GetAssetDirectory(directory), lua_file_name);
            const String asset_path = AppendChildAssetPath(content.GetAssetDirectory(directory), asset_file_name);
            String normalized_uri;
            Path document_path;
            String path_error;
            if (!AssetSystem::Get().Authoring().ResolveWritablePath(asset_path, normalized_uri, document_path, path_error))
            {
                LOG_ERROR("AssetBrowser: script target is invalid: {}: {}", asset_path, path_error);
                return false;
            }
            const Path lua_sys_path = AssetSystem::GetResSysPath(lua_asset_path);
            if (AssetSystem::Get().Database().Find(asset_path).has_value() || fs::exists(AssetSystem::GetResSysPath(asset_path)) || fs::exists(lua_sys_path))
                return false;

            const String script_template = std::format(R"(---@class {} : AiluScript
local script = {{}}

function script:on_create()
end

function script:on_enable()
end

function script:on_disable()
end

function script:on_fixed_update(fixed_delta_time)
end

function script:on_update(delta_time)
end

function script:on_late_update(delta_time)
end

function script:on_destroy()
end

function script:on_reload()
end

return script
)", trimmed_name);
            if (!FileManager::WriteFile(lua_sys_path, false, script_template))
            {
                std::error_code error;
                fs::remove(lua_sys_path, error);
                if (error)
                    LOG_ERROR("AssetBrowser: could not remove failed script source {}: {}", PathUtils::ToUtf8(lua_sys_path), error.message());
                return false;
            }
            if (auto *watcher = AssetSystem::GetFileWatchService())
                watcher->AcknowledgeWrite(lua_sys_path);
            auto script_asset = MakeRef<ScriptAsset>(PathUtils::ToUtf8(lua_sys_path));
            script_asset->Name(trimmed_name);
            const auto result = AssetSystem::Get().Authoring().CreateAndSave(asset_path, script_asset);
            if (!result._success)
            {
                std::error_code error;
                fs::remove(lua_sys_path, error);
                LOG_ERROR("AssetBrowser: script creation failed: {} [{}]: {}", asset_path, result._code, result._message);
            }
            return result._success;
        }

        bool AssetBrowserOperations::RenameAsset(Guid asset, const String &new_name)
        {
            const String name = TrimNameCopy(new_name);
            return !asset.IsEmpty() && !name.empty() && AssetSystem::Get().Authoring().Rename(asset, name);
        }

        bool AssetBrowserOperations::RenameFolder(const fs::path &folder, const String &new_name)
        {
            const String name = TrimNameCopy(new_name);
            if (name.empty() || HasInvalidFileNameChars(name))
            {
                return false;
            }
            const fs::path destination = folder.parent_path() / PathUtils::FromUtf8(name);
            return AssetSystem::Get().Authoring().MoveDirectory(AssetSystem::GetAssetUri(folder), AssetSystem::GetAssetUri(destination));
        }

        bool AssetBrowserOperations::DeleteAsset(Guid asset)
        {
            return AssetSystem::Get().Authoring().Delete(asset);
        }

        bool AssetBrowserOperations::DeleteAssets(const Vector<Guid> &assets)
        {
            return AssetSystem::Get().Authoring().Delete(assets);
        }

        bool AssetBrowserOperations::DeleteFolder(const fs::path &folder)
        {
            return AssetSystem::Get().Authoring().DeleteDirectory(AssetSystem::GetAssetUri(folder));
        }

        bool AssetBrowserOperations::CreateFolder(const fs::path &directory, const String &name)
        {
            const String trimmed_name = TrimNameCopy(name);
            if (trimmed_name.empty())
                return false;

            const fs::path new_folder_path = directory / PathUtils::FromUtf8(trimmed_name);
            if (fs::exists(new_folder_path))
                return false;

            FileManager::CreateDirectory(new_folder_path.wstring());
            return fs::exists(new_folder_path);
        }

        bool AssetBrowserOperations::MoveAssets(const Vector<Guid> &assets, const fs::path &target_directory)
        {
            if (assets.empty() || !fs::is_directory(target_directory))
            {
                return false;
            }
            bool moved_any = false;
            for (Guid asset : assets)
            {
                if (!AssetSystem::Get().Database().Find(asset))
                {
                    continue;
                }
                const Path source = AssetSystem::GetResSysPath(AssetSystem::Get().Database().Find(asset)->_uri);
                if (source.parent_path() == target_directory)
                {
                    moved_any = true;
                    continue;
                }
                const Path target = MakeUniqueTransferPath(target_directory, source);
                moved_any = AssetSystem::Get().Authoring().Move(asset, GetAssetPathForSystemPath(target)) || moved_any;
            }
            return moved_any;
        }

        bool AssetBrowserOperations::CopyAssets(const Vector<Guid> &assets, const fs::path &target_directory)
        {
            if (assets.empty() || !fs::exists(target_directory) || !fs::is_directory(target_directory))
                return false;

            bool copied_any = false;
            for (const Guid &asset: assets)
            {
                if (!AssetSystem::Get().Database().Find(asset))
                    continue;

                const fs::path source_path(AssetSystem::GetResSysPath(AssetSystem::Get().Database().Find(asset)->_uri));
                if (!fs::exists(source_path) || !fs::is_regular_file(source_path))
                    continue;

                const fs::path target_path = MakeUniqueTransferPath(target_directory, source_path);
                // Editable payload copies receive new child identities through the normal authoring Create path.
                if (auto session = AssetSystem::Get().Authoring().BeginEdit(asset); session && session->_working)
                {
                    session->_working->Name(PathUtils::ToUtf8(target_path.stem()));
                    copied_any = AssetSystem::Get().Authoring().CreateAndSave(
                        GetAssetPathForSystemPath(target_path), session->_working, false)._success || copied_any;
                    continue;
                }
                std::error_code copy_error;
                fs::copy_file(source_path, target_path, fs::copy_options::none, copy_error);
                if (copy_error)
                {
                    LOG_WARNING("AssetBrowser: copy asset failed, {}", copy_error.message());
                    continue;
                }

                const String target_name = target_path.stem().string();
                if (!RewriteAssetHeaderGuid(target_path.wstring(), Guid::Generate()) ||
                    !RewriteAssetHeaderName(target_path.wstring(), target_name))
                {
                    std::error_code remove_error;
                    fs::remove(target_path, remove_error);
                    continue;
                }

                const String target_asset_path = GetAssetPathForSystemPath(target_path);
                if (AssetSystem::Get().Load(target_asset_path, nullptr, AssetSystem::Get().Database().Find(asset)->_type) == nullptr)
                {
                    std::error_code remove_error;
                    fs::remove(target_path, remove_error);
                    continue;
                }
                copied_any = true;
            }

            return copied_any;
        }

        String AssetBrowserOperations::MakeUniqueEntryName(const fs::path &directory, const String &base_name,
                                                           const String &extension, bool is_directory) const
        {
            const String fallback_name = is_directory ? "NewFolder" : "NewAsset";
            const String seed = TrimNameCopy(base_name).empty() ? fallback_name : TrimNameCopy(base_name);
            String candidate = seed;
            u32 suffix = 1u;
            while (true)
            {
                String file_name = candidate;
                if (!is_directory)
                    file_name += extension;
                const fs::path candidate_path = directory / PathUtils::FromUtf8(file_name);
                if (!fs::exists(candidate_path))
                    return candidate;
                candidate = std::format("{}_{}", seed, suffix++);
            }
        }
    }// namespace Editor
}// namespace Ailu
