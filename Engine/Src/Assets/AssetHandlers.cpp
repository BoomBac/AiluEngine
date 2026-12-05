#include "Framework/Core/FnvHash.h"
#include "AssetDocumentHelpers.h"
#include "Assets/AssetHandlers.h"
#include <fstream>
#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"
#include "Animation/SkeletonAsset.h"
#include "Animation/TransformTrack.h"
#include "Assets/AssetDocument.h"
#include "Assets/AssetPersistence.h"
#include "Assets/AssetArtifact.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/AnimationClipArtifact.h"
#include "Assets/MeshArtifact.h"
#include "Assets/EmbeddedMaterialIdentity.h"
#include "Assets/PrefabAsset.h"
#include "Assets/ScriptAsset.h"
#include "Framework/Script/ScriptDeclarations.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "Assets/TextureArtifact.h"
#include "Assets/TextureImporter.h"
#include "Assets/WidgetAsset.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"
#include "Assets/WidgetAssetValidation.h"
#include "Audio/AudioClip.h"
#include "Audio/AudioClipDocument.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Common/Assert.h"
#include "Framework/Interface/IParser.h"
#include "Framework/Math/Guid.h"
#include "Framework/Parser/AssetParser.h"
#include "Framework/Parser/GltfParser.h"
#include "Graph/GraphAsset.h"
#include "Input/InputActionAsset.h"
#include "Input/InputComposite.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Physics/3D/Physics3DWorld.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"
#include "Render/Camera.h"
#include "Render/Font.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/RayTracing/RayTracingShader.h"
#include "Render/StaticDiffuseProbeData.h"
// Material asset references are initialized through its Guid-to-handle setters.
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <sstream>
#include <limits>
#include <filesystem>
#include <unordered_set>

namespace Ailu
{
using AssetDocumentInternal::LoadAssetDocument;
using AssetDocumentInternal::MakeStoredExternalAssetPath;

using namespace Render;
using namespace SceneManagement;

namespace
{
    String ResolveExternalAssetPath(const String &asset_path, const String &stored_external_path);

    u64 ElapsedMicroseconds(const std::chrono::steady_clock::time_point start)
    {
        return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now() - start)
                                    .count());
    }

    bool ReadBinaryFile(const Path &path, Vector<u8> &out_data)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
            return false;
        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size < 0)
            return false;
        file.seekg(0, std::ios::beg);
        out_data.resize(static_cast<size_t>(size));
        if (size > 0)
            file.read(reinterpret_cast<char *>(out_data.data()), size);
        return file.good() || file.eof();
    }

    u64 CalculateMeshDependencyHash(const Path &source_system_path)
    {
        const String extension = StringUtils::ToLower(PathUtils::ToUtf8(source_system_path.extension()));
        if (extension != ".gltf")
            return 0u;

        u64 dependency_hash = 14695981039346656037ull;
        const fs::path source_path(source_system_path);
        for (const String &uri : GltfParser::CollectExternalDependencyUris(source_system_path))
        {
            const fs::path dependency_path = (source_path.parent_path() / PathUtils::FromUtf8(uri)).lexically_normal();
            SourceFingerprint fingerprint;
            if (!CalculateSourceFingerprint(dependency_path.wstring(), fingerprint))
                fingerprint = {};

            const u64 entry_hash = HashArtifactDependency(uri, fingerprint);
            for (u32 shift = 0u; shift < sizeof(entry_hash); ++shift)
            {
                dependency_hash = Hash::Fnv1a64Byte(dependency_hash, static_cast<u8>(entry_hash >> (shift * 8u)));
            }
        }
        return dependency_hash;
    }
}

template<typename TDocument>
bool SaveAssetDocument(const Path &sys_path, TDocument &document);
AssetDocumentHeader MakeAssetDocumentHeader(const Asset *asset);

// ============================================================
// ScriptAssetHandler
// ============================================================

const Type *ScriptAssetHandler::AssetType() const
{
    return ScriptAsset::StaticType();
}

namespace
{
    bool DeriveScriptDependencies(ResourceMgr &resources, const String &owner_uri, const String &source_file,
                                  const Vector<AssetDependency> &previous, Vector<AssetDependency> &dependencies, bool &has_dynamic_resources)
    {
        const String resolved_source = ResolveExternalAssetPath(owner_uri, source_file);
        const Path source_path = PathUtils::IsSystemPath(resolved_source) ? PathUtils::FromUtf8(resolved_source)
                                                                       : resources.GetResSysPath(resolved_source);
        std::ifstream input(source_path, std::ios::binary | std::ios::ate);
        const auto length = input ? input.tellg() : std::streampos(-1);
        if (length < 0 || static_cast<u64>(length) > 4u * 1024u * 1024u)
        {
            LOG_ERROR("Script source is missing or oversized: {} ({})", owner_uri, PathUtils::ToUtf8(source_path));
            return false;
        }
        String source(static_cast<size_t>(length), '\0');
        input.seekg(0);
        if (!input.read(source.data(), static_cast<std::streamsize>(source.size())) || source.find('\0') != String::npos)
            return false;
        const auto analysis = AnalyzeScriptDeclarations(source);
        has_dynamic_resources = analysis._has_dynamic_resources;
        for (const auto &diagnostic : analysis._diagnostics)
            LOG_WARNING("Script declaration {}:{} [{}]: {}", owner_uri, diagnostic._line, diagnostic._code, diagnostic._message);
        std::map<Guid, EAssetDependencyType> merged;
        for (const auto &edge : previous)
            if (edge._type == EAssetDependencyType::kBuild || edge._type == EAssetDependencyType::kBuildAndRuntime)
                merged[edge._guid] = EAssetDependencyType::kBuild;
        const auto sub_assets = resources.GetSubAssets();
        for (const auto &reference : analysis._resources)
        {
            String uri;
            Asset *target = nullptr;
            Guid guid;
            if (reference._reference.find("://") != String::npos && ResourceMgr::TryNormalizeAssetUri(reference._reference, uri))
            {
                target = resources.GetAsset(uri);
                if (target != nullptr) guid = target->GetGuid();
            }
            else
            {
                guid = Guid(reference._reference);
                uri = resources.GuidToAssetPath(guid);
                target = uri.empty() ? nullptr : resources.GetAsset(uri);
            }
            const Type *target_type = target != nullptr ? target->_asset_type : nullptr;
            if (target != nullptr && guid != target->GetGuid())
            {
                const auto sub = std::find_if(sub_assets.begin(), sub_assets.end(), [&guid](const auto &entry) { return entry._guid == guid; });
                target_type = sub == sub_assets.end() ? nullptr : sub->_type;
            }
            AssetDocumentHeader target_header;
            if (target == nullptr || target_type == nullptr || target->_domain == EAssetDomain::kEditor ||
                !ScriptAssetValue::IsTypeCompatible(reference._asset_type, target_type) ||
                !LoadAssetDocumentHeader(resources.GetResSysPath(uri).wstring(), target_header) ||
                Guid(target_header._guid) != target->GetGuid() || target_header._asset_type != target->_asset_type->FullName())
            {
                LOG_ERROR("Script {}:{} property {} requires registered {} resource {} with matching document identity",
                          owner_uri, reference._line, reference._name, reference._asset_type, reference._reference);
                return false;
            }
            const auto existing = merged.find(guid);
            const bool build = existing != merged.end() && existing->second != EAssetDependencyType::kRuntime;
            merged[guid] = build ? EAssetDependencyType::kBuildAndRuntime : EAssetDependencyType::kRuntime;
        }
        dependencies.clear();
        for (const auto &[guid, kind] : merged) dependencies.emplace_back(guid, kind);
        return true;
    }
}

Scope<Asset> ScriptAssetHandler::Load(const AssetLoadContext &context)
{
    ScriptAssetDocument document;
    if (!LoadAssetDocument(context._system_path, document))
        return nullptr;

    const String source_file = ResolveExternalAssetPath(context._asset_path, document._file);
    auto script_asset = MakeRef<ScriptAsset>(source_file);
    if (!DeriveScriptDependencies(*context._resource_mgr, context._asset_path, source_file, document._header._dependencies,
                                 script_asset->_resource_dependencies, script_asset->_has_dynamic_resources))
        return nullptr;
    script_asset->Name(document._header._asset_name);
    auto asset = MakeScope<Asset>(Guid(document._header._guid), ScriptAsset::StaticType(), context._asset_path);
    asset->_p_obj = script_asset;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool ScriptAssetHandler::Save(const AssetSaveContext &context)
{
    ScriptAsset *script_asset = context._asset->As<ScriptAsset>();
    if (script_asset == nullptr)
        return false;

    ScriptAssetDocument document;
    document._header = MakeAssetDocumentHeader(context._asset);
    AssetDocumentHeader previous;
    const auto &previous_dependencies = std::filesystem::is_regular_file(context._system_path) &&
        LoadAssetDocumentHeader(context._system_path.wstring(), previous)
        ? previous._dependencies : script_asset->ResourceDependencies();
    bool has_dynamic_resources = false;
    if (!DeriveScriptDependencies(*context._resource_mgr, context._asset_path, script_asset->SourceFile(), previous_dependencies,
                                 document._header._dependencies, has_dynamic_resources))
        return false;
    document._file = PathUtils::GetFileName(script_asset->SourceFile(), true);
    const auto dependencies = document._header._dependencies;
    if (!SaveAssetDocument(context._system_path, document)) return false;
    script_asset->_resource_dependencies = dependencies;
    script_asset->_has_dynamic_resources = has_dynamic_resources;
    return true;
}

// ============================================================
// Helper function templates (implementations)
// ============================================================

template<typename TDocument>
bool SaveAssetDocument(const Path &sys_path, TDocument &document)
{
    const Type *type = document.GetType();
    if (type == nullptr)
    {
        LOG_ERROR("Save asset document to {} failed, document type is nullptr", PathUtils::ToUtf8(sys_path));
        return false;
    }
    JsonArchive ar;
    if constexpr (Serializable<TDocument>)
    {
        // 文档类自定义 Serialize 优先（例如 SceneAssetDocument 需显式写出场景格式版本）。
        document.Serialize(ar);
    }
    else
    {
        for (auto &prop : type->GetProperties())
        {
            prop.Serialize(&document, ar);
        }
    }
    return SaveAssetArchiveAtomically(ar, sys_path);
}


AssetDocumentHeader MakeAssetDocumentHeader(const Asset *asset)
{
    AssetDocumentHeader header;
    header._format_version = kSerializedAssetDocumentVersion;
    header._guid = asset->GetGuid().ToString();
    header._asset_type = asset->_asset_type ? asset->_asset_type->FullName() : String{};
    header._asset_name = asset->Name();
    return header;
}

// ============================================================
// Internal helpers shared across handlers
// ============================================================

namespace
{
    String ResolveExternalAssetPath(const String &asset_path, const String &stored_external_path)
    {
        if (stored_external_path.empty() || PathUtils::IsSystemPath(stored_external_path))
            return stored_external_path;

        String normalized_stored_path = PathUtils::FormatFilePath(stored_external_path);
        const bool has_directory = normalized_stored_path.find('/') != String::npos;
        if (has_directory)
        {
            return ResourceMgr::NormalizeAssetPath(normalized_stored_path, ResourceMgr::GetAssetPathDomain(asset_path));
        }

        String asset_dir = asset_path;
        for (auto &ch : asset_dir)
        {
            if (ch == '\\')
                ch = '/';
        }
        asset_dir = asset_dir.substr(0, asset_dir.find_last_of("/") + 1);
        return asset_dir + normalized_stored_path;
    }

    InputProcessorDocument ToInputProcessorDocument(const InputProcessor *processor)
    {
        InputProcessorDocument doc;
        if (const auto *typed_processor = dynamic_cast<const ScaleProcessor *>(processor))
        {
            const Vector3f &scale = typed_processor->GetScale();
            doc._type = "Scale";
            doc._params = Vector4f(scale.x, scale.y, scale.z, 0.0f);
        }
        else if (const auto *typed_processor = dynamic_cast<const InvertProcessor *>(processor))
        {
            doc._type = "Invert";
            doc._params = Vector4f(typed_processor->GetInvertX() ? 1.0f : 0.0f,
                                   typed_processor->GetInvertY() ? 1.0f : 0.0f,
                                   typed_processor->GetInvertZ() ? 1.0f : 0.0f, 0.0f);
        }
        else if (const auto *typed_processor = dynamic_cast<const StickDeadZoneProcessor *>(processor))
        {
            doc._type = "StickDeadZone";
            doc._params = Vector4f(typed_processor->GetMinDeadZone(), typed_processor->GetMaxDeadZone(), 0.0f, 0.0f);
        }
        else if (const auto *typed_processor = dynamic_cast<const AxisDeadZoneProcessor *>(processor))
        {
            doc._type = "AxisDeadZone";
            doc._params = Vector4f(typed_processor->GetDeadZone(), 0.0f, 0.0f, 0.0f);
        }
        else if (dynamic_cast<const NormalizeProcessor *>(processor) != nullptr)
        {
            doc._type = "Normalize";
        }
        else if (const auto *typed_processor = dynamic_cast<const ClampProcessor *>(processor))
        {
            doc._type = "Clamp";
            doc._params = Vector4f(typed_processor->GetMin(), typed_processor->GetMax(), 0.0f, 0.0f);
        }
        else if (const auto *typed_processor = dynamic_cast<const AxisToButtonProcessor *>(processor))
        {
            doc._type = "AxisToButton";
            doc._params = Vector4f(typed_processor->GetThreshold(), 0.0f, 0.0f, 0.0f);
        }
        return doc;
    }

    Scope<InputProcessor> FromInputProcessorDocument(const InputProcessorDocument &doc)
    {
        if (doc._type == "Scale")
            return MakeScope<ScaleProcessor>(Vector3f(doc._params.x, doc._params.y, doc._params.z));
        if (doc._type == "Invert")
            return MakeScope<InvertProcessor>(doc._params.x != 0.0f, doc._params.y != 0.0f, doc._params.z != 0.0f);
        if (doc._type == "StickDeadZone")
            return MakeScope<StickDeadZoneProcessor>(doc._params.x, doc._params.y);
        if (doc._type == "AxisDeadZone")
            return MakeScope<AxisDeadZoneProcessor>(doc._params.x);
        if (doc._type == "Normalize")
            return MakeScope<NormalizeProcessor>();
        if (doc._type == "Clamp")
            return MakeScope<ClampProcessor>(doc._params.x, doc._params.y);
        if (doc._type == "AxisToButton")
            return MakeScope<AxisToButtonProcessor>(doc._params.x);
        return nullptr;
    }

    InputInteractionDocument ToInputInteractionDocument(const InputInteraction *interaction)
    {
        InputInteractionDocument doc;
        if (dynamic_cast<const PressInteraction *>(interaction) != nullptr)
        {
            doc._type = "Press";
        }
        else if (dynamic_cast<const ReleaseInteraction *>(interaction) != nullptr)
        {
            doc._type = "Release";
        }
        else if (const auto *typed_interaction = dynamic_cast<const HoldInteraction *>(interaction))
        {
            doc._type = "Hold";
            doc._params = Vector4f(typed_interaction->GetDuration(), 0.0f, 0.0f, 0.0f);
        }
        else if (const auto *typed_interaction = dynamic_cast<const TapInteraction *>(interaction))
        {
            doc._type = "Tap";
            doc._params = Vector4f(typed_interaction->GetMaxDuration(), 0.0f, 0.0f, 0.0f);
        }
        return doc;
    }

    Scope<InputInteraction> FromInputInteractionDocument(const InputInteractionDocument &doc)
    {
        if (doc._type == "Press")
            return MakeScope<PressInteraction>();
        if (doc._type == "Release")
            return MakeScope<ReleaseInteraction>();
        if (doc._type == "Hold")
            return MakeScope<HoldInteraction>(doc._params.x);
        if (doc._type == "Tap")
            return MakeScope<TapInteraction>(doc._params.x);
        return nullptr;
    }

    InputBindingDocument ToInputBindingDocument(const InputBinding &binding)
    {
        InputBindingDocument doc;
        doc._name = binding._name;
        doc._control_path = binding._control_path;
        doc._groups = binding._groups;
        doc._is_composite = binding._is_composite;
        doc._is_part_of_composite = binding._is_part_of_composite;
        doc._composite_part_name = binding._composite_part_name;
        for (const auto &processor : binding._processors)
        {
            if (processor)
            {
                InputProcessorDocument processor_doc = ToInputProcessorDocument(processor.get());
                if (!processor_doc._type.empty())
                    doc._processors.emplace_back(std::move(processor_doc));
            }
        }
        for (const auto &interaction : binding._interactions)
        {
            if (interaction)
            {
                InputInteractionDocument interaction_doc = ToInputInteractionDocument(interaction.get());
                if (!interaction_doc._type.empty())
                    doc._interactions.emplace_back(std::move(interaction_doc));
            }
        }
        return doc;
    }

    InputBinding FromInputBindingDocument(const InputBindingDocument &doc)
    {
        InputBinding binding;
        binding._name = doc._name;
        binding._control_path = doc._control_path;
        binding._groups = doc._groups;
        binding._is_composite = doc._is_composite;
        binding._is_part_of_composite = doc._is_part_of_composite;
        binding._composite_part_name = doc._composite_part_name;
        for (const auto &processor_doc : doc._processors)
        {
            auto processor = FromInputProcessorDocument(processor_doc);
            if (processor)
                binding._processors.emplace_back(std::move(processor));
        }
        for (const auto &interaction_doc : doc._interactions)
        {
            auto interaction = FromInputInteractionDocument(interaction_doc);
            if (interaction)
                binding._interactions.emplace_back(std::move(interaction));
        }
        return binding;
    }

    void FillCompositeDocument(const InputAction &action, InputActionDocument &doc)
    {
        const auto &composite = action.GetComposite();
        if (!composite)
            return;

        if (const auto *axis_2d = dynamic_cast<const Axis2DCompositeBinding *>(composite.get()))
        {
            doc._composite_type = "Axis2D";
            doc._composite_params = Vector4f(axis_2d->_normalize ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
            doc._composite_bindings = {ToInputBindingDocument(axis_2d->_up), ToInputBindingDocument(axis_2d->_down),
                                       ToInputBindingDocument(axis_2d->_left), ToInputBindingDocument(axis_2d->_right)};
        }
        else if (const auto *axis_1d = dynamic_cast<const Axis1DCompositeBinding *>(composite.get()))
        {
            doc._composite_type = "Axis1D";
            doc._composite_bindings = {ToInputBindingDocument(axis_1d->_positive), ToInputBindingDocument(axis_1d->_negative)};
        }
        else if (const auto *button_with_modifier = dynamic_cast<const ButtonWithModifierCompositeBinding *>(composite.get()))
        {
            doc._composite_type = "ButtonWithModifier";
            doc._composite_bindings = {ToInputBindingDocument(button_with_modifier->_modifier),
                                       ToInputBindingDocument(button_with_modifier->_button)};
        }
    }

    Scope<InputCompositeBinding> FromInputCompositeDocument(const InputActionDocument &doc)
    {
        if (doc._composite_type == "Axis2D" && doc._composite_bindings.size() >= 4u)
        {
            auto composite = MakeScope<Axis2DCompositeBinding>();
            composite->_normalize = doc._composite_params.x != 0.0f;
            composite->_up = FromInputBindingDocument(doc._composite_bindings[0]);
            composite->_down = FromInputBindingDocument(doc._composite_bindings[1]);
            composite->_left = FromInputBindingDocument(doc._composite_bindings[2]);
            composite->_right = FromInputBindingDocument(doc._composite_bindings[3]);
            return composite;
        }
        if (doc._composite_type == "Axis1D" && doc._composite_bindings.size() >= 2u)
        {
            auto composite = MakeScope<Axis1DCompositeBinding>();
            composite->_positive = FromInputBindingDocument(doc._composite_bindings[0]);
            composite->_negative = FromInputBindingDocument(doc._composite_bindings[1]);
            return composite;
        }
        if (doc._composite_type == "ButtonWithModifier" && doc._composite_bindings.size() >= 2u)
        {
            auto composite = MakeScope<ButtonWithModifierCompositeBinding>();
            composite->_modifier = FromInputBindingDocument(doc._composite_bindings[0]);
            composite->_button = FromInputBindingDocument(doc._composite_bindings[1]);
            return composite;
        }
        return nullptr;
    }

    InputActionDocument ToInputActionDocument(const InputAction &action)
    {
        InputActionDocument doc;
        doc._name = action.GetName();
        doc._id = action.GetId();
        doc._action_type = static_cast<u8>(action.GetActionType());
        doc._value_type = static_cast<u8>(action.GetValueType());
        doc._merge_strategy = static_cast<u8>(action.GetMergeStrategy());
        for (const auto &binding : action.GetBindings())
            doc._bindings.emplace_back(ToInputBindingDocument(binding));
        FillCompositeDocument(action, doc);
        return doc;
    }

    InputAction FromInputActionDocument(const InputActionDocument &doc)
    {
        InputAction action(doc._name);
        action.SetId(doc._id);
        action.SetActionType(static_cast<EInputActionType>(doc._action_type));
        action.SetValueType(static_cast<EInputValueType>(doc._value_type));
        action.SetMergeStrategy(static_cast<EBindingMergeStrategy>(doc._merge_strategy));
        for (const auto &binding_doc : doc._bindings)
            action.AddBinding(FromInputBindingDocument(binding_doc));
        auto composite = FromInputCompositeDocument(doc);
        if (composite)
            action.SetComposite(std::move(composite));
        return action;
    }

    InputActionMapDocument ToInputActionMapDocument(const InputActionMap &action_map)
    {
        InputActionMapDocument doc;
        doc._name = action_map.GetName();
        doc._id = action_map.GetId();
        for (const auto &action : action_map.GetActions())
            doc._actions.emplace_back(ToInputActionDocument(action));
        return doc;
    }

    InputActionMap FromInputActionMapDocument(const InputActionMapDocument &doc)
    {
        InputActionMap action_map(doc._name);
        action_map.SetId(doc._id);
        for (const auto &action_doc : doc._actions)
            action_map.AddAction(FromInputActionDocument(action_doc));
        return action_map;
    }

    InputContextDocument ToInputContextDocument(const InputContext &context)
    {
        InputContextDocument doc;
        doc._name = context.GetName();
        doc._priority = context.GetPriority();
        doc._consume_input = context.ConsumeInput();
        doc._block_lower_contexts = context.BlocksLowerContexts();
        doc._active = context.IsActive();
        for (const auto &action_map : context.GetActionMaps())
        {
            if (action_map)
                doc._action_map_names.emplace_back(action_map->GetName());
        }
        return doc;
    }

    InputContext FromInputContextDocument(const InputContextDocument &doc)
    {
        InputContext context(doc._name);
        context.SetPriority(doc._priority);
        context.SetConsumeInput(doc._consume_input);
        context.SetBlocksLowerContexts(doc._block_lower_contexts);
        context.SetActive(doc._active);
        for (const auto &action_map_name : doc._action_map_names)
            context.AddActionMap(MakeRef<InputActionMap>(action_map_name));
        return context;
    }
} // anonymous namespace


// ============================================================
// SpriteAssetHandler
// ============================================================

const Type *SpriteAssetHandler::AssetType() const
{
    return Sprite::StaticType();
}

Scope<Asset> SpriteAssetHandler::Load(const AssetLoadContext &context)
{
    SpriteAssetDocument document;
    if (!LoadAssetDocument(context._system_path, document))
        return nullptr;

    Ref<Texture2D> texture;
    if (document._texture != Guid::EmptyGuid())
        texture = context._resource_mgr->Load<Texture2D>(document._texture);

    auto sprite = MakeRef<Sprite>(document._header._asset_name);
    sprite->_texture.Set(document._texture, std::move(texture));
    sprite->_uv_rect = document._uv_rect;
    sprite->_pivot = document._pivot;
    // Sprite assets written before the uniform-size model stored the final width and height.
    // Keep those assets loadable by using the old height as the new uniform base size.
    sprite->_size = std::max(document._size.y, 0.0001f);
    sprite->_border = document._border;

    auto asset = MakeScope<Asset>(Guid(document._header._guid),Sprite::StaticType(),context._asset_path);
    asset->_p_obj = sprite;

    return asset;
}

bool SpriteAssetHandler::Save(const AssetSaveContext &context)
{
    const Sprite *sprite = context._asset->As<Sprite>();
    if (sprite == nullptr)
        return false;

    SpriteAssetDocument document;
    document._header = MakeAssetDocumentHeader(context._asset);
    document._texture = sprite->_texture.GetGuid();
    if (document._texture.IsEmpty() && sprite->_texture != nullptr)
        document._texture = context._resource_mgr->GetAssetGuid(sprite->_texture.get());
    if (!document._texture.IsEmpty())
        document._header._dependencies.push_back(AssetDependency{document._texture, EAssetDependencyType::kRuntime});
    document._uv_rect = sprite->_uv_rect;
    document._pivot = sprite->_pivot;
    document._size = sprite->GetRenderSize();
    document._border = sprite->_border;

    return SaveAssetDocument(context._system_path, document);
}

// ============================================================
// SpriteAtlasAssetHandler
// ============================================================

const Type *SpriteAtlasAssetHandler::AssetType() const
{
    return SpriteAtlas::StaticType();
}

Scope<Asset> SpriteAtlasAssetHandler::Load(const AssetLoadContext &context)
{
    SpriteAtlasAssetDocument document;
    if (!LoadAssetDocument(context._system_path, document))
        return nullptr;

    Ref<Texture2D> texture;
    if (document._texture != Guid::EmptyGuid())
        texture = context._resource_mgr->Load<Texture2D>(document._texture);

    auto atlas = MakeRef<SpriteAtlas>(document._header._asset_name);
    atlas->SetTexture(document._texture, std::move(texture));
    auto asset = MakeScope<Asset>(Guid(document._header._guid), SpriteAtlas::StaticType(), context._asset_path);
    asset->_p_obj = atlas;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);

    for (const auto &entry : document._sprites)
    {
        Guid sprite_guid = entry._guid;
        if (sprite_guid.IsEmpty())
            sprite_guid = Guid::Generate();

        auto sprite = MakeRef<Sprite>(entry._name);
        sprite->_texture.Set(document._texture, texture);
        sprite->_uv_rect = entry._uv_rect;
        sprite->_pivot = entry._pivot;
        sprite->_size = std::max(entry._size, 0.0001f);
        sprite->_border = entry._border;
        atlas->Sprites().push_back(sprite);
        context._resource_mgr->RegisterSubAsset(asset.get(), sprite_guid, sprite, entry._name);
    }

    return asset;
}

bool SpriteAtlasAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *atlas = context._asset->As<SpriteAtlas>();
    if (atlas == nullptr)
        return false;

    SpriteAtlasAssetDocument document;
    document._header = MakeAssetDocumentHeader(context._asset);
    document._texture = atlas->TextureRef().GetGuid();
    if (document._texture.IsEmpty() && atlas->Texture() != nullptr)
        document._texture = context._resource_mgr->GetAssetGuid(atlas->Texture().get());
    if (!document._texture.IsEmpty())
        document._header._dependencies.emplace_back(document._texture, EAssetDependencyType::kRuntime);

    for (const auto &sprite : atlas->Sprites())
    {
        if (sprite == nullptr)
            continue;
        SpriteAtlasEntryDocument entry;
        entry._guid = context._resource_mgr->GetAssetGuid(sprite.get());
        if (entry._guid.IsEmpty())
        {
            entry._guid = Guid::Generate();
            context._resource_mgr->RegisterSubAsset(const_cast<Asset *>(context._asset), entry._guid, sprite,
                                                    sprite->Name());
        }
        entry._name = sprite->Name();
        entry._uv_rect = sprite->_uv_rect;
        entry._pivot = sprite->_pivot;
        entry._size = sprite->_size;
        entry._border = sprite->_border;
        document._sprites.emplace_back(entry);
    }

    return SaveAssetDocument(context._system_path, document);
}

// ============================================================
// AudioClipAssetHandler
// ============================================================

const Type *AudioClipAssetHandler::AssetType() const
{
    return AudioClip::StaticType();
}

Scope<Asset> AudioClipAssetHandler::Load(const AssetLoadContext &context)
{
    AudioClipDocument doc;
    if (!LoadAssetDocument(context._system_path, doc))
        return nullptr;

    const String source_file = doc._source_file;
    const String resolved_file = ResolveExternalAssetPath(context._asset_path, source_file);
        auto clip = MakeRef<AudioClip>();
        clip->Name(doc._header._asset_name);
    clip->_load_mode = doc._load_mode;
    clip->_channel_mode = doc._channel_mode;
    clip->_force_mono = doc._force_mono;
    clip->_runtime_path = PathUtils::ToUtf8(context._resource_mgr->GetResSysPath(resolved_file));

    auto asset = MakeScope<Asset>(Guid(doc._header._guid), AudioClip::StaticType(), context._asset_path);
    asset->_external_asset_path = source_file;
    asset->_p_obj = clip;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool AudioClipAssetHandler::Save(const AssetSaveContext &context)
{
    const AudioClip *clip = context._asset->As<AudioClip>();
    if (clip == nullptr)
        return false;

    AudioClipDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._source_file = MakeStoredExternalAssetPath(context._asset->_external_asset_path);
    doc._load_mode = clip->_load_mode;
    doc._channel_mode = clip->_channel_mode;
    doc._force_mono = clip->_force_mono;

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save audio clip to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    return true;
}

// ============================================================
// ShaderAssetHandler
// ============================================================

const Type *ShaderAssetHandler::AssetType() const
{
    return Shader::StaticType();
}

Scope<Asset> ShaderAssetHandler::Load(const AssetLoadContext &context)
{
    auto sys_path = context._system_path;
    ShaderAssetDocument doc;
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;

    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._asset_path, file);
    auto asset = MakeScope<Asset>(Guid(doc._header._guid),Shader::StaticType(),context._asset_path);
    asset->_external_asset_path = file;
    asset->_p_obj = Shader::Create(context._resource_mgr->GetResSysPath(resolved_file).wstring());
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool ShaderAssetHandler::Save(const AssetSaveContext &context)
{
    auto shader = context._asset->As<Shader>();
    auto [vs, ps] = shader->GetShaderEntry();
    ShaderAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._file = MakeStoredExternalAssetPath(context._asset->_external_asset_path);
    doc._vs_entry = vs;
    doc._ps_entry = ps;
    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save shader to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    return true;
}

// ============================================================
// ComputeShaderAssetHandler
// ============================================================

const Type *ComputeShaderAssetHandler::AssetType() const
{
    return ComputeShader::StaticType();
}

Scope<Asset> ComputeShaderAssetHandler::Load(const AssetLoadContext &context)
{
    auto sys_path = context._system_path;
    ComputeShaderAssetDocument doc;
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;

    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._asset_path, file);
    auto asset = MakeScope<Asset>(Guid(doc._header._guid),ComputeShader::StaticType(),context._asset_path);
    asset->_external_asset_path = file;
    bool defer_compile = false;
    if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(context._import_setting))
        defer_compile = shader_setting->_defer_compile;
    asset->_p_obj = ComputeShader::Create(context._resource_mgr->GetResSysPath(resolved_file).wstring(), defer_compile);
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool ComputeShaderAssetHandler::Save(const AssetSaveContext &context)
{
    ComputeShaderAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._file = MakeStoredExternalAssetPath(context._asset->_external_asset_path);
    doc._kernel = "Noname";

    // Check import settings for kernel name
    if (const auto *setting = context._resource_mgr->GetImportSetting(context._asset_path))
    {
        if (auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(setting))
        {
            if (!shader_setting->_cs_kernel.empty())
                doc._kernel = shader_setting->_cs_kernel;
        }
    }

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save compute shader to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    return true;
}

// ============================================================
// RayTracingShaderAssetHandler
// ============================================================

const Type *RayTracingShaderAssetHandler::AssetType() const
{
    return RayTracingShader::StaticType();
}

Scope<Asset> RayTracingShaderAssetHandler::Load(const AssetLoadContext &context)
{
    auto sys_path = context._system_path;
    ShaderAssetDocument doc;
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;

    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._asset_path, file);
    auto asset = MakeScope<Asset>(Guid(doc._header._guid), RayTracingShader::StaticType(), context._asset_path);
    asset->_external_asset_path = file;
    asset->_p_obj = RayTracingShader::Create(context._resource_mgr->GetResSysPath(resolved_file).wstring(),
                                             doc._header._asset_name);
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool RayTracingShaderAssetHandler::Save(const AssetSaveContext &context)
{
    ShaderAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._file = MakeStoredExternalAssetPath(context._asset->_external_asset_path);
    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save ray tracing shader to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    return true;
}

// ============================================================
// TextureAssetHandler
// ============================================================

const Type *TextureAssetHandler::AssetType() const
{
    return Texture2D::StaticType();
}

Scope<Asset> TextureAssetHandler::Load(const AssetLoadContext &context)
{
    auto sys_path = context._system_path;
    Texture2DAssetDocument doc;
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;
    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._asset_path, file);
    auto json_setting = doc._import_setting;

    const Path source_system_path = context._resource_mgr->GetResSysPath(resolved_file);
    AssetArtifactKey artifact_key;
    SourceFingerprint source_fingerprint;
    artifact_key._importer_version = kTextureImporterVersion;
    artifact_key._artifact_version = kTextureArtifactVersion;
    artifact_key._import_setting_hash = HashTextureImportSetting(json_setting);

    Ref<Texture2D> tex;
    bool loaded_from_artifact = false;
    u64 artifact_read_us = 0u;
    u64 native_import_us = 0u;
    u64 runtime_create_us = 0u;
    u64 gpu_upload_us = 0u;
    u64 artifact_write_us = 0u;
    u64 artifact_size = 0u;
    Path artifact_path;
    Vector<u8> artifact_data;
    bool artifact_loaded = false;
    bool artifact_deserialized = false;
    bool artifact_store_attempted = false;
    bool artifact_stored = false;
    bool artifact_serialized = false;
    bool artifact_exists_before_load = false;
    bool artifact_exists_after_store = false;
    bool native_imported = false;
    const bool has_source_fingerprint = CalculateSourceFingerprint(source_system_path, source_fingerprint);
    if (context._has_runtime_payload)
    {
        artifact_key = context._runtime_artifact_key;
        artifact_path = context._runtime_payload_path;
        artifact_loaded = ReadBinaryFile(artifact_path, artifact_data);
        artifact_size = artifact_data.size();
        TextureArtifact artifact;
        artifact_deserialized = artifact_loaded &&
                                DeserializeTextureArtifact(artifact_data, artifact_key, artifact);
        if (artifact_deserialized)
        {
            tex = CreateTextureFromArtifact(artifact);
            loaded_from_artifact = tex != nullptr;
        }
        artifact_data.clear();
        if (tex == nullptr)
        {
            LOG_ERROR("Texture cooked payload failed: asset_path={}, payload_path={}", context._asset_path,
                      PathUtils::ToUtf8(context._runtime_payload_path));
            return nullptr;
        }
    }
    if (!context._has_runtime_payload && has_source_fingerprint)
    {
        artifact_key._source_hash = source_fingerprint._content_hash;
        if (context._derived_data_cache != nullptr)
        {
            artifact_path = context._derived_data_cache->GetArtifactPath(Guid(doc._header._guid), artifact_key);
            std::error_code artifact_error;
            artifact_exists_before_load = fs::is_regular_file(artifact_path, artifact_error);
            if (artifact_error && artifact_error != std::errc::no_such_file_or_directory)
                LOG_WARNING("Texture artifact inspect failed: {} ({})", PathUtils::ToUtf8(artifact_path),
                            artifact_error.message());
        }
        const auto artifact_read_start = std::chrono::steady_clock::now();
        artifact_loaded = !context._force_reimport && context._derived_data_cache != nullptr &&
                          context._derived_data_cache->TryLoad(Guid(doc._header._guid), artifact_key, artifact_data);
        artifact_read_us = ElapsedMicroseconds(artifact_read_start);
        if (artifact_loaded)
        {
            artifact_size = artifact_data.size();
            const auto runtime_create_start = std::chrono::steady_clock::now();
            TextureArtifact artifact;
            artifact_deserialized = DeserializeTextureArtifact(artifact_data, artifact_key, artifact);
            if (artifact_deserialized)
            {
                tex = CreateTextureFromArtifact(artifact);
                if (tex != nullptr)
                {
                    loaded_from_artifact = true;
                    LOG_MODULE_DEBUG(ELogModule::kAsset, "Texture artifact cache hit: {}",
                                     PathUtils::ToUtf8(source_system_path));
                }
            }
            runtime_create_us = ElapsedMicroseconds(runtime_create_start);
            artifact_data.clear();
        }
    }

    if (tex == nullptr && !context._has_runtime_payload)
    {
        TextureArtifact artifact;
        TextureImporter importer;
        const auto native_import_start = std::chrono::steady_clock::now();
        native_imported = importer.Import(source_system_path, json_setting, artifact);
        if (native_imported)
        {
            native_import_us = ElapsedMicroseconds(native_import_start);
            tex = CreateTextureFromArtifact(artifact);
            if (tex != nullptr && has_source_fingerprint && context._derived_data_cache != nullptr)
            {
                artifact_store_attempted = true;
                const auto artifact_write_start = std::chrono::steady_clock::now();
                Vector<u8> serialized_artifact;
                artifact_serialized = SerializeTextureArtifact(artifact, artifact_key, serialized_artifact);
                if (artifact_serialized)
                {
                    artifact_size = serialized_artifact.size();
                    artifact_stored = context._derived_data_cache->Store(Guid(doc._header._guid), artifact_key,
                                                                          serialized_artifact);
                    std::error_code artifact_error;
                    artifact_exists_after_store = fs::is_regular_file(artifact_path, artifact_error);
                    if (artifact_error && artifact_error != std::errc::no_such_file_or_directory)
                        LOG_WARNING("Texture artifact inspect after store failed: {} ({})",
                                    PathUtils::ToUtf8(artifact_path), artifact_error.message());
                }
                artifact_write_us = ElapsedMicroseconds(artifact_write_start);
            }
        }
        else
        {
            native_import_us = ElapsedMicroseconds(native_import_start);
        }
    }
    if (tex == nullptr)
    {
        LOG_ERROR("Texture load failed: asset_path={}, source_path={}, PathUtils::ToUtf8(artifact_path)={}, "
                  "has_source_fingerprint={}, cache_available={}, artifact_exists_before_load={}, "
                  "artifact_loaded={}, artifact_deserialized={}, native_imported={}, artifact_store_attempted={}, "
                  "artifact_serialized={}, artifact_stored={}, artifact_read={} us, native_import={} us, "
                  "runtime_create={} us, artifact_write={} us)",
                  context._asset_path, PathUtils::ToUtf8(source_system_path), PathUtils::ToUtf8(artifact_path),
                  has_source_fingerprint, context._derived_data_cache != nullptr, artifact_exists_before_load,
                  artifact_loaded, artifact_deserialized, native_imported, artifact_store_attempted,
                  artifact_serialized, artifact_stored, artifact_read_us, native_import_us, runtime_create_us,
                  artifact_write_us);
        return nullptr;
    }
    const String texture_name = !doc._header._asset_name.empty()
        ? doc._header._asset_name
        : PathUtils::GetFileName(context._asset_path);
    tex->Name(texture_name);
    tex->SetSamplerDesc(json_setting._sampler_desc);
    const auto gpu_upload_start = std::chrono::steady_clock::now();
    tex->Apply();
    gpu_upload_us = ElapsedMicroseconds(gpu_upload_start);
    LOG_MODULE_DEBUG(ELogModule::kAsset,
                     "Texture artifact {}: {} (PathUtils::ToUtf8(artifact_path)={}, has_source_fingerprint={}, "
                     "cache_available={}, "
                     "artifact_exists_before_load={}, artifact_store_attempted={}, artifact_serialized={}, "
                     "artifact_stored={}, artifact_exists_after_store={}, artifact_read={} us, "
                     "native_import={} us, runtime_create={} us, gpu_upload={} us, artifact_write={} us, "
                     "artifact_size={} bytes)",
                     loaded_from_artifact ? "hit" : "miss", PathUtils::ToUtf8(source_system_path),
                     PathUtils::ToUtf8(artifact_path), has_source_fingerprint, context._derived_data_cache != nullptr,
                     artifact_exists_before_load, artifact_store_attempted, artifact_serialized, artifact_stored,
                     artifact_exists_after_store, artifact_read_us, native_import_us, runtime_create_us, gpu_upload_us,
                     artifact_write_us, artifact_size);
    auto asset = MakeScope<Asset>(Guid(doc._header._guid),Texture2D::StaticType(),context._asset_path);
    asset->_external_asset_path = file;
    asset->_artifact_key = artifact_key;
    asset->_p_obj = tex;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);

    // Store import setting
    context._resource_mgr->SetImportSetting(context._asset_path, json_setting);
    return asset;
}

bool TextureAssetHandler::Save(const AssetSaveContext &context)
{
    Texture2DAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._file = MakeStoredExternalAssetPath(context._asset->_external_asset_path);

    if (const auto *setting = context._resource_mgr->GetImportSetting(context._asset_path))
    {
        if (auto *tex_setting = dynamic_cast<const TextureImportSetting *>(setting))
        {
            doc._import_setting = *tex_setting;
        }
    }

    if (auto *texture = context._asset->As<Texture2D>())
        doc._import_setting._sampler_desc = texture->GetSamplerDesc();

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save texture2d to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    return true;
}

// ============================================================
// MaterialAssetHandler
// ============================================================

const Type *MaterialAssetHandler::AssetType() const
{
    return Material::StaticType();
}

Scope<Asset> MaterialAssetHandler::Load(const AssetLoadContext &context)
{
    Path sys_path = context._system_path;
    MaterialAssetDocument doc;
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;

    const Guid shader_guid(doc._shader_guid);
    Ref<Shader> shader_asset = shader_guid.IsEmpty() ? nullptr : context._resource_mgr->Load<Shader>(shader_guid);
    Shader *shader = shader_asset.get();
    if (shader == nullptr && !shader_guid.IsEmpty())
        LOG_WARNING("Load material with path: {} has missing shader reference {}", PathUtils::ToUtf8(sys_path),
                    doc._shader_guid);

    Ref<Material> mat = MakeRef<Material>(shader, doc._header._asset_name);
    mat->SetShaderGuid(shader_guid);

    mat->SavedKeyworkds().clear();
    for (auto &kw : doc._keywords)
    {
        if (!kw.empty()) mat->SavedKeyworkds().insert(kw);
    }
    if (shader != nullptr)
    {
        mat->Construct(true);
        for (auto &prop : doc._float_properties)
            mat->SetFloat(prop._name, prop._value);
        for (auto &prop : doc._vector_properties)
        {
            if (std::find(doc._color_properties.begin(), doc._color_properties.end(), prop._name) != doc._color_properties.end())
            {
                const Color linear = Color::FromSrgb(Color(prop._value));
                prop._value = Vector4f(linear.r, linear.g, linear.b, linear.a);
            }
            mat->SetVector(prop._name, prop._value);
        }
        for (auto &prop : doc._uint_properties)
            mat->SetInt(prop._name, prop._value);
        for (auto &prop : doc._int_vector_properties)
            mat->SetVector(prop._name, prop._value);
    }

    for (auto &prop : doc._texture_properties)
    {
        mat->SetTextureSamplingSettings(ShaderPropertyRegistry::Get().Intern(prop._name), prop._sampling);
        if (prop._texture_guid.empty())
            continue;
        const Guid texture_guid(prop._texture_guid);
        mat->SetTextureGuid(prop._name, texture_guid);
        auto texture_asset_path = ResourceMgr::Get().GuidToAssetPath(texture_guid);
        if (!texture_asset_path.empty())
        {
            Ref<Texture2D> texture = context._resource_mgr->Load<Texture2D>(texture_asset_path);
            if (texture != nullptr)
                mat->SetTexture(prop._name, texture.get());
            else
                LOG_WARNING("Load material: {}, property {} has missing texture reference {}", mat->Name(),
                            prop._name, prop._texture_guid);
        }
        else
        {
            LOG_WARNING("Load material: {}, property {} failed!", mat->Name(), prop._name);
        }
    }

    if (mat->IsStandardLit())
    {
        mat->SurfaceType((ESurfaceType)mat->GetUint("_surface"));
        mat->MaterialID((EMaterialID)mat->GetUint("_MaterialID"));
    }

    auto asset = MakeScope<Asset>(Guid(doc._header._guid),Material::StaticType(),context._asset_path);
    asset->_p_obj = mat;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool MaterialAssetHandler::Save(const AssetSaveContext &context)
{
    Material *mat = context._asset->As<Material>();
    if (mat == nullptr)
    {
        LOG_ERROR("Save material to {} failed, asset is not a Material", PathUtils::ToUtf8(context._system_path));
        return false;
    }

    std::multimap<std::string, ShaderPropertyInfo *> props;
    for (auto &prop : mat->GetShaderProperty())
        props.insert(std::make_pair(prop->_value_name, prop));

    MaterialAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    Guid shader_guid = mat->ShaderGuid();
    if (shader_guid.IsEmpty() && mat->GetShader() != nullptr)
        shader_guid = context._resource_mgr->GetAssetGuid(mat->GetShader());
    doc._shader_guid = shader_guid.ToString();
    if (!shader_guid.IsEmpty())
        doc._header._dependencies.emplace_back(shader_guid, EAssetDependencyType::kRuntime);
    doc._keywords.assign(mat->SavedKeyworkds().begin(), mat->SavedKeyworkds().end());

    auto float_props = mat->GetShader() != nullptr ? mat->GetAllFloatValue() : List<std::tuple<String, float>>{};
    auto vector_props = mat->GetShader() != nullptr ? mat->GetAllVectorValue() : List<std::tuple<String, Vector4f>>{};
    auto int_vector_props = mat->GetShader() != nullptr ? mat->GetAllIntVectorValue() : List<std::tuple<String, Vector4Int>>{};
    auto uint_props = mat->GetShader() != nullptr ? mat->GetAllUintValue() : List<std::tuple<String, u32>>{};

    for (auto &[name, value] : uint_props)
    {
        AssetNamedUIntProperty entry;
        entry._name = name;
        entry._value = value;
        doc._uint_properties.push_back(entry);
    }
    for (auto &[name, value] : float_props)
    {
        AssetNamedFloatProperty entry;
        entry._name = name;
        entry._value = value;
        doc._float_properties.push_back(entry);
    }
    for (auto &[name, value] : vector_props)
    {
        AssetNamedVectorProperty entry;
        entry._name = name;
        const auto prop_it = props.find(name);
        const bool is_color = prop_it != props.end() && prop_it->second->_type == EShaderPropertyType::kColor;
        if (is_color)
        {
            const Color srgb = Color(value).ToSrgb();
            entry._value = Vector4f(srgb.r, srgb.g, srgb.b, srgb.a);
            doc._color_properties.emplace_back(name);
        }
        else
        {
            entry._value = value;
        }
        doc._vector_properties.push_back(entry);
    }
    for (auto &[name, value] : int_vector_props)
    {
        AssetNamedIntVectorProperty entry;
        entry._name = name;
        entry._value = value;
        doc._int_vector_properties.push_back(entry);
    }
    for (auto &[prop_name, prop] : props)
    {
        if (prop->_type == EShaderPropertyType::kTexture2D)
        {
            auto tex = reinterpret_cast<Texture *>(prop->_value_ptr);
            Guid tex_guid = mat->TextureGuid(prop->_value_name);
            if (tex)
            {
                Asset *linked_asset = context._resource_mgr->GetLinkedAsset(tex);
                if (linked_asset && linked_asset->_asset_type == Texture2D::StaticType())
                    tex_guid = linked_asset->GetGuid();
                else if (tex_guid.IsEmpty())
                {
                    AL_ASSERT(true);
                    LOG_ERROR("Texture2D {} hasn't a linked asset or asset type error!", tex->Name());
                }
            }
            AssetTextureBinding entry;
            entry._name = prop->_value_name;
            entry._sampling = mat->GetTextureSamplingSettings(prop->_property_id);
            entry._texture_guid = tex_guid == Guid::EmptyGuid() ? String{} : tex_guid.ToString();
            doc._texture_properties.push_back(entry);
            if (!tex_guid.IsEmpty())
                doc._header._dependencies.emplace_back(tex_guid, EAssetDependencyType::kRuntime);
        }
    }
    if (props.empty())
    {
        for (const auto &[name, guid] : mat->TextureGuids())
        {
            if (guid.IsEmpty())
                continue;
            AssetTextureBinding entry;
            entry._name = name;
            entry._sampling = mat->GetTextureSamplingSettings(ShaderPropertyRegistry::Get().Intern(name));
            entry._texture_guid = guid.ToString();
            doc._texture_properties.push_back(std::move(entry));
            doc._header._dependencies.emplace_back(guid, EAssetDependencyType::kRuntime);
        }
    }

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save material to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    LOG_WARNING("Save material to {}", PathUtils::ToUtf8(context._system_path));
    return true;
}

// ============================================================
// SkeletonAssetHandler
// ============================================================

const Type *SkeletonAssetHandler::AssetType() const
{
    return SkeletonAsset::StaticType();
}

Scope<Asset> SkeletonAssetHandler::Load(const AssetLoadContext &context)
{
    SkeletonAssetDocument document;
    if (!LoadAssetDocument(context._system_path, document))
        return nullptr;

    auto skeleton_asset = MakeRef<SkeletonAsset>();
    skeleton_asset->Name(document._header._asset_name);
    Skeleton &skeleton = skeleton_asset->GetSkeletonMutable();
    skeleton.Clear();
    for (const SkeletonJointDocument &joint_document : document._joints)
    {
        Joint joint;
        joint._name = joint_document._name;
        joint._parent = joint_document._parent;
        joint._inv_bind_pos = joint_document._inverse_bind_pose;
        skeleton.AddJoint(joint);
        skeleton.SetBindPoseLocalTransform(skeleton.JointNum() - 1u, joint_document._bind_local_transform);
    }
    skeleton_asset->Rebuild();

    auto asset = MakeScope<Asset>(Guid(document._header._guid), SkeletonAsset::StaticType(), context._asset_path);
    asset->_p_obj = std::move(skeleton_asset);
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool SkeletonAssetHandler::Save(const AssetSaveContext &context)
{
    const SkeletonAsset *skeleton_asset = context._asset->As<SkeletonAsset>();
    if (skeleton_asset == nullptr)
        return false;

    SkeletonAssetDocument document;
    document._header = MakeAssetDocumentHeader(context._asset);
    const Skeleton &skeleton = skeleton_asset->GetSkeleton();
    document._joints.reserve(skeleton.JointNum());
    for (u32 index = 0u; index < skeleton.JointNum(); ++index)
    {
        const Joint &joint = skeleton[index];
        SkeletonJointDocument &joint_document = document._joints.emplace_back();
        joint_document._name = joint._name;
        joint_document._parent = joint._parent;
        joint_document._inverse_bind_pose = joint._inv_bind_pos;
        joint_document._bind_local_transform = skeleton.GetBindPose().GetLocalTransform(index);
    }
    return SaveAssetDocument(context._system_path, document);
}

// ============================================================
// MeshAssetHandler (handles Mesh)
// ============================================================

const Type *MeshAssetHandler::AssetType() const
{
    return Mesh::StaticType();
}

static Scope<Asset> LoadMeshImpl(const AssetLoadContext &context)
{
    auto sys_path = context._system_path;
    List<Ref<AnimationClip>> clips;
    MeshAssetDocument doc;
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;
    if (doc._material_identity_version > 1u)
    {
        LOG_ERROR("Unsupported mesh material identity version {}", doc._material_identity_version);
        return nullptr;
    }

    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._asset_path, file);
    MeshImportSetting setting = doc._import_setting;
    setting._import_flag |= MeshImportSetting::kImportFlagMesh;
    setting._mesh_name = doc._inner_file_name;
    if (!doc._skeleton.IsEmpty())
        setting._skeleton = doc._skeleton;
    // 文档里按 submesh 记录了导入时生成的材质资产，重新走原生导入时要把这些槽位接回去
    Vector<Guid> slot_material_guids;
    slot_material_guids.reserve(doc._materials.size());
    for (const String &material_guid : doc._materials)
        slot_material_guids.emplace_back(material_guid.empty() ? Guid::EmptyGuid() : Guid(material_guid));

    const auto apply_doc_material_refs = [&slot_material_guids, &doc](const Ref<Mesh> &mesh) -> bool
    {
        if (mesh == nullptr)
            return false;
        for (u16 slot = 0u; slot < slot_material_guids.size() && slot < mesh->GetCacheMaterials().size(); ++slot)
            mesh->SetCacheMaterialAssetGuid(slot, slot_material_guids[slot]);
        String error;
        if (!ResolveEmbeddedMaterialIdentities(mesh->GetMutableCacheMaterials(), doc._embedded_materials,
                                              doc._material_identity_version >= 1u, error))
        {
            LOG_ERROR("Mesh material identity: {}", error);
            return false;
        }
        return true;
    };

    if (context._has_runtime_payload)
    {
        Vector<u8> payload;
        MeshArtifact artifact;
        if (!ReadBinaryFile(context._runtime_payload_path, payload) ||
            !DeserializeMeshArtifact(payload, context._runtime_artifact_key, artifact))
        {
            LOG_ERROR("Mesh cooked payload failed: asset_path={}, payload_path={}", context._asset_path,
                      PathUtils::ToUtf8(context._runtime_payload_path));
            return nullptr;
        }

        Ref<Mesh> mesh = CreateMeshFromArtifact(artifact);
        if (mesh == nullptr)
        {
            LOG_ERROR("Mesh cooked payload created no runtime mesh: asset_path={}, payload_path={}",
                      context._asset_path, PathUtils::ToUtf8(context._runtime_payload_path));
            return nullptr;
        }
        if (!apply_doc_material_refs(mesh)) return nullptr;
        if (!doc._skeleton.IsEmpty())
        {
            Ref<SkeletonAsset> skeleton_asset = context._resource_mgr->GetRef<SkeletonAsset>(doc._skeleton);
            if (skeleton_asset == nullptr)
                skeleton_asset = context._resource_mgr->Load<SkeletonAsset>(doc._skeleton);
            auto *skeleton_mesh = dynamic_cast<SkeletonMesh *>(mesh.get());
            if (skeleton_mesh == nullptr)
            {
                LOG_ERROR("Mesh {} references an invalid SkeletonAsset {}", context._asset_path,
                          doc._skeleton.ToString());
                return nullptr;
            }
            skeleton_mesh->SetSkeletonAsset(doc._skeleton, std::move(skeleton_asset));
        }
        mesh->Apply();
        const bool is_skeleton_mesh = dynamic_cast<SkeletonMesh *>(mesh.get()) != nullptr;
        auto asset = MakeScope<Asset>(Guid(doc._header._guid), Mesh::StaticType(), context._asset_path);
        asset->_asset_type = is_skeleton_mesh ? static_cast<const Type *>(SkeletonMesh::StaticType())
                                              : static_cast<const Type *>(Mesh::StaticType());
        asset->_external_asset_path = file;
        asset->_artifact_key = context._runtime_artifact_key;
        asset->_p_obj = mesh;
        asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
        context._resource_mgr->CreateAndRegisterEmbeddedMaterial(mesh.get(), slot_material_guids);
        return asset;
    }

    const Path source_system_path = context._resource_mgr->GetResSysPath(resolved_file);
    // Durable procedural mesh source, independent of disposable DDC and external DCC files.
    if (std::filesystem::path(source_system_path).extension() == ".almesh")
    {
        std::ifstream source(source_system_path, std::ios::binary);
        Vector<u8> bytes((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
        MeshArtifact artifact;
        AssetArtifactKey native_key;
        native_key._artifact_version = kMeshArtifactVersion;
        if (!source.is_open() || source.bad() || !DeserializeMeshArtifact(bytes, native_key, artifact))
            return nullptr;
        auto mesh = CreateMeshFromArtifact(artifact);
        if (!mesh) return nullptr;
        if (!apply_doc_material_refs(mesh)) return nullptr;
        mesh->Apply();
        auto asset = MakeScope<Asset>(Guid(doc._header._guid), Mesh::StaticType(), context._asset_path);
        asset->_p_obj = mesh;
        asset->_external_asset_path = file;
        return asset;
    }
    AssetArtifactKey artifact_key;
    SourceFingerprint source_fingerprint;
    artifact_key._importer_version = kMeshImporterVersion;
    artifact_key._artifact_version = kMeshArtifactVersion;
    artifact_key._import_setting_hash = HashMeshImportSetting(setting);
    artifact_key._dependency_hash = CalculateMeshDependencyHash(source_system_path);

    List<Ref<Mesh>> mesh_list;
    bool loaded_from_artifact = false;
    u64 artifact_read_us = 0u;
    u64 native_import_us = 0u;
    u64 runtime_create_us = 0u;
    u64 gpu_upload_us = 0u;
    u64 artifact_write_us = 0u;
    u64 artifact_size = 0u;
    Path artifact_path;
    if (CalculateSourceFingerprint(source_system_path, source_fingerprint))
    {
        artifact_key._source_hash = source_fingerprint._content_hash;
        if (context._derived_data_cache != nullptr)
            artifact_path = context._derived_data_cache->GetArtifactPath(Guid(doc._header._guid), artifact_key);
        Vector<u8> artifact_data;
        const auto artifact_read_start = std::chrono::steady_clock::now();
    const bool artifact_loaded = !context._force_reimport && context._derived_data_cache != nullptr &&
                                     context._derived_data_cache->TryLoad(Guid(doc._header._guid), artifact_key,
                                                                          artifact_data);
        artifact_read_us = ElapsedMicroseconds(artifact_read_start);
        if (artifact_loaded)
        {
            artifact_size = artifact_data.size();
            const auto runtime_create_start = std::chrono::steady_clock::now();
            MeshArtifact artifact;
            if (DeserializeMeshArtifact(artifact_data, artifact_key, artifact))
            {
                auto mesh = CreateMeshFromArtifact(artifact);
                if (mesh != nullptr)
                {
                    mesh_list.emplace_back(std::move(mesh));
                    loaded_from_artifact = true;
                    LOG_MODULE_DEBUG(ELogModule::kAsset, "Mesh artifact cache hit: {}",
                                     PathUtils::ToUtf8(source_system_path));
                }
            }
            runtime_create_us = ElapsedMicroseconds(runtime_create_start);
        }
    }

    // 文档是材质引用的权威来源：写回 cache materials，避免重新导入或重建 artifact 时丢掉引用
    const auto apply_doc_material_refs_to_list = [&apply_doc_material_refs, &mesh_list]() -> bool
    {
        for (const Ref<Mesh> &mesh : mesh_list)
            if (!apply_doc_material_refs(mesh)) return false;
        return true;
    };

    if (!loaded_from_artifact)
    {
        LOG_MODULE_DEBUG(ELogModule::kAsset, "Mesh artifact cache miss: {}", PathUtils::ToUtf8(source_system_path));
        const auto native_import_start = std::chrono::steady_clock::now();
        mesh_list = std::move(context._resource_mgr->LoadExternalMesh(source_system_path, setting, clips));
        native_import_us = ElapsedMicroseconds(native_import_start);
        if (!apply_doc_material_refs_to_list()) return nullptr;
        if (!mesh_list.empty() && artifact_key._source_hash != 0u && context._derived_data_cache != nullptr)
        {
            const auto artifact_write_start = std::chrono::steady_clock::now();
            MeshArtifact artifact;
            Vector<u8> serialized_artifact;
            if (BuildMeshArtifact(*mesh_list.front(), artifact) &&
                SerializeMeshArtifact(artifact, artifact_key, serialized_artifact))
            {
                artifact_size = serialized_artifact.size();
                context._derived_data_cache->Store(Guid(doc._header._guid), artifact_key, serialized_artifact);
            }
            artifact_write_us = ElapsedMicroseconds(artifact_write_start);
        }
    }
    if (mesh_list.empty())
        return nullptr;
    if (!apply_doc_material_refs_to_list()) return nullptr;
    if (!doc._skeleton.IsEmpty())
    {
        Ref<SkeletonAsset> skeleton_asset = context._resource_mgr->GetRef<SkeletonAsset>(doc._skeleton);
        if (skeleton_asset == nullptr)
            skeleton_asset = context._resource_mgr->Load<SkeletonAsset>(doc._skeleton);
        auto *skeleton_mesh = dynamic_cast<SkeletonMesh *>(mesh_list.front().get());
        if (skeleton_mesh == nullptr)
        {
            LOG_ERROR("Mesh {} references an invalid SkeletonAsset {}", context._asset_path,
                      doc._skeleton.ToString());
            return nullptr;
        }
        if (skeleton_asset != nullptr)
            skeleton_mesh->SetSkeletonAsset(doc._skeleton, std::move(skeleton_asset));
        else
        {
            skeleton_mesh->SetSkeletonAsset(doc._skeleton, nullptr);
            LOG_WARNING("Mesh {} has missing SkeletonAsset reference {}", context._asset_path,
                        doc._skeleton.ToString());
        }
    }
    if (loaded_from_artifact)
    {
        const auto gpu_upload_start = std::chrono::steady_clock::now();
        mesh_list.front()->Apply();
        gpu_upload_us = ElapsedMicroseconds(gpu_upload_start);
    }
    LOG_MODULE_DEBUG(
            ELogModule::kAsset,
            "Mesh artifact {}: {} (PathUtils::ToUtf8(artifact_path)={}, artifact_read={} us, native_import={} us, "
            "runtime_create={} us, gpu_upload={} us, artifact_write={} us, artifact_size={} bytes)",
            loaded_from_artifact ? "hit" : "miss", PathUtils::ToUtf8(source_system_path),
            PathUtils::ToUtf8(artifact_path), artifact_read_us, native_import_us, runtime_create_us, gpu_upload_us,
            artifact_write_us, artifact_size);

    bool is_sk_mesh = dynamic_cast<SkeletonMesh *>(mesh_list.front().get()) != nullptr;
    auto asset = MakeScope<Asset>(Guid(doc._header._guid),Mesh::StaticType(),context._asset_path);
    asset->_asset_type = is_sk_mesh ? (const Type*)SkeletonMesh::StaticType() : (const Type*)Mesh::StaticType();
    asset->_external_asset_path = file;
    asset->_artifact_key = artifact_key;
    asset->_p_obj = mesh_list.front();
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);

    context._resource_mgr->CreateAndRegisterEmbeddedMaterial(mesh_list.front().get(), slot_material_guids);
    context._resource_mgr->SetImportSetting(context._asset_path, setting);
    return asset;
}

Scope<Asset> MeshAssetHandler::Load(const AssetLoadContext &context)
{
    return LoadMeshImpl(context);
}

// 把网格按 submesh 记录的材质资产写进文档，并登记为运行时依赖
static void CollectMeshMaterialRefs(const Render::Mesh *mesh, MeshAssetDocument &doc)
{
    doc._materials.clear();
    doc._embedded_materials.clear();
    if (mesh == nullptr)
        return;

    std::unordered_set<String> embedded_material_ids;
    const auto &cached_materials = mesh->GetCacheMaterials();
    for (u32 index = 0u; index < cached_materials.size(); ++index)
    {
        const auto &material_info = cached_materials[index];
        doc._materials.emplace_back(material_info._asset_guid.IsEmpty()
                                        ? String{}
                                        : material_info._asset_guid.ToString());
        if (material_info._asset_guid.IsEmpty())
        {
            const String local_id = Render::GetImportedMaterialLocalId(material_info);
            if (!embedded_material_ids.emplace(local_id).second)
                continue;
            MeshEmbeddedMaterialDocument &embedded = doc._embedded_materials.emplace_back();
            embedded._local_id = local_id;
            embedded._binding_key = material_info._binding_key;
            embedded._legacy_slots = material_info._legacy_slots;
            embedded._slot = static_cast<u16>(index);
            embedded._name = material_info._name;
            embedded._source_id = material_info._source_id;
            embedded._diffuse = material_info._diffuse;
            embedded._specular = material_info._specular;
            embedded._emissive = material_info._emissive;
            embedded._roughness = material_info._roughness;
            for (const String &texture_path : material_info._textures)
            {
                if (!texture_path.empty())
                    embedded._texture_paths.emplace_back(texture_path);
            }
            continue;
        }
        const bool already_added = std::any_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                                               [&material_info](const AssetDependency &dependency)
                                               {
                                                   return dependency._guid == material_info._asset_guid;
                                               });
        if (!already_added)
            doc._header._dependencies.emplace_back(material_info._asset_guid, EAssetDependencyType::kRuntime);
    }
}

namespace
{
    void PopulateMeshAssetDocument(const AssetSaveContext &context, MeshAssetDocument &doc)
    {
        doc._header = MakeAssetDocumentHeader(context._asset);
        if (doc._file.empty()) doc._file = MakeStoredExternalAssetPath(context._asset->_external_asset_path);
        doc._inner_file_name = context._asset->_p_obj->Name();

        if (const auto *setting = context._resource_mgr->GetImportSetting(context._asset_path))
        {
            if (auto *mesh_setting = dynamic_cast<const MeshImportSetting *>(setting))
            {
                doc._import_setting = *mesh_setting;
            }
        }
        if (const auto *skeleton_mesh = dynamic_cast<const SkeletonMesh *>(context._asset->_p_obj.get()))
        {
            const Guid &skeleton_guid = skeleton_mesh->GetSkeletonAsset().GetGuid();
            doc._skeleton = skeleton_guid;
            if (!skeleton_guid.IsEmpty())
                doc._header._dependencies.emplace_back(skeleton_guid, EAssetDependencyType::kRuntime);
        }
        CollectMeshMaterialRefs(dynamic_cast<const Render::Mesh *>(context._asset->_p_obj.get()), doc);

    }
}

bool MeshAssetHandler::Save(const AssetSaveContext &context)
{
    MeshAssetDocument doc;
    auto *runtime_mesh = dynamic_cast<Mesh *>(context._asset->_p_obj.get());
    if (runtime_mesh == nullptr) return false;
    String identity_error;
    if (!ResolveEmbeddedMaterialIdentitiesForDocument(*runtime_mesh, Path(context._system_path), identity_error))
    {
        LOG_ERROR("Cannot save mesh material identities: {}", identity_error);
        return false;
    }
    doc._material_identity_version = 1u;
    doc._header = MakeAssetDocumentHeader(context._asset);
    if (context._asset->_external_asset_path.empty()
        || context._asset->_external_asset_path.ends_with(".almesh"))
    {
        const auto *mesh = dynamic_cast<const Mesh*>(context._asset->_p_obj.get());
        if (!mesh || dynamic_cast<const SkeletonMesh*>(mesh)) return false;
        MeshArtifact artifact;
        Vector<u8> bytes;
        AssetArtifactKey native_key;
        native_key._artifact_version = kMeshArtifactVersion;
        const String sidecar_uri = context._asset_path + ".almesh";
        const Path native_system_path = context._resource_mgr->GetResSysPath(sidecar_uri);
        std::filesystem::create_directories(std::filesystem::path(native_system_path).parent_path());
        if (!BuildMeshArtifact(*mesh, artifact) || !SerializeMeshArtifact(artifact, native_key, bytes)) return false;
        std::ofstream source(native_system_path, std::ios::binary | std::ios::trunc);
        source.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        source.close();
        if (!source) return false;
        doc._file = MakeStoredExternalAssetPath(sidecar_uri);
    }
    if (doc._file.empty()) doc._file = MakeStoredExternalAssetPath(context._asset->_external_asset_path);
    PopulateMeshAssetDocument(context, doc);

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save mesh to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    return true;
}

// ============================================================
// SkeletonMeshAssetHandler
// ============================================================

const Type *SkeletonMeshAssetHandler::AssetType() const
{
    return SkeletonMesh::StaticType();
}

Scope<Asset> SkeletonMeshAssetHandler::Load(const AssetLoadContext &context)
{
    return LoadMeshImpl(context);
}

bool SkeletonMeshAssetHandler::Save(const AssetSaveContext &context)
{
    MeshAssetDocument doc;
    PopulateMeshAssetDocument(context, doc);

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save skeleton mesh to {} failed!", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    return true;
}

// ============================================================
// SceneAssetHandler
// ============================================================

const Type *SceneAssetHandler::AssetType() const
{
    return Scene::StaticType();
}

const Type *PrefabAssetHandler::AssetType() const
{
    return PrefabAssetDocument::StaticType();
}

Scope<Asset> PrefabAssetHandler::Load(const AssetLoadContext &context)
{
    auto prefab = MakeRef<PrefabAssetDocument>();
    if (!LoadAssetDocument(context._system_path, *prefab))
        return nullptr;

    if (!ValidatePrefabPhysics3DHierarchy(*prefab))
    {
        return nullptr;
    }

    // Object initializes _name to object_xxx. Restore the persisted asset name after loading;
    // otherwise the Asset Browser changes the displayed name as soon as the prefab is loaded.
    const String prefab_name = !prefab->_header._asset_name.empty()
        ? prefab->_header._asset_name
        : PathUtils::GetFileName(context._asset_path);
    prefab->Name(prefab_name);

    auto asset = MakeScope<Asset>(Guid(prefab->_header._guid), PrefabAssetDocument::StaticType(), context._asset_path);
    asset->_asset_type = PrefabAssetDocument::StaticType();
    asset->_p_obj = std::move(prefab);
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool PrefabAssetHandler::Save(const AssetSaveContext &context)
{
    auto *prefab = context._asset->As<PrefabAssetDocument>();
    if (prefab == nullptr)
        return false;

    if (!ValidatePrefabPhysics3DHierarchy(*prefab))
    {
        return false;
    }
    prefab->_header = MakeAssetDocumentHeader(context._asset);
    auto add_dependency = [&header = prefab->_header](const Guid &guid)
    {
        if (guid.IsEmpty() || std::any_of(header._dependencies.begin(), header._dependencies.end(),
                                          [&guid](const AssetDependency &dependency) { return dependency._guid == guid; }))
            return;
        header._dependencies.emplace_back(AssetDependency{guid, EAssetDependencyType::kRuntime});
    };
    auto add_dependency_string = [&add_dependency](const String &guid_string)
    {
        if (!guid_string.empty())
            add_dependency(Guid(guid_string));
    };
    for (PrefabEntityDocument &entity : prefab->_entities)
    {
        SceneEntityDocument &document = entity._entity;
        if (document._has_character_controller_3d_component)
        {
            ECS::CCharacterController3D component;
            document._character_controller_3d_component.ApplyTo(component);
            document._character_controller_3d_component.CaptureFrom(component);
        }
        if (document._has_rigidbody_component)
        {
            ECS::CRigidBody component;
            document._rigidbody_component.ApplyTo(component);
            document._rigidbody_component.CaptureFrom(component);
        }
        if (document._has_collider_component)
        {
            ECS::CCollider component;
            document._collider_component.ApplyTo(component);
            document._collider_component.CaptureFrom(component);
        }
        if (document._has_script_component)
            add_dependency(document._script_component._script_asset);
        if (document._has_static_mesh_component)
        {
            add_dependency_string(document._static_mesh_component._mesh_guid);
            for (const String &guid : document._static_mesh_component._material_guids)
                add_dependency_string(guid);
        }
        if (document._has_skeleton_mesh_component)
        {
            add_dependency_string(document._skeleton_mesh_component._mesh_guid);
            for (const String &guid : document._skeleton_mesh_component._material_guids)
                add_dependency_string(guid);
        }
        if (document._has_animator_component)
        {
            add_dependency_string(document._animator_component._controller_guid);
            add_dependency_string(document._animator_component._clip_guid);
        }
        if (document._has_sprite_renderer_component)
        {
            add_dependency_string(document._sprite_renderer_component._sprite_guid);
            add_dependency_string(document._sprite_renderer_component._material_guid);
        }
    }
    return SaveAssetDocument(context._system_path, *prefab);
}

bool Ailu::ValidateScenePhysics3DHierarchy(const SceneAssetDocument &document)
{
    if (std::none_of(document._entities.begin(), document._entities.end(),
                     [](const SceneEntityDocument &entity) { return entity._has_character_controller_3d_component; }))
    {
        for (const auto &entity : document._entities)
        {
            if (!ValidateScenePhysics3DDocument(entity))
            {
                return false;
            }
        }
        return true;
    }
    HashMap<Guid, const SceneEntityDocument *, GuidHasher> by_guid;
    HashMap<u64, const SceneEntityDocument *> by_id;
    for (const auto &entity : document._entities)
    {
        by_guid.emplace(entity._entity_guid, &entity);
        by_id.emplace(entity._entity_id, &entity);
    }
    const bool guid_hierarchy = document._scene_format_version >= SceneAssetDocument::kEntityGuidSceneFormatVersion;
    for (const auto &entity : document._entities)
    {
        if (!entity._has_character_controller_3d_component)
        {
            if (!ValidateScenePhysics3DDocument(entity))
            {
                return false;
            }
            continue;
        }
        const SceneEntityDocument *cursor = &entity;
        bool enabled = true;
        for (size_t guard = 0u; cursor && guard <= document._entities.size(); ++guard)
        {
            if (!cursor->_has_hierarchy_component)
            {
                break;
            }
            const auto &hierarchy = cursor->_hierarchy_component;
            if (!hierarchy._enabled)
            {
                enabled = false;
                break;
            }
            if (guid_hierarchy)
            {
                const auto found = by_guid.find(hierarchy._parent_guid);
                cursor = !hierarchy._parent_guid.IsEmpty() && found != by_guid.end() ? found->second : nullptr;
            }
            else
            {
                const auto found = by_id.find(hierarchy._parent);
                cursor = hierarchy._parent != ECS::kInvalidEntity && found != by_id.end() ? found->second : nullptr;
            }
        }
        const auto &hierarchy = entity._hierarchy_component;
        const bool supported_parent = !entity._has_hierarchy_component ||
            (guid_hierarchy ? hierarchy._parent_guid.IsEmpty() : hierarchy._parent == ECS::kInvalidEntity);
        if (!ValidateScenePhysics3DDocument(entity, supported_parent, enabled))
        {
            return false;
        }
    }
    return true;
}

bool Ailu::ValidatePrefabPhysics3DHierarchy(const PrefabAssetDocument &document, bool supported_root, bool root_enabled)
{
    if (std::none_of(document._entities.begin(), document._entities.end(),
                     [](const PrefabEntityDocument &entity) { return entity._entity._has_character_controller_3d_component; }))
    {
        for (const auto &entity : document._entities)
        {
            if (!ValidateScenePhysics3DDocument(entity._entity))
            {
                return false;
            }
        }
        return true;
    }
    HashMap<Guid, const PrefabEntityDocument *, GuidHasher> by_guid;
    for (const auto &entity : document._entities)
    {
        by_guid.emplace(entity._guid, &entity);
    }
    for (const auto &entity : document._entities)
    {
        if (!entity._entity._has_character_controller_3d_component)
        {
            if (!ValidateScenePhysics3DDocument(entity._entity))
            {
                return false;
            }
            continue;
        }
        if (entity._entity._has_hierarchy_component &&
            entity._enabled != entity._entity._hierarchy_component._enabled)
        {
            LOG_ERROR("Character Prefab row and hierarchy enabled flags disagree");
            return false;
        }
        bool enabled = root_enabled;
        const PrefabEntityDocument *cursor = &entity;
        for (size_t guard = 0u; enabled && cursor && guard <= document._entities.size(); ++guard)
        {
            enabled = cursor->_enabled;
            const auto found = by_guid.find(cursor->_parent);
            cursor = !cursor->_parent.IsEmpty() && found != by_guid.end() ? found->second : nullptr;
        }
        if (!ValidateScenePhysics3DDocument(entity._entity, entity._parent.IsEmpty() && supported_root, enabled))
        {
            return false;
        }
    }
    return true;
}

void ScenePhysics3DCollisionDocument::CaptureFrom(const Physics3DCollisionConfig &configuration)
{
    _schema_version = 1u;
    _names.assign(configuration._names.begin(), configuration._names.end());
    _masks.assign(configuration._masks.begin(), configuration._masks.end());
}

Physics3DResult ScenePhysics3DCollisionDocument::ApplyTo(Physics3DCollisionConfig &configuration) const
{
    if (_schema_version != 1u || _names.size() != 32u || _masks.size() != 32u)
    {
        return {EPhysics3DError::kInvalidArgument, "Scene collision configuration requires schema1 and exactly 32 names/masks"};
    }
    Physics3DCollisionConfig candidate;
    std::copy(_names.begin(), _names.end(), candidate._names.begin());
    std::copy(_masks.begin(), _masks.end(), candidate._masks.begin());
    const auto validation = Physics3DWorld::ValidateCollisionConfig(candidate);
    if (!validation)
    {
        return validation;
    }
    using std::swap;
    swap(configuration, candidate);
    return {};
}

Scope<Asset> SceneAssetHandler::Load(const AssetLoadContext &context)
{
    Path sys_path = context._system_path;
    SceneAssetDocument doc;
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;

    const String scene_name = !doc._header._asset_name.empty()
        ? doc._header._asset_name
        : PathUtils::GetFileName(context._asset_path);

    if (!ValidateScenePhysics3DHierarchy(doc))
    {
        return nullptr;
    }
    Physics3DCollisionConfig collision_configuration;
    const auto collision_result = doc._physics3d_collision.ApplyTo(collision_configuration);
    if (!collision_result)
    {
        LOG_ERROR("Scene Physics3D collision configuration: {}", collision_result._message);
        return nullptr;
    }
    Ref<Scene> loaded_scene = MakeRef<Scene>(scene_name, !context._resource_mgr->IsCpuOnly());
    String collision_error;
    if (!loaded_scene->SetPhysics3DCollisionConfig(collision_configuration, collision_error))
    {
        LOG_ERROR("Scene Physics3D collision configuration: {}", collision_error);
        return nullptr;
    }
    loaded_scene->SetAssetGuid(Guid(doc._header._guid));
    auto &reg = loaded_scene->GetRegister();

    const bool has_entity_guids = doc._scene_format_version >= SceneAssetDocument::kEntityGuidSceneFormatVersion;
    const bool has_scene_root_order = doc._scene_format_version >= SceneAssetDocument::kSceneRootFormatVersion;

    // First pass: create entities and build identity index.
    // 与 doc._entities 保持索引对齐，避免重复计算修复后的 GUID。
    Vector<ECS::Entity> created_entities;
    created_entities.reserve(doc._entities.size());

    // 修复后的 Guid -> 运行时 Entity；同时用于 V2 重复 GUID 检测与层级重建。
    HashMap<Guid, ECS::Entity, GuidHasher> guid_to_entity;
    guid_to_entity.reserve(doc._entities.size());
    // V1 旧场景：legacy entity id -> 新运行时 Entity。
    HashMap<ECS::Entity, ECS::Entity> old_to_new_entities;
    old_to_new_entities.reserve(doc._entities.size());

    for (const auto &entity_doc : doc._entities)
    {
        Guid guid = entity_doc._entity_guid;
        bool generated = false;
        if (guid.IsEmpty())
        {
            LOG_WARNING("Scene load: entity '{}' has empty guid, generating a new one", entity_doc._tag_component._name);
            generated = true;
        }
        else if (guid_to_entity.contains(guid))
        {
            LOG_ERROR("Scene load: duplicate guid {} for entity '{}', generating a new one", guid.ToString(), entity_doc._tag_component._name);
            generated = true;
        }

        ECS::Entity new_entity = loaded_scene->AddObject(entity_doc._tag_component._name,
                                                          generated ? Guid::EmptyGuid() : guid, false);
        if (generated)
        {
            guid = loaded_scene->GetEntityGuid(new_entity);
        }
        if (auto *tag = reg.GetComponent<ECS::TagComponent>(new_entity))
        {
            tag->_tag = entity_doc._tag_component._tag;
            tag->_source_scene_guid = entity_doc._tag_component._source_scene_guid;
            tag->_source_object_guid = entity_doc._tag_component._source_object_guid;
            tag->_prefab_entity = entity_doc._tag_component._prefab_entity;
            tag->_layer_mask = entity_doc._tag_component._layer_mask;
        }

        created_entities.emplace_back(new_entity);
        guid_to_entity.emplace(guid, new_entity);

        if (!has_entity_guids)
        {
            old_to_new_entities.emplace(static_cast<ECS::Entity>(entity_doc._entity_id), new_entity);
        }
    }

    // Helper to load material refs
    auto loadMaterialRefs = [&](const Vector<String> &mat_guids, Mesh *mesh, Vector<Ref<Material>> &materials)
    {
        materials.clear();
        materials.reserve(mat_guids.size());
        for (u32 index = 0u; index < mat_guids.size(); ++index)
        {
            Ref<Material> loaded_material = nullptr;
            const String &mat_guid_str = mat_guids[index];
            if (!mat_guid_str.empty())
            {
                const Guid mat_guid(mat_guid_str);
                context._resource_mgr->Load<Material>(mat_guid);
                loaded_material = context._resource_mgr->GetRef<Material>(mat_guid);
            }
            if (loaded_material == nullptr && mesh != nullptr)
            {
                loaded_material = context._resource_mgr->GetEmbeddedMaterial(mesh, static_cast<u16>(index));
            }
            if (loaded_material != nullptr)
            {
                materials.emplace_back(loaded_material);
            }
            else
            {
                LOG_WARNING("Load material slot {} failed for mesh {}", index, mesh != nullptr ? mesh->Name() : String("null"));
            }
        }
    };

    auto is_component_disabled = [](const SceneEntityDocument &entity_doc, StringView component_name)
    {
        return std::find(entity_doc._disabled_components.begin(), entity_doc._disabled_components.end(), component_name) !=
               entity_doc._disabled_components.end();
    };

    // Second pass: add all other components
    for (u32 doc_index = 0u; doc_index < doc._entities.size(); ++doc_index)
    {
        const auto &entity_doc = doc._entities[doc_index];
        const ECS::Entity entity = created_entities[doc_index];

        if (entity_doc._has_transform_component)
        {
            // CreateEntityInternal 已预置默认 TransformComponent，这里只覆盖文件中的本地变换。
            auto *component = reg.GetComponent<ECS::TransformComponent>(entity);
            if (component == nullptr)
                component = &reg.AddComponent<ECS::TransformComponent>(entity);
            component->_local_transform._position = entity_doc._transform_component._position;
            component->_local_transform._rotation = entity_doc._transform_component._rotation;
            component->_local_transform._scale = entity_doc._transform_component._scale;
        }
        if (entity_doc._has_script_component)
        {
            auto &component = reg.AddComponent<ECS::ScriptComponent>(entity);
            reg.SetComponentEnabled<ECS::ScriptComponent>(entity, !is_component_disabled(entity_doc, "ScriptComponent"));
            component._script_asset = entity_doc._script_component._script_asset;
            component._properties = entity_doc._script_component._properties;
        }
        if (entity_doc._has_static_mesh_component)
        {
            auto &component = reg.AddComponent<ECS::StaticMeshComponent>(entity);
            component._mesh_guid = entity_doc._static_mesh_component._mesh_guid.empty()
                ? Guid::EmptyGuid() : Guid(entity_doc._static_mesh_component._mesh_guid);
            component._material_guids.clear();
            for (const String &guid : entity_doc._static_mesh_component._material_guids)
                component._material_guids.emplace_back(guid.empty() ? Guid::EmptyGuid() : Guid(guid));
            reg.SetComponentEnabled<ECS::StaticMeshComponent>(entity, !is_component_disabled(entity_doc, "StaticMeshComponent"));
            if (!entity_doc._static_mesh_component._mesh_guid.empty())
            {
                const Guid mesh_guid(entity_doc._static_mesh_component._mesh_guid);
                context._resource_mgr->Load<Mesh>(mesh_guid);
                component._p_mesh = context._resource_mgr->GetRef<Mesh>(mesh_guid);
                if (component._p_mesh != nullptr)
                {
                    component._transformed_aabbs.resize(component._p_mesh->SubmeshCount() + 1u);
                }
            }
            loadMaterialRefs(entity_doc._static_mesh_component._material_guids, component._p_mesh.get(), component._p_mats);
        }
        if (entity_doc._has_light_component)
        {
            auto &component = reg.AddComponent<ECS::LightComponent>(entity);
            reg.SetComponentEnabled<ECS::LightComponent>(entity, !is_component_disabled(entity_doc, "LightComponent"));
            entity_doc._light_component.ApplyTo(component);
        }
        if (entity_doc._has_camera_component)
        {
            auto &component = reg.AddComponent<ECS::CCamera>(entity);
            reg.SetComponentEnabled<ECS::CCamera>(entity, !is_component_disabled(entity_doc, "CCamera"));
            entity_doc._camera_component.ApplyTo(component);
        }
        if (entity_doc._has_local_fog_volume_component)
        {
            reg.AddComponent<ECS::LocalFogVolumeComponent>(entity) = entity_doc._local_fog_volume_component;
            reg.SetComponentEnabled<ECS::LocalFogVolumeComponent>(
                entity, !is_component_disabled(entity_doc, "LocalFogVolumeComponent"));
        }
        if (entity_doc._has_postprocess_volume_component)
        {
            auto &component = reg.AddComponent<ECS::PostprocessVolumeComponent>(entity);
            reg.SetComponentEnabled<ECS::PostprocessVolumeComponent>(
                entity, !is_component_disabled(entity_doc, "PostprocessVolumeComponent"));
            entity_doc._postprocess_volume_component.ApplyTo(component);
        }
        if (entity_doc._has_lightprobe_component)
        {
            auto &component = reg.AddComponent<ECS::CLightProbe>(entity);
            reg.SetComponentEnabled<ECS::CLightProbe>(entity, !is_component_disabled(entity_doc, "CLightProbe"));
            component._size = entity_doc._lightprobe_component._size;
            component._is_update_every_tick = entity_doc._lightprobe_component._is_update_every_tick;
            component._is_dirty = true;
        }
        if (entity_doc._has_light_probe_group_component)
        {
            auto &component = reg.AddComponent<ECS::CLightProbeGroup>(entity);
            reg.SetComponentEnabled<ECS::CLightProbeGroup>(
                entity, !is_component_disabled(entity_doc, "CLightProbeGroup"));
            const auto &document = entity_doc._light_probe_group_component;
            component._probe_count = document._probe_count;
            component._size = document._size;
            component._baked_data = document._baked_data_guid.empty() ? Guid::EmptyGuid() : Guid(document._baked_data_guid);
            component._draw_probes = document._draw_probes;
        }
        if (entity_doc._has_ddgi_volume_component)
        {
            auto &component = reg.AddComponent<ECS::DDGIVolumeComponent>(entity);
            reg.SetComponentEnabled<ECS::DDGIVolumeComponent>(
                entity, !is_component_disabled(entity_doc, "DDGIVolumeComponent"));
            const auto &document = entity_doc._ddgi_volume_component;
            component._probe_count = document._probe_count;
            component._probe_spacing = document._probe_spacing;
            component._draw_probes = document._draw_probes;
            component._max_ray_distance = document._max_ray_distance;
            component._draw_probe_rays = document._draw_probe_rays;
            component._use_probe_relocation = document._use_probe_relocation;
            component._relocation_backface_threshold = document._relocation_backface_threshold;
            component._random_ray_backface_threshold = document._random_ray_backface_threshold;
            component._relocation_min_frontface_distance_ratio = document._relocation_min_frontface_distance_ratio;
            component._draw_relocation_debug = document._draw_relocation_debug;
            component._freeze_ray_rotation = document._freeze_ray_rotation;
            component._debug_probe_radius = document._debug_probe_radius;
            component._debug_ray_length = document._debug_ray_length;
            component._debug_mode = document._debug_mode;
        }
        if (entity_doc._has_surfel_gi_component)
        {
            auto &component = reg.AddComponent<ECS::SurfelGIComponent>(entity);
            reg.SetComponentEnabled<ECS::SurfelGIComponent>(
                entity, !is_component_disabled(entity_doc, "SurfelGIComponent"));
            const auto &document = entity_doc._surfel_gi_component;
            component._enabled = document._enabled;
            component._debug_draw_surfels = document._debug_draw_surfels;
            component._debug_show_irradiance = document._debug_show_irradiance;
            component._debug_opaque_disks = document._debug_opaque_disks;
            component._debug_irradiance_exposure = document._debug_irradiance_exposure;
            component._lighting_enabled = document._lighting_enabled;
            component._two_bounce = document._two_bounce;
            component._rays_per_surfel = document._rays_per_surfel;
            component._max_lighting_updates_per_frame = document._max_lighting_updates_per_frame;
            component._lighting_hysteresis = document._lighting_hysteresis;
            component._lighting_max_ray_distance = document._lighting_max_ray_distance;
            component._debug_coverage = document._debug_coverage;
            component._base_cell_size = document._base_cell_size;
            component._cascade_count = document._cascade_count;
            component._grid_resolution = document._grid_resolution;
            component._target_pixel_radius = document._target_pixel_radius;
            component._spawn_coverage_threshold = document._spawn_coverage_threshold;
            component._spawn_spacing_scale = document._spawn_spacing_scale;
            component._max_spawn_per_frame = document._max_spawn_per_frame;
            component._spawn_normal_threshold = document._spawn_normal_threshold;
            component._blue_noise_strength = document._blue_noise_strength;
            component._max_surfel_count = document._max_surfel_count;
            component._debug_cascade = document._debug_cascade;
        }
        if (entity_doc._has_environment_component)
        {
            auto &component = reg.AddComponent<ECS::EnvironmentComponent>(entity);
            reg.SetComponentEnabled<ECS::EnvironmentComponent>(entity,
                                                                !is_component_disabled(entity_doc, "EnvironmentComponent"));
            const auto &document = entity_doc._environment_component;
            component._source = document._source;
            component._texture = document._texture_guid.empty() ? Guid::EmptyGuid() : Guid(document._texture_guid);
            component._background_texture = document._background_texture_guid.empty()
                ? Guid::EmptyGuid() : Guid(document._background_texture_guid);
            component._procedural_sky._sky_color = document._sky_color;
            component._procedural_sky._ground_color = document._ground_color;
            component._intensity = document._intensity;
            component._rotation = document._rotation;
            component._render_sky = document._render_sky;
            component._enable_ibl = document._enable_ibl;
        }
        if (entity_doc._has_character_controller_3d_component)
        {
            auto &component = reg.AddComponent<ECS::CCharacterController3D>(entity);
            reg.SetComponentEnabled<ECS::CCharacterController3D>(entity, !is_component_disabled(entity_doc, "CCharacterController3D"));
            entity_doc._character_controller_3d_component.ApplyTo(component);
        }
        if (entity_doc._has_rigidbody_component)
        {
            auto &component = reg.AddComponent<ECS::CRigidBody>(entity);
            reg.SetComponentEnabled<ECS::CRigidBody>(entity, !is_component_disabled(entity_doc, "CRigidBody"));
            entity_doc._rigidbody_component.ApplyTo(component);
        }
        if (entity_doc._has_collider_component)
        {
            auto &component = reg.AddComponent<ECS::CCollider>(entity);
            reg.SetComponentEnabled<ECS::CCollider>(entity, !is_component_disabled(entity_doc, "CCollider"));
            entity_doc._collider_component.ApplyTo(component);
        }
        if (entity_doc._has_rigidbody_2d_component)
        {
            auto &component = reg.AddComponent<ECS::RigidBody2DComponent>(entity);
            reg.SetComponentEnabled<ECS::RigidBody2DComponent>(entity,
                                                                !is_component_disabled(entity_doc, "RigidBody2DComponent"));
            component._type = entity_doc._rigidbody_2d_component._type;
            component._gravity_scale = entity_doc._rigidbody_2d_component._gravity_scale;
            component._linear_damping = entity_doc._rigidbody_2d_component._linear_damping;
            component._angular_damping = entity_doc._rigidbody_2d_component._angular_damping;
            component._fixed_rotation = entity_doc._rigidbody_2d_component._fixed_rotation;
            component._continuous = entity_doc._rigidbody_2d_component._continuous;
            component._allow_sleep = entity_doc._rigidbody_2d_component._allow_sleep;
        }
        if (entity_doc._has_collider_2d_component)
        {
            auto &component = reg.AddComponent<ECS::Collider2DComponent>(entity);
            reg.SetComponentEnabled<ECS::Collider2DComponent>(entity,
                                                               !is_component_disabled(entity_doc, "Collider2DComponent"));
            component._preset = entity_doc._collider_2d_component._preset;
            component._collision_profile = entity_doc._collider_2d_component._collision_profile;
            component._shapes = entity_doc._collider_2d_component._shapes;
        }
        if (entity_doc._has_skeleton_mesh_component)
        {
            auto &component = reg.AddComponent<ECS::CSkeletonMesh>(entity);
            entity_doc._skeleton_mesh_component.ApplyTo(component, context._resource_mgr);
            reg.SetComponentEnabled<ECS::CSkeletonMesh>(entity, !is_component_disabled(entity_doc, "CSkeletonMesh"));
        }
        if (entity_doc._has_animator_component)
        {
            auto &component = reg.AddComponent<ECS::AnimatorComponent>(entity);
            reg.SetComponentEnabled<ECS::AnimatorComponent>(entity, !is_component_disabled(entity_doc, "AnimatorComponent"));
            if (!entity_doc._animator_component._controller_guid.empty())
                component._controller = Guid(entity_doc._animator_component._controller_guid);
            if (!entity_doc._animator_component._clip_guid.empty())
                component._clip = Guid(entity_doc._animator_component._clip_guid);
            component._speed = entity_doc._animator_component._speed;
            component._play_on_awake = entity_doc._animator_component._play_on_awake;
            component._root_motion_mode = DeserializeRootMotionMode(entity_doc._animator_component._root_motion_mode);
        }
        if (entity_doc._has_vxgi_component)
        {
            auto &component = reg.AddComponent<ECS::CVXGI>(entity);
            reg.SetComponentEnabled<ECS::CVXGI>(entity, !is_component_disabled(entity_doc, "CVXGI"));
            component._grid_num = entity_doc._vxgi_component._grid_num;
            component._distance = entity_doc._vxgi_component._distance;
        }
        if (entity_doc._has_vfx_component)
        {
            auto &component = reg.AddComponent<ECS::VfxComponent>(entity);
            const SceneVfxComponentDocument &document = entity_doc._vfx_component;
            component._asset_guid = document._asset_guid.empty() ? Guid::EmptyGuid() : Guid(document._asset_guid);
            component._seed_override = document._seed_override;
            component._has_seed_override = document._has_seed_override;
            component._play_on_awake = document._play_on_awake;
            component._playback_speed = document._playback_speed;
            component._auto_destroy = document._auto_destroy;
            component._visible = document._visible;
            reg.SetComponentEnabled<ECS::VfxComponent>(entity, !is_component_disabled(entity_doc, "VfxComponent"));
        }
        if (entity_doc._has_sprite_renderer_component)
        {
            auto &component = reg.AddComponent<ECS::SpriteRendererComponent>(entity);
            component._sprite_guid = entity_doc._sprite_renderer_component._sprite_guid.empty()
                ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._sprite_guid);
            component._material_guid = entity_doc._sprite_renderer_component._material_guid.empty()
                ? Guid::EmptyGuid() : Guid(entity_doc._sprite_renderer_component._material_guid);
            reg.SetComponentEnabled<ECS::SpriteRendererComponent>(entity,
                                                                  !is_component_disabled(entity_doc, "SpriteRendererComponent"));
            if (!entity_doc._sprite_renderer_component._sprite_guid.empty())
            {
                const Guid sprite_guid(entity_doc._sprite_renderer_component._sprite_guid);
                context._resource_mgr->Load<Sprite>(sprite_guid);
                component._sprite = context._resource_mgr->Get<Sprite>(sprite_guid);
            }
            if (!entity_doc._sprite_renderer_component._material_guid.empty())
            {
                const Guid mat_guid(entity_doc._sprite_renderer_component._material_guid);
                context._resource_mgr->Load<Material>(mat_guid);
                component._material = context._resource_mgr->GetRef<Material>(mat_guid);
            }
            const auto &c = entity_doc._sprite_renderer_component._color;
            component._color = Color(c.x, c.y, c.z, c.w);
            component._sorting_layer = static_cast<i16>(entity_doc._sprite_renderer_component._sorting_layer);
            component._order_in_layer = entity_doc._sprite_renderer_component._order_in_layer;
            component._blend_mode = static_cast<ESpriteBlendMode>(entity_doc._sprite_renderer_component._blend_mode);
            component._flip_x = entity_doc._sprite_renderer_component._flip_x;
            component._flip_y = entity_doc._sprite_renderer_component._flip_y;
            component._visible = entity_doc._sprite_renderer_component._visible;
        }
    }

    // Third pass: rebuild hierarchy through Scene API.
    // 统一收集每个实体的父 GUID 与兄弟顺序，按父分组稳定排序后调用 Reparent，不直接写 CHierarchy 链表字段。
    struct HierarchyIntent
    {
        ECS::Entity entity;
        Guid _parent_guid;
        u32 _sibling_index = 0u;
        const SceneHierarchyComponentDocument *_doc = nullptr;
    };

    Vector<HierarchyIntent> hierarchy_intents;
    if (has_entity_guids)
    {
        u32 legacy_root_sibling_index = 0u;
        for (u32 doc_index = 0u; doc_index < doc._entities.size(); ++doc_index)
        {
            const auto &entity_doc = doc._entities[doc_index];
            if (!entity_doc._has_hierarchy_component)
                continue;
            const Guid parent_guid = entity_doc._hierarchy_component._parent_guid;
            const u32 sibling_index = parent_guid.IsEmpty() && !has_scene_root_order
                ? legacy_root_sibling_index++ : entity_doc._hierarchy_component._sibling_index;
            hierarchy_intents.push_back({created_entities[doc_index], parent_guid, sibling_index,
                                        &entity_doc._hierarchy_component});
        }
    }
    else
    {
        // V1 迁移：按 legacy _parent 解析父节点，并从 first_child -> next_sibling 链推导 sibling index。
        HashMap<u64, u32> legacy_id_to_doc_index;
        for (u32 i = 0u; i < doc._entities.size(); ++i)
            legacy_id_to_doc_index.emplace(doc._entities[i]._entity_id, i);

        HashMap<u64, u32> sibling_index_by_legacy_id;
        u32 legacy_root_sibling_index = 0u;
        for (u32 doc_index = 0u; doc_index < doc._entities.size(); ++doc_index)
        {
            const auto &entity_doc = doc._entities[doc_index];
            if (!entity_doc._has_hierarchy_component)
                continue;
            u64 cursor = entity_doc._hierarchy_component._first_child;
            u32 idx = 0u;
            u32 guard = 0u;
            while (cursor != ECS::kInvalidEntity && guard <= doc._entities.size())
            {
                sibling_index_by_legacy_id[cursor] = idx++;
                const auto child_it = legacy_id_to_doc_index.find(cursor);
                if (child_it == legacy_id_to_doc_index.end())
                    break;
                const auto &child_doc = doc._entities[child_it->second];
                if (!child_doc._has_hierarchy_component)
                    break;
                cursor = child_doc._hierarchy_component._next_sibling;
                ++guard;
            }
        }

        for (u32 doc_index = 0u; doc_index < doc._entities.size(); ++doc_index)
        {
            const auto &entity_doc = doc._entities[doc_index];
            if (!entity_doc._has_hierarchy_component)
                continue;
            Guid parent_guid;
            if (entity_doc._hierarchy_component._parent != ECS::kInvalidEntity)
            {
                const auto parent_it = old_to_new_entities.find(static_cast<ECS::Entity>(entity_doc._hierarchy_component._parent));
                if (parent_it != old_to_new_entities.end())
                    parent_guid = loaded_scene->GetEntityGuid(parent_it->second);
            }
            u32 sibling_index = 0u;
            const auto sidx_it = sibling_index_by_legacy_id.find(entity_doc._entity_id);
            if (sidx_it != sibling_index_by_legacy_id.end())
                sibling_index = sidx_it->second;
            else if (parent_guid.IsEmpty())
                sibling_index = legacy_root_sibling_index++;
            hierarchy_intents.push_back({created_entities[doc_index], parent_guid, sibling_index, &entity_doc._hierarchy_component});
        }
    }

    // 统一挂接：分组、稳定排序、逐节点 Reparent。
    HashMap<Guid, Vector<HierarchyIntent *>, GuidHasher> children_by_parent;
    for (auto &intent : hierarchy_intents)
        children_by_parent[intent._parent_guid].push_back(&intent);

    auto reparent_intent = [&](ECS::Entity child, ECS::Entity parent, const SceneHierarchyComponentDocument &hier_doc)
    {
        if (child == parent)
        {
            LOG_ERROR("Scene load: entity {} referenced as its own parent, keep as root", child);
            parent = loaded_scene->SceneRoot();
        }
        if (!loaded_scene->Reparent(child, parent, false))
        {
            LOG_ERROR("Scene load: Reparent entity {} under {} failed (cycle or invalid), degraded to root", child, parent);
            if (!loaded_scene->Reparent(child, loaded_scene->SceneRoot(), false))
                return;
        }
        if (!hier_doc._inv_matrix_attach.empty())
        {
            if (auto *hier = reg.GetComponent<ECS::CHierarchy>(child))
                hier->_inv_matrix_attach.FromString(hier_doc._inv_matrix_attach);
        }
    };

    for (auto &[parent_guid, children] : children_by_parent)
    {
        ECS::Entity parent = loaded_scene->SceneRoot();
        if (!parent_guid.IsEmpty())
        {
            const auto parent_it = guid_to_entity.find(parent_guid);
            if (parent_it == guid_to_entity.end())
            {
                LOG_ERROR("Scene load: parent guid {} not found, degrading its children to root", parent_guid.ToString());
            }
            else
            {
                parent = parent_it->second;
            }
        }
        std::stable_sort(children.begin(), children.end(),
                         [](const HierarchyIntent *a, const HierarchyIntent *b) { return a->_sibling_index < b->_sibling_index; });
        for (const HierarchyIntent *intent : children)
            reparent_intent(intent->entity, parent, *intent->_doc);
    }

    for (u32 doc_index = 0u; doc_index < doc._entities.size(); ++doc_index)
    {
        if (!doc._entities[doc_index]._has_hierarchy_component)
            loaded_scene->Reparent(created_entities[doc_index], loaded_scene->SceneRoot(), false);
    }

    for (u32 doc_index = 0u; doc_index < doc._entities.size(); ++doc_index)
    {
        const auto &entity_doc = doc._entities[doc_index];
        if (entity_doc._has_hierarchy_component && !entity_doc._hierarchy_component._enabled)
            loaded_scene->SetEntityEnabled(created_entities[doc_index], false);
    }

    loaded_scene->MutablePrefabInstances() = doc._prefab_instances;
    loaded_scene->SetGameUIAssetGuid(Guid(doc._game_ui_asset_guid));

    // 旧场景在内存中迁移，标记 Dirty 使下一次保存升级到 SceneRoot 格式。
    if (!has_entity_guids || !has_scene_root_order)
        loaded_scene->MarkDirty();

    auto asset = MakeScope<Asset>(Guid(doc._header._guid),Scene::StaticType(),context._asset_path);
    asset->_asset_type = Scene::StaticType();
    asset->_p_obj = loaded_scene;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool SceneAssetHandler::Save(const AssetSaveContext &context)
{
    Scene *scene = context._asset->As<Scene>();
    auto sys_path = context._system_path;
    SceneAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
    doc._prefab_instances = scene->PrefabInstances();
    doc._game_ui_asset_guid = scene->GameUIAssetGuid().ToString();
    doc._physics3d_collision.CaptureFrom(scene->GetPhysics3DCollisionConfig());

    // 保存前校验身份索引；Release 发现缺失时修复，Debug 额外触发断言。
    const bool index_valid = scene->ValidateEntityGuidIndex();
    if (!index_valid)
    {
        LOG_ERROR("SceneAssetHandler::Save: entity guid index invalid for scene '{}', repairing", scene->Name());
        POW2_ASSERT(index_valid);
        scene->EnsureValidEntityIdentities();
    }

    const ECS::Register &reg = scene->GetRegister();
    const auto &tag_view = reg.View<ECS::TagComponent>();
    doc._entities.reserve(tag_view.size() > 0u ? tag_view.size() - 1u : 0u);

    // 预先按当前兄弟链顺序计算每个实体的 sibling index。
    HashMap<ECS::Entity, u32> entity_sibling_index;
    for (u64 index = 0u; index < tag_view.size(); ++index)
    {
        const ECS::Entity parent = reg.GetEntity<ECS::TagComponent>(index);
        const auto *parent_hier = reg.GetComponent<ECS::CHierarchy>(parent);
        if (parent_hier == nullptr || parent_hier->_first_child == ECS::kInvalidEntity)
            continue;
        ECS::Entity cursor = parent_hier->_first_child;
        u32 sibling_idx = 0u;
        u32 guard = 0u;
        while (cursor != ECS::kInvalidEntity && guard <= tag_view.size())
        {
            entity_sibling_index[cursor] = sibling_idx++;
            const auto *cursor_hier = reg.GetComponent<ECS::CHierarchy>(cursor);
            if (cursor_hier == nullptr)
                break;
            cursor = cursor_hier->_next_sibling;
            ++guard;
        }
    }

    for (u64 index = 0u; index < tag_view.size(); ++index)
    {
        ECS::Entity entity = reg.GetEntity<ECS::TagComponent>(index);
        if (scene->IsSceneRoot(entity))
            continue;
        const auto *tag = reg.GetComponent<ECS::TagComponent>(entity);
        if (tag != nullptr && tag->_is_transient)
            continue;

        const auto sibling_it = entity_sibling_index.find(entity);
        const u32 sibling_index = sibling_it != entity_sibling_index.end() ? sibling_it->second : 0u;
        if (reg.HasComponent<ECS::CCharacterController3D>(entity))
        {
            Physics3DCharacterDesc description;
            Physics3DConfigurationDiagnostic diagnostic;
            const auto result = Physics3DAuthoring::DescribeCharacter(scene->GetRegister(), entity, scene->SceneRoot(), description, diagnostic);
            if (!result && diagnostic._code != "disabled")
            {
                LOG_ERROR("Scene Character save validation: {}", result._message);
                return false;
            }
        }
        SceneEntityDocument entity_doc = EntitySerializer::BuildEntityDocument(*scene, entity, sibling_index);
        if (!ValidateScenePhysics3DDocument(entity_doc, !entity_doc._has_hierarchy_component ||
                                          entity_doc._hierarchy_component._parent_guid.IsEmpty(), scene->IsEntityEnabled(entity)))
        {
            return false;
        }
        doc._entities.emplace_back(std::move(entity_doc));
    }

    for (const auto &entity_doc : doc._entities)
    {
        if (!entity_doc._has_environment_component)
            continue;
        for (const auto &guid_text : {entity_doc._environment_component._texture_guid,
                                      entity_doc._environment_component._background_texture_guid})
        {
            if (guid_text.empty())
                continue;
            const Guid texture_guid(guid_text);
            if (texture_guid.IsEmpty() || std::any_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                [&texture_guid](const AssetDependency &dependency) { return dependency._guid == texture_guid; }))
                continue;
            doc._header._dependencies.emplace_back(texture_guid, EAssetDependencyType::kRuntime);
        }
    }
    for (const auto &entity : doc._entities)
    {
        if (!entity._has_vfx_component || entity._vfx_component._asset_guid.empty()) continue;
        const Guid vfx_guid(entity._vfx_component._asset_guid);
        if (vfx_guid.IsEmpty() || std::any_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                                              [&vfx_guid](const AssetDependency &dependency) { return dependency._guid == vfx_guid; }))
            continue;
        doc._header._dependencies.emplace_back(vfx_guid, EAssetDependencyType::kRuntime);
    }

    if (!scene->GameUIAssetGuid().IsEmpty() &&
        std::none_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                     [&scene](const AssetDependency &dependency)
                     { return dependency._guid == scene->GameUIAssetGuid(); }))
        doc._header._dependencies.emplace_back(scene->GameUIAssetGuid(), EAssetDependencyType::kRuntime);

    std::sort(doc._header._dependencies.begin(), doc._header._dependencies.end(),
              [](const AssetDependency &left, const AssetDependency &right) { return left._guid.ToString() < right._guid.ToString(); });


    // 按 GUID 字符串排序，减少 ECS dense storage 调整导致的无意义文件 diff。
    std::sort(doc._entities.begin(), doc._entities.end(),
              [](const SceneEntityDocument &a, const SceneEntityDocument &b)
              { return a._entity_guid.ToString() < b._entity_guid.ToString(); });

    if (!SaveAssetDocument(sys_path, doc))
    {
        LOG_ERROR("Save scene failed to {}", PathUtils::ToUtf8(sys_path));
        return false;
    }
    LOG_INFO("Save scene to {}", PathUtils::ToUtf8(sys_path));
    return true;
}

// ============================================================
// AnimationClipAssetHandler
// ============================================================

const Type *AnimationClipAssetHandler::AssetType() const
{
    return AnimationClip::StaticType();
}

Scope<Asset> AnimationClipAssetHandler::Load(const AssetLoadContext &context)
{
    const auto load_start = std::chrono::steady_clock::now();
    Path sys_path = context._system_path;
    AssetDocumentHeader header;
    const bool has_header = LoadAssetDocumentHeader(sys_path, header);
    AssetArtifactKey artifact_key;
    artifact_key._importer_version = kAnimationClipImporterVersion;
    artifact_key._artifact_version = kAnimationClipArtifactVersion;
    SourceFingerprint source_fingerprint;
    const bool has_source_fingerprint = CalculateSourceFingerprint(sys_path, source_fingerprint);
    if (has_source_fingerprint)
        artifact_key._source_hash = source_fingerprint._content_hash;

    if (context._has_runtime_payload)
    {
        Vector<u8> payload;
        AnimationClipArtifact artifact;
        if (!ReadBinaryFile(context._runtime_payload_path, payload) ||
            !DeserializeAnimationClipArtifact(payload, context._runtime_artifact_key, artifact))
        {
            LOG_ERROR("Animation cooked payload failed: asset_path={}, payload_path={}", context._asset_path,
                      PathUtils::ToUtf8(context._runtime_payload_path));
            return nullptr;
        }
        Ref<AnimationClip> loaded_clip = CreateAnimationClipFromArtifact(artifact);
        if (loaded_clip == nullptr)
        {
            LOG_ERROR("Animation cooked payload created no runtime clip: asset_path={}, payload_path={}",
                      context._asset_path, PathUtils::ToUtf8(context._runtime_payload_path));
            return nullptr;
        }
        auto asset = MakeScope<Asset>(Guid(header._guid), AnimationClip::StaticType(), context._asset_path);
        asset->_artifact_key = context._runtime_artifact_key;
        asset->_p_obj = loaded_clip;
        asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
        AnimationClipLibrary::AddClip(loaded_clip);
        return asset;
    }

    if (!context._force_reimport && has_header && has_source_fingerprint && context._derived_data_cache != nullptr)
    {
        Vector<u8> artifact_data;
        const auto artifact_read_start = std::chrono::steady_clock::now();
        const bool artifact_loaded = context._derived_data_cache->TryLoad(Guid(header._guid), artifact_key, artifact_data);
        const u64 artifact_read_us = ElapsedMicroseconds(artifact_read_start);
        if (artifact_loaded)
        {
            AnimationClipArtifact artifact;
            const auto runtime_create_start = std::chrono::steady_clock::now();
            const bool artifact_valid = DeserializeAnimationClipArtifact(artifact_data, artifact_key, artifact);
            Ref<AnimationClip> loaded_clip = artifact_valid ? CreateAnimationClipFromArtifact(artifact) : nullptr;
            const u64 runtime_create_us = ElapsedMicroseconds(runtime_create_start);
            if (loaded_clip != nullptr)
            {
                auto asset = MakeScope<Asset>(Guid(header._guid), AnimationClip::StaticType(), context._asset_path);
                asset->_artifact_key = artifact_key;
                asset->_p_obj = loaded_clip;
                asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
                AnimationClipLibrary::AddClip(loaded_clip);
                LOG_MODULE_DEBUG(ELogModule::kAsset, "AnimationClip artifact cache hit: {} (read {} us, build {} us)",
                                 PathUtils::ToUtf8(sys_path), artifact_read_us, runtime_create_us);
                return asset;
            }
            LOG_WARNING("AnimationClip artifact rejected, rebuilding from JSON: {}", PathUtils::ToUtf8(sys_path));
        }
    }

    AnimationClipAssetDocument doc;
    const auto json_load_start = std::chrono::steady_clock::now();
    if (!LoadAssetDocument(sys_path, doc))
        return nullptr;
    const u64 json_load_us = ElapsedMicroseconds(json_load_start);

    Ref<AnimationClip> loaded_clip = MakeRef<AnimationClip>();
    loaded_clip->Name(!doc._clip_name.empty() ? doc._clip_name : doc._header._asset_name);
    loaded_clip->FrameCount(doc._frame_count);
    loaded_clip->Duration(doc._duration);
    loaded_clip->FrameRate(doc._frame_rate);
    const f32 frame_duration = doc._frame_duration > 0.0f ? doc._frame_duration
        : ((doc._frame_count > 1u && doc._duration > 0.0f) ?
           (doc._duration / static_cast<f32>(doc._frame_count - 1u)) : 0.0f);
    loaded_clip->FrameDuration(frame_duration);
    loaded_clip->IsLooping(doc._is_looping);
    loaded_clip->SetRootMotionSettings(doc._root_motion);
    loaded_clip->SkeletonGuid(doc._skeleton);
    loaded_clip->PreviewMeshGuid(doc._preview_mesh_guid);
    loaded_clip->StartTime(0.0f);
    loaded_clip->EndTime(doc._duration);

    for (const auto &track_doc : doc._tracks)
    {
        auto &track = (*loaded_clip)[track_doc._joint_index];
        auto &pos_track = track.GetPositionTrack();
        pos_track.Resize(static_cast<u32>(track_doc._position_keys.size()));
        for (u32 key_index = 0u; key_index < track_doc._position_keys.size(); ++key_index)
        {
            const auto &key_doc = track_doc._position_keys[key_index];
            auto frame = TrackHelpers::FromVector(key_doc._value);
            frame._time = key_doc._time;
            pos_track[key_index] = frame;
        }

        auto &rot_track = track.GetRotationTrack();
        rot_track.Resize(static_cast<u32>(track_doc._rotation_keys.size()));
        for (u32 key_index = 0u; key_index < track_doc._rotation_keys.size(); ++key_index)
        {
            const auto &key_doc = track_doc._rotation_keys[key_index];
            auto frame = TrackHelpers::FromQuaternion(key_doc._value);
            frame._time = key_doc._time;
            rot_track[key_index] = frame;
        }

        auto &scale_track = track.GetScaleTrack();
        scale_track.Resize(static_cast<u32>(track_doc._scale_keys.size()));
        for (u32 key_index = 0u; key_index < track_doc._scale_keys.size(); ++key_index)
        {
            const auto &key_doc = track_doc._scale_keys[key_index];
            auto frame = TrackHelpers::FromVector(key_doc._value);
            frame._time = key_doc._time;
            scale_track[key_index] = frame;
        }
    }
    for (const auto &frame_doc : doc._sprite_frames)
        loaded_clip->SpriteTrack().AddFrame(SpriteKeyFrame{frame_doc._time, frame_doc._sprite});
    for (const auto &event_doc : doc._events)
        loaded_clip->AddEvent(AnimationEvent{event_doc._time, event_doc._event_id, event_doc._kind});
    if (doc._duration <= 0.0f)
    {
        loaded_clip->RecalculateDuration();
    }

    if (has_source_fingerprint && has_header && context._derived_data_cache != nullptr)
    {
        AnimationClipArtifact artifact;
        Vector<u8> serialized_artifact;
        if (BuildAnimationClipArtifact(*loaded_clip, artifact) &&
            SerializeAnimationClipArtifact(artifact, artifact_key, serialized_artifact))
        {
            if (context._derived_data_cache->Store(Guid(header._guid), artifact_key, serialized_artifact))
                LOG_MODULE_DEBUG(ELogModule::kAsset, "AnimationClip artifact rebuilt: {} ({} bytes)",
                                 PathUtils::ToUtf8(sys_path), serialized_artifact.size());
        }
    }

    LOG_MODULE_DEBUG(ELogModule::kAsset, "AnimationClip JSON load: {} (load {} us, total {} us)",
                     PathUtils::ToUtf8(sys_path), json_load_us, ElapsedMicroseconds(load_start));

    auto asset = MakeScope<Asset>(Guid(doc._header._guid),AnimationClip::StaticType(),context._asset_path);
    asset->_artifact_key = artifact_key;
    asset->_p_obj = loaded_clip;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    AnimationClipLibrary::AddClip(loaded_clip);
    return asset;
}

bool AnimationClipAssetHandler::Save(const AssetSaveContext &context)
{
    AnimationClip *clip = context._asset->As<AnimationClip>();
    auto sys_path = context._system_path;
    AnimationClipAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._clip_name = clip->Name();
    doc._frame_count = clip->FrameCount();
    doc._duration = clip->Duration();
    doc._frame_rate = clip->FrameRate();
    doc._frame_duration = clip->FrameDuration();
    doc._is_looping = clip->IsLooping();
    doc._root_motion = clip->GetRootMotionSettings();
    doc._skeleton = clip->SkeletonGuid();
    doc._preview_mesh_guid = clip->PreviewMeshGuid();
    if (!doc._skeleton.IsEmpty())
        doc._header._dependencies.push_back(AssetDependency{doc._skeleton, EAssetDependencyType::kRuntime});
    if (!doc._preview_mesh_guid.IsEmpty())
        doc._header._dependencies.push_back(AssetDependency{doc._preview_mesh_guid, EAssetDependencyType::kBuild});
    doc._tracks.reserve(clip->Size());
    doc._sprite_frames.reserve(clip->SpriteTrack().Frames().size());
    doc._events.reserve(clip->Events().size());

    for (u32 index = 0u; index < clip->Size(); ++index)
    {
        const TransformTrack &track = clip->GetTrackAtIndex(index);
        const auto &pos_track = track.GetPositionTrack();
        const auto &rot_track = track.GetRotationTrack();
        const auto &scale_track = track.GetScaleTrack();

        AnimationClipTrackDocument track_doc;
        track_doc._joint_index = clip->GetIdAtIndex(index);
        track_doc._position_keys.reserve(pos_track.Size());
        for (u32 key_index = 0u; key_index < pos_track.Size(); ++key_index)
        {
            AnimationVectorKeyDocument key_doc;
            key_doc._time = pos_track[key_index]._time;
            key_doc._value = TrackHelpers::ToVector(pos_track[key_index]);
            track_doc._position_keys.emplace_back(std::move(key_doc));
        }
        track_doc._rotation_keys.reserve(rot_track.Size());
        for (u32 key_index = 0u; key_index < rot_track.Size(); ++key_index)
        {
            AnimationQuaternionKeyDocument key_doc;
            key_doc._time = rot_track[key_index]._time;
            key_doc._value = TrackHelpers::ToQuaternion(rot_track[key_index]);
            track_doc._rotation_keys.emplace_back(std::move(key_doc));
        }
        track_doc._scale_keys.reserve(scale_track.Size());
        for (u32 key_index = 0u; key_index < scale_track.Size(); ++key_index)
        {
            AnimationVectorKeyDocument key_doc;
            key_doc._time = scale_track[key_index]._time;
            key_doc._value = TrackHelpers::ToVector(scale_track[key_index]);
            track_doc._scale_keys.emplace_back(std::move(key_doc));
        }
        doc._tracks.emplace_back(std::move(track_doc));
    }
    for (const auto &frame : clip->SpriteTrack().Frames())
    {
        AnimationSpriteFrameDocument frame_doc;
        frame_doc._time = frame._time;
        frame_doc._sprite = frame._sprite;
        doc._sprite_frames.emplace_back(std::move(frame_doc));
        if (!frame._sprite.IsEmpty())
            doc._header._dependencies.push_back(AssetDependency{frame._sprite, EAssetDependencyType::kRuntime});
    }
    for (const auto &event : clip->Events())
    {
        AnimationEventDocument event_doc;
        event_doc._time = event._time;
        event_doc._event_id = event._event_id;
        event_doc._kind = event._kind;
        doc._events.emplace_back(std::move(event_doc));
    }

    if (!SaveAssetDocument(sys_path, doc))
    {
        LOG_ERROR("Save animclip failed to {}", PathUtils::ToUtf8(sys_path));
        return false;
    }
    LOG_INFO("Save animclip to {}", PathUtils::ToUtf8(sys_path));
    return true;
}

// ============================================================
// AnimationControllerAssetHandler
// ============================================================

const Type *AnimationControllerAssetHandler::AssetType() const
{
    return AnimationControllerAsset::StaticType();
}

Scope<Asset> AnimationControllerAssetHandler::Load(const AssetLoadContext &context)
{
    AnimationControllerAssetDocument doc;
    if (!LoadAssetDocument(context._system_path, doc))
        return nullptr;

    Ref<AnimationControllerAsset> controller = MakeRef<AnimationControllerAsset>(
        !doc._header._asset_name.empty() ? doc._header._asset_name : "AnimationControllerAsset");
    controller->Parameters() = doc._parameters;
    controller->States() = doc._states;
    controller->Transitions() = doc._transitions;
    controller->AnyStateTransitions() = doc._any_state_transitions;
    controller->EntryState(doc._entry_state);

    auto asset = MakeScope<Asset>(Guid(doc._header._guid), AnimationControllerAsset::StaticType(), context._asset_path);
    asset->_p_obj = controller;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool AnimationControllerAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *controller = context._asset->As<AnimationControllerAsset>();
    if (controller == nullptr)
        return false;

    AnimationControllerAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._parameters = controller->Parameters();
    doc._states = controller->States();
    doc._transitions = controller->Transitions();
    doc._any_state_transitions = controller->AnyStateTransitions();
    doc._entry_state = controller->EntryState();
    for (const auto &state : doc._states)
    {
        const Guid &guid = state._motion._asset;
        if (guid.IsEmpty() || std::any_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                                          [&guid](const AssetDependency &dependency) { return dependency._guid == guid; }))
            continue;
        doc._header._dependencies.emplace_back(AssetDependency{guid, EAssetDependencyType::kRuntime});
    }

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save animation controller failed to {}", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    LOG_INFO("Save animation controller to {}", PathUtils::ToUtf8(context._system_path));
    return true;
}

// ============================================================
// BlendSpaceAssetHandler
// ============================================================

const Type *BlendSpaceAssetHandler::AssetType() const
{
    return BlendSpaceAsset::StaticType();
}

Scope<Asset> BlendSpaceAssetHandler::Load(const AssetLoadContext &context)
{
    BlendSpaceAssetDocument doc;
    if (!LoadAssetDocument(context._system_path, doc))
        return nullptr;

    Ref<BlendSpaceAsset> blend_space = MakeRef<BlendSpaceAsset>(
        !doc._header._asset_name.empty() ? doc._header._asset_name : "BlendSpaceAsset");
    blend_space->Samples() = doc._samples;
    blend_space->XRange(doc._x_range);
    blend_space->YRange(doc._y_range);
    blend_space->Is2D(doc._is_2d);
    std::stable_sort(blend_space->Samples().begin(), blend_space->Samples().end(),
              [](const BlendSpaceSample &lhs, const BlendSpaceSample &rhs)
              { return lhs._position.x < rhs._position.x; });

    auto asset = MakeScope<Asset>(Guid(doc._header._guid), BlendSpaceAsset::StaticType(), context._asset_path);
    asset->_p_obj = blend_space;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool BlendSpaceAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *blend_space = context._asset->As<BlendSpaceAsset>();
    if (blend_space == nullptr)
        return false;

    BlendSpaceAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._samples = blend_space->Samples();
    doc._x_range = blend_space->XRange();
    doc._y_range = blend_space->YRange();
    doc._is_2d = blend_space->Is2D();
    for (const auto &sample : doc._samples)
    {
        if (sample._clip.IsEmpty() || std::any_of(doc._header._dependencies.begin(), doc._header._dependencies.end(),
                                                   [&sample](const AssetDependency &dependency)
                                                   { return dependency._guid == sample._clip; }))
            continue;
        doc._header._dependencies.emplace_back(AssetDependency{sample._clip, EAssetDependencyType::kRuntime});
    }

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save blend space failed, {}", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    LOG_INFO("Save blend space to {}", PathUtils::ToUtf8(context._system_path));
    return true;
}

// ============================================================
// InputActionAssetHandler
// ============================================================

const Type *InputActionAssetHandler::AssetType() const
{
    return InputActionAsset::StaticType();
}

Scope<Asset> InputActionAssetHandler::Load(const AssetLoadContext &context)
{
    InputActionAssetDocument doc;
    if (!LoadAssetDocument(context._system_path, doc))
        return nullptr;

    auto input_asset = MakeRef<InputActionAsset>(doc._header._asset_name);
    for (const auto &action_map_doc : doc._action_maps)
        input_asset->AddActionMap(FromInputActionMapDocument(action_map_doc));
    for (const auto &context_doc : doc._contexts)
        input_asset->AddContext(FromInputContextDocument(context_doc));

    auto asset = MakeScope<Asset>(Guid(doc._header._guid), InputActionAsset::StaticType(), context._asset_path);
    asset->_p_obj = input_asset;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool InputActionAssetHandler::Save(const AssetSaveContext &context)
{
    const InputActionAsset *input_asset = context._asset->As<InputActionAsset>();
    if (input_asset == nullptr)
        return false;

    InputActionAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    for (const auto &action_map : input_asset->GetActionMaps())
        doc._action_maps.emplace_back(ToInputActionMapDocument(action_map));
    for (const auto &input_context : input_asset->GetContexts())
        doc._contexts.emplace_back(ToInputContextDocument(input_context));

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save input action asset failed to {}", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    LOG_INFO("Save input action asset to {}", PathUtils::ToUtf8(context._system_path));
    return true;
}

// ============================================================
// GraphAssetHandler
// ============================================================

const Type *GraphAssetHandler::AssetType() const
{
    return GraphAsset::StaticType();
}

Scope<Asset> GraphAssetHandler::Load(const AssetLoadContext &context)
{
    GraphAssetDocument doc;
    if (!LoadAssetDocument(context._system_path, doc))
        return nullptr;

    auto graph = MakeRef<GraphAsset>(doc._header._asset_name);
    graph->SchemaType(doc._schema_type.empty() ? "FlowGraphSchema" : doc._schema_type);
    graph->MutableNodes() = doc._nodes;
    graph->MutableLinks() = doc._links;
    graph->MutableComments() = doc._comments;

    auto asset = MakeScope<Asset>(Guid(doc._header._guid), GraphAsset::StaticType(), context._asset_path);
    asset->_p_obj = graph;
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool GraphAssetHandler::Save(const AssetSaveContext &context)
{
    const GraphAsset *graph = context._asset->As<GraphAsset>();
    if (graph == nullptr)
        return false;

    GraphAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._version = graph->Version();
    doc._schema_type = graph->SchemaType();
    doc._nodes = graph->Nodes();
    doc._links = graph->Links();
    doc._comments = graph->Comments();

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save graph asset failed to {}", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    LOG_INFO("Save graph asset to {}", PathUtils::ToUtf8(context._system_path));
    return true;
}

// ============================================================
// WidgetAssetHandler
// ============================================================

const Type *StaticDiffuseProbeDataAssetHandler::AssetType() const
{
    return Render::StaticDiffuseProbeData::StaticType();
}

Scope<Asset> StaticDiffuseProbeDataAssetHandler::Load(const AssetLoadContext &context)
{
    StaticDiffuseProbeDataAssetDocument document;
    if (!LoadAssetDocument(context._system_path, document))
        return nullptr;

    auto data = MakeRef<Render::StaticDiffuseProbeData>(document._header._asset_name);
    data->_grid = document._grid;
    data->_revision = document._revision;
    const u32 probe_count = data->_grid.ProbeCount();
    if (document._coefficients.size() != static_cast<size_t>(probe_count) * Render::SphericalHarmonicsL2::kCoefficientCount)
        LOG_WARNING("Static diffuse probe asset '{}' has {} coefficients, expected {}",
                    PathUtils::ToUtf8(context._system_path), document._coefficients.size(),
                    probe_count * Render::SphericalHarmonicsL2::kCoefficientCount);
    data->_probes.resize(probe_count);
    for (u32 probe_index = 0u; probe_index < probe_count; ++probe_index)
    {
        for (u32 coefficient = 0u; coefficient < Render::SphericalHarmonicsL2::kCoefficientCount; ++coefficient)
        {
            const u32 flat_index = probe_index * Render::SphericalHarmonicsL2::kCoefficientCount + coefficient;
            if (flat_index < document._coefficients.size())
                data->_probes[probe_index]._coefficients[coefficient] = document._coefficients[flat_index];
        }
    }
    auto asset = MakeScope<Asset>(Guid(document._header._guid), Render::StaticDiffuseProbeData::StaticType(),
                                  context._asset_path);
    asset->_p_obj = std::move(data);
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool StaticDiffuseProbeDataAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *data = context._asset->As<Render::StaticDiffuseProbeData>();
    if (data == nullptr)
        return false;
    StaticDiffuseProbeDataAssetDocument document;
    document._header = MakeAssetDocumentHeader(context._asset);
    document._grid = data->_grid;
    document._revision = data->_revision;
    document._coefficients.reserve(data->_probes.size() * Render::SphericalHarmonicsL2::kCoefficientCount);
    for (const auto &probe : data->_probes)
        for (const auto &coefficient : probe._coefficients)
            document._coefficients.emplace_back(coefficient);
    return SaveAssetDocument(context._system_path, document);
}

// ============================================================
// WidgetAssetHandler
// ============================================================

const Type *WidgetAssetHandler::AssetType() const
{
    return WidgetAsset::StaticType();
}

Scope<Asset> WidgetAssetHandler::Load(const AssetLoadContext &context)
{
    Vector<WidgetValidationDiagnostic> diagnostics;
    if (!ValidateWidgetDocumentFile(context._system_path.wstring(), diagnostics))
    {
        for (const auto &diagnostic : diagnostics)
            LOG_ERROR("{}: {} at {} [{}], actual={}, expected={}", diagnostic._code, diagnostic._message,
                      PathUtils::ToUtf8(context._system_path), diagnostic._element_path, diagnostic._actual_type, diagnostic._expected_type);
        return nullptr;
    }
    WidgetAssetDocument doc;
    if (!LoadAssetDocument(context._system_path, doc))
        return nullptr;

    auto widget_asset = MakeRef<WidgetAsset>(doc._header._asset_name);
    widget_asset->SetDesignSize(doc._design_size);
    widget_asset->SetRoot(std::move(doc._root));

    auto asset = MakeScope<Asset>(Guid(doc._header._guid), WidgetAsset::StaticType(), context._asset_path);
    asset->_p_obj = std::move(widget_asset);
    asset->_domain = context._resource_mgr->GetAssetPathDomain(asset->_asset_path);
    return asset;
}

bool WidgetAssetHandler::Save(const AssetSaveContext &context)
{
    const WidgetAsset *widget_asset = context._asset->As<WidgetAsset>();
    if (widget_asset == nullptr)
        return false;

    Vector<WidgetValidationDiagnostic> diagnostics;
    if (!ValidateWidgetAsset(*widget_asset, context._system_path.wstring(), diagnostics))
    {
        for (const auto &diagnostic : diagnostics)
            LOG_ERROR("{}: {} at {} [{}], actual={}, expected={}", diagnostic._code, diagnostic._message,
                      PathUtils::ToUtf8(context._system_path), diagnostic._element_path, diagnostic._actual_type, diagnostic._expected_type);
        return false;
    }

    WidgetAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(context._asset);
    doc._design_size = widget_asset->DesignSize();
    doc._root = widget_asset->RootRef();

    if (!SaveAssetDocument(context._system_path, doc))
    {
        LOG_ERROR("Save widget asset failed to {}", PathUtils::ToUtf8(context._system_path));
        return false;
    }
    LOG_INFO("Save widget asset to {}", PathUtils::ToUtf8(context._system_path));
    return true;
}

const Type *VfxAssetHandler::AssetType() const
{
    return VfxAsset::StaticType();
}

Scope<Asset> VfxAssetHandler::Load(const AssetLoadContext &context)
{
    VfxAssetDocument document;
    if (!LoadAssetDocument(context._system_path, document)) return nullptr;
    VfxEffectDesc description;
    VfxCodecResult validation;
    if (!DecodeVfxEffect(document._body, description, &validation))
    {
        for (const auto &diagnostic : validation._diagnostics)
            LOG_ERROR("VFX {} at {}: {}", diagnostic._code, diagnostic._path, diagnostic._message);
        return nullptr;
    }
    auto object = MakeRef<VfxAsset>(document._header._asset_name);
    object->SetDescription(std::move(description));
    auto asset = MakeScope<Asset>(Guid(document._header._guid), VfxAsset::StaticType(), context._asset_path);
    asset->_p_obj = std::move(object);
    asset->_domain = context._resource_mgr->GetAssetPathDomain(context._asset_path);
    return asset;
}

bool VfxAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *object = context._asset->As<VfxAsset>();
    if (object == nullptr || !ValidateVfxEffect(object->GetDescription())) return false;
    VfxAssetDocument document;
    document._header = MakeAssetDocumentHeader(context._asset);
    document._header._dependencies.clear();
    for (const auto &emitter : object->GetDescription()._emitters)
        for (const auto &renderer : emitter._renderers)
            for (const auto &guid : {renderer._material_guid, renderer._texture_guid})
                if (!guid.IsEmpty() && std::none_of(document._header._dependencies.begin(), document._header._dependencies.end(),
                    [&](const AssetDependency &dependency) { return dependency._guid == guid; }))
                    document._header._dependencies.push_back({guid, EAssetDependencyType::kRuntime});
    document._body = EncodeVfxEffect(object->GetDescription());
    return SaveAssetDocument(context._system_path, document);
}

} // namespace Ailu
