#include "Vfx/VfxDependencies.h"

#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Vfx/VfxAsset.h"
#include <Ext/rapidjson/inc/document.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>

namespace Ailu
{
    namespace
    {
        bool Fail(VfxCodecResult *result, String code, String path, String message)
        {
            if (result)
            {
                result->_success = false;
                result->_error_code = code;
                result->_message = message;
                result->_diagnostics.push_back({std::move(code), std::move(path), std::move(message), {}, {}});
            }
            return false;
        }

        bool UniqueMembers(const rapidjson::Value &object)
        {
            std::set<String> names;
            for (auto member = object.MemberBegin(); member != object.MemberEnd(); ++member)
            {
                if (!names.emplace(member->name.GetString(), member->name.GetStringLength()).second)
                    return false;
            }
            return true;
        }
        bool VfxDocumentType(StringView type)
        {
            return type == "VfxAsset" || type == "VfxAssetDocument" || type == "Ailu::VfxAsset" || type == "Ailu::VfxAssetDocument";
        }
    }// namespace

    Vector<AssetReference> CollectVfxAssetReferences(const VfxEffectDesc &description)
    {
        Vector<AssetReference> references;
        const auto append = [&](const Guid &guid, String origin, String expected_type)
        {
            if (!guid.IsEmpty())
                references.push_back({guid, Guid::EmptyGuid(), EAssetReferenceKind::kOptionalRuntime, std::move(origin),
                                      EAssetDependencyType::kRuntime, {}, std::move(expected_type), false});
        };
        for (size_t emitter_index = 0u; emitter_index < description._emitters.size(); ++emitter_index)
        {
            const auto &emitter = description._emitters[emitter_index];
            for (size_t renderer_index = 0u; renderer_index < emitter._renderers.size(); ++renderer_index)
            {
                const auto &renderer = emitter._renderers[renderer_index];
                const String prefix = "Vfx.Emitters[" + std::to_string(emitter_index) + "].Renderers[" + std::to_string(renderer_index) + "]";
                append(renderer._material_guid, prefix + ".Material", "Material");
                append(renderer._texture_guid, prefix + ".Texture", "Texture2D");
                append(renderer._mesh_guid, prefix + ".Mesh", "Mesh");
            }
        }
        for (size_t index = 0u; index < description._events.size(); ++index)
            append(description._events[index]._child_asset_guid, "Vfx.Events[" + std::to_string(index) + "].ChildAsset", "VfxAsset");
        return references;
    }

    Vector<AssetDependency> CollectVfxAssetDependencies(const VfxEffectDesc &description)
    {
        Vector<AssetDependency> dependencies;
        std::set<Guid> seen;
        for (const auto &reference: CollectVfxAssetReferences(description))
        {
            if (seen.insert(reference._guid).second)
                dependencies.emplace_back(reference._guid, EAssetDependencyType::kRuntime);
        }
        return dependencies;
    }

    bool ValidateVfxChildGraph(const Guid &root_guid, const VfxEffectDesc &candidate, const VfxDescriptionResolver &resolver,
                              VfxCodecResult *result, const VfxChildGraphLimits &limits)
    {
        if (result)
            *result = {};
        if (!limits._max_nodes || limits._max_depth > 64u || !limits._max_edges)
            return Fail(result, "invalid_child_graph_limits", "events", "Child graph limits must be bounded and nonzero (depth may be zero)");
        if (!ValidateVfxEffect(candidate, result))
            return false;
        // Each call owns its exact CPU values. The candidate always replaces the published root, including Undo and Reload.
        std::map<Guid, VfxEffectDesc> descriptions;
        descriptions.emplace(root_guid, candidate);
        std::set<Guid> active;
        std::map<Guid, u32> heights;
        u32 edges = 0u;
        Vector<Guid> path;
        std::function<bool(const Guid &, u32)> visit = [&](const Guid &guid, u32 depth)
        {
            if (active.contains(guid))
            {
                String chain;
                for (const auto &ancestor: path)
                    chain += ancestor.ToString() + " -> ";
                return Fail(result, "child_asset_cycle", "events", "Child asset cycle: " + chain + guid.ToString());
            }
            if (depth > limits._max_depth)
                return Fail(result, "child_depth_limit", "events", "Child asset graph exceeds maximum depth");
            if (const auto found = heights.find(guid); found != heights.end())
            {
                if (found->second > limits._max_depth - depth)
                    return Fail(result, "child_depth_limit", "events", "Shared child path exceeds maximum depth");
                return true;
            }
            if (!descriptions.contains(guid))
            {
                if (descriptions.size() >= limits._max_nodes)
                    return Fail(result, "child_node_limit", "events", "Child asset graph exceeds node budget");
                VfxEffectDesc description;
                String error;
                if (!resolver || !resolver(guid, description, error))
                    return Fail(result, "child_asset_unavailable", "events", guid.ToString() + ": " + error);
                if (!ValidateVfxEffect(description, result))
                    return false;
                descriptions.emplace(guid, std::move(description));
            }
            const auto &description = descriptions.at(guid);
            if (depth != 0u && std::any_of(description._emitters.begin(), description._emitters.end(),
                                           [](const VfxEmitterDesc &emitter) { return emitter._backend == EVfxBackend::kGpu; }))
                return Fail(result, "unsupported_backend", "events", "GPU M2 effects cannot be child event targets");
            if (description._events.size() > limits._max_edges - edges)
                return Fail(result, "child_edge_limit", "events", "Child asset graph exceeds event edge budget");
            edges += static_cast<u32>(description._events.size());
            active.insert(guid);
            path.push_back(guid);
            u32 height = 0u;
            for (const auto &event: description._events)
            {
                if (!visit(event._child_asset_guid, depth + 1u))
                    return false;
                height = std::max(height, 1u + heights.at(event._child_asset_guid));
            }
            path.pop_back();
            active.erase(guid);
            heights.emplace(guid, height);
            return true;
        };
        if (!visit(root_guid, 0u))
            return false;
        if (result)
            result->_success = true;
        return true;
    }

    bool DecodeVfxAssetDocument(StringView document_json, const Guid &expected_guid, VfxEffectDesc &description, VfxCodecResult *result)
    {
        if (result)
            *result = {};
        if (document_json.empty() || document_json.size() > 32u * 1024u * 1024u || document_json.find('\0') != StringView::npos)
            return Fail(result, "invalid_vfx_document", "_body", "VFX asset document bytes are empty, oversized or contain NUL");
        rapidjson::Document document;
        document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag | rapidjson::kParseFullPrecisionFlag>(
                document_json.data(), document_json.size());
        if (document.HasParseError() || !document.IsObject() || !document.HasMember("_header") || !document["_header"].IsObject() ||
            !document.HasMember("_body") || !document["_body"].IsString())
            return Fail(result, "invalid_vfx_document", "_body", "VFX asset requires an object header and string body");
        const auto &header = document["_header"];
        if (!UniqueMembers(document) || !UniqueMembers(header))
            return Fail(result, "invalid_vfx_document", "_header", "Duplicate asset document/header fields are not allowed");
        if (!header.HasMember("_guid") || !header["_guid"].IsString() || !header.HasMember("_asset_type") || !header["_asset_type"].IsString())
            return Fail(result, "invalid_vfx_document", "_header", "VFX asset header requires GUID and type");
        const StringView guid_text(header["_guid"].GetString(), header["_guid"].GetStringLength());
        bool valid_guid = guid_text.size() == 36u;
        for (size_t index = 0u; valid_guid && index < guid_text.size(); ++index)
        {
            const bool dash = index == 8u || index == 13u || index == 18u || index == 23u;
            valid_guid = dash ? guid_text[index] == '-' : std::isxdigit(static_cast<unsigned char>(guid_text[index])) != 0;
        }
        if (!valid_guid || Guid(String(guid_text)) != expected_guid || expected_guid.IsEmpty() ||
            !VfxDocumentType(StringView(header["_asset_type"].GetString(), header["_asset_type"].GetStringLength())))
            return Fail(result, "vfx_document_identity", "_header", "VFX document GUID/type does not match the requested asset");
        if (header.HasMember("_format_version") && (!header["_format_version"].IsUint() ||
            header["_format_version"].GetUint() != kSerializedAssetDocumentVersion))
            return Fail(result, "invalid_vfx_document", "_header._format_version", "Unsupported VFX document format version");
        VfxEffectDesc candidate;
        if (!DecodeVfxEffect(StringView(document["_body"].GetString(), document["_body"].GetStringLength()), candidate, result))
            return false;
        description = std::move(candidate);
        return true;
    }

    bool ReadVfxAssetDescription(const AssetDatabase &database, const AssetStorage &storage, const Guid &guid,
                                VfxEffectDesc &description, String &error)
    {
        if (!database.IsOwnerThread())
        {
            error = "VFX Catalog document reads require the Catalog owner thread";
            return false;
        }
        const auto record = database.Find(guid);
        if (!record || record->_type != VfxAsset::StaticType() || record->_sub_asset)
        {
            error = "Child GUID must refer to a registered standalone VfxAsset";
            return false;
        }
        std::ifstream input(storage.ResolvePath(record->_uri), std::ios::binary | std::ios::ate);
        const auto length = input ? input.tellg() : std::streampos(-1);
        if (length <= 0 || static_cast<u64>(length) > 32ull * 1024ull * 1024ull)
        {
            error = "VFX child document is missing, empty or exceeds 32 MiB";
            return false;
        }
        String bytes(static_cast<size_t>(length), '\0');
        input.seekg(0);
        input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        VfxCodecResult validation;
        if (!input || !DecodeVfxAssetDocument(bytes, guid, description, &validation))
        {
            error = validation._message.empty() ? "VFX child document could not be read" : validation._message;
            return false;
        }
        error.clear();
        return true;
    }
}// namespace Ailu
