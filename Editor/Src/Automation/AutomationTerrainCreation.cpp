#include "Automation/AutomationTerrainService.h"
#include "Assets/AssetDatabase.h"

#include "Assets/AssetEditor.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Terrain/TerrainAuthoring.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <filesystem>
#include <utility>
#include <stdexcept>

namespace Ailu::Editor
{
    namespace
    {
        constexpr const char *kBaseLayerGuid = "992f00f3-6d3f-4eb2-8f37-c55cb35c82ad";

        AutomationResult CreationFailure(String code, String message, String path = {})
        {
            auto error = AutomationError::Make(std::move(code), std::move(message));
            if (!path.empty())
                error._details.emplace("path", AutomationValue(std::move(path)));
            return AutomationResult::Fail(std::move(error));
        }

        bool CanonicalGuid(StringView text)
        {
            if (text.size() != 36u)
                return false;
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                if (separator ? text[index] != '-' : !std::isxdigit(static_cast<unsigned char>(text[index])))
                    return false;
            }
            return true;
        }

        AutomationResult CheckCreationOwner()
        {
            const auto *resources = AssetSystem::TryGet();
            if (!resources || !resources->Database().IsOwnerThread())
                return CreationFailure("unsupported_mode", "Terrain asset creation requires the active asset owner thread");
            return AutomationResult::Ok();
        }

        bool ValidHeightResolution(u32 resolution)
        {
            return resolution == 129u || resolution == 257u || resolution == 513u || resolution == 1025u || resolution == 2049u;
        }
    }

    void AutomationTerrainService::AddCreateSchema(AutomationSchema &schema)
    {
        auto &terrain = schema.AddParam("terrain", "Terrain configuration; X/Z and height are meters, height samples include endpoints.",
                                        EAutomationValueType::kObject);
        terrain._strict = true;
        for (const char *name : {"size_x", "size_z"})
        {
            auto &field = terrain.AddField(name, "Physical axis extent in meters; default 1024.", EAutomationValueType::kFloat);
            field._strict = true;
            field.SetRange(1.0, 32768.0);
        }
        for (const char *name : {"height_resolution_x", "height_resolution_z"})
        {
            auto &field = terrain.AddField(name, "Endpoint-inclusive samples: 129,257,513,1025,2049; default 1025.", EAutomationValueType::kInteger);
            field._strict = true;
            field.SetRange(129.0, 2049.0);
        }
        for (const char *name : {"weight_resolution_x", "weight_resolution_z"})
        {
            auto &field = terrain.AddField(name, "Cell-centered texels; must equal matching height resolution minus one.", EAutomationValueType::kInteger);
            field._strict = true;
            field.SetRange(128.0, 2048.0);
        }
        auto &height = terrain.AddField("base_height", "Initial height in meters; default zero.", EAutomationValueType::kFloat);
        height._strict = true;
        height.SetRange(-10000.0, 10000.0);
        auto &layers = terrain.AddField("layers", "One to four stable GUID material layers; omitted selects a fixed default base layer.",
                                       EAutomationValueType::kObject, false, true);
        layers._strict = true;
        layers._min_items = 1u;
        layers._max_items = 4u;
        auto &guid = layers.AddField("guid", "Stable material layer GUID, independent from texture identities.", EAutomationValueType::kGuid, true);
        guid._strict = true;
        auto &name = layers.AddField("name", "Layer label; at most 4096 UTF-8 bytes.", EAutomationValueType::kString);
        name._strict = true;
        for (const char *channel : {"albedo_guid", "normal_guid", "mask_guid"})
        {
            auto &field = layers.AddField(channel, "Registered runtime Texture2D GUID; empty selects the default material input.", EAutomationValueType::kGuid);
            field._strict = true;
        }
        auto &tile_size = layers.AddField("tile_size", "Texture repetition length in meters; default 4.", EAutomationValueType::kFloat);
        tile_size._strict = true;
        tile_size.SetRange(0.001, 32768.0);
        auto &roughness = layers.AddField("roughness", "Default surface roughness; default 0.8.", EAutomationValueType::kFloat);
        roughness._strict = true;
        roughness.SetRange(0.0, 1.0);
        auto &normal_strength = layers.AddField("normal_strength", "Normal map intensity; default 1.", EAutomationValueType::kFloat);
        normal_strength._strict = true;
        normal_strength.SetRange(0.0, 16.0);
    }

    AutomationResult AutomationTerrainService::PrepareCreate(const AutomationObject &arguments, Ref<TerrainAsset> &candidate)
    {
        const auto owner = CheckCreationOwner();
        if (!owner._success)
            return owner;
        for (const auto &[field, value] : arguments)
        {
            (void)value;
            if (field != "kind" && field != "asset_path" && field != "terrain")
                return CreationFailure("invalid_argument", "Unknown Terrain asset.create field: " + field, field);
        }
        if (ReadStringMember(arguments, "kind") != "terrain")
            return CreationFailure("invalid_argument", "kind must be terrain", "kind");
        const auto path_it = arguments.find("asset_path");
        String uri;
        if (path_it == arguments.end() || !path_it->second.IsString() || path_it->second.AsString().size() > 4096u ||
            !path_it->second.AsString().starts_with("project://") ||
            !AssetStorage::NormalizeUri(path_it->second.AsString(), uri, EAssetDomain::kProject) || !uri.starts_with("project://") ||
            !uri.ends_with(".alasset"))
            return CreationFailure("path_not_allowed",
                                   "Terrain creation requires an explicit project://*.alasset URI within the mounted project", "asset_path");
        AutomationSchema schema;
        AddCreateSchema(schema);
        const auto terrain_it = arguments.find("terrain");
        const AutomationObject empty;
        const AutomationObject *body = &empty;
        if (terrain_it != arguments.end())
        {
            String error;
            if (!ValidateAutomationValue(*schema.Find("terrain"), terrain_it->second, error))
                return CreationFailure("invalid_argument", std::move(error), "terrain");
            body = &terrain_it->second.AsObject();
        }
        TerrainData data;
        data._size = {static_cast<f32>(ReadFloatMember(*body, "size_x", 1024.0)), static_cast<f32>(ReadFloatMember(*body, "size_z", 1024.0))};
        data._height_resolution = {static_cast<u32>(ReadIntMember(*body, "height_resolution_x", 1025)),
                                   static_cast<u32>(ReadIntMember(*body, "height_resolution_z", 1025))};
        if (!ValidHeightResolution(data._height_resolution.x) || !ValidHeightResolution(data._height_resolution.y))
            return CreationFailure("invalid_argument", "Each height resolution must be 129,257,513,1025 or 2049", "terrain.height_resolution");
        data._weight_resolution = {static_cast<u32>(ReadIntMember(*body, "weight_resolution_x", data._height_resolution.x - 1u)),
                                   static_cast<u32>(ReadIntMember(*body, "weight_resolution_z", data._height_resolution.y - 1u))};
        u64 height_count = 0u, weight_bytes = 0u;
        String error;
        if (!ValidateTerrainLayout(data, height_count, weight_bytes, &error))
            return CreationFailure("invalid_argument", std::move(error), "terrain");
        const auto layers_it = body->find("layers");
        if (layers_it == body->end())
            data._layers.push_back({Guid(kBaseLayerGuid), "Base"});
        else
        {
            const auto &layers = layers_it->second.AsArray();
            for (size_t index = 0u; index < layers.size(); ++index)
            {
                const auto &layer_body = layers[index].AsObject();
                const String prefix = std::format("terrain.layers[{}]", index);
                const String guid_text = ReadStringMember(layer_body, "guid");
                if (!CanonicalGuid(guid_text))
                    return CreationFailure("invalid_argument", "Layer requires a canonical 8-4-4-4-12 hexadecimal GUID", prefix + ".guid");
                TerrainLayer layer;
                layer._guid = Guid(guid_text);
                layer._name = ReadStringMember(layer_body, "name", "Layer " + std::to_string(index));
                if (layer._name.size() > 4096u)
                    return CreationFailure("budget_exceeded", "Layer name exceeds 4096 UTF-8 bytes", prefix + ".name");
                if (std::any_of(data._layers.begin(), data._layers.end(), [&](const auto &previous) { return previous._guid == layer._guid; }))
                    return CreationFailure("invalid_argument", "Layer GUIDs must be unique", prefix + ".guid");
                const std::pair<const char *, Guid *> channels[] = {
                    {"albedo_guid", &layer._albedo}, {"normal_guid", &layer._normal}, {"mask_guid", &layer._mask}};
                for (const auto &[channel, destination] : channels)
                {
                    const String reference = ReadStringMember(layer_body, channel);
                    if (reference.empty())
                        continue;
                    if (!CanonicalGuid(reference))
                        return CreationFailure("invalid_argument", "Texture reference must be a canonical GUID or empty", prefix + "." + channel);
                    const Guid texture_guid(reference);
                    const auto metadata = AssetSystem::Get().Database().Find(texture_guid);
                    if (!metadata || metadata->_type != Render::Texture2D::StaticType() || metadata->_domain == EAssetDomain::kEditor)
                        return CreationFailure("dependency_missing", "Layer texture requires registered runtime Texture2D metadata", prefix + "." + channel);
                    *destination = metadata->_guid;
                }
                layer._tile_size = static_cast<f32>(ReadFloatMember(layer_body, "tile_size", 4.0));
                layer._roughness = static_cast<f32>(ReadFloatMember(layer_body, "roughness", 0.8));
                layer._normal_strength = static_cast<f32>(ReadFloatMember(layer_body, "normal_strength", 1.0));
                data._layers.push_back(std::move(layer));
            }
        }
        // Layout and all layer/reference metadata are checked before allocating authoritative arrays. No asset is published here.
        const f32 base_height = static_cast<f32>(ReadFloatMember(*body, "base_height", 0.0));
        data._heights.assign(static_cast<size_t>(height_count), base_height);
        data._weights.assign(static_cast<size_t>(weight_bytes), 0u);
        for (size_t index = 0u; index < data._weights.size(); index += 4u)
            data._weights[index] = 255u;
        String asset_name = uri.substr(uri.find_last_of('/') + 1u);
        asset_name.resize(asset_name.size() - 8u);
        auto prepared = MakeRef<TerrainAsset>(asset_name);
        if (!prepared->SetData(std::move(data), &error))
            return CreationFailure("invalid_argument", std::move(error), "terrain");
        candidate = std::move(prepared);
        return AutomationResult::Ok();
    }

    AutomationResult AutomationTerrainService::Create(EditorAutomationContext &context, const AutomationObject &arguments)
    {
        if (!context._policy || !context._policy->Allows(EAutomationPermission::kSafeWrite))
            return CreationFailure("permission_denied", "Terrain asset creation requires the trusted host safe_write grant");
        const auto owner = CheckCreationOwner();
        if (!owner._success)
            return owner;
        auto &resources = AssetSystem::Get();
        try
        {
            const auto &scenes = SceneManagement::SceneMgr::Get();
            if (scenes.IsPlaying() || scenes.IsSimulating())
                return CreationFailure("unsupported_mode", "Terrain asset creation is available only in Edit mode");
        }
        catch (const std::logic_error &)
        {
            if (!resources.IsCpuOnly())
                return CreationFailure("unsupported_mode", "Editor scene services are unavailable for Edit-mode authoring");
        }
        Ref<TerrainAsset> candidate;
        const auto prepared = PrepareCreate(arguments, candidate);
        if (!prepared._success)
            return prepared;
        String uri, error;
        Path system_path;
        if (!resources.Authoring().ResolveWritablePath(ReadStringMember(arguments, "asset_path"), uri, system_path, error) ||
            !uri.starts_with("project://") || !uri.ends_with(".alasset"))
            return CreationFailure("path_not_allowed", "Terrain requires a writable contained project://*.alasset URI: " + error, "asset_path");
        std::error_code file_error;
        const bool exists = std::filesystem::exists(system_path, file_error);
        if (file_error)
            return CreationFailure("save_failed", "Terrain target existence could not be checked", "asset_path");
        if (exists || resources.Database().Find(uri))
            return CreationFailure("asset_exists", "Terrain creation never overwrites an existing catalog entry or project file", "asset_path");
        const auto created = resources.Authoring().CreateAndSave(uri, candidate, false);
        if (!created._success)
            return CreationFailure(created._code.empty() ? "save_failed" : created._code, created._message, "asset_path");
        auto inspected = Inspect(created._guid);
        if (!inspected._success)
        {
            inspected._error._details.emplace("created", AutomationValue(true));
            inspected._error._details.emplace("asset_guid", AutomationValue(created._guid.ToString()));
            inspected._error._details.emplace("asset_path", AutomationValue(uri));
            inspected._error._details.emplace("persistence", AutomationValue("saved"));
            return inspected;
        }
        auto &result = inspected._data.EnsureObject();
        const auto dependencies = resources.Database().GetDependencies(created._guid);
        const char *dependency_status = dependencies._state == EAssetDependencyState::kComplete ? "complete" :
                                         dependencies._state == EAssetDependencyState::kError ? "failed" : "unknown";
        result["asset_guid"] = AutomationValue(created._guid.ToString());
        result["asset_path"] = AutomationValue(uri);
        result["kind"] = AutomationValue("terrain");
        result["type"] = AutomationValue("Ailu.TerrainAsset");
        result["created"] = AutomationValue(true);
        result["creation_undoable"] = AutomationValue(false);
        result["persistence"] = AutomationValue("saved");
        result["dependency_status"] = AutomationValue(dependency_status);
        result["dependency_count"] = AutomationValue(static_cast<u64>(dependencies._dependencies.size()));
        return inspected;
    }
}
