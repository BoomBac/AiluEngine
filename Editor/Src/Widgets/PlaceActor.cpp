#include "Framework/Common/Log.h"
#include "Widgets/PlaceActor.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "UI/Style/UITheme.h"
#include "Common/EditorIconButton.h"
#include "Assets/AssetDatabase.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/AssetSystem.h"
#include "PlaceActor/PlaceActorRegistry.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/UIRenderer.h"
#include "UI/Container.h"
#include "UI/DragDrop.h"
#include "UI/UIFramework.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            constexpr f32 kDragThreshold = 5.0f;
            constexpr f32 kEntryHeight = 26.0f;

            struct PrimitiveDefinition
            {
                const char *_id;
                const char *_display_name;
                const char *_asset_path;
                i32 _order;
            };

            constexpr PrimitiveDefinition kPrimitiveDefinitions[] = {
                    {"basic.cube", "Cube", "Meshs/src_res/cube.alasset", 0},
                    {"basic.sphere", "Sphere", "Meshs/src_res/sphere.alasset", 1},
                    {"basic.capsule", "Capsule", "Meshs/src_res/capsule.alasset", 2},
                    {"basic.cylinder", "Cylinder", "Meshs/src_res/cylinder.alasset", 3},
                    {"basic.cone", "Cone", "Meshs/src_res/cone.alasset", 4},
                    {"basic.torus", "Torus", "Meshs/src_res/torus.alasset", 5},
                    {"basic.plane", "Plane", "Meshs/src_res/plane.alasset", 6},
                    {"basic.monkey", "Monkey", "Meshs/src_res/monkey.alasset", 7}};
        }

        PlaceActor::PlaceActor() : DockWindow("Place Actor", {440.0f, 520.0f})
        {
            BuildUI();
        }

        void PlaceActor::BuildUI()
        {
            _entry_panel = _content_root->AddChild<UI::VerticalBox>();
            _entry_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            _entry_panel->SetPadding(UI::Padding(8.0f));
            _search_input = _entry_panel->AddChild<UI::InputBlock>();
            _search_input->Name("PlaceActorSearch");
            _search_input->SetContent("");
            _search_input->SetCommitLogEnabled(false);
            _search_input->SetStyleId("Editor.PropertyInput");
            _search_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                .Size({0.0f, 24.0f}).Margin(UI::Padding(0.0f, 0.0f, 0.0f, 6.0f));
            _search_input->_on_content_changed += [this](String value)
            {
                _search_text = std::move(value);
                RefreshEntries();
            };

            _entry_scroll = _entry_panel->AddChild<UI::ScrollView>();
            _entry_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            _entry_content = _entry_scroll->AddChild<UI::VerticalBox>();
            _entry_content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            _entry_content->SetPadding(UI::Padding(0.0f, 2.0f, 0.0f, 2.0f));

            BuildEntries();
            BuildCategories();
            ResolveEntries();
            RefreshEntries();
        }

        void PlaceActor::BuildEntries()
        {
            constexpr size_t kPrimitiveCount = sizeof(kPrimitiveDefinitions) / sizeof(kPrimitiveDefinitions[0]);
            const auto &place_actor_entries = PlaceActorRegistry::Get().Entries();
            _entries.reserve(kPrimitiveCount + place_actor_entries.size());
            for (const auto &definition : kPrimitiveDefinitions)
            {
                PlaceActorUIEntry entry;
                entry._id = definition._id;
                entry._display_name = definition._display_name;
                entry._category = "Basic Geometry";
                entry._order = definition._order;
                entry._asset_path = definition._asset_path;
                entry._is_mesh = true;
                _entries.emplace_back(std::move(entry));
            }
            for (const auto &desc : place_actor_entries)
            {
                PlaceActorUIEntry entry;
                entry._id = desc._id;
                entry._display_name = desc._display_name;
                entry._category = desc._category;
                entry._order = desc._order;
                _entries.emplace_back(std::move(entry));
            }

            std::sort(_entries.begin(), _entries.end(), [](const PlaceActorUIEntry &left, const PlaceActorUIEntry &right)
            {
                if (left._category != right._category)
                    return left._category < right._category;
                if (left._order != right._order)
                    return left._order < right._order;
                return left._display_name < right._display_name;
            });
        }

        void PlaceActor::BuildCategories()
        {
            _categories.clear();
            for (const auto &entry : _entries)
            {
                if (std::find(_categories.begin(), _categories.end(), entry._category) == _categories.end())
                    _categories.emplace_back(entry._category);
            }
        }

        void PlaceActor::RefreshEntries()
        {
            if (_entry_content == nullptr)
                return;
            _entry_content->ClearChildren();

            String current_category;
            UI::HorizontalBox *entry_row = nullptr;
            u32 column = 0u;
            String lowered_query = _search_text;
            std::transform(lowered_query.begin(), lowered_query.end(), lowered_query.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            bool has_entries = false;
            for (u32 i = 0u; i < _entries.size(); ++i)
            {
                const auto &entry = _entries[i];
                String lowered_name = entry._display_name;
                std::transform(lowered_name.begin(), lowered_name.end(), lowered_name.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (!lowered_query.empty() && lowered_name.find(lowered_query) == String::npos)
                    continue;
                has_entries = true;
                if (current_category != entry._category)
                {
                    if (column != 0u && entry_row != nullptr)
                        entry_row->AddChild<UI::Text>(" ")->GetSlotAs<UI::LinearSlot>()
                            .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                    current_category = entry._category;
                    String category_label = current_category == "Basic Geometry" ? "BASIC" : current_category == "Lighting" ? "LIGHTS" : current_category;
                    auto *category = _entry_content->AddChild<UI::Text>(category_label);
                    category->SetFontRole(UI::EUIFontRole::kMonospace);
                    ApplyEditorTextColor(category, true);
                    category->FontSize(10.0f);
                    category->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size({0.0f, 20.0f}).Margin(UI::Padding(0.0f, 6.0f, 0.0f, 2.0f));
                    column = 0u;
                }
                if (column == 0u)
                {
                    entry_row = _entry_content->AddChild<UI::HorizontalBox>();
                    entry_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size({0.0f, kEntryHeight});
                }
                const i32 entry_index = static_cast<i32>(i);
                const auto icon = entry._category == "VFX" ? EEditorIcon::Particles : entry._category == "Lighting" ? EEditorIcon::Light :
                    entry._id == "basic.cube" ? EEditorIcon::Cube : entry._id == "basic.plane" ? EEditorIcon::Plane :
                    entry._id == "basic.cylinder" ? EEditorIcon::Cylinder : EEditorIcon::Sphere;
                auto *button = entry_row->AddChild<EditorIconButton>(icon, entry._display_name);
                column = (column + 1u) % 2u;
                button->SetStyleId("Editor.ToolbarButton");
                if (auto *label = button->ChildAt(0)->As<UI::Text>(); label != nullptr)
                {
                    label->_horizontal_align = UI::EAlignment::kLeft;
                    label->GetSlotAs<UI::LinearSlot>().Margin(UI::Padding(8.0f, 0.0f, 4.0f, 0.0f));
                }
                button->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                    .Size({0.0f, kEntryHeight})
                    .Margin(UI::Padding(0.0f, 1.0f, 0.0f, 1.0f));
                button->OnMouseDown() += [this, entry_index](UI::UIEvent &e)
                {
                    if (e._key_code != EKey::kLBUTTON)
                        return;
                    _drag_source_index = entry_index;
                    _drag_start_pos = e._mouse_position;
                    _is_dragging = false;
                };
                button->OnMouseMove() += [this, entry_index](UI::UIEvent &e)
                {
                    if (_drag_source_index != entry_index || _is_dragging || !Input::IsKeyDown(EKey::kLBUTTON))
                        return;
                    if (Magnitude(e._mouse_position - _drag_start_pos) <= kDragThreshold)
                        return;
                    _is_dragging = true;
                    BeginActorDrag(entry_index);
                };
                button->OnMouseUp() += [this, entry_index](UI::UIEvent &)
                {
                    if (_drag_source_index == entry_index)
                    {
                        _drag_source_index = -1;
                        _is_dragging = false;
                    }
                };
            }
            if (column != 0u && entry_row != nullptr)
                entry_row->AddChild<UI::Text>(" ")->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            if (!has_entries)
            {
                const String empty_message = lowered_query.empty() ? "No presets available."
                                                                    : "No actors match this search.";
                auto *empty = _entry_content->AddChild<UI::Text>(empty_message);
                ApplyEditorTextColor(empty, true);
                empty->FontSize(11.0f);
                empty->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                    .Size({0.0f, 24.0f});
            }
        }

        void PlaceActor::ResolveEntries()
        {
            for (auto &entry : _entries)
            {
                if (!entry._is_mesh)
                    continue;
                if (entry._mesh == nullptr)
                {
                    entry._mesh = AssetSystem::Get().GetHandle<Render::Mesh>(entry._asset_path).ResolveMutableSnapshot();
                    if (entry._mesh == nullptr)
                        entry._mesh = AssetSystem::Get().LoadSnapshot<Render::Mesh>(entry._asset_path);
                }
                if (entry._asset.IsEmpty())
                {
                    const auto record = AssetSystem::Get().Database().Find(entry._asset_path);
                    entry._asset = record ? record->_guid : Guid::EmptyGuid();
                }
            }
        }

        void PlaceActor::BeginActorDrag(i32 entry_index)
        {
            if (entry_index < 0 || static_cast<size_t>(entry_index) >= _entries.size())
                return;
            auto &entry = _entries[entry_index];
            if (entry._is_mesh)
            {
                ResolveEntries();
                if (entry._asset.IsEmpty())
                {
                    LOG_WARNING("PlaceActor: primitive asset is not available: {}",
                                entry._asset_path);
                    return;
                }
                UI::DragDropManager::Get().BeginDrag({UI::EDragType::kMesh, nullptr, entry._asset}, entry._display_name);
                return;
            }
            _drag_payload._id = entry._id;
            UI::DragDropManager::Get().BeginDrag({UI::EDragType::kCustomUserData, &_drag_payload},
                                                 entry._display_name);
        }

        void PlaceActor::Update(f32 dt)
        {
            DockWindow::Update(dt);
            if (auto *theme = UI::UIManager::Get() != nullptr ? UI::UIManager::Get()->GetTheme() : nullptr;
                theme != nullptr && theme->Revision() != _observed_theme_revision && !_is_dragging)
            {
                _observed_theme_revision = theme->Revision();
                RefreshEntries();
            }
            ResolveEntries();
            if (!Input::IsKeyDown(EKey::kLBUTTON))
            {
                _drag_source_index = -1;
                _is_dragging = false;
            }
        }
    }// namespace Editor
}// namespace Ailu
