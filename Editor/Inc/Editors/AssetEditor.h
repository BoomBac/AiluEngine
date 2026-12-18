#pragma once

#include "Dock/DockWindow.h"
#include "Assets/AssetCatalogTypes.h"
#include "Assets/AssetEditSession.h"
#include "Assets/AssetHandle.h"
#include "Framework/Interface/ImportSettings.h"

#include <variant>

namespace Ailu
{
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

            bool Open(const Guid &guid);
            virtual void Close();

            void Update(f32 dt) override;
            void RequestClose() override;

            virtual bool IsDirty() const;
            virtual bool Save();
            virtual bool DiscardChanges();
            bool HasAsset() const { return _session != nullptr; }
            Guid GetAssetGuid() const { return _session ? _session->_guid : Guid::EmptyGuid(); }
            std::optional<AssetRecord> GetAssetRecord() const;
            Ref<AssetEditSession> GetEditSession() const { return _session; }
            AssetEditState EditState() const;
            bool PublishChanges();
            void MarkAssetDirty();

            template<typename T>
            T *GetAssetObject() const
            {
                if (!_session)
                {
                    return nullptr;
                }
                return dynamic_cast<T *>((_session->_working ? _session->_working : _session->_snapshot).get());
            }

        protected:
            virtual bool UseInPlaceEditing() const { return false; }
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
            void HandleAssetReloaded(const Guid &guid);

        private:
            void RemoveAssetListeners();

            String _editor_title;
            Ref<AssetEditSession> _session;
            bool _publishing_changes = false;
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
