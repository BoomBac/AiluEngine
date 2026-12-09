#include "Assets/VfxAuthoring.h"
#include <algorithm>
#include <format>
#include <unordered_set>

#include "Assets/AssetRegistry.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"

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
                if (key.empty() || key == "id" || key == "backend" || key == "runtime" || key == "renderers")
                {
                    error = "path is not an editable VFX field";
                    return false;
                }
                if (dot == String::npos)
                {
                    if (!target->IsObject() || !target->HasMember(key.c_str()))
                    {
                        error = "path does not name a supported field";
                        return false;
                    }
                    AutomationValue value = value_it->second;
                    const String value_json = AutomationJson::Write(value);
                    JsonDocument replacement;
                    replacement.Parse(value_json.c_str(), value_json.size());
                    if (replacement.HasParseError())
                    {
                        error = "value could not be encoded as JSON";
                        return false;
                    }
                    auto member = target->FindMember(key.c_str());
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
            if (op == "set") allowed = {"op", "emitter_id", "renderer_id", "path", "value"};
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
                    added.Parse(json.c_str(), json.size());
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
                added.Parse(json.c_str(), json.size());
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

        Vector<AssetDependency> BuildDependencies(const VfxEffectDesc &description)
        {
            Vector<AssetDependency> dependencies;
            std::unordered_set<Guid, GuidHasher> seen;
            for (const VfxEmitterDesc &emitter: description._emitters)
                for (const VfxRendererDesc &renderer: emitter._renderers)
                    for (const Guid *guid: {&renderer._material_guid, &renderer._texture_guid})
                        if (!guid->IsEmpty() && seen.insert(*guid).second) dependencies.emplace_back(*guid, EAssetDependencyType::kRuntime);
            return dependencies;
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
                if (!ValidateResourceReferences(description, error)) return {false, "asset_reference_invalid", error};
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

    bool ValidateResourceReferences(const VfxEffectDesc &description, String &error) { return ValidateResourceReferencesImpl(description, error); }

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
        document.Parse(source_json.c_str(), source_json.size());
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
        if (!ValidateResourceReferences(after, error)) return Failure("asset_reference_invalid", error);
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
        if (!ValidateResourceReferences(description, error)) return false;
        auto candidate = MakeRef<VfxAsset>(asset->_name);
        candidate->SetDescription(description);
        AssetEditPublication publication;
        return AssetSystem::Get().Authoring().PublishEditedAsset(asset->_guid, std::static_pointer_cast<Object>(candidate), expected_revision, expected_snapshot_revision, error,
                                                     BuildDependencies(description), &publication);
    }
}// namespace Ailu::Editor::VfxAuthoring
