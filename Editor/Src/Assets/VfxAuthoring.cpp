#include "Objects/JsonArchive.h"
#include "Assets/VfxAuthoring.h"
#include "Objects/Object.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetDatabase.h"
#include <algorithm>
#include <format>
#include <initializer_list>
#include <unordered_set>

#include "Assets/AssetRegistry.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxDependencies.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

namespace Ailu::Editor::VfxAuthoring
{
    namespace
    {
        using JsonDocument = rapidjson::Document;
        using JsonValue = rapidjson::Value;
        using JsonAllocator = rapidjson::Document::AllocatorType;

        Result Failure(String code, String message, Vector<VfxDiagnostic> diagnostics = {})
        {
            Result result;
            result._code = std::move(code);
            result._message = std::move(message);
            result._diagnostics = std::move(diagnostics);
            return result;
        }

        JsonValue *FindById(JsonValue &array, StringView id)
        {
            if (!array.IsArray()) return nullptr;
            for (JsonValue &item: array.GetArray())
            {
                if (!item.IsObject()) continue;
                const auto found = item.FindMember("id");
                if (found != item.MemberEnd() && found->value.IsString() && StringView(found->value.GetString()) == id) return &item;
            }
            return nullptr;
        }

        JsonValue *FindEmitter(JsonValue &document, StringView id)
        {
            auto emitters = document.FindMember("emitters");
            return emitters != document.MemberEnd() ? FindById(emitters->value, id) : nullptr;
        }

        bool ReadId(const AutomationObject &operation, const char *name, String &out)
        {
            const auto found = operation.find(name);
            if (found == operation.end() || !found->second.IsString()) return false;
            out = found->second.AsString();
            return Guid(out).IsValid();
        }

        bool ReadIndex(const AutomationObject &operation, const char *name, size_t &out)
        {
            const auto found = operation.find(name);
            if (found == operation.end() || !found->second.IsInt()) return false;
            const i64 value = found->second.AsInt();
            if (value < 0) return false;
            out = static_cast<size_t>(value);
            return true;
        }

        bool ApplySet(JsonDocument &document, const AutomationObject &operation, JsonAllocator &allocator, String &error)
        {
            String emitter_id;
            const auto path_it = operation.find("path");
            const auto value_it = operation.find("value");
            if (!ReadId(operation, "emitter_id", emitter_id) || path_it == operation.end() || !path_it->second.IsString() || value_it == operation.end())
            {
                error = "set requires emitter_id, path and value";
                return false;
            }
            JsonValue *target = FindEmitter(document, emitter_id);
            const auto renderer_it = operation.find("renderer_id");
            if (renderer_it != operation.end())
            {
                if (!renderer_it->second.IsString() || target == nullptr || !target->IsObject() || !target->HasMember("renderers"))
                {
                    error = "renderer_id requires a valid emitter and renderer array";
                    return false;
                }
                target = FindById((*target)["renderers"], renderer_it->second.AsString());
                if (target == nullptr)
                {
                    error = "renderer_id does not exist";
                    return false;
                }
            }
            if (target == nullptr)
            {
                error = "emitter_id does not exist";
                return false;
            }
            String path = path_it->second.AsString();
            size_t start = 0u;
            while (true)
            {
                const size_t dot = path.find('.', start);
                const String key = path.substr(start, dot == String::npos ? dot : dot - start);
                if (key.empty() || key == "id" || key == "runtime" || key == "renderers")
                {
                    error = "path is not an editable VFX field";
                    return false;
                }
                if (dot == String::npos)
                {
                    const bool optional_bounds = start == 0u && key == "bounds" && renderer_it == operation.end();
                    const bool optional_world_module = renderer_it == operation.end() && (path == "update.wind_strength" || path == "update.collision_plane");
                    const bool optional_medium = renderer_it != operation.end() && path == "medium_fog";
                    const bool optional_field = optional_bounds || optional_world_module || optional_medium;
                    if (!target->IsObject() || (!target->HasMember(key.c_str()) && !optional_field))
                    {
                        error = "path does not name a supported field";
                        return false;
                    }
                    AutomationValue value = value_it->second;
                    const String value_json = AutomationJson::Write(value);
                    JsonDocument replacement;
                    replacement.Parse<rapidjson::kParseFullPrecisionFlag>(value_json.c_str(), value_json.size());
                    if (replacement.HasParseError())
                    {
                        error = "value could not be encoded as JSON";
                        return false;
                    }
                    auto member = target->FindMember(key.c_str());
                    if (optional_field && replacement.IsNull())
                    {
                        if (member != target->MemberEnd())
                            target->RemoveMember(member);
                    }
                    else if (member == target->MemberEnd())
                    {
                        JsonValue name;
                        name.SetString(key.c_str(), static_cast<rapidjson::SizeType>(key.size()), allocator);
                        JsonValue bounds;
                        bounds.CopyFrom(replacement, allocator);
                        target->AddMember(name, bounds, allocator);
                    }
                    else
                        member->value.CopyFrom(replacement, allocator);
                    return true;
                }
                if (!target->IsObject() || !target->HasMember(key.c_str()))
                {
                    error = "path does not name a supported field";
                    return false;
                }
                target = &(*target)[key.c_str()];
                start = dot + 1u;
            }
        }

        void ReorderArray(JsonValue::Array items, rapidjson::SizeType source, rapidjson::SizeType destination)
        {
            while (source < destination)
            {
                items[source].Swap(items[source + 1]);
                ++source;
            }
            while (source > destination)
            {
                items[source].Swap(items[source - 1]);
                --source;
            }
        }

        bool ApplyOperation(JsonDocument &document, const AutomationObject &operation, JsonAllocator &allocator, String &error)
        {
            const auto op_it = operation.find("op");
            if (op_it == operation.end() || !op_it->second.IsString())
            {
                error = "operation requires string op";
                return false;
            }
            const String op = op_it->second.AsString();
            Vector<StringView> allowed;
            if (op == "set_effect_seed")
                allowed = {"op", "seed"};
            else if (op == "add_event" || op == "replace_event")
                allowed = {"op", "event"};
            else if (op == "remove_event")
                allowed = {"op", "event_id"};
            else if (op == "add_parameter" || op == "replace_parameter")
                allowed = {"op", "parameter"};
            else if (op == "remove_parameter") allowed = {"op", "parameter_id"};
            else if (op == "set") allowed = {"op", "emitter_id", "renderer_id", "path", "value"};
            else if (op == "add_emitter")
                allowed = {"op", "emitter"};
            else if (op == "remove_emitter" || op == "duplicate_emitter")
                allowed = {"op", "emitter_id"};
            else if (op == "reorder_emitter")
                allowed = {"op", "emitter_id", "index"};
            else if (op == "add_renderer")
                allowed = {"op", "emitter_id", "renderer"};
            else if (op == "remove_renderer" || op == "duplicate_renderer")
                allowed = {"op", "emitter_id", "renderer_id"};
            else if (op == "reorder_renderer")
                allowed = {"op", "emitter_id", "renderer_id", "index"};
            else
            {
                error = "unsupported VFX patch operation";
                return false;
            }
            for (const auto &[key, value]: operation)
            {
                (void) value;
                if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
                {
                    error = "unknown operation field: " + key;
                    return false;
                }
            }
            if (op == "set_effect_seed")
            {
                const auto seed = operation.find("seed");
                if (seed == operation.end() || !seed->second.IsInt())
                {
                    error = "set_effect_seed requires seed as a u64 JSON integer";
                    return false;
                }
                // Preserve the raw integer through JSON; AsInt/f64 would narrow valid seeds above INT64_MAX/2^53.
                const String json = AutomationJson::Write(seed->second);
                JsonDocument candidate;
                candidate.Parse<rapidjson::kParseFullPrecisionFlag>(json.c_str(), json.size());
                if (candidate.HasParseError() || !candidate.IsUint64())
                {
                    error = "set_effect_seed requires seed as a u64 JSON integer";
                    return false;
                }
                document["seed"].CopyFrom(candidate, allocator);
                return true;
            }
            const bool event_operation = op == "add_event" || op == "replace_event" || op == "remove_event";
            if (event_operation || op == "add_parameter" || op == "replace_parameter" || op == "remove_parameter")
            {
                const char *array_name = event_operation ? "events" : "parameters";
                const char *item_name = event_operation ? "event" : "parameter";
                const char *id_name = event_operation ? "event_id" : "parameter_id";
                const bool add = op.starts_with("add_");
                const bool remove = op.starts_with("remove_");
                auto values = document.FindMember(array_name);
                if (values == document.MemberEnd() || !values->value.IsArray())
                {
                    error = String("effect has no ") + array_name + " array";
                    return false;
                }
                auto &items = values->value;
                if (remove)
                {
                    String id;
                    if (!ReadId(operation, id_name, id))
                    {
                        error = String("remove requires a valid stable ") + id_name;
                        return false;
                    }
                    auto *found = FindById(items, id);
                    if (!found)
                    {
                        error = String(id_name) + " does not exist";
                        return false;
                    }
                    auto array = items.GetArray();
                    array.Erase(array.Begin() + std::distance(&array[0], found));
                    return true;
                }
                const auto item = operation.find(item_name);
                if (item == operation.end() || !item->second.IsObject())
                {
                    error = String(item_name) + " operation requires a typed object";
                    return false;
                }
                const String json = AutomationJson::Write(item->second);
                JsonDocument candidate;
                candidate.Parse<rapidjson::kParseFullPrecisionFlag>(json.c_str(), json.size());
                if (candidate.HasParseError() || !candidate.IsObject())
                {
                    error = String(item_name) + " is not a valid JSON object";
                    return false;
                }
                if (!candidate.HasMember("id") && add)
                    candidate.AddMember("id", JsonValue(Guid::Generate().ToString().c_str(), allocator), allocator);
                if (!candidate.HasMember("id") || !candidate["id"].IsString())
                {
                    error = String(item_name) + " requires a stable id";
                    return false;
                }
                auto *found = FindById(items, candidate["id"].GetString());
                if (add && !found)
                    items.PushBack(JsonValue(candidate, allocator), allocator);
                else if (!add && found)
                    found->CopyFrom(candidate, allocator);
                else
                {
                    error = "add requires a new stable id; replace requires an existing stable id";
                    return false;
                }
                return true;
            }
            if (op == "set") return ApplySet(document, operation, allocator, error);

            String emitter_id;
            if (op == "add_renderer" || op == "remove_renderer" || op == "duplicate_renderer" || op == "reorder_renderer")
            {
                if (!ReadId(operation, "emitter_id", emitter_id))
                {
                    error = "renderer operation requires a valid emitter_id";
                    return false;
                }
                JsonValue *emitter = FindEmitter(document, emitter_id);
                if (emitter == nullptr || !emitter->IsObject() || !emitter->HasMember("renderers") || !(*emitter)["renderers"].IsArray())
                {
                    error = "emitter has no renderer array";
                    return false;
                }
                JsonValue &renderers = (*emitter)["renderers"];
                if (op == "add_renderer")
                {
                    const auto renderer_it = operation.find("renderer");
                    if (renderer_it == operation.end() || !renderer_it->second.IsObject())
                    {
                        error = "add_renderer requires renderer object";
                        return false;
                    }
                    JsonDocument added;
                    const String json = AutomationJson::Write(renderer_it->second);
                    added.Parse<rapidjson::kParseFullPrecisionFlag>(json.c_str(), json.size());
                    if (!added.HasParseError() && added.IsObject() && !added.HasMember("id"))
                        added.AddMember("id", JsonValue(Guid::Generate().ToString().c_str(), allocator), allocator);
                    const auto added_id = added.IsObject() ? added.FindMember("id") : added.MemberEnd();
                    if (added.HasParseError() || !added.IsObject() || added_id == added.MemberEnd() || !added_id->value.IsString() ||
                        FindById(renderers, added_id->value.GetString()) != nullptr)
                    {
                        error = "renderer must have a unique stable id";
                        return false;
                    }
                    renderers.PushBack(JsonValue(added, allocator), allocator);
                    return true;
                }
                String renderer_id;
                if (!ReadId(operation, "renderer_id", renderer_id))
                {
                    error = "renderer operation requires a valid renderer_id";
                    return false;
                }
                JsonValue *renderer = FindById(renderers, renderer_id);
                if (renderer == nullptr)
                {
                    error = "renderer_id does not exist";
                    return false;
                }
                auto items = renderers.GetArray();
                const size_t index = static_cast<size_t>(renderer - &items[0]);
                if (op == "remove_renderer")
                {
                    if (items.Size() <= 1u)
                    {
                        error = "an emitter must keep at least one renderer";
                        return false;
                    }
                    items.Erase(items.Begin() + static_cast<rapidjson::SizeType>(index));
                    return true;
                }
                if (op == "duplicate_renderer")
                {
                    JsonDocument duplicate;
                    duplicate.CopyFrom(*renderer, allocator);
                    duplicate["id"].SetString(Guid::Generate().ToString().c_str(), allocator);
                    items.PushBack(JsonValue(duplicate, allocator), allocator);
                    return true;
                }
                size_t destination = 0u;
                if (!ReadIndex(operation, "index", destination) || destination >= items.Size())
                {
                    error = "reorder_renderer index is outside the renderer array";
                    return false;
                }
                ReorderArray(items, static_cast<rapidjson::SizeType>(index), static_cast<rapidjson::SizeType>(destination));
                return true;
            }

            auto emitters = document.FindMember("emitters");
            if (emitters == document.MemberEnd() || !emitters->value.IsArray())
            {
                error = "effect has no emitter array";
                return false;
            }
            if (op == "add_emitter")
            {
                const auto value_it = operation.find("emitter");
                if (value_it == operation.end() || !value_it->second.IsObject())
                {
                    error = "add_emitter requires emitter object";
                    return false;
                }
                JsonDocument added;
                const String json = AutomationJson::Write(value_it->second);
                added.Parse<rapidjson::kParseFullPrecisionFlag>(json.c_str(), json.size());
                if (added.HasParseError() || !added.IsObject())
                {
                    error = "emitter must be valid JSON object";
                    return false;
                }
                if (!added.HasMember("id")) added.AddMember("id", JsonValue(Guid::Generate().ToString().c_str(), allocator), allocator);
                const auto added_id = added.FindMember("id");
                if (added_id == added.MemberEnd() || !added_id->value.IsString() || FindById(emitters->value, added_id->value.GetString()) != nullptr)
                {
                    error = "emitter must have a unique stable id";
                    return false;
                }
                emitters->value.PushBack(JsonValue(added, allocator), allocator);
                return true;
            }
            if (!ReadId(operation, "emitter_id", emitter_id))
            {
                error = "operation requires a valid emitter_id";
                return false;
            }
            JsonValue *emitter = FindById(emitters->value, emitter_id);
            if (emitter == nullptr)
            {
                error = "emitter_id does not exist";
                return false;
            }
            auto items = emitters->value.GetArray();
            const size_t index = static_cast<size_t>(emitter - &items[0]);
            if (op == "remove_emitter")
            {
                items.Erase(items.Begin() + static_cast<rapidjson::SizeType>(index));
                return true;
            }
            if (op == "duplicate_emitter")
            {
                JsonDocument duplicate;
                duplicate.CopyFrom(*emitter, allocator);
                duplicate["id"].SetString(Guid::Generate().ToString().c_str(), allocator);
                items.PushBack(JsonValue(duplicate, allocator), allocator);
                return true;
            }
            if (op == "reorder_emitter")
            {
                size_t destination = 0u;
                if (!ReadIndex(operation, "index", destination) || destination >= items.Size())
                {
                    error = "reorder_emitter index is outside the emitter array";
                    return false;
                }
                ReorderArray(items, static_cast<rapidjson::SizeType>(index), static_cast<rapidjson::SizeType>(destination));
                return true;
            }
            error = "unsupported VFX patch operation";
            return false;
        }

        bool ValidateResourceReferencesImpl(const VfxEffectDesc &description, String &error)
        {
            for (size_t emitter_index = 0u; emitter_index < description._emitters.size(); ++emitter_index)
            {
                const VfxEmitterDesc &emitter = description._emitters[emitter_index];
                for (size_t renderer_index = 0u; renderer_index < emitter._renderers.size(); ++renderer_index)
                {
                    const VfxRendererDesc &renderer = emitter._renderers[renderer_index];
                    if (!renderer._mesh_guid.IsEmpty())
                    {
                        const auto mesh = AssetSystem::Get().Database().Find(renderer._mesh_guid);
                        if (!mesh || mesh->_type != Render::Mesh::StaticType())
                        {
                            error = std::format("emitters[{}].renderers[{}].mesh_guid must refer to a registered Mesh asset", emitter_index,
                                                renderer_index);
                            return false;
                        }
                    }
                    if (!renderer._material_guid.IsEmpty())
                    {
                        const auto material = AssetSystem::Get().Database().Find(renderer._material_guid);
                        if (!material || material->_type != Render::Material::StaticType())
                        {
                            error = std::format("emitters[{}].renderers[{}].material_guid must refer to a registered Material asset", emitter_index,
                                                renderer_index);
                            return false;
                        }
                    }
                    if (!renderer._texture_guid.IsEmpty())
                    {
                        const auto texture = AssetSystem::Get().Database().Find(renderer._texture_guid);
                        if (!texture || texture->_type != Render::Texture2D::StaticType())
                        {
                            error = std::format("emitters[{}].renderers[{}].texture_guid must refer to a registered Texture2D asset", emitter_index,
                                                renderer_index);
                            return false;
                        }
                    }
                }
            }
            return true;
        }

        bool ValidateChildReferences(const Guid &root_guid, const VfxEffectDesc &description, VfxCodecResult &validation)
        {
            auto &resources = AssetSystem::Get();
            const VfxDescriptionResolver resolver = [&](const Guid &guid, VfxEffectDesc &child, String &error)
            {
                const auto record = resources.Database().Find(guid);
                if (!record || record->_type != VfxAsset::StaticType())
                {
                    error = "Child GUID must refer to a registered VfxAsset";
                    return false;
                }
                if (const auto snapshot = resources.GetHandle<VfxAsset>(guid).Resolve())
                {
                    child = snapshot->GetDescription();
                    return true;
                }
                return ReadVfxAssetDescription(resources.Database(), resources.Storage(), guid, child, error);
            };
            return ValidateVfxChildGraph(root_guid, description, resolver, &validation);
        }

        Vector<AssetDependency> BuildDependencies(const VfxEffectDesc &description)
        {
            return CollectVfxAssetDependencies(description);
        }
        class PatchCommand final : public IEditorCommand
        {
        public:
            PatchCommand(Guid asset_guid, VfxEffectDesc before, VfxEffectDesc after, u64 expected_revision, u64 expected_snapshot_revision,
                         std::shared_ptr<AssetEditPublication> publication)
                : _asset_guid(std::move(asset_guid)), _before(std::move(before)), _after(std::move(after)), _expected_revision(expected_revision),
                  _expected_snapshot_revision(expected_snapshot_revision), _publication(std::move(publication))
            {
            }

            EditorCommandResult Validate(EditorCommandContext &) override
            {
                const auto asset = AssetSystem::Get().Database().Find(_asset_guid);
                if (!asset || asset->_type != VfxAsset::StaticType())
                    return {false, "asset_not_found", "VFX asset no longer exists"};
                const auto handle = AssetSystem::Get().GetHandle<Object>(_asset_guid);
                if (!_has_executed)
                {
                    if (AssetSystem::Get().Authoring().EditState(asset->_guid)._revision != _expected_revision || handle.GetRevision() != _expected_snapshot_revision)
                        return {false, "asset_revision_conflict", "VFX asset changed since the patch was prepared"};
                    return {true, {}, {}};
                }
                const auto vfx = AssetSystem::Get().GetHandle<VfxAsset>(asset->_guid).ResolveMutableSnapshot();
                const VfxEffectDesc &expected = _is_undone ? _before : _after;
                if (vfx == nullptr || EncodeVfxEffect(vfx->GetDescription()) != EncodeVfxEffect(expected))
                    return {false, "asset_revision_conflict", "VFX asset content changed outside this command stack"};
                _expected_revision = AssetSystem::Get().Authoring().EditState(asset->_guid)._revision;
                _expected_snapshot_revision = handle.GetRevision();
                return {true, {}, {}};
            }

            EditorCommandResult Execute(EditorCommandContext &) override { return Apply(_after, false); }
            EditorCommandResult Undo(EditorCommandContext &) override { return Apply(_before, true); }
            StringView Name() const override { return "VfxPatch"; }

        private:
            EditorCommandResult Apply(const VfxEffectDesc &description, bool undone)
            {
                const auto asset = AssetSystem::Get().Database().Find(_asset_guid);
                if (!asset || asset->_type != VfxAsset::StaticType())
                    return {false, "asset_not_found", "VFX asset no longer exists"};
                const auto handle = AssetSystem::Get().GetHandle<Object>(_asset_guid);
                u64 expected_revision = _expected_revision;
                u64 expected_generation = _expected_snapshot_revision;
                if (_has_executed)
                {
                    const auto current = AssetSystem::Get().GetHandle<VfxAsset>(asset->_guid).ResolveMutableSnapshot();
                    const VfxEffectDesc &expected = _is_undone ? _before : _after;
                    if (current == nullptr || EncodeVfxEffect(current->GetDescription()) != EncodeVfxEffect(expected))
                        return {false, "asset_revision_conflict", "VFX asset content changed outside this command stack"};
                    expected_revision = AssetSystem::Get().Authoring().EditState(asset->_guid)._revision;
                    expected_generation = handle.GetRevision();
                }
                else if (AssetSystem::Get().Authoring().EditState(asset->_guid)._revision != expected_revision || handle.GetRevision() != expected_generation)
                    return {false, "asset_revision_conflict", "VFX asset changed since the patch was prepared"};
                String error;
                if (!ValidateResourceReferencesImpl(description, error))
                    return {false, "asset_reference_invalid", error};
                VfxCodecResult child_validation;
                if (!ValidateChildReferences(_asset_guid, description, child_validation))
                    return {false, child_validation._error_code, child_validation._message};
                auto candidate = MakeRef<VfxAsset>(asset->_name);
                candidate->SetDescription(description);
                AssetEditPublication publication;
                if (!AssetSystem::Get().Authoring().PublishEditedAsset(asset->_guid, std::static_pointer_cast<Object>(candidate), expected_revision, expected_generation, error,
                                                           BuildDependencies(description), &publication))
                    return {false, "asset_revision_conflict", error};
                _expected_revision = publication._revision;
                _expected_snapshot_revision = publication._snapshot_revision;
                *_publication = publication;
                _has_executed = true;
                _is_undone = undone;
                return {true, {}, {}};
            }

            Guid _asset_guid;
            VfxEffectDesc _before;
            VfxEffectDesc _after;
            u64 _expected_revision = 0u;
            u64 _expected_snapshot_revision = 0u;
            bool _has_executed = false;
            bool _is_undone = false;
            std::shared_ptr<AssetEditPublication> _publication;
        };
    }// namespace

    AutomationObject DescribePatchOperations()
    {
        // Keep these descriptions aligned with ApplyOperation/ApplySet; this metadata does not drive or relax validation.
        AutomationArray operations;
        const auto append = [&operations](const char *op, std::initializer_list<const char *> required,
                                          std::initializer_list<const char *> optional, const char *description)
        {
            AutomationArray required_fields{AutomationValue("op")};
            AutomationArray allowed_fields{AutomationValue("op")};
            for (const char *field : required)
            {
                required_fields.emplace_back(AutomationValue(field));
                allowed_fields.emplace_back(AutomationValue(field));
            }
            for (const char *field : optional)
            {
                allowed_fields.emplace_back(AutomationValue(field));
            }
            operations.emplace_back(AutomationValue(AutomationObject{{"op", AutomationValue(op)},
                {"required_fields", AutomationValue(std::move(required_fields))}, {"allowed_fields", AutomationValue(std::move(allowed_fields))},
                {"description", AutomationValue(description)}}));
        };
        append("set", {"emitter_id", "path", "value"}, {"renderer_id"},
               "Replace an existing emitter field, or a field of its selected renderer when renderer_id is supplied. See patch_usage.set_paths.");
        append("set_effect_seed", {"seed"}, {}, "Replace the effect seed with a u64 JSON integer; no emitter_id or path is accepted.");
        append("add_emitter", {"emitter"}, {}, "Append an emitter object; omitted emitter.id is generated, supplied id must be new.");
        append("remove_emitter", {"emitter_id"}, {}, "Remove an existing emitter; repair affected parameter/event references in the same patch.");
        append("duplicate_emitter", {"emitter_id"}, {},
               "Append a copy with a fresh emitter id; nested values are copied unchanged and the final effect is validated.");
        append("reorder_emitter", {"emitter_id", "index"}, {}, "Move an existing emitter to a zero-based index in the current emitter array.");
        append("add_renderer", {"emitter_id", "renderer"}, {},
               "Append a renderer object to the selected emitter; omitted renderer.id is generated, supplied id must be new in that array.");
        append("remove_renderer", {"emitter_id", "renderer_id"}, {},
               "Remove an existing renderer; immediately rejects removing the last renderer, even if a later operation would add one.");
        append("duplicate_renderer", {"emitter_id", "renderer_id"}, {}, "Append a renderer copy with a fresh renderer id.");
        append("reorder_renderer", {"emitter_id", "renderer_id", "index"}, {},
               "Move an existing renderer to a zero-based index in that emitter's current renderer array.");
        append("add_parameter", {"parameter"}, {}, "Append a typed parameter object; omitted parameter.id is generated, supplied id must be new.");
        append("replace_parameter", {"parameter"}, {}, "Replace the complete typed parameter object selected by its existing parameter.id.");
        append("remove_parameter", {"parameter_id"}, {}, "Remove the parameter selected by its existing stable id.");
        append("add_event", {"event"}, {}, "Append a typed child event object; omitted event.id is generated, supplied id must be new.");
        append("replace_event", {"event"}, {}, "Replace the complete typed event object selected by its existing event.id.");
        append("remove_event", {"event_id"}, {}, "Remove the event selected by its existing stable id.");

        AutomationObject usage;
        usage.emplace("request_fields", AutomationValue(AutomationArray{AutomationValue("asset_guid"), AutomationValue("expected_revision"),
            AutomationValue("expected_snapshot_revision"), AutomationValue("operations")}));
        usage.emplace("discovery", AutomationValue(
            "Read asset.inspect for current revision/snapshot_revision and stable IDs; vfx.describe.schema gives values."));
        usage.emplace("revision_guard", AutomationValue(
            "Both nonnegative integer tokens are required by vfx.patch and patch-mode vfx.validate; stale tokens fail with asset_revision_conflict."));
        usage.emplace("operations", AutomationValue(
            "A nonempty array applied in order to one working copy; every item requires a string op and rejects fields outside allowed_fields."));
        usage.emplace("field_types", AutomationValue(AutomationObject{
            {"op", AutomationValue("string enum from patch_operations")}, {"emitter_id", AutomationValue("existing emitter GUID string")},
            {"renderer_id", AutomationValue("existing renderer GUID string within emitter_id")},
            {"parameter_id", AutomationValue("existing parameter GUID string")}, {"event_id", AutomationValue("existing event GUID string")},
            {"index", AutomationValue("integer >= 0 and < selected array count at this operation")}, {"path", AutomationValue("dot-separated string")},
            {"value", AutomationValue("JSON value matching the canonical target field")},
            {"seed", AutomationValue("u64 JSON integer in [0,18446744073709551615]; never a floating-point or string value")},
            {"emitter", AutomationValue("canonical emitter object")}, {"renderer", AutomationValue("canonical renderer object")},
            {"parameter", AutomationValue("canonical typed parameter object")}, {"event", AutomationValue("canonical typed child event object")}}));
        usage.emplace("set_paths", AutomationValue(
            "Without renderer_id, path is relative to emitter_id (e.g. emission.rate, initialize.speed, update.gravity). "
            "With renderer_id, path is relative to that renderer (e.g. blend, trail.width). "
            "Only existing object members are traversed; set bounds, update.collision_plane as objects or update.wind_strength as a number to opt in; renderer medium_fog may be set to true for GPU premultiplied billboard-family; null removes optional fields. Backend conversion is validated atomically with other fields. No JSON Pointer, slash paths or array index syntax."));
        usage.emplace("set_forbidden_segments", AutomationValue(AutomationArray{AutomationValue("id"), AutomationValue("runtime"), AutomationValue("renderers")}));
        usage.emplace("identity", AutomationValue(
            "Asset GUID is not patchable. set cannot change stable id fields; replace_parameter/event select by the unchanged embedded id. "
            "Use add/remove for a new identity; duplicate creates a fresh top-level emitter/renderer id."));
        usage.emplace("effect_seed_patchable", AutomationValue(true));
        usage.emplace("effect_seed", AutomationValue(
            "Use {op:set_effect_seed,seed:<u64>} to change the existing asset seed; generic set remains emitter/renderer-relative."));
        usage.emplace("validation", AutomationValue(
            "Final codec validation/normalization checks the complete effect. Patch validation and commit also check typed resources and child closure. "
            "Operation-specific existence/index/last-renderer checks occur immediately, before final validation."));
        usage.emplace("atomic", AutomationValue(
            "vfx.validate never publishes. A successful vfx.patch publishes once as one undoable asset command; any rejected operation/validation "
            "leaves the asset and history unchanged. No-op commits fail with vfx_patch_no_change. Not a cross-domain Scene/filesystem transaction."));
        usage.emplace("persistence", AutomationValue(
            "Patch updates the in-memory asset and returns new tokens; asset.save at expected_revision persists it separately."));
        return {{"operations", AutomationValue(std::move(operations))}, {"usage", AutomationValue(std::move(usage))}};
    }

    Vector<String> TemplateNames()
    {
        return {"blank", "fountain", "fire", "smoke", "gpu_fountain", "explosion"};
    }

    bool CreateTemplate(StringView name, VfxEffectDesc &description)
    {
        if (name != "blank" && name != "fountain" && name != "fire" && name != "smoke" && name != "gpu_fountain" && name != "explosion")
        {
            return false;
        }
        VfxEffectDesc candidate;
        auto &emitter = candidate._emitters.front();
        emitter._name = "Emitter";
        if (name == "gpu_fountain")
        {
            // Shared CPU fountain modules, explicitly switched to the supported GPU M2 path.
            CreateTemplate("fountain", description);
            auto &gpu_emitter = description._emitters.front();
            gpu_emitter._name = "GPU Fountain";
            gpu_emitter._backend = EVfxBackend::kGpu;
            gpu_emitter._space = EVfxSimulationSpace::kLocal;
            gpu_emitter._bounds = VfxEmitterBounds{Vector3f(-5.0f), Vector3f(5.0f)};
            gpu_emitter._renderers.front()._sort = EVfxSortMode::kNone;
            gpu_emitter._renderers.front()._blend = EVfxBlendMode::kPremultiplied;
            return true;
        }
        if (name == "fountain")
        {
            // Same semantic settings as the M2/M3 Fountain pipeline fixture.
            emitter._name = "Fountain";
            emitter._space = EVfxSimulationSpace::kWorld;
            emitter._capacity = 128u;
            emitter._duration = 3.0f;
            emitter._loop = true;
            emitter._emission._rate = 24.0f;
            emitter._initialize._shape._type = EVfxShape::kCone;
            emitter._initialize._shape._angle_degrees = 18.0f;
            emitter._initialize._lifetime = {1.8f, 1.8f};
            emitter._initialize._speed = {2.4f, 2.4f};
            emitter._initialize._size_x = emitter._initialize._size_y = {0.12f, 0.12f};
            emitter._initialize._color = {0.25f, 0.7f, 1.0f, 0.8f};
            emitter._update._gravity = {0.0f, -3.0f, 0.0f};
            emitter._update._color_over_lifetime._keys = {{0.0f, {0.25f, 0.7f, 1.0f, 0.9f}}, {1.0f, {0.1f, 0.3f, 1.0f, 0.0f}}};
            emitter._renderers.front()._type = EVfxRendererType::kStretchedBillboard;
        }
        else if (name == "fire")
        {
            // Same semantic settings as the M2/M3 Fire pipeline fixture.
            emitter._name = "Fire";
            emitter._capacity = 160u;
            emitter._duration = 2.0f;
            emitter._loop = true;
            emitter._emission._rate = 36.0f;
            emitter._initialize._shape._type = EVfxShape::kCone;
            emitter._initialize._shape._angle_degrees = 12.0f;
            emitter._initialize._speed = {1.4f, 1.4f};
            emitter._initialize._size_x = {0.2f, 0.2f};
            emitter._initialize._size_y = {0.35f, 0.35f};
            emitter._initialize._color = {2.2f, 0.45f, 0.06f, 0.95f};
            emitter._update._gravity = {0.0f, 0.7f, 0.0f};
            emitter._update._color_over_lifetime._keys = {{0.0f, {2.2f, 0.45f, 0.06f, 0.95f}}, {1.0f, {0.25f, 0.03f, 0.0f, 0.0f}}};
            emitter._renderers.front()._blend = EVfxBlendMode::kPremultiplied;
        }
        else if (name == "smoke")
        {
            emitter._name = "Smoke";
            emitter._capacity = 128u;
            emitter._duration = 2.0f;
            emitter._loop = true;
            emitter._emission._rate = 18.0f;
            emitter._initialize._shape._type = EVfxShape::kCone;
            emitter._initialize._shape._radius = 0.2f;
            emitter._initialize._shape._angle_degrees = 18.0f;
            emitter._initialize._lifetime = {1.5f, 2.0f};
            emitter._initialize._speed = {0.4f, 0.8f};
            emitter._initialize._size_x = emitter._initialize._size_y = {0.3f, 0.5f};
            emitter._initialize._color = {0.3f, 0.32f, 0.35f, 0.45f};
            emitter._update._acceleration = {0.0f, 0.3f, 0.0f};
            emitter._update._drag = 0.2f;
            emitter._update._size_over_lifetime._keys = {{0.0f, 0.5f}, {1.0f, 2.0f}};
            emitter._update._color_over_lifetime._keys = {{0.0f, {1.0f, 1.0f, 1.0f, 0.0f}}, {0.15f, {1.0f, 1.0f, 1.0f, 1.0f}},
                                                        {1.0f, {1.0f, 1.0f, 1.0f, 0.0f}}};
        }
        else if (name == "explosion")
        {
            // Burst derives from the accepted pipeline fixture; smoke/sparks use the same canonical modules.
            emitter._name = "Burst";
            emitter._space = EVfxSimulationSpace::kWorld;
            emitter._capacity = 96u;
            emitter._duration = 0.2f;
            emitter._emission._bursts = {{0.0f, 48u}};
            emitter._initialize._shape._type = EVfxShape::kSphere;
            emitter._initialize._shape._distribution = EVfxDistribution::kSurface;
            emitter._initialize._shape._radius = 0.4f;
            emitter._initialize._lifetime = {1.2f, 1.2f};
            emitter._initialize._speed = {3.5f, 3.5f};
            emitter._initialize._size_x = emitter._initialize._size_y = {0.18f, 0.18f};
            emitter._initialize._color = {3.0f, 0.7f, 0.12f, 1.0f};
            emitter._update._gravity = {0.0f, -0.5f, 0.0f};
            emitter._update._color_over_lifetime._keys = {{0.0f, {3.0f, 0.7f, 0.12f, 1.0f}}, {1.0f, {0.2f, 0.02f, 0.0f, 0.0f}}};
            emitter._renderers.front()._blend = EVfxBlendMode::kAdditive;
            emitter._renderers.front()._sort = EVfxSortMode::kNone;
            VfxEmitterDesc sparks = emitter;
            sparks._name = "Sparks";
            sparks._emission._bursts = {{0.0f, 24u}};
            sparks._initialize._lifetime = {0.5f, 1.0f};
            sparks._initialize._speed = {3.0f, 5.0f};
            sparks._initialize._size_x = {0.035f, 0.035f};
            sparks._initialize._size_y = {0.06f, 0.06f};
            sparks._update._gravity = {0.0f, -3.0f, 0.0f};
            sparks._renderers.front()._type = EVfxRendererType::kStretchedBillboard;
            VfxEffectDesc smoke;
            CreateTemplate("smoke", smoke);
            smoke._emitters.front()._space = EVfxSimulationSpace::kWorld;
            smoke._emitters.front()._loop = false;
            smoke._emitters.front()._start_delay = 0.08f;
            smoke._emitters.front()._duration = 0.2f;
            smoke._emitters.front()._emission._rate = 0.0f;
            smoke._emitters.front()._emission._bursts = {{0.0f, 20u}};
            candidate._emitters.push_back(std::move(sparks));
            candidate._emitters.push_back(std::move(smoke._emitters.front()));
        }
        // Copies never share stable IDs, even when a template is composed from another template.
        for (auto &item : candidate._emitters)
        {
            item._id = Guid::Generate();
            for (auto &renderer : item._renderers)
            {
                renderer._id = Guid::Generate();
            }
        }
        description = std::move(candidate);
        return true;
    }

    bool ValidateResourceReferences(const VfxEffectDesc &description, String &error)
    {
        return ValidateResourceReferences(description, error, Guid::EmptyGuid());
    }

    bool ValidateResourceReferences(const VfxEffectDesc &description, String &error, const Guid &root_guid)
    {
        if (!ValidateResourceReferencesImpl(description, error))
            return false;
        VfxCodecResult validation;
        if (!ValidateChildReferences(root_guid, description, validation))
        {
            error = validation._error_code + ": " + validation._message;
            return false;
        }
        return true;
    }

    Result DiscardChanges(const Guid &guid, u64 expected_revision, u64 expected_snapshot_revision)
    {
        const auto record = AssetSystem::Get().Database().Find(guid);
        const auto state = AssetSystem::Get().Authoring().EditState(guid);
        const auto handle = AssetSystem::Get().GetHandle<VfxAsset>(guid);
        if (!record || record->_type != VfxAsset::StaticType() || state._revision != expected_revision ||
            handle.GetRevision() != expected_snapshot_revision)
        {
            return Failure("asset_revision_conflict", "VFX asset changed before discard");
        }
        VfxAssetDocument document;
        JsonArchive archive;
        try
        {
            archive.Load(AssetSystem::GetResSysPath(record->_uri));
            if (!archive.IsLoaded())
            {
                return Failure("vfx_document_invalid", "Cannot read the saved VFX document");
            }
            archive >> static_cast<Object &>(document);
        }
        catch (const std::exception &error)
        {
            return Failure("vfx_document_invalid", error.what());
        }
        VfxEffectDesc saved;
        VfxCodecResult validation;
        if (document._header._guid != guid.ToString() || document._header._asset_type != AssetTypeName(record->_type) ||
            !DecodeVfxEffect(document._body, saved, &validation))
        {
            return Failure("vfx_document_invalid", "Saved VFX identity or body is invalid");
        }
        String error;
        if (!PublishDescription(guid, saved, expected_revision, expected_snapshot_revision, error))
        {
            return Failure("vfx_discard_failed", std::move(error));
        }
        // Discard restores the existing saved edit token; the fresh published snapshot token still rejects stale clients.
        AssetSystem::Get().Authoring().RestoreRevision(guid, state._saved_revision);
        Result result;
        result._success = true;
        result._normalized_json = EncodeVfxEffect(saved);
        result._new_revision = state._saved_revision;
        result._new_snapshot_revision = handle.GetRevision();
        return result;
    }

    Result Validate(StringView json)
    {
        VfxEffectDesc description;
        VfxCodecResult codec;
        if (!DecodeVfxEffect(json, description, &codec)) return Failure(codec._error_code, codec._message, codec._diagnostics);
        Result result;
        result._success = true;
        result._normalized_json = EncodeVfxEffect(description);
        return result;
    }

    Result ApplyPatch(const VfxEffectDesc &source, const AutomationArray &operations)
    {
        if (operations.empty()) return Failure("vfx_patch_empty", "patch requires at least one operation");
        JsonDocument document;
        const String source_json = EncodeVfxEffect(source);
        document.Parse<rapidjson::kParseFullPrecisionFlag>(source_json.c_str(), source_json.size());
        if (document.HasParseError() || !document.IsObject()) return Failure("vfx_asset_invalid", "cannot encode current VFX description");
        JsonAllocator &allocator = document.GetAllocator();
        Result result;
        for (size_t index = 0u; index < operations.size(); ++index)
        {
            if (!operations[index].IsObject()) return Failure("vfx_patch_invalid", "every operation must be an object");
            String error;
            if (!ApplyOperation(document, operations[index].AsObject(), allocator, error))
            {
                VfxDiagnostic diagnostic;
                diagnostic._code = "vfx_patch_invalid";
                diagnostic._path = std::format("operations[{}]", index);
                diagnostic._message = error;
                return Failure("vfx_patch_invalid", std::format("operations[{}]: {}", index, error), {std::move(diagnostic)});
            }
            const auto &operation_object = operations[index].AsObject();
            const auto operation = operation_object.find("op");
            String changed_path = operation != operation_object.end() && operation->second.IsString() ? operation->second.AsString() : "unknown";
            if (changed_path == "set")
            {
                const auto emitter = operation_object.find("emitter_id");
                const auto path = operation_object.find("path");
                changed_path = "emitters";
                if (emitter != operation_object.end() && emitter->second.IsString()) changed_path += "[" + emitter->second.AsString() + "]";
                if (path != operation_object.end() && path->second.IsString()) changed_path += "." + path->second.AsString();
            }
            result._changed_paths.push_back(std::move(changed_path));
        }
        String patched_json;
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        document.Accept(writer);
        patched_json.assign(buffer.GetString(), buffer.GetSize());
        VfxEffectDesc description;
        VfxCodecResult codec;
        if (!DecodeVfxEffect(patched_json, description, &codec))
            return Failure(codec._error_code.empty() ? "vfx_validation_failed" : codec._error_code, codec._message, codec._diagnostics);
        result._success = true;
        result._normalized_json = EncodeVfxEffect(description);
        return result;
    }

    Result CommitPatch(const Guid &guid, StringView patched_json, u64 expected_revision, u64 expected_snapshot_revision)
    {
        const auto asset = AssetSystem::Get().Database().Find(guid);
        if (!asset || asset->_type != VfxAsset::StaticType())
            return Failure("invalid_asset_type", "asset is not a registered VFX asset");
        VfxEffectDesc before;
        String error;
        if (!ReadDescription(asset->_guid, before, error)) return Failure("vfx_asset_invalid", error);
        VfxEffectDesc after;
        VfxCodecResult codec;
        if (!DecodeVfxEffect(patched_json, after, &codec))
            return Failure(codec._error_code.empty() ? "vfx_validation_failed" : codec._error_code, codec._message, codec._diagnostics);
        if (EncodeVfxEffect(before) == EncodeVfxEffect(after)) return Failure("vfx_patch_no_change", "patch does not change the VFX description");
        if (!ValidateResourceReferencesImpl(after, error))
            return Failure("asset_reference_invalid", error);
        VfxCodecResult child_validation;
        if (!ValidateChildReferences(guid, after, child_validation))
            return Failure(child_validation._error_code, child_validation._message, child_validation._diagnostics);
        auto publication = std::make_shared<AssetEditPublication>();
        auto command =
                MakeScope<PatchCommand>(asset->_guid, std::move(before), std::move(after), expected_revision, expected_snapshot_revision, publication);
        const EditorCommandResult applied = EditorCommandManager::Get().ExecuteCommand(std::move(command));
        if (!applied._success) return Failure(applied._error_code, applied._message);
        Result result;
        result._success = true;
        result._normalized_json = String(patched_json);
        result._new_revision = publication->_revision;
        result._new_snapshot_revision = publication->_snapshot_revision;
        return result;
    }
    bool ReadDescription(const Guid &guid, VfxEffectDesc &out, String &error)
    {
        const auto vfx = AssetSystem::Get().GetHandle<VfxAsset>(guid).ResolveMutableSnapshot();
        if (vfx == nullptr)
        {
            error = "asset is not a VfxAsset";
            return false;
        }
        out = vfx->GetDescription();
        VfxCodecResult result;
        if (!ValidateVfxEffect(out, &result))
        {
            error = result._message;
            return false;
        }
        return true;
    }

    bool PublishDescription(const Guid &guid, const VfxEffectDesc &description, u64 expected_revision, u64 expected_snapshot_revision, String &error)
    {
        const auto asset = AssetSystem::Get().Database().Find(guid);
        if (!asset || asset->_type != VfxAsset::StaticType())
        {
            error = "asset is not a registered VFX asset";
            return false;
        }
        VfxCodecResult validation;
        if (!ValidateVfxEffect(description, &validation))
        {
            error = validation._message;
            return false;
        }
        if (!ValidateResourceReferencesImpl(description, error))
            return false;
        VfxCodecResult child_validation;
        if (!ValidateChildReferences(guid, description, child_validation))
        {
            error = child_validation._error_code + ": " + child_validation._message;
            return false;
        }
        auto candidate = MakeRef<VfxAsset>(asset->_name);
        candidate->SetDescription(description);
        AssetEditPublication publication;
        return AssetSystem::Get().Authoring().PublishEditedAsset(asset->_guid, std::static_pointer_cast<Object>(candidate), expected_revision, expected_snapshot_revision, error,
                                                     BuildDependencies(description), &publication);
    }
}// namespace Ailu::Editor::VfxAuthoring
