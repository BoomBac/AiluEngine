#include "Framework/Common/Log.h"
#include <optional>
#include "Animation/Clip.h"
#include "Editors/AssetEditor.h"
#include "Objects/Object.h"
#include "Objects/Type.h"
#include "Framework/Interface/ImportSettings.h"
#include "Assets/AssetDatabase.h"

#include "Assets/AssetEditor.h"
#include "Common/EditorPopup.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/AssetSystem.h"
#include "UI/Container.h"
#include "UI/Menu.h"

#include <type_traits>

namespace Ailu
{
    namespace Editor
    {
        AssetEditor::AssetEditor(const String &title, Vector2f size)
            : DockWindow(title, size), _editor_title(title)
        {
        }

        AssetEditor::~AssetEditor()
        {
            RemoveAssetListeners();
        }

        void AssetEditor::RemoveAssetListeners()
        {
            // Dispatchers copy callbacks. Expire their guards before unregistering, including Close during another callback.
            _asset_listener_lifetime.reset();
            if (auto *resources = AssetSystem::TryGet())
            {
                if (_asset_reload_listener_id != 0u)
                    resources->RemoveAssetReloadedListener(_asset_reload_listener_id);
                if (_asset_published_listener_id != 0u)
                    resources->RemovePublishedListener(_asset_published_listener_id);
            }
            _asset_reload_listener_id = 0u;
            _asset_published_listener_id = 0u;
            _publication_handle = {};
            _publication_revision = 0u;
        }

        bool AssetEditor::Open(const Guid &guid)
        {
            if (guid.IsEmpty())
            {
                return false;
            }
            if (_session && _session->_guid == guid)
                return true;
            Close();
            _session = AssetSystem::Get().Authoring().BeginEdit(guid);
            if (_session && UseInPlaceEditing())
                _session->_working.reset();
            if (!_session || !OnOpen())
            {
                _session.reset();
                return false;
            }
            _asset_listener_lifetime = std::make_shared<u8>(0u);
            const std::weak_ptr<u8> lifetime = _asset_listener_lifetime;
            auto &resources = AssetSystem::Get();
            const auto record = resources.Database().Find(guid);
            const String type = record && record->_type != nullptr ? record->_type->FullName() : String{};
            // Animation editors cache evaluation snapshots and follow external publications through the existing edit session boundary.
            if (type == "Ailu::AnimationClip" || type == "Ailu::AnimationControllerAsset" || type == "Ailu::BlendSpaceAsset")
            {
                _publication_handle = resources.GetHandle<Object>(guid);
                _publication_revision = _publication_handle.GetRevision();
                _asset_published_listener_id = resources.AddPublishedListener(
                    [this, lifetime](const AssetPublishedEvent &event)
                    {
                        if (lifetime.expired())
                            return;
                        if (event._asset._index == _publication_handle._index &&
                            event._asset._slot_generation == _publication_handle._slot_generation && _session)
                        {
                            HandleAssetReloaded(_session->_guid);
                        }
                    });
            }
            _asset_reload_listener_id = resources.AddAssetReloadedListener(
                [this, lifetime](const Guid &reloaded_guid)
                {
                    if (!lifetime.expired())
                        HandleAssetReloaded(reloaded_guid);
                });
            RefreshTitle();
            RefreshEditor();
            return true;
        }

        std::optional<AssetRecord> AssetEditor::GetAssetRecord() const
        {
            return AssetSystem::Get().Database().Find(GetAssetGuid());
        }

        AssetEditState AssetEditor::EditState() const
        {
            return AssetSystem::Get().Authoring().EditState(GetAssetGuid());
        }

        bool AssetEditor::PublishChanges()
        {
            if (!_session || !_session->_working)
            {
                return false;
            }
            String error;
            _publishing_changes = true;
            bool published = false;
            try
            {
                published = AssetSystem::Get().Authoring().PublishEdit(*_session, error);
            }
            catch (...)
            {
                _publishing_changes = false;
                throw;
            }
            _publishing_changes = false;
            if (!published)
            {
                LOG_ERROR("Asset editor publish failed for {}: {}", GetAssetGuid().ToString(), error);
            }
            return published;
        }

        void AssetEditor::MarkAssetDirty()
        {
            if (!_session)
            {
                return;
            }
            if (_session->_working)
            {
                PublishChanges();
            }
            else
            {
                _session->_edit_revision = AssetSystem::Get().Authoring().MarkModified(_session->_guid);
            }
        }

        void AssetEditor::Close()
        {
            RemoveAssetListeners();
            if (_session)
                OnClose();
            _editor_import_setting.emplace<std::monostate>();
            _session.reset();
            RefreshTitle();
        }

        void AssetEditor::Update(f32 dt)
        {
            DockWindow::Update(dt);
            if (!_session)
                return;

            const bool ctrl = Input::IsKeyDown(EKey::kLCONTROL) || Input::IsKeyDown(EKey::kRCONTROL) ||
                              Input::IsKeyDown(EKey::kCONTROL);
            if (ctrl && Input::IsKeyDownAccurate(EKey::kS))
                Save();

            RefreshTitle();
            OnUpdate(dt);
        }

        void AssetEditor::AddAssetMenu(UI::HorizontalBox *toolbar)
        {
            if (toolbar == nullptr)
                return;

            auto *menu_button = toolbar->AddChild<UI::Button>("Asset");
            menu_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                .Size({54.0f, 0.0f}).Margin({0.0f, 0.0f, 2.0f, 0.0f});
            menu_button->OnMouseClick() += [this, menu_button](UI::UIEvent &event)
            {
                Vector<UI::MenuEntry> file_entries;
                file_entries.push_back({"Save", [this]() { Save(); }});
                file_entries.push_back({"Discard Changes", [this]() { DiscardChanges(); }, true});
                file_entries.push_back({"Close", [this]() { RequestClose(); }});

                Vector<UI::MenuEntry> entries;
                entries.push_back({"File", {}, false, {}, true, false});
                entries.back()._children = std::move(file_entries);
                UI::Menu::ShowAt(menu_button, entries);
                event._is_handled = true;
            };
        }

        void AssetEditor::RequestClose()
        {
            if (IsDirty())
            {
                ShowClosePrompt();
                return;
            }

            Close();
            DockWindow::RequestClose();
        }

        bool AssetEditor::IsDirty() const
        {
            return _session != nullptr && EditState().IsDirty();
        }

        bool AssetEditor::Save()
        {
            if (!_session)
                return false;

            OnBeforeSave();
            if (const ImportSetting *setting = GetEditorImportSetting())
                AssetSystem::Get().Authoring().SetImportSetting(GetAssetGuid(), *setting);
            _publishing_changes = true;
            bool saved = false;
            try
            {
                saved = _session->_working ? AssetSystem::Get().Authoring().Save(*_session) : AssetSystem::Get().Authoring().Save(GetAssetGuid());
            }
            catch (...)
            {
                _publishing_changes = false;
                throw;
            }
            _publishing_changes = false;
            if (!saved)
                return false;

            OnAssetSaved();
            RefreshTitle();
            RefreshEditor();
            return true;
        }

        bool AssetEditor::DiscardChanges()
        {
            if (!_session)
                return false;
            if (!IsDirty())
                return true;

            // Publication listeners can replace _session; retain the authorizing session through the synchronous request.
            const auto session = _session;
            String error;
            return AssetSystem::Get().Authoring().DiscardChanges(*session, error);
        }

        void AssetEditor::SetEditorImportSetting(const ImportSetting &setting)
        {
            if (const auto *texture_setting = dynamic_cast<const TextureImportSetting *>(&setting))
            {
                _editor_import_setting = *texture_setting;
                return;
            }
            if (const auto *mesh_setting = dynamic_cast<const MeshImportSetting *>(&setting))
            {
                _editor_import_setting = *mesh_setting;
                return;
            }
            if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(&setting))
            {
                _editor_import_setting = *shader_setting;
                return;
            }
            _editor_import_setting = setting;
        }

        ImportSetting *AssetEditor::GetEditorImportSetting()
        {
            return std::visit(
                [](auto &value) -> ImportSetting *
                {
                    using value_t = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<value_t, std::monostate>)
                        return nullptr;
                    else
                        return &value;
                },
                _editor_import_setting);
        }

        const ImportSetting *AssetEditor::GetEditorImportSetting() const
        {
            return std::visit(
                [](const auto &value) -> const ImportSetting *
                {
                    using value_t = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<value_t, std::monostate>)
                        return nullptr;
                    else
                        return &value;
                },
                _editor_import_setting);
        }

        void AssetEditor::HandleAssetReloaded(const Guid &guid)
        {
            if (!_session || guid != _session->_guid || _publishing_changes || _session->_publishing)
            {
                return;
            }
            const auto current = AssetSystem::Get().GetHandle<Object>(guid);
            if (current.GetRevision() == _session->_snapshot_revision)
                return;
            if (_publication_handle.IsValid())
            {
                const u64 revision = _publication_handle.GetRevision();
                if (revision == _publication_revision)
                    return;
                // Publication precedes legacy reload notification; update before invoking reentrant UI callbacks.
                _publication_revision = revision;
            }
            auto replacement = AssetSystem::Get().Authoring().BeginEdit(guid);
            if (!replacement)
            {
                return;
            }
            if (UseInPlaceEditing())
                replacement->_working.reset();
            _session = std::move(replacement);
            OnAssetReloaded();
            RefreshTitle();
            RefreshEditor();
        }

        void AssetEditor::RefreshTitle()
        {
            if (!_session)
            {
                SetTitle(_editor_title);
                return;
            }

            const auto record = GetAssetRecord();
            String asset_name = record ? record->_name : GetAssetGuid().ToString();
            if (asset_name.empty() && record)
            {
                asset_name = record->_uri;
            }
            SetTitle(_editor_title + " - " + asset_name + (IsDirty() ? " *" : ""));
        }

        void AssetEditor::ShowClosePrompt()
        {
            const Vector2f kPopupSize = {300.0f, 120.0f};
            const auto &main_window = Application::Get().GetWindow();
            const Vector2f main_window_size = {static_cast<f32>(main_window.GetWidth()),
                                             static_cast<f32>(main_window.GetHeight())};
            const Vector2f popup_pos = (main_window_size - kPopupSize) * 0.5f;
            EditorPopup::ShowDialogAt(
                popup_pos, "AssetEditorClosePrompt", "Unsaved Changes", kPopupSize,
                [](UI::VerticalBox *content, UI::Text *)
                {
                    auto *message = content->AddChild<UI::Text>("Save changes before closing?");
                    message->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size({280.0f, 40.0f});
                },
                {
                    {"Save", [this]() -> std::optional<String>
                     {
                         if (!Save())
                             return String("Save failed");
                         Close();
                         DockWindow::RequestClose();
                         return std::nullopt;
                     }},
                    {"Discard", [this]() -> std::optional<String>
                     {
                         if (!DiscardChanges())
                             return String("Discard failed");
                         Close();
                         DockWindow::RequestClose();
                         return std::nullopt;
                     }, true},
                    {"Cancel", []() -> std::optional<String> { return std::nullopt; }}
                });
        }
    }// namespace Editor
}// namespace Ailu
