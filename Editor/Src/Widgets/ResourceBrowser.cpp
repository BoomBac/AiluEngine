#include <set>
#include "Framework/Common/Log.h"
#include "Widgets/ResourceBrowser.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"

#include "Ext/imgui/imgui.h"
#include "Framework/Common/AssetSystem.h"
#include "Objects/Type.h"
#include "Render/2D/Sprite.h"
#include "Render/AssetPreviewGenerator.h"
#include "Render/ImGuiRenderer.h"

#include <algorithm>
#include <cstdio>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            // ImGui-only reflection view for the retained resource debug panel.

            bool DrawFloatField(const char *label, f32 &value)
            {
                f32 old_value = value;
                if (!ImGui::InputFloat(label, &value))
                    return false;
                return old_value != value;
            }

            bool DrawU32Field(const char *label, u32 &value)
            {
                u32 old_value = value;
                if (!ImGui::InputScalar(label, ImGuiDataType_U32, &value))
                    return false;
                return old_value != value;
            }

            bool DrawStringField(const char *label, String &value)
            {
                char buffer[512];
                const size_t len = (std::min)(value.size(), sizeof(buffer) - 1u);
                memcpy(buffer, value.c_str(), len);
                buffer[len] = '\0';
                if (!ImGui::InputText(label, buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue))
                    return false;
                if (value == buffer)
                    return false;
                value = buffer;
                return true;
            }

            bool DrawVector2Field(const char *label, Vector2f &value)
            {
                Vector2f old_value = value;
                if (!ImGui::InputFloat2(label, value.data))
                    return false;
                return old_value != value;
            }

            bool DrawVector4Field(const char *label, Vector4f &value)
            {
                Vector4f old_value = value;
                if (!ImGui::InputFloat4(label, value.data))
                    return false;
                return old_value != value;
            }

            bool DrawColorField(const char *label, Color &value)
            {
                Color old_value = value;
                Color srgb_value = value.ToSrgb();
                if (!ImGui::ColorEdit4(label, srgb_value.data, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
                    return false;
                value = Color::FromSrgb(srgb_value);
                return old_value != value;
            }

            bool DrawEnumField(const PropertyInfo &prop, void *instance)
            {
                const auto *enum_type = static_cast<const Enum *>(prop.GetType());
                u32 &raw_value = prop.Get<u32>(instance);
                const String &preview = enum_type->GetNameByIndex(raw_value);
                bool changed = false;
                if (ImGui::BeginCombo(prop.Name().c_str(), preview.c_str()))
                {
                    for (const String *name : enum_type->GetEnumNames())
                    {
                        if (name == nullptr)
                            continue;
                        const u32 enum_value = static_cast<u32>(enum_type->GetIndexByName(*name));
                        const bool selected = raw_value == enum_value;
                        if (ImGui::Selectable(name->c_str(), selected))
                        {
                            raw_value = enum_value;
                            changed = true;
                        }
                        if (selected)
                            ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                return changed;
            }

            bool DrawProperties(const Type *type, void *instance);

            bool DrawProperty(const PropertyInfo &prop, void *instance)
            {
                if (prop.IsConst())
                    return false;

                const Type *prop_type = prop.GetType();
                if (prop_type == nullptr)
                    return false;

                if (prop_type == StaticClass<f32>())
                    return DrawFloatField(prop.Name().c_str(), prop.Get<f32>(instance));
                if (prop_type == StaticClass<u32>())
                    return DrawU32Field(prop.Name().c_str(), prop.Get<u32>(instance));
                if (prop_type == StaticClass<String>())
                    return DrawStringField(prop.Name().c_str(), prop.Get<String>(instance));
                if (prop_type == StaticClass<Vector2f>())
                    return DrawVector2Field(prop.Name().c_str(), prop.Get<Vector2f>(instance));
                if (prop.TypeName() == "Color")
                    return DrawColorField(prop.Name().c_str(), prop.Get<Color>(instance));
                if (prop_type == StaticClass<Vector4f>())
                {
                    if (prop.MetaInfo().GetBool("IsColor"))
                        return DrawColorField(prop.Name().c_str(), prop.Get<Color>(instance));
                    return DrawVector4Field(prop.Name().c_str(), prop.Get<Vector4f>(instance));
                }
                if (prop_type->IsEnum())
                    return DrawEnumField(prop, instance);

                // For nested struct/object types, draw as a tree node
                if (prop_type->GetProperties().size() > 0)
                {
                    // Use Get<u8> to compute the address at the property offset
                    void *nested_instance = static_cast<void *>(&prop.Get<u8>(instance));
                    if (nested_instance == nullptr)
                    {
                        ImGui::TextDisabled("%s: %s (null)", prop.Name().c_str(), prop.TypeName().c_str());
                        return false;
                    }
                    bool changed = false;
                    if (ImGui::TreeNode(prop.Name().c_str()))
                    {
                        changed = DrawProperties(prop_type, nested_instance);
                        ImGui::TreePop();
                    }
                    return changed;
                }

                ImGui::TextDisabled("%s: %s", prop.Name().c_str(), prop.TypeName().c_str());
                return false;
            }

            bool DrawProperties(const Type *type, void *instance)
            {
                bool changed = false;
                for (auto *cur_type = type; cur_type != nullptr; cur_type = cur_type->BaseType())
                {
                    for (auto &prop : cur_type->GetProperties())
                    {
                        ImGui::PushID(prop.Name().c_str());
                        changed |= DrawProperty(prop, instance);
                        ImGui::PopID();
                    }
                }
                return changed;
            }

            // --- Resource list helpers ---

            /// A minimal filter query that searches asset name, path, and type name.
            struct AssetFilterQuery
            {
                String search_text;       ///< case-insensitive substring match
                const Type *type_filter = nullptr; ///< if non-null, only show assets of this type
            };

            bool PassesFilter(const AssetRecord &record, const AssetFilterQuery &query)
            {
                // Type filter
                if (query.type_filter != nullptr && record._type != query.type_filter)
                {
                    return false;
                }

                // Text search
                if (!query.search_text.empty())
                {
                    const String lower_search = [&]()
                    {
                        String s = query.search_text;
                        std::transform(s.begin(), s.end(), s.begin(), ::tolower);
                        return s;
                    }();

                    const String asset_name = [&]()
                    {
                        String s = record._name;
                        std::transform(s.begin(), s.end(), s.begin(), ::tolower);
                        return s;
                    }();

                    const String asset_path = [&]()
                    {
                        String s = record._uri;
                        std::transform(s.begin(), s.end(), s.begin(), ::tolower);
                        return s;
                    }();

                    if (asset_name.find(lower_search) == String::npos &&
                        asset_path.find(lower_search) == String::npos)
                        return false;
                }

                return true;
            }

            /// Collect all registered asset types for the type-filter combo.
            void CollectAssetTypes(std::vector<const Type *> &out_types)
            {
                auto &rm = AssetSystem::Get();
                std::set<const Type *> unique_types;
                for (const AssetRecord &record : rm.Database().Query())
                {
                    if (!record._sub_asset && record._type != nullptr)
                    {
                        unique_types.insert(record._type);
                    }
                }
                out_types.assign(unique_types.begin(), unique_types.end());
                // Sort by type name for stable UI
                std::sort(out_types.begin(), out_types.end(),
                          [](const Type *a, const Type *b)
                          { return a->Name() < b->Name(); });
            }
        } // namespace

        void ShowResourceBrowserWindow(bool *is_show, ResourceBrowserState &state)
        {
            if (is_show == nullptr || !*is_show)
            {
                state = {};
                return;
            }

            if (!ImGui::Begin("Resource Browser", is_show))
            {
                ImGui::End();
                return;
            }

            auto &rm = AssetSystem::Get();

            // --- Top bar: search + type filter ---
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
            ImGui::InputTextWithHint("##Search", "Filter by name or path...", state._search_buffer, sizeof(state._search_buffer));

            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);

            if (state._types_dirty)
            {
                state._cached_types.clear();
                CollectAssetTypes(state._cached_types);
                state._types_dirty = false;
            }

            if (ImGui::BeginCombo("##TypeFilter", state._type_filter_index < 0 ? "All Types" : state._cached_types[state._type_filter_index]->Name().c_str()))
            {
                if (ImGui::Selectable("All Types", state._type_filter_index < 0))
                {
                    state._type_filter_index = -1;
                    state._selected_index = -1;
                    state._selected_guid = Guid::EmptyGuid();
                }
                if (state._type_filter_index < 0)
                    ImGui::SetItemDefaultFocus();

                for (int i = 0; i < (int)state._cached_types.size(); ++i)
                {
                    const bool selected = (i == state._type_filter_index);
                    if (ImGui::Selectable(state._cached_types[i]->Name().c_str(), selected))
                    {
                        state._type_filter_index = i;
                        state._selected_index = -1;
                        state._selected_guid = Guid::EmptyGuid();
                    }
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            // Refresh button
            ImGui::SameLine();
            if (ImGui::Button("Refresh"))
            {
                state._types_dirty = true;
                state._selected_index = -1;
                state._selected_guid = Guid::EmptyGuid();
            }

            ImGui::Separator();

            // --- Build filtered asset list ---
            AssetFilterQuery query;
            query.search_text = state._search_buffer;
            if (state._type_filter_index >= 0 && state._type_filter_index < (int)state._cached_types.size())
                query.type_filter = state._cached_types[state._type_filter_index];

            Vector<AssetRecord> filtered_assets;
            for (const AssetRecord &record : rm.Database().Query())
            {
                if (!record._sub_asset && PassesFilter(record, query))
                {
                    filtered_assets.push_back(record);
                }
            }
            if (!state._selected_guid.IsEmpty() && std::none_of(filtered_assets.begin(), filtered_assets.end(), [&](const AssetRecord &record)
                { return record._guid == state._selected_guid; }))
            {
                state._selected_guid = Guid::EmptyGuid();
                state._selected_index = -1;
            }
            std::sort(filtered_assets.begin(), filtered_assets.end(), [](const AssetRecord &left, const AssetRecord &right)
            {
                return left._name < right._name;
            });

            auto selected_asset = rm.Database().Find(state._selected_guid);
            auto selected_object = rm.GetHandle<Object>(state._selected_guid).ResolveMutableSnapshot();

            // --- Two-column layout ---
            const float left_width = ImGui::GetContentRegionAvail().x * 0.4f;
            const float footer_height = ImGui::GetFrameHeightWithSpacing();

            // Left panel: asset list
            if (ImGui::BeginChild("AssetList", ImVec2(left_width, -footer_height), ImGuiChildFlags_Border))
            {
                for (int i = 0; i < (int)filtered_assets.size(); ++i)
                {
                    const AssetRecord &record = filtered_assets[i];

                    // Build display name: prefer _name, fall back to filename from _asset_path
                    auto display_name = record._name;
                    if (display_name.empty())
                        display_name = PathUtils::GetFileName(record._uri);
                    if (display_name.empty())
                        display_name = "(Unnamed)";

                    // Separate display text from ID to avoid empty-ID assertion
                    char selectable_label[640];
                    snprintf(selectable_label, sizeof(selectable_label), "%s###asset_%d", display_name.c_str(), i);

                    const bool is_selected = (i == state._selected_index && state._selected_guid == record._guid);
                    if (ImGui::Selectable(selectable_label, is_selected))
                    {
                        state._selected_index = i;
                        state._selected_guid = record._guid;
                        selected_asset = record;
                        selected_object = rm.GetHandle<Object>(record._guid).ResolveMutableSnapshot();
                    }

                    // Right-click context menu
                    if (ImGui::BeginPopupContextItem())
                    {
                        auto object = rm.GetHandle<Object>(record._guid).ResolveMutableSnapshot();
                        if (ImGui::MenuItem("Copy Path"))
                        {
                            auto path_str = record._uri;
                            ImGui::SetClipboardText(path_str.c_str());
                        }
                        if (object != nullptr && ImGui::MenuItem("Copy Object Name"))
                        {
                            ImGui::SetClipboardText(object->Name().c_str());
                        }
                        ImGui::EndPopup();
                    }

                    // Tooltip with full path
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::BeginTooltip();
                        auto path_str = record._uri;
                        ImGui::Text("Path: %s", path_str.c_str());
                        ImGui::Text("Type: %s", record._type ? record._type->Name().c_str() : "Unknown");
                        ImGui::Text("Domain: %d", (int)record._domain);
                        ImGui::EndTooltip();
                    }
                }

                if (filtered_assets.empty())
                    ImGui::TextDisabled("No resources match the filter.");
            }
            ImGui::EndChild();

            ImGui::SameLine();

            // Right panel: detail view
            if (ImGui::BeginChild("AssetDetail", ImVec2(0.0f, -footer_height), ImGuiChildFlags_Border))
            {
                if (selected_asset.has_value())
                {
                    // Header info
                    auto name_str = selected_asset->_name;
                    ImGui::TextUnformatted(name_str.c_str());
                    ImGui::SameLine();
                    ImGui::TextDisabled(" | %s", selected_asset->_type ? selected_asset->_type->Name().c_str() : "Unknown");

                    ImGui::Separator();

                    // Path info
                    auto path_str = selected_asset->_uri;
                    ImGui::TextDisabled("Path:");
                    ImGui::SameLine();
                    ImGui::TextUnformatted(path_str.c_str());

                    if (!selected_asset->_source_reference.empty())
                    {
                        auto addi_str = selected_asset->_source_reference;
                        ImGui::TextDisabled("Addi Info:");
                        ImGui::SameLine();
                        ImGui::TextUnformatted(addi_str.c_str());
                    }

                    ImGui::TextDisabled("Domain:");
                    ImGui::SameLine();
                    ImGui::Text("%d", (int)selected_asset->_domain);

                    ImGui::TextDisabled("GUID:");
                    ImGui::SameLine();
                    ImGui::TextUnformatted(selected_asset->_guid.ToString().c_str());

                    ImGui::TextDisabled("Object ID:");
                    ImGui::SameLine();
                    if (selected_object)
                    {
                        ImGui::Text("%llu", static_cast<unsigned long long>(selected_object->ID()));
                    }
                    else
                        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "(not loaded)");

                    // --- Sprite / Texture preview ---
                    {
                        using Render::Sprite;
                        using Render::Texture2D;
                        using Render::RenderTexture;

                        Sprite *sprite = nullptr;
                        RenderTexture *sprite_preview_rt = nullptr;
                        Texture2D *preview_tex = nullptr;

                        if (selected_asset->_type == StaticClass<Sprite>())
                        {
                            // Auto-load sprite if not loaded
                            if (selected_object == nullptr)
                            {
                                selected_object =
                                        AssetSystem::Get().LoadSnapshot<Sprite>(selected_asset->_uri);
                            }

                            sprite = dynamic_cast<Sprite *>(selected_object.get());
                            if (sprite)
                            {
                                // Generate preview via full rendering pipeline (matches actual render)
                                if (!state._sprite_previews.contains(sprite->ID()))
                                {
                                    Ref<RenderTexture> preview_rt;
                                    AssetPreviewGenerator::GeneratorSpriteSnapshot(AssetPreviewGenerator::kDynamicPreviewSize,
                                                                                    AssetPreviewGenerator::kDynamicPreviewSize,
                                                                                    sprite, preview_rt);
                                    if (preview_rt)
                                        state._sprite_previews[sprite->ID()] = preview_rt;
                                }
                                sprite_preview_rt = state._sprite_previews.contains(sprite->ID()) ? state._sprite_previews[sprite->ID()].get() : nullptr;
                            }
                        }
                        else if (selected_object)
                        {
                            // Fallback: if the object itself is a Texture2D, preview it directly
                            preview_tex = dynamic_cast<Texture2D *>(selected_object.get());
                        }

                        if (sprite_preview_rt || preview_tex)
                        {
                            bool is_sprite = sprite_preview_rt != nullptr;
                            auto *display_tex = is_sprite ? static_cast<Texture *>(sprite_preview_rt) : static_cast<Texture *>(preview_tex);
                            ImGui::SeparatorText(is_sprite ? "Sprite Preview" : "Texture Preview");

                            const f32 available_w = ImGui::GetContentRegionAvail().x;
                            const f32 preview_sz = std::min(available_w * 0.7f, 256.0f);
                            const f32 tex_aspect = display_tex->Width() > 0 && display_tex->Height() > 0
                                                       ? (f32)display_tex->Width() / (f32)display_tex->Height()
                                                       : 1.0f;
                            const f32 preview_h = preview_sz / tex_aspect;

                            // Ensure the render texture is in SRV state for ImGui sampling
                            if (sprite_preview_rt)
                                Render::ImGuiRenderer::Get().RecordImguiUsedTexture(sprite_preview_rt);

                            auto tex_handle = (ImTextureID)(uintptr_t)display_tex->GetNativeTextureHandle();
                            if (tex_handle)
                            {
                                ImGui::Image(tex_handle, ImVec2(preview_sz, preview_h));

                                // Sprite metadata
                                if (sprite)
                                {
                                    const Vector2f sprite_size = sprite->GetRenderSize();
                                    ImGui::TextDisabled("Size: %.1f x %.1f", sprite_size.x, sprite_size.y);
                                    ImGui::TextDisabled("Pivot: (%.2f, %.2f)", sprite->_pivot.x, sprite->_pivot.y);
                                    if (sprite->_border != Vector4f::kZero)
                                        ImGui::TextDisabled("Border: L%.0f R%.0f B%.0f T%.0f",
                                                            sprite->_border.x, sprite->_border.y,
                                                            sprite->_border.z, sprite->_border.w);
                                }
                                if (preview_tex)
                                    ImGui::TextDisabled("Texture: %dx%d", preview_tex->Width(), preview_tex->Height());
                            }
                        }
                    }

                    // Dependencies
                    const auto dependencies = selected_asset->_dependencies;
                    if (!dependencies.empty())
                    {
                        ImGui::SeparatorText("Dependencies");
                        for (size_t d = 0; d < dependencies.size(); ++d)
                        {
                            const auto &dep = dependencies[d];
                            ImGui::BulletText("[%zu] %s (type:%d)", d,
                                              dep._guid.ToString().c_str(), (int)dep._type);
                        }
                    }

                    ImGui::SeparatorText("Object Properties");

                    // Object property inspection
                    if (selected_object != nullptr)
                    {
                        const Type *obj_type = selected_object->GetType();
                        if (obj_type != nullptr)
                        {
                            auto session = rm.Authoring().BeginEdit(selected_asset->_guid);
                            if (session && session->_working)
                            {
                                if (DrawProperties(obj_type, session->_working.get()))
                                {
                                    String error;
                                    if (!rm.Authoring().PublishEdit(*session, error))
                                        LOG_ERROR("ResourceBrowser: publication failed: {}", error);
                                }
                            }
                            else
                            {
                                ImGui::BeginDisabled();
                                DrawProperties(obj_type, selected_object.get());
                                ImGui::EndDisabled();
                            }
                        }
                        else
                        {
                            ImGui::TextDisabled("Object has no registered type.");
                        }
                    }
                    else
                    {
                        ImGui::TextDisabled("Object not loaded. Use ResourceMgr::Load() to load it first.");
                    }
                }
                else
                {
                    ImGui::TextDisabled("Select a resource from the list to view its properties.");
                }
            }
            ImGui::EndChild();

            // --- Footer status bar ---
            char status[128];
            snprintf(status, sizeof(status), "%d assets registered | %d visible",
                     (int)rm.AssetNum(), (int)filtered_assets.size());
            ImGui::TextDisabled("%s", status);

            ImGui::End();
        }
    } // namespace Editor
} // namespace Ailu
