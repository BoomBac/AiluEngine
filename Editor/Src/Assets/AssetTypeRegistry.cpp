#include "Assets/AssetTypeRegistry.h"
#include "Objects/Object.h"
#include "Objects/Type.h"

#include "Widgets/AssetBrowserOperations.h"

#include "Assets/AssetDatabase.h"
#include "Animation/BlendSpace.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/2D/Sprite.h"
#include "Render/AssetPreviewGenerator.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"

#include <filesystem>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            constexpr const char *kAssetIconDirectory = "editor://Icons/Assets/";
            constexpr const char *kDefaultAssetIconName = "default.alasset";

            // 这些 provider 都在 AssetBrowser 建 item widget 时被调用，而那时贴图/顶点缓冲
            // /shader 变体经常还在异步创建。生成器返回 false 时保留 target 交给上层的重试，
            // 等资源就绪后再渲染到同一张贴图上（图标会自己变好）。
            AssetPreviewResult FinishPreview(Ref<Render::RenderTexture> &target, bool is_ready)
            {
                AssetPreviewResult result;
                if (!is_ready)
                {
                    result._needs_retry = target != nullptr;
                    return result;
                }
                result._texture = std::static_pointer_cast<Render::Texture>(target);
                return result;
            }

            AssetPreviewResult GenerateMeshPreview(const Ref<Object> &object, Ref<Render::RenderTexture> &target)
            {
                auto mesh = std::dynamic_pointer_cast<Render::Mesh>(object);
                if (!mesh)
                    return {};

                const bool is_ready = AssetPreviewGenerator::GeneratorMeshSnapshot(
                        AssetPreviewGenerator::kDynamicPreviewSize, AssetPreviewGenerator::kDynamicPreviewSize, mesh.get(), target);
                return FinishPreview(target, is_ready);
            }

            AssetPreviewResult GenerateSpritePreview(const Ref<Object> &object, Ref<Render::RenderTexture> &target)
            {
                auto sprite = std::dynamic_pointer_cast<Render::Sprite>(object);
                if (!sprite)
                    return {};

                const bool is_ready = AssetPreviewGenerator::GeneratorSpriteSnapshot(
                        AssetPreviewGenerator::kDynamicPreviewSize, AssetPreviewGenerator::kDynamicPreviewSize, sprite.get(), target);
                return FinishPreview(target, is_ready);
            }

            AssetPreviewResult GenerateMaterialPreview(const Ref<Object> &object, Ref<Render::RenderTexture> &target)
            {
                auto material = std::dynamic_pointer_cast<Render::Material>(object);
                if (!material)
                    return {};

                const bool is_ready = AssetPreviewGenerator::GeneratorMaterialSnapshot(
                        AssetPreviewGenerator::kDynamicPreviewSize, AssetPreviewGenerator::kDynamicPreviewSize, material.get(), target);
                return FinishPreview(target, is_ready);
            }

            AssetPreviewResult GetTexturePreview(const Ref<Object> &object, Ref<Render::RenderTexture> &target)
            {
                (void) target;
                auto texture = std::dynamic_pointer_cast<Render::Texture2D>(object);
                if (!texture)
                    return {};

                AssetPreviewResult result;
                // 贴图本身不需要渲染，等它上传完自己就显示了，无需重试
                result._texture = texture == nullptr ? nullptr : std::static_pointer_cast<Render::Texture>(texture);
                return result;
            }
        }

        AssetTypeRegistry &AssetTypeRegistry::Get()
        {
            static AssetTypeRegistry s_registry;
            return s_registry;
        }

        AssetTypeRegistry::AssetTypeRegistry()
        {
            RegisterPreview(Render::Mesh::StaticType(), GenerateMeshPreview);
            RegisterPreview(Render::SkeletonMesh::StaticType(), GenerateMeshPreview);
            RegisterPreview(Render::Sprite::StaticType(), GenerateSpritePreview);
            RegisterPreview(Render::Texture2D::StaticType(), GetTexturePreview);
            RegisterPreview(Render::Material::StaticType(), GenerateMaterialPreview);

            RegisterCreator({"New Terrain", "Create Terrain Asset", "NewTerrain", "Terrain already exists.", ".alasset", nullptr,
                [](const fs::path &directory, Vector2f position, std::function<void()> on_created)
                {
                    ShowCreateTerrainDialog(position, directory, std::move(on_created));
                }});
            RegisterCreator({
                "New Scene", "Create Scene", "NewScene", "Scene already exists.", ".almap",
                [](const fs::path &directory, const String &name) { return CreateSceneAsset(directory, name); },
                nullptr
            });
            RegisterCreator({
                "New Sprite Atlas", "Create Sprite Atlas", "NewSpriteAtlas", "Sprite Atlas already exists.", ".alasset",
                [](const fs::path &directory, const String &name) { return CreateSpriteAtlasAsset(directory, name); },
                nullptr
            });
            RegisterCreator({
                "New Sprite", "Create Sprite", "NewSprite", "Sprite already exists.", ".alasset",
                [](const fs::path &directory, const String &name) { return CreateSpriteAsset(directory, name); },
                nullptr
            });
            RegisterCreator({
                "New Material", "Create Material", "NewMaterial", "Material already exists.", ".alasset",
                nullptr,
                [](const fs::path &directory, Vector2f popup_pos, std::function<void()> on_created)
                {
                    ShowCreateMaterialDialog(popup_pos, directory, std::move(on_created));
                }
            });
            RegisterCreator({"New Input Action Asset", "Create Input Action Asset", "NewInputActions",
                             "Input Action Asset already exists.", ".alasset",
                             [](const fs::path &directory, const String &name)
                             { return CreateInputActionAsset(directory, name); }, nullptr});
            RegisterCreator({"New Animation Clip", "Create Animation Clip", "NewAnimationClip",
                             "Animation Clip already exists.", ".alasset",
                             [](const fs::path &directory, const String &name)
                             { return CreateAnimationClipAsset(directory, name); }, nullptr});
            RegisterCreator({
                "New Animation Controller", "Create Animation Controller", "NewAnimationController",
                "Animation Controller already exists.", ".alasset",
                [](const fs::path &directory, const String &name) { return CreateAnimationControllerAsset(directory, name); },
                nullptr
            });
            RegisterCreator({
                "New Blend Space", "Create Blend Space", "NewBlendSpace", "Blend Space already exists.", ".alasset",
                [](const fs::path &directory, const String &name) { return CreateBlendSpaceAsset(directory, name); },
                nullptr
            });
            RegisterCreator({
                "New VFX Asset", "Create VFX Asset", "NewVfx", "VFX Asset already exists or the target path is unavailable.", ".alasset",
                [](const fs::path &directory, const String &name) { return CreateVfxAsset(directory, name); },
                nullptr
            });
            RegisterCreator({
                "New Widget Asset", "Create Widget Asset", "NewWidget", "Widget Asset already exists.", ".alasset",
                [](const fs::path &directory, const String &name) { return CreateWidgetAsset(directory, name); },
                [](const fs::path &directory, Vector2f popup_pos, std::function<void()> on_created)
                {
                    ShowWidgetAssetDialog(popup_pos, directory, false, std::move(on_created));
                }
            });
            RegisterCreator({
                "Register Existing Widget", "Register Existing Widget", "Existing.alasset", "Widget registration failed.", ".alasset", nullptr,
                [](const fs::path &directory, Vector2f popup_pos, std::function<void()> on_created)
                {
                    ShowWidgetAssetDialog(popup_pos, directory, true, std::move(on_created));
                }
            });
            RegisterCreator({
                "New Flow Graph", "Create Flow Graph", "NewFlowGraph", "Flow Graph already exists.", ".alasset",
                [](const fs::path &directory, const String &name) { return CreateFlowGraphAsset(directory, name); },
                nullptr
            });
            RegisterCreator({
                "New Script", "Create Script", "NewScript", "Script already exists.", ".lua",
                [](const fs::path &directory, const String &name) { return CreateScriptAsset(directory, name); },
                nullptr
            });
        }

        void AssetTypeRegistry::RegisterCreator(AssetCreatorDesc creator)
        {
            if (creator._menu_name.empty() || (!creator._create && !creator._create_dialog))
                return;
            _creators.push_back(std::move(creator));
        }

        const Vector<AssetCreatorDesc> &AssetTypeRegistry::Creators() const
        {
            return _creators;
        }

        Render::Texture *AssetTypeRegistry::GetIcon(const Guid &guid, const Type *type, const Ref<Object> &object)
        {
            if (guid.IsEmpty() || type == nullptr)
                return GetStaticIcon(type);

            const u64 revision = AssetSystem::Get().GetHandle<Object>(guid).GetRevision();
            if (_preview_revisions[guid] != revision)
            {
                if (auto it = _sub_asset_preview_cache.find(guid); it != _sub_asset_preview_cache.end())
                {
                    RetirePreview(it->second);
                    _sub_asset_preview_cache.erase(it);
                }
                _pending_sub_previews.erase(guid);
                _preview_revisions[guid] = revision;
            }
            if (auto cache_it = _sub_asset_preview_cache.find(guid); cache_it != _sub_asset_preview_cache.end() &&
                cache_it->second != nullptr)
                return cache_it->second.get();

            if (_preview_providers.find(type) == _preview_providers.end())
                return GetStaticIcon(type);

            // 不在 UI 构建期间渲染；按 GUID 和发布版本登记请求，先返回类型图标。
            if (_pending_sub_previews.find(guid) == _pending_sub_previews.end())
            {
                PendingPreview pending;
                pending._frames_to_wait = kPreviewRetryDelayFrames;
                pending._object = object;
                pending._type = type;
                pending._revision = revision;
                _pending_sub_previews.emplace(guid, std::move(pending));
            }

            return GetStaticIcon(type);
        }

        Render::Texture *AssetTypeRegistry::GetCachedIcon(const Guid &guid, const Type *type) const
        {
            if (const auto cached = _sub_asset_preview_cache.find(guid); cached != _sub_asset_preview_cache.end() && cached->second)
            {
                const auto revision = _preview_revisions.find(guid);
                if (revision != _preview_revisions.end() && revision->second == AssetSystem::Get().GetHandle<Object>(guid).GetRevision())
                    return cached->second.get();
            }
            if (const auto icon = _icon_cache.find(type); icon != _icon_cache.end() && icon->second)
                return icon->second.get();
            if (const auto fallback = _icon_cache.find(nullptr); fallback != _icon_cache.end())
                return fallback->second.get();
            return nullptr;
        }

        Render::Texture *AssetTypeRegistry::GetTypeIcon(const Type *type)
        {
            return GetStaticIcon(type);
        }

        void AssetTypeRegistry::RegisterPreview(const Type *type, AssetPreviewProvider provider)
        {
            if (type == nullptr || !provider)
                return;
            _preview_providers[type] = std::move(provider);
        }

        void AssetTypeRegistry::BeginFrame()
        {
            _retired_previews[_retired_preview_index].clear();
            _retired_preview_index = (_retired_preview_index + 1u) % Render::RenderConstants::kFrameCount;
            RetryPendingPreviews();
        }

        void AssetTypeRegistry::ClearProjectPreviews()
        {
            _preview_revisions.clear();
            _pending_sub_previews.clear();
            _sub_asset_preview_cache.clear();
            for (auto &retired : _retired_previews)
                retired.clear();
            _retired_preview_index = 0u;
            ++_preview_revision;
        }

        // 预览生成统一放在这里（每帧 UI 构建之前、RenderPass 之外）：输入资源（贴图/顶点缓冲
        // /shader 变体）是异步就绪的，没就绪就下一帧再来；生成成功的一律进缓存并抬高版本号，
        // AssetBrowser 据此重建一次 item 换上真预览（UI 永远不会拿到还没渲染过的空贴图）。
        void AssetTypeRegistry::RetryPendingPreviews()
        {
            bool any_generated = false;

            for (auto it = _pending_sub_previews.begin(); it != _pending_sub_previews.end();)
            {
                PendingPreview &pending = it->second;
                if (pending._frames_to_wait > 0u)
                {
                    --pending._frames_to_wait;
                    ++it;
                    continue;
                }

                if (AssetSystem::Get().GetHandle<Object>(it->first).GetRevision() != pending._revision)
                {
                    it = _pending_sub_previews.erase(it);
                    continue;
                }
                if (!pending._object)
                    pending._object = AssetSystem::Get().Load(it->first.IsEmpty() ? String{} : AssetSystem::Get().GuidToAssetPath(it->first), nullptr, pending._type);
                const Type *type = pending._type;
                auto provider_it = (pending._object != nullptr && type != nullptr)
                                           ? _preview_providers.find(type)
                                           : _preview_providers.end();
                if (provider_it == _preview_providers.end())
                {
                    it = _pending_sub_previews.erase(it);
                    continue;
                }

                AssetPreviewResult result = provider_it->second(pending._object, pending._target);
                if (result._texture != nullptr)
                {
                    auto cache_it = _sub_asset_preview_cache.find(it->first);
                    if (cache_it != _sub_asset_preview_cache.end() && cache_it->second != result._texture)
                        RetirePreview(cache_it->second);
                    _sub_asset_preview_cache[it->first] = result._texture;
                    any_generated = true;
                    it = _pending_sub_previews.erase(it);
                    continue;
                }
                if (result._needs_retry)
                {
                    ++it;
                    continue;
                }
                it = _pending_sub_previews.erase(it);
            }

            if (any_generated)
                ++_preview_revision;
        }

        Render::Texture *AssetTypeRegistry::GetStaticIcon(const Type *type)
        {
            auto path_it = _resolved_icon_paths.find(type);
            if (path_it == _resolved_icon_paths.end())
                path_it = _resolved_icon_paths.emplace(type, ResolveIconPath(type)).first;
            const String &icon_path = path_it->second;
            const String default_icon_path = String(kAssetIconDirectory) + kDefaultAssetIconName;
            const Type *cache_type = icon_path == default_icon_path ? nullptr : type;
            if (auto cache_it = _icon_cache.find(cache_type); cache_it != _icon_cache.end())
                return cache_it->second.get();

            if (icon_path.empty())
            {
                _icon_cache[cache_type] = nullptr;
                return nullptr;
            }
            Ref<Render::Texture2D> icon = AssetSystem::Get().LoadSnapshot<Render::Texture2D>(icon_path);
            _icon_cache[cache_type] = icon;
            return icon.get();
        }

        String AssetTypeRegistry::ResolveIconPath(const Type *type)
        {
            const String type_name = type == nullptr ? "" : type->Name();
            const String type_path = String(kAssetIconDirectory) + type_name + ".alasset";
            if (!type_name.empty() && std::filesystem::exists(AssetSystem::GetResSysPath(type_path)))
                return type_path;

            const String default_path = String(kAssetIconDirectory) + kDefaultAssetIconName;
            return std::filesystem::exists(AssetSystem::GetResSysPath(default_path)) ? default_path : String{};
        }

        void AssetTypeRegistry::RetirePreview(const Ref<Render::Texture> &preview)
        {
            auto render_texture = std::dynamic_pointer_cast<Render::RenderTexture>(preview);
            if (render_texture != nullptr)
                _retired_previews[_retired_preview_index].push_back(std::move(render_texture));
        }
    }// namespace Editor
}// namespace Ailu
