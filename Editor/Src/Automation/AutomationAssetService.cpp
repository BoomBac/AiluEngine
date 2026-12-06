#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationVfxService.h"
#include "Vfx/VfxAsset.h"

#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationReadModel.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetDocument.h"
#include "Scene/Scene.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Utils.h"

#include <format>
#include <stdexcept>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            String AssetName(const std::optional<AssetRecord> &asset)
            {
                if (!asset->_name.empty())
                    return asset->_name;
                const String path = asset->_uri;
                const size_t pos = path.find_last_of("/\\");
                return pos == String::npos ? path : path.substr(pos + 1);
            }

            String AssetTypeName(const std::optional<AssetRecord> &asset)
            {
                if (asset->_type != nullptr)
                {
                    return NormalizeTypeName(asset->_type->FullName());
                }
                return String{};
            }


        }// namespace

        void AutomationAssetService::Register(EditorAutomationRegistry &registry)
        {
            {
                AutomationMethodDesc desc;
                desc._name = "asset.save";
                desc._description = "Persist a registered project asset at the expected editing revision. Destructive, not undoable.";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("asset_guid", "Persistent asset GUID (or supply asset_path).", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("asset_path", "Registered project asset URI (or supply asset_guid).", EAutomationValueType::kString);
                desc._input_schema.AddParam("expected_revision", "Required editing revision from asset.inspect.", EAutomationValueType::kInteger, true);
                registry.Register("asset.save", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    const bool by_guid = arguments.contains("asset_guid"), by_path = arguments.contains("asset_path");
                    if (by_guid == by_path || !arguments.at("expected_revision").IsInt() || arguments.at("expected_revision").AsInt() < 0)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Supply one asset GUID or path and a nonnegative revision");
                    auto &resources = ResourceMgr::Get();
                    auto asset = by_guid ? resources.Database().Find(Guid(arguments.at("asset_guid").AsString()))
                                           : resources.Database().Find(arguments.at("asset_path").AsString());
                    if (!asset || asset->_domain != EAssetDomain::kProject)
                    {
                        return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Registered project asset not found");
                    }
                    if (ResourceMgr::Get().Authoring().EditState(asset->_guid)._revision != arguments.at("expected_revision").AsUInt())
                        return AutomationResult::Fail("asset_revision_conflict", "Asset changed before save");
                    bool saved = false;
                    String save_error;
                    if (asset->_type == SceneAssetDocument::StaticType())
                    {
                        SceneManagement::SceneMgr *scenes = nullptr;
                        try
                        {
                            scenes = &SceneManagement::SceneMgr::Get();
                        }
                        catch (const std::logic_error &)
                        {
                            return AutomationResult::Fail("asset_save_failed", "Scene save requires an active editing Scene owner");
                        }
                        auto *scene = scenes->ActiveScene();
                        if (!scene || scene->AssetGuid() != asset->_guid || scenes->IsPlaying() || scenes->IsSimulating() || scenes->IsTemporaryScene())
                        {
                            return AutomationResult::Fail("asset_save_failed", "Open the matching authored Scene in Edit mode before saving");
                        }
                        saved = scenes->SaveScene(*scene, &save_error);
                    }
                    else
                    {
                        saved = resources.Authoring().Save(asset->_guid);
                    }
                    if (!saved)
                    {
                        return AutomationResult::Fail("asset_save_failed", save_error.empty() ?
                            "Asset could not be persisted; it remains unsaved" : save_error);
                    }
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"saved", AutomationValue(true)},
                        {"asset_guid", AutomationValue(asset->_guid.ToString())}, {"revision", AutomationValue(ResourceMgr::Get().Authoring().EditState(asset->_guid)._revision)}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.query";
                desc._description = "Query project assets by name, type and path prefix.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("name", "Asset name substring filter.", EAutomationValueType::kString);
                desc._input_schema.AddParam("type", "Asset type filter (e.g. Ailu.Render.Material).", EAutomationValueType::kString);
                desc._input_schema.AddParam("path_prefix", "Asset path prefix filter.", EAutomationValueType::kString);
                desc._input_schema.AddParam("limit", "Maximum number of items.", EAutomationValueType::kInteger);
                registry.Register("asset.query", std::move(desc), HandleQuery);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.inspect";
                desc._description = "Inspect an asset by guid or path: metadata and reflected properties.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("asset_guid", "Persistent guid of the asset.", EAutomationValueType::kGuid);
                desc._input_schema.AddParam("asset_path", "Asset path (e.g. Assets/Materials/M.alasset).", EAutomationValueType::kString);
                registry.Register("asset.inspect", std::move(desc), HandleInspect);
            }
        }

        AutomationResult AutomationAssetService::HandleQuery(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const String name_filter = ReadStringMember(arguments, "name");
            const String type_filter = ReadStringMember(arguments, "type");
            const String path_prefix = ReadStringMember(arguments, "path_prefix");
            const i64 limit = ReadIntMember(arguments, "limit", 20);

            AutomationArray items;
            bool has_more = false;
            i64 count = 0;

            for (const AssetRecord &record : ResourceMgr::Get().Database().Query())
            {
                if (record._sub_asset)
                {
                    continue;
                }
                const String name = record._name.empty() ? PathUtils::GetFileName(record._uri) : record._name;
                const String type = record._type != nullptr ? NormalizeTypeName(record._type->FullName()) : String{};

                if (!name_filter.empty() && name.find(name_filter) == String::npos)
                {
                    continue;
                }
                if (!type_filter.empty() && type != type_filter)
                {
                    continue;
                }
                if (!path_prefix.empty())
                {
                    const String path = record._uri;
                    if (path.rfind(path_prefix, 0) != 0)
                        continue;
                }

                if (static_cast<i64>(items.size()) >= limit)
                {
                    has_more = true;
                    break;
                }

                AutomationObject item;
                item.emplace("asset_guid", AutomationValue(record._guid.ToString()));
                item.emplace("name", AutomationValue(name));
                item.emplace("type", AutomationValue(type));
                item.emplace("path", AutomationValue(record._uri));
                items.emplace_back(AutomationValue(std::move(item)));
                ++count;
            }

            AutomationObject result;
            result.emplace("items", AutomationValue(std::move(items)));
            result.emplace("has_more", AutomationValue(has_more));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationAssetService::HandleInspect(EditorAutomationContext &, const AutomationObject &arguments)
        {
            std::optional<AssetRecord> asset;

            if (const auto it = arguments.find("asset_guid"); it != arguments.end())
            {
                const Guid guid(it->second.AsString());
                if (!guid.IsValid() || guid.IsEmpty())
                    return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "asset_guid is missing or invalid");
                asset = ResourceMgr::Get().Database().Find(guid);
                if (!asset)
                    return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "asset not found");
            }
            else if (const auto it = arguments.find("asset_path"); it != arguments.end())
            {
                asset = ResourceMgr::Get().Database().Find(it->second.AsString());
                if (!asset)
                    return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "asset not found");
            }
            else
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_guid or asset_path is required");
            }

            AutomationObject result;
            if (asset->_type == VfxAsset::StaticType()) return AutomationVfxService::Inspect(asset->_guid);
            const auto object = ResourceMgr::Get().GetRef<Object>(asset->_guid);
            result.emplace("asset_guid", AutomationValue(asset->_guid.ToString()));
            result.emplace("revision", AutomationValue(static_cast<u64>(ResourceMgr::Get().Authoring().EditState(asset->_guid)._revision)));
            result.emplace("name", AutomationValue(AssetName(asset)));
            result.emplace("type", AutomationValue(AssetTypeName(asset)));
            result.emplace("path", AutomationValue(asset->_uri));

            const String type_name = AssetTypeName(asset);
            if (object != nullptr)
            {
                const IAutomationTypeAdapter *adapter = AutomationAdapterRegistry::Get().Resolve(type_name);
                if (adapter != nullptr)
                {
                    AutomationObject properties;
                    for (const String &path : AutomationReadablePaths(adapter, type_name))
                    {
                        AutomationResult value = adapter->ReadProperty(type_name, object.get(), path);
                        if (value._success)
                            properties.emplace(path, std::move(value._data));
                    }
                    result.emplace("properties", AutomationValue(std::move(properties)));
                }
            }

            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }
    }// namespace Editor
}// namespace Ailu
