#pragma once

#include "Dock/DockWindow.h"
#include "Assets/Asset.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Interface/IParser.h"

#include <variant>

namespace Ailu
{
    class Asset;
    namespace UI
    {
        class HorizontalBox;
    }

    namespace Editor
    {
        class AssetEditor : public DockWindow
        {
        public:
            AssetEditor(const String &title, Vector2f size);
            ~AssetEditor() override;

            bool Open(Asset *asset);
            virtual void Close();

            void Update(f32 dt) override;
            void RequestClose() override;

            bool IsDirty() const;
            bool Save();
            bool DiscardChanges();
            Asset *GetAsset() const { return _asset; }

            template<typename T>
            T *GetAssetObject() const
            {
                return _asset != nullptr ? _asset->As<T>() : nullptr;
            }

        protected:
            virtual bool OnOpen() { return true; }
            virtual void OnClose() {}
            virtual void OnUpdate(f32) {}
            virtual void OnAssetReloaded() {}
            virtual void OnBeforeSave() {}
            virtual void OnAssetSaved() {}
            virtual void RefreshEditor() {}

            void SetEditorImportSetting(const ImportSetting &setting);
            ImportSetting *GetEditorImportSetting();
            const ImportSetting *GetEditorImportSetting() const;
            void AddAssetMenu(UI::HorizontalBox *toolbar);
            void RefreshTitle();
            void ShowClosePrompt();

        private:
            void HandleAssetReloaded(Asset *asset);
            void RemoveAssetListeners();

            String _editor_title;
            Asset *_asset = nullptr;
            std::variant<std::monostate, ImportSetting, TextureImportSetting, MeshImportSetting, ShaderImportSetting>
                _editor_import_setting;
            u64 _asset_reload_listener_id = 0u;
            u64 _asset_published_listener_id = 0u;
            AssetHandle<Object> _publication_handle;
            u64 _publication_revision = 0u;
            std::shared_ptr<u8> _asset_listener_lifetime;
        };
    }// namespace Editor
}// namespace Ailu
