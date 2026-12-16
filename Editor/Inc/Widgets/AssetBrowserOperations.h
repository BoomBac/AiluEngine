#pragma once
#ifndef __ASSET_BROWSER_OPERATIONS_H__
#define __ASSET_BROWSER_OPERATIONS_H__

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/String.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/EntityTypes.h"

#include <filesystem>
#include <functional>
#include <optional>

namespace Ailu
{
    namespace fs = std::filesystem;


    namespace Render
    {
        class Shader;
    }

    namespace Editor
    {
        // 名称校验与规整。
        String TrimNameCopy(const String &value);
        std::optional<String> ValidateEntryName(const String &value);

        // 各具体 Asset 的创建逻辑，全部显式传入目标目录。
        void ShowCreateTerrainDialog(Vector2f popup_pos, const fs::path &target_directory, std::function<void()> on_created);
        bool CreateSceneAsset(const fs::path &directory, const String &name);
        bool CreateSpriteAsset(const fs::path &directory, const String &name);
        bool CreateSpriteAtlasAsset(const fs::path &directory, const String &name);
        bool CreateMaterialAsset(const fs::path &directory, const String &name, Render::Shader *shader);
        bool CreateInputActionAsset(const fs::path &directory, const String &name);
        bool CreateAnimationClipAsset(const fs::path &directory, const String &name);
        bool CreateAnimationControllerAsset(const fs::path &directory, const String &name);
        bool CreateBlendSpaceAsset(const fs::path &directory, const String &name);
        bool CreateVfxAsset(const fs::path &directory, const String &name);
        bool CreateWidgetAsset(const fs::path &directory, const String &name);
        bool CreateFlowGraphAsset(const fs::path &directory, const String &name);
        bool CreateScriptAsset(const fs::path &directory, const String &name);
        bool CreatePrefabAsset(ECS::Entity entity, const fs::path &target_directory);

        Vector<Ref<Render::Shader>> CollectMaterialShaders();
        // 材质创建需要选择 Shader，使用自定义对话框，供 AssetTypeRegistry 注册为特殊 Creator。
        void ShowCreateMaterialDialog(Vector2f popup_pos, const fs::path &target_directory,
                                      std::function<void()> on_created);
        // Widget creation and in-place registration share the existing text-input popup and structured authoring diagnostics.
        void ShowWidgetAssetDialog(Vector2f popup_pos, const fs::path &target_directory, bool register_existing,
                                   std::function<void()> on_created);

        class AssetBrowserOperations
        {
        public:
            bool RenameAsset(Guid asset, const String &new_name);
            bool RenameFolder(const fs::path &folder, const String &new_name);
            bool DeleteAsset(Guid asset);
            bool DeleteAssets(const Vector<Guid> &assets);
            bool DeleteFolder(const fs::path &folder);
            bool CreateFolder(const fs::path &directory, const String &name);
            bool MoveAssets(const Vector<Guid> &assets, const fs::path &target_directory);
            bool CopyAssets(const Vector<Guid> &assets, const fs::path &target_directory);

            String MakeUniqueEntryName(const fs::path &directory, const String &base_name, const String &extension,
                                       bool is_directory) const;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__ASSET_BROWSER_OPERATIONS_H__
