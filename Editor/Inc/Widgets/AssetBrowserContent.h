#pragma once
#ifndef __ASSET_BROWSER_CONTENT_H__
#define __ASSET_BROWSER_CONTENT_H__

#include "Assets/AssetDatabase.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/String.h"
#include "Framework/Math/Guid.h"
#include "UI/TreeView.h"

#include <filesystem>
#include <optional>

namespace Ailu
{
    namespace fs = std::filesystem;

    class Asset;
    class Type;
    namespace Render { class Texture2D; }
    namespace Editor
    {
        struct AssetBrowserRootDesc
        {
            EAssetDomain _domain = EAssetDomain::kEngine;
            String _label;
            fs::path _sys_path;
        };

        struct AssetBrowserEntry
        {
            enum class EType : u8
            {
                kFolder,
                kAsset,
                kSubAsset
            };

            EType _type = EType::kAsset;
            String _display_name;
            fs::path _sys_path;
            AssetRecord _record;
            Guid _sub_asset_guid = Guid::EmptyGuid();
            const Type *_sub_asset_type = nullptr;
        };

        // 逻辑路径辅助函数，供 AssetBrowser / AssetBrowserOperations 共用。
        String FormatLogicalAssetPath(String path);
        String NormalizeLogicalPathWithoutTrailingSlash(const String &path);
        String NormalizeLogicalDirectoryPath(const String &path);
        String StripLogicalAssetPathScheme(const String &path);
        String AppendChildAssetPath(const String &directory_asset_path, const String &file_name);

        class AssetBrowserContent
        {
        public:
            Vector<AssetBrowserEntry> Query(const fs::path &directory, const String &search_text) const;

            Vector<AssetBrowserEntry> GetSubAssets(const AssetRecord &owner) const;

            Vector<AssetBrowserRootDesc> GetRoots() const;

            std::optional<AssetBrowserRootDesc> FindRoot(const fs::path &path) const;

            bool IsInsideRoot(const fs::path &path) const;

            EAssetDomain GetDomain(const fs::path &path) const;

            String GetAssetDirectory(const fs::path &path) const;

            Vector<Asset *> CollectAssetsUnderDirectory(const String &directory_asset_path) const;
        };

        class DirectoryTreeDataSource final : public UI::ITreeViewDataSource
        {
        public:
            DirectoryTreeDataSource();
            void Rebuild();

            Vector<UI::TreeItemId> GetRootItems() const override;
            Vector<UI::TreeItemId> GetChildren(UI::TreeItemId parent) const override;
            UI::TreeItemId GetParent(UI::TreeItemId item) const override;
            UI::TreeItemPresentation GetPresentation(UI::TreeItemId item) const override;
            bool IsValid(UI::TreeItemId item) const override;

            fs::path GetPath(UI::TreeItemId item) const;
            UI::TreeItemId FindItemByPath(const fs::path &path) const;

        private:
            struct DirectoryNode
            {
                UI::TreeItemId _id = UI::kInvalidTreeItemId;
                UI::TreeItemId _parent = UI::kInvalidTreeItemId;
                EAssetDomain _domain = EAssetDomain::kEngine;
                String _label;
                fs::path _path;
                Vector<UI::TreeItemId> _children;
            };

            UI::TreeItemId AddNode(const String &label, const fs::path &path, UI::TreeItemId parent, EAssetDomain domain);
            void AddDirectoryChildren(UI::TreeItemId parent, const fs::path &path, EAssetDomain domain);

            Ref<Render::Texture2D> _icon_atlas;
            UI::TreeItemId _next_id = 1u;
            Vector<UI::TreeItemId> _roots;
            HashMap<UI::TreeItemId, DirectoryNode> _nodes;
            HashMap<Path, UI::TreeItemId> _path_to_id;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__ASSET_BROWSER_CONTENT_H__
