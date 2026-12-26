#include <optional>
#include "Framework/Common/StringUtils.h"
#include "Render/Shader.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Framework/Core/FnvHash.h"
#include "Render/ShaderNameRegistry.h"
#include "AssetDocumentHelpers.h"
#include "Assets/AssetHandlers.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetStorage.h"
#include <mutex>
#include <fstream>
#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"
#include "Animation/SkeletonAsset.h"
#include "Animation/TransformTrack.h"
#include "Assets/AssetDocument.h"
#include "Assets/AssetReferences.h"
#include "Assets/AssetArtifact.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/AnimationClipArtifact.h"
#include "Assets/MeshArtifact.h"
#include "Assets/FoliagePayload.h"
#include "Assets/EmbeddedMaterialIdentity.h"
#include "Assets/PrefabAsset.h"
#include "Assets/ScriptAsset.h"
#include "Framework/Script/ScriptDeclarations.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "Assets/TextureArtifact.h"
#include "Assets/TextureImporter.h"
#include "Assets/VolumeTextureImport.h"
#include "Assets/WidgetAsset.h"
#include "Vfx/VfxAsset.h"
#include "Weather/WeatherPreset.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxDependencies.h"
#include "Assets/WidgetAssetValidation.h"
#include "Audio/AudioClip.h"
#include "Audio/AudioClipDocument.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Common/Assert.h"
#include "Framework/Interface/ImportSettings.h"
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
#include <type_traits>
#include <thread>
#include <Windows.h>

namespace Ailu
{
using AssetDocumentInternal::LoadAssetDocument;
using AssetDocumentInternal::MakeStoredExternalAssetPath;
using AssetDocumentInternal::SerializeAssetDocument;

using namespace Render;
using namespace SceneManagement;

// Existing external-import serialization, shared with the authoring importer.
extern std::mutex g_mesh_load_mutex;

Path AssetPrepareContext::ResolvePath(StringView input) const
{
    if (PathUtils::IsSystemPath(String(input)))
        return PathUtils::FromUtf8(input);
    String canonical;
    if (!AssetStorage::NormalizeUri(input, canonical))
        return {};
    for (const auto &[scheme, root] : _mount_roots)
    {
        if (canonical.starts_with(scheme))
            return root / PathUtils::FromUtf8(StringView(canonical).substr(scheme.size()));
    }
    return {};
}

Ref<AssetPreparedData> IAssetHandler::Prepare(const AssetPrepareContext &context)
{
    auto prepared = MakeRef<AssetPreparedData>();
    prepared->_worker_thread_id = static_cast<u64>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    if (!context._document_text.empty())
    {
        prepared->_document_text = context._document_text;
        prepared->_prepared_payload_bytes = prepared->_document_text.size();
        return prepared;
    }
    std::ifstream input(context._system_path, std::ios::binary);
    if (!input)
    {
        prepared->_error = "Asset document could not be read";
        return prepared;
    }
    prepared->_document_text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    prepared->_prepared_payload_bytes = prepared->_document_text.size();
    if (input.bad() || prepared->_document_text.empty())
        prepared->_error = "Asset document is empty or unreadable";
    return prepared;
}

namespace
{
    String ResolveExternalAssetPath(const String &asset_path, const String &stored_external_path);

    AssetLoadResult BeginAssetLoad(const AssetLoadContext &context, const AssetDocumentHeader &header)
    {
        AssetLoadResult result;
        result._document_guid = Guid(header._guid);
        result._document_type = header._asset_type;
        result._name = header._asset_name;
        result._dependencies = header._dependencies;
        if (context._record == nullptr || context._storage == nullptr || result._document_guid.IsEmpty() ||
            result._document_guid != context._record->_guid || FindAssetType(header._asset_type) != context._record->_type)
        {
            result._error = "Asset document identity/type does not match its requested catalog record";
            return result;
        }
        if (result._name.empty())
        {
            result._name = context._record->_name;
        }
        result._source_reference = context._record->_source_reference;
        return result;
    }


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
        if (extension != ".gltf" && extension != ".glb")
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
AssetSaveResult FinishAssetSave(const AssetSaveContext &context, TDocument &document);
AssetDocumentHeader MakeAssetDocumentHeader(const AssetRecord &record);

// ============================================================
// ScriptAssetHandler
// ============================================================

const Type *ScriptAssetHandler::AssetType() const
{
    return ScriptAsset::StaticType();
}

namespace
{
    bool DeriveScriptDependencies(const AssetDatabase &database, const AssetStorage &storage, const String &owner_uri,
                                  const String &source_file, const Vector<AssetDependency> &previous,
                                  Vector<AssetDependency> &dependencies, bool &has_dynamic_resources)
    {
        const String resolved_source = ResolveExternalAssetPath(owner_uri, source_file);
        const Path source_path = storage.ResolvePath(resolved_source);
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
        {
            return false;
        }
        const auto analysis = AnalyzeScriptDeclarations(source);
        has_dynamic_resources = analysis._has_dynamic_resources;
        for (const auto &diagnostic : analysis._diagnostics)
        {
            LOG_WARNING("Script declaration {}:{} [{}]: {}", owner_uri, diagnostic._line, diagnostic._code, diagnostic._message);
        }
        std::map<Guid, EAssetDependencyType> merged;
        for (const auto &edge : previous)
        {
            if (edge._type == EAssetDependencyType::kBuild || edge._type == EAssetDependencyType::kBuildAndRuntime)
            {
                merged[edge._guid] = EAssetDependencyType::kBuild;
            }
        }
        for (const auto &reference : analysis._resources)
        {
            String uri;
            const auto target = reference._reference.find("://") != String::npos && AssetStorage::NormalizeUri(reference._reference, uri)
                ? database.Find(uri) : database.Find(Guid(reference._reference));
            const auto owner = target && target->_sub_asset ? database.Find(target->_sub_asset->_owner_guid) : target;
            AssetDocumentHeader target_header;
            if (!target || !owner || target->_type == nullptr || target->_domain == EAssetDomain::kEditor ||
                !ScriptAssetValue::IsTypeCompatible(reference._asset_type, target->_type) ||
                !LoadAssetDocumentHeader(storage.ResolvePath(owner->_uri).wstring(), target_header) ||
                Guid(target_header._guid) != owner->_guid || FindAssetType(target_header._asset_type) != owner->_type)
            {
                LOG_ERROR("Script {}:{} property {} requires registered {} resource {} with matching document identity",
                          owner_uri, reference._line, reference._name, reference._asset_type, reference._reference);
                return false;
            }
            const auto existing = merged.find(target->_guid);
            const bool build = existing != merged.end() && existing->second != EAssetDependencyType::kRuntime;
            merged[target->_guid] = build ? EAssetDependencyType::kBuildAndRuntime : EAssetDependencyType::kRuntime;
        }
        dependencies.clear();
        for (const auto &[guid, kind] : merged)
        {
            dependencies.emplace_back(guid, kind);
        }
        return true;
    }
}

Ref<AssetPreparedData> ScriptAssetHandler::Prepare(const AssetPrepareContext &context)
{
    auto prepared = IAssetHandler::Prepare(context);
    if (!prepared->_error.empty())
        return prepared;
    ScriptAssetDocument document;
    JsonArchive archive;
    if (!archive.LoadFromString(prepared->_document_text) || !AssetDocumentInternal::DeserializeAssetDocument(archive, document))
    {
        prepared->_error = "Script document could not be decoded";
        return prepared;
    }
    if (!context._record || Guid(document._header._guid) != context._record->_guid ||
        !context._record->_type || document._header._asset_type != context._record->_type->FullName())
    {
        prepared->_error = "Prepared document identity/type differs from the requested owner";
        return prepared;
    }
    const Path source_path = context.ResolvePath(ResolveExternalAssetPath(context._record->_uri, document._file));
    std::ifstream source(source_path, std::ios::binary | std::ios::ate);
    const auto length = source ? source.tellg() : std::streampos(-1);
    if (length < 0 || static_cast<u64>(length) > 4u * 1024u * 1024u)
    {
        prepared->_error = "Script source is missing or oversized";
        return prepared;
    }
    prepared->_prepared_payload_bytes += static_cast<u64>(length);
    prepared->_source_text.resize(static_cast<size_t>(length));
    source.seekg(0);
    if (!source.read(prepared->_source_text.data(), static_cast<std::streamsize>(length)) || prepared->_source_text.find('\0') != String::npos)
        prepared->_error = "Script source is unreadable or contains NUL";
    return prepared;
}

AssetLoadResult ScriptAssetHandler::Load(const AssetLoadContext &context)
{
    ScriptAssetDocument document;
    if (!LoadAssetDocument(context, document))
    {
        return {._error = "Script document could not be read"};
    }
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
    {
        return result;
    }
    const String source_file = ResolveExternalAssetPath(context._record->_uri, document._file);
    auto script_asset = MakeRef<ScriptAsset>(source_file);
    result._dependencies = context._record->_dependencies;
    script_asset->Name(result._name);
    result._source_reference = document._file;
    result._dependency_state = EAssetDependencyState::kComplete;
    result._object = std::move(script_asset);
    return result;
}

AssetSaveResult ScriptAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *script_asset = dynamic_cast<const ScriptAsset *>(context._snapshot.get());
    if (script_asset == nullptr || context._database == nullptr || context._storage == nullptr)
    {
        return {._error = "Script snapshot and metadata/storage are required"};
    }
    ScriptAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
    AssetDocumentHeader previous;
    const auto &previous_dependencies = std::filesystem::is_regular_file(context._system_path) &&
        LoadAssetDocumentHeader(context._system_path.wstring(), previous) ? previous._dependencies : context._record->_dependencies;
    bool has_dynamic_resources = false;
    if (!DeriveScriptDependencies(*context._database, *context._storage, context._record->_uri, script_asset->SourceFile(),
                                 previous_dependencies, document._header._dependencies, has_dynamic_resources))
    {
        return {._error = "Script resource declarations could not be serialized"};
    }
    String source_file = script_asset->SourceFile();
    if (PathUtils::IsSystemPath(source_file))
    {
        const String source_uri = context._storage->GetUri(PathUtils::FromUtf8(source_file));
        if (!source_uri.empty())
            source_file = source_uri;
    }
    document._file = MakeStoredExternalAssetPath(source_file, context._record->_uri);
    auto result = FinishAssetSave(context, document);
    result._dependency_state = EAssetDependencyState::kComplete;
    return result;
}

// ============================================================
// Helper function templates (implementations)
// ============================================================

template<typename TDocument>
AssetSaveResult FinishAssetSave(const AssetSaveContext &context, TDocument &document)
{
    AssetSaveResult result;
    result._source_reference = context._record->_source_reference;
    if constexpr (requires { document._file; })
    {
        result._source_reference = document._file;
    }
    else if constexpr (requires { document._source_file; })
    {
        result._source_reference = document._source_file;
    }
    result._dependencies = document._header._dependencies;
    if constexpr (std::is_same_v<TDocument, SceneAssetDocument> || std::is_same_v<TDocument, PrefabAssetDocument>)
    {
        Vector<AssetReference> references;
        if constexpr (std::is_same_v<TDocument, SceneAssetDocument>)
        {
            references = ExtractSceneAssetReferences(document);
        }
        else
        {
            references = ExtractPrefabAssetReferences(document);
        }
        for (const auto &reference : references)
        {
            result._dependencies.emplace_back(reference._guid, reference._dependency_type);
        }
        result._dependency_state = EAssetDependencyState::kComplete;
    }
    std::map<Guid, EAssetDependencyType> merged;
    for (const auto &dependency : result._dependencies)
    {
        if (dependency._guid.IsEmpty())
        {
            continue;
        }
        const auto previous = merged.find(dependency._guid);
        if (previous == merged.end())
        {
            merged.emplace(dependency._guid, dependency._type);
        }
        else if (previous->second != dependency._type)
        {
            previous->second = EAssetDependencyType::kBuildAndRuntime;
        }
    }
    result._dependencies.clear();
    for (const auto &[guid, type] : merged)
    {
        result._dependencies.emplace_back(guid, type);
    }
    document._header._dependencies = result._dependencies;
    result._document = SerializeAssetDocument(document);
    if (result._document.empty())
    {
        result._error = "Asset document serialization failed";
    }
    return result;
}

AssetDocumentHeader MakeAssetDocumentHeader(const AssetRecord &record)
{
    AssetDocumentHeader header;
    header._format_version = kSerializedAssetDocumentVersion;
    header._guid = record._guid.ToString();
    header._asset_type = AssetTypeName(record._type);
    header._asset_name = record._name;
    for (const auto &dependency : record._dependencies)
    {
        if (dependency._type == EAssetDependencyType::kBuild || dependency._type == EAssetDependencyType::kBuildAndRuntime)
        {
            header._dependencies.emplace_back(dependency._guid, EAssetDependencyType::kBuild);
        }
    }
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
            String normalized;
            return AssetStorage::NormalizeUri(normalized_stored_path, normalized, AssetStorage::GetDomain(asset_path)) ? normalized : String{};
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

AssetLoadResult SpriteAssetHandler::Load(const AssetLoadContext &context)
{
    SpriteAssetDocument document;
    if (!LoadAssetDocument(context, document))
        return {};
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
    {
        return result;
    }

    Ref<Texture2D> texture;
    if (document._texture != Guid::EmptyGuid())
        texture = context.ResolveDependency<Texture2D>(document._texture);

    auto sprite = MakeRef<Sprite>(document._header._asset_name);
    sprite->SetTexture(document._texture, std::move(texture));
    sprite->_uv_rect = document._uv_rect;
    sprite->_pivot = document._pivot;
    // Sprite assets written before the uniform-size model stored the final width and height.
    // Keep those assets loadable by using the old height as the new uniform base size.
    sprite->_size = std::max(document._size.y, 0.0001f);
    sprite->_border = document._border;
    result._object = sprite;

    return result;
}

AssetSaveResult SpriteAssetHandler::Save(const AssetSaveContext &context)
{
    const Sprite *sprite = dynamic_cast<const Sprite *>(context._snapshot.get());
    if (sprite == nullptr)
        return {._error = "SpriteAssetHandler serialization failed"};

    SpriteAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
    document._texture = sprite->TextureGuid();
    const auto texture = sprite->Texture();
    if (document._texture.IsEmpty() && texture && context._registry != nullptr)
    {
        document._texture = context._registry->FindCurrent(texture->ID())._guid;
    }
    if (!document._texture.IsEmpty())
        document._header._dependencies.push_back(AssetDependency{document._texture, EAssetDependencyType::kRuntime});
    document._uv_rect = sprite->_uv_rect;
    document._pivot = sprite->_pivot;
    document._size = sprite->GetRenderSize();
    document._border = sprite->_border;

    return FinishAssetSave(context, document);
}

// ============================================================
// SpriteAtlasAssetHandler
// ============================================================

const Type *SpriteAtlasAssetHandler::AssetType() const
{
    return SpriteAtlas::StaticType();
}

AssetLoadResult SpriteAtlasAssetHandler::Load(const AssetLoadContext &context)
{
    SpriteAtlasAssetDocument document;
    if (!LoadAssetDocument(context, document))
    {
        return {._error = "Sprite atlas document could not be read"};
    }
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
    {
        return result;
    }
    const auto extracted = ExtractSpriteAtlasSubAssets(context._record->_guid, document);
    if (!extracted._errors.empty() || extracted._sub_assets.size() != document._sprites.size())
    {
        result._error = extracted._errors.empty() ? "Sprite atlas child identity is incomplete" : extracted._errors.front();
        return result;
    }
    Ref<Texture2D> texture;
    if (!document._texture.IsEmpty())
    {
        texture = context.ResolveDependency<Texture2D>(document._texture);
        result._dependencies.emplace_back(document._texture, EAssetDependencyType::kRuntime);
    }
    auto atlas = MakeRef<SpriteAtlas>(result._name);
    atlas->SetTexture(document._texture, texture);
    for (size_t index = 0u; index < document._sprites.size(); ++index)
    {
        const auto &entry = document._sprites[index];
        const auto &identity = extracted._sub_assets[index];
        auto sprite = MakeRef<Sprite>(entry._name);
        sprite->SetTexture(document._texture, texture);
        sprite->_uv_rect = entry._uv_rect;
        sprite->_pivot = entry._pivot;
        sprite->_size = std::max(entry._size, 0.0001f);
        sprite->_border = entry._border;
        atlas->Sprites().push_back(sprite);
        SubAssetLoadResult child;
        child._guid = identity._guid;
        child._local_id = identity._local_id;
        child._name = identity._name;
        child._aliases = identity._legacy_aliases;
        child._dependencies.emplace_back(context._record->_guid, EAssetDependencyType::kRuntime);
        if (!document._texture.IsEmpty())
        {
            child._dependencies.emplace_back(document._texture, EAssetDependencyType::kRuntime);
        }
        child._object = std::move(sprite);
        result._sub_assets.emplace_back(std::move(child));
    }
    result._object = std::move(atlas);
    result._dependency_state = EAssetDependencyState::kComplete;
    return result;
}

AssetSaveResult SpriteAtlasAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *atlas = dynamic_cast<const SpriteAtlas *>(context._snapshot.get());
    if (atlas == nullptr)
    {
        return {._error = "Sprite atlas snapshot is required"};
    }
    SpriteAtlasAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
    document._texture = atlas->TextureGuid();
    const auto texture = atlas->Texture();
    if (document._texture.IsEmpty() && texture && context._registry != nullptr)
    {
        document._texture = context._registry->FindCurrent(texture->ID())._guid;
    }
    if (!document._texture.IsEmpty())
    {
        document._header._dependencies.emplace_back(document._texture, EAssetDependencyType::kRuntime);
    }
    for (const auto &sprite : atlas->Sprites())
    {
        if (sprite == nullptr)
        {
            continue;
        }
        const auto identity = std::find_if(context._sub_assets.begin(), context._sub_assets.end(), [&sprite](const SubAssetLoadResult &child)
        {
            return child._object.get() == sprite.get();
        });
        if (identity == context._sub_assets.end() || identity->_guid.IsEmpty())
        {
            return {._error = "Sprite atlas child identities must be assigned by authoring before serialization"};
        }
        SpriteAtlasEntryDocument entry;
        entry._guid = identity->_guid;
        entry._name = sprite->Name();
        entry._uv_rect = sprite->_uv_rect;
        entry._pivot = sprite->_pivot;
        entry._size = sprite->_size;
        entry._border = sprite->_border;
        document._sprites.emplace_back(std::move(entry));
    }
    const auto extracted = ExtractSpriteAtlasSubAssets(context._record->_guid, document);
    if (!extracted._errors.empty())
    {
        return {._error = extracted._errors.front()};
    }
    for (const auto &child : extracted._sub_assets)
    {
        const auto existing = context._database != nullptr ? context._database->Find(child._guid) : std::optional<AssetRecord>{};
        if (existing && (existing->_guid != child._guid || !existing->_sub_asset ||
            existing->_sub_asset->_owner_guid != context._record->_guid || existing->_sub_asset->_local_id != child._local_id ||
            existing->_type != Sprite::StaticType()))
        {
            return {._error = "Sprite atlas child identity conflicts with the catalog"};
        }
    }
    auto result = FinishAssetSave(context, document);
    result._dependency_state = EAssetDependencyState::kComplete;
    return result;
}

// ============================================================
// AudioClipAssetHandler
// ============================================================

const Type *AudioClipAssetHandler::AssetType() const
{
    return AudioClip::StaticType();
}

AssetLoadResult AudioClipAssetHandler::Load(const AssetLoadContext &context)
{
    AudioClipDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    const String source_file = doc._source_file;
    const String resolved_file = ResolveExternalAssetPath(context._record->_uri, source_file);
    auto clip = MakeRef<AudioClip>();
    clip->Name(doc._header._asset_name);
    clip->_load_mode = doc._load_mode;
    clip->_channel_mode = doc._channel_mode;
    clip->_force_mono = doc._force_mono;
    clip->_runtime_path = PathUtils::ToUtf8(context._storage->ResolvePath(resolved_file));
    result._source_reference = source_file;
    result._object = clip;
    return result;
}

AssetSaveResult AudioClipAssetHandler::Save(const AssetSaveContext &context)
{
    const AudioClip *clip = dynamic_cast<const AudioClip *>(context._snapshot.get());
    if (clip == nullptr)
        return {._error = "AudioClipAssetHandler serialization failed"};

    AudioClipDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._source_file = MakeStoredExternalAssetPath(context._record->_source_reference, context._record->_uri);
    doc._load_mode = clip->_load_mode;
    doc._channel_mode = clip->_channel_mode;
    doc._force_mono = clip->_force_mono;

    return FinishAssetSave(context, doc);
}

// ============================================================
// ShaderAssetHandler
// ============================================================

const Type *ShaderAssetHandler::AssetType() const
{
    return Shader::StaticType();
}

AssetLoadResult ShaderAssetHandler::Load(const AssetLoadContext &context)
{
    ShaderAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._record->_uri, file);
    result._source_reference = file;
    result._object = Shader::Create(context._storage->ResolvePath(resolved_file).wstring(), context._record->_uri);
    return result;
}

AssetSaveResult ShaderAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *shader = dynamic_cast<const Shader *>(context._snapshot.get());
    if (shader == nullptr)
    {
        return {._error = "Shader snapshot is required"};
    }
    auto [vs, ps] = shader->GetShaderEntry();
    ShaderAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._file = MakeStoredExternalAssetPath(context._record->_source_reference, context._record->_uri);
    doc._vs_entry = vs;
    doc._ps_entry = ps;
    return FinishAssetSave(context, doc);
}

// ============================================================
// ComputeShaderAssetHandler
// ============================================================

const Type *ComputeShaderAssetHandler::AssetType() const
{
    return ComputeShader::StaticType();
}

AssetLoadResult ComputeShaderAssetHandler::Load(const AssetLoadContext &context)
{
    ComputeShaderAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._record->_uri, file);
    result._source_reference = file;
    bool defer_compile = false;
    if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(context._import_setting))
        defer_compile = shader_setting->_defer_compile;
    result._object = ComputeShader::Create(context._storage->ResolvePath(resolved_file).wstring(), defer_compile, context._record->_uri);
    return result;
}

AssetSaveResult ComputeShaderAssetHandler::Save(const AssetSaveContext &context)
{
    ComputeShaderAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._file = MakeStoredExternalAssetPath(context._record->_source_reference, context._record->_uri);
    doc._kernel = "Noname";

    // Check import settings for kernel name
    if (const auto *setting = context._import_setting)
    {
        if (auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(setting))
        {
            if (!shader_setting->_cs_kernel.empty())
                doc._kernel = shader_setting->_cs_kernel;
        }
    }

    return FinishAssetSave(context, doc);
}

// ============================================================
// RayTracingShaderAssetHandler
// ============================================================

const Type *RayTracingShaderAssetHandler::AssetType() const
{
    return RayTracingShader::StaticType();
}

AssetLoadResult RayTracingShaderAssetHandler::Load(const AssetLoadContext &context)
{
    ShaderAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    auto file = doc._file;
    auto resolved_file = ResolveExternalAssetPath(context._record->_uri, file);
    result._source_reference = file;
    result._object = RayTracingShader::Create(context._storage->ResolvePath(resolved_file).wstring(),
                                             doc._header._asset_name);
    return result;
}

AssetSaveResult RayTracingShaderAssetHandler::Save(const AssetSaveContext &context)
{
    ShaderAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._file = MakeStoredExternalAssetPath(context._record->_source_reference, context._record->_uri);
    return FinishAssetSave(context, doc);
}

// ============================================================
// TextureAssetHandler
// ============================================================

const Type *TextureAssetHandler::AssetType() const
{
    return Texture2D::StaticType();
}

namespace
{
    struct PreparedTexture final : AssetPreparedData
    {
        Texture2DAssetDocument _document;
        TextureArtifact _artifact;
        AssetArtifactKey _artifact_key;
    };

    Ref<AssetPreparedData> FinishPreparedTexture(Ref<PreparedTexture> prepared, const char *kind)
    {
        prepared->_payload_kind = kind;
        prepared->_prepared_payload_bytes = prepared->_artifact._pixel_data.size();
        return prepared;
    }
}

Ref<AssetPreparedData> TextureAssetHandler::Prepare(const AssetPrepareContext &context)
{
    auto prepared = MakeRef<PreparedTexture>();
    const auto document_data = IAssetHandler::Prepare(context);
    static_cast<AssetPreparedData &>(*prepared) = *document_data;
    if (!prepared->_error.empty())
        return prepared;
    JsonArchive archive;
    auto &document = prepared->_document;
    if (!archive.LoadFromString(prepared->_document_text) || !AssetDocumentInternal::DeserializeAssetDocument(archive, document))
    {
        prepared->_error = "Texture document could not be decoded";
        return prepared;
    }
    if (!context._record || Guid(document._header._guid) != context._record->_guid ||
        !context._record->_type || document._header._asset_type != context._record->_type->FullName())
    {
        prepared->_error = "Prepared document identity/type differs from the requested owner";
        return prepared;
    }
    auto &key = prepared->_artifact_key;
    auto &artifact = prepared->_artifact;
    const Path source_path = context.ResolvePath(ResolveExternalAssetPath(context._record->_uri, document._file));
    Vector<u8> bytes;
    if (context._has_runtime_payload)
    {
        key = context._runtime_artifact_key;
        if (!ReadBinaryFile(context._runtime_payload_path, bytes) || !DeserializeTextureArtifact(bytes, key, artifact))
            prepared->_error = "Texture cooked payload could not be hydrated";
        return FinishPreparedTexture(std::move(prepared), "artifact-hydration");
    }
    key._importer_version = kTextureImporterVersion;
    key._artifact_version = kTextureArtifactVersion;
    key._import_setting_hash = HashTextureImportSetting(document._import_setting);
    SourceFingerprint fingerprint;
    const bool has_fingerprint = CalculateSourceFingerprint(source_path, fingerprint);
    if (has_fingerprint)
        key._source_hash = fingerprint._content_hash;
    if (!context._force_reimport && has_fingerprint && context._derived_data_cache)
    {
        prepared->_artifact_lookup = EAssetArtifactLookupResult::kMiss;
        if (context._derived_data_cache->TryLoad(context._record->_guid, key, bytes) && DeserializeTextureArtifact(bytes, key, artifact))
        {
            prepared->_artifact_lookup = EAssetArtifactLookupResult::kHit;
            return FinishPreparedTexture(std::move(prepared), "artifact-hydration");
        }
    }
    TextureImporter importer;
    if (!importer.Import(source_path, document._import_setting, artifact))
    {
        prepared->_error = "Texture source import failed";
        return prepared;
    }
    if (has_fingerprint && context._derived_data_cache && SerializeTextureArtifact(artifact, key, bytes))
        context._derived_data_cache->Store(context._record->_guid, key, bytes);
    return FinishPreparedTexture(std::move(prepared), "native-decode");
}

AssetLoadResult TextureAssetHandler::Load(const AssetLoadContext &context)
{
    const auto prepared = std::dynamic_pointer_cast<const PreparedTexture>(context._prepared);
    if (!prepared || !prepared->_error.empty())
        return {._error = prepared ? prepared->_error : "Texture CPU preparation is required"};
    const auto &document = prepared->_document;
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
        return result;
    auto texture = CreateTextureFromArtifact(prepared->_artifact);
    if (!texture)
        return {._error = "Prepared texture could not create a runtime object"};
    texture->Name(result._name.empty() ? PathUtils::GetFileName(context._record->_uri) : result._name);
    texture->SetSamplerDesc(document._import_setting._sampler_desc);
    texture->Apply();
    result._source_reference = document._file;
    result._artifact_key = prepared->_artifact_key;
    result._import_setting = MakeRef<TextureImportSetting>(document._import_setting);
    result._object = std::move(texture);
    return result;
}

AssetSaveResult TextureAssetHandler::Save(const AssetSaveContext &context)
{
    Texture2DAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._file = MakeStoredExternalAssetPath(context._record->_source_reference, context._record->_uri);

    if (const auto *setting = context._import_setting)
    {
        if (auto *tex_setting = dynamic_cast<const TextureImportSetting *>(setting))
        {
            doc._import_setting = *tex_setting;
        }
    }

    if (auto *texture = dynamic_cast<const Texture2D *>(context._snapshot.get()))
        doc._import_setting._sampler_desc = texture->GetSamplerDesc();

    return FinishAssetSave(context, doc);
}

// ============================================================
// VolumeTextureAssetHandler
// ============================================================

namespace
{
    struct PreparedVolumeTexture final : AssetPreparedData
    {
        Texture3DAssetDocument _document;
        VolumeTextureFile::Metadata _metadata;
        std::vector<u16> _pixels;
    };
}

const Type *VolumeTextureAssetHandler::AssetType() const
{
    return Texture3D::StaticType();
}

Ref<AssetPreparedData> VolumeTextureAssetHandler::Prepare(const AssetPrepareContext &context)
{
    auto prepared = MakeRef<PreparedVolumeTexture>();
    static_cast<AssetPreparedData &>(*prepared) = *IAssetHandler::Prepare(context);
    if (!prepared->_error.empty())
        return prepared;
    auto &document = prepared->_document;
    JsonArchive archive;
    if (!context._record || !archive.LoadFromString(prepared->_document_text) ||
        !AssetDocumentInternal::DeserializeAssetDocument(archive, document) ||
        Guid(document._header._guid) != context._record->_guid || document._header._asset_type != Texture3D::StaticType()->FullName())
    {
        prepared->_error = "Volume texture document identity/type is invalid";
        return prepared;
    }
    const auto uri = ResolveExternalAssetPath(context._record->_uri, document._file);
    const auto domain = AssetStorage::GetDomain(context._record->_uri);
    String normalized;
    const auto path = !PathUtils::IsSystemPath(uri) && AssetStorage::NormalizeUri(uri, normalized, domain) &&
        AssetStorage::GetDomain(normalized) == domain ? context.ResolvePath(normalized) : Path{};
    if (path.empty() || path.extension() != L".ailuvolume" ||
        !VolumeTextureFile::Read(path, prepared->_metadata, &prepared->_pixels, prepared->_error))
    {
        if (prepared->_error.empty())
            prepared->_error = "Volume texture document requires a native .ailuvolume payload";
        return prepared;
    }
    prepared->_payload_kind = "native-volume-hydration";
    prepared->_prepared_payload_bytes = prepared->_pixels.size() * sizeof(u16);
    return prepared;
}

AssetLoadResult VolumeTextureAssetHandler::Load(const AssetLoadContext &context)
{
    const auto prepared = std::dynamic_pointer_cast<const PreparedVolumeTexture>(context._prepared);
    if (!prepared || !prepared->_error.empty())
        return {._error = prepared ? prepared->_error : "Volume texture CPU preparation is required"};
    auto result = BeginAssetLoad(context, prepared->_document._header);
    if (!result._error.empty())
        return result;
    auto texture = CreateVolumeTexture(prepared->_metadata, prepared->_pixels);
    if (!texture)
        return {._error = "Could not create the prepared Texture3D"};
    texture->Name(result._name);
    texture->Apply();
    result._source_reference = ResolveExternalAssetPath(context._record->_uri, prepared->_document._file);
    result._object = std::move(texture);
    return result;
}

AssetSaveResult VolumeTextureAssetHandler::Save(const AssetSaveContext &context)
{
    if (!context._record || context._record->_source_reference.empty())
        return {._error = "Texture3D requires a durable .ailuvolume source"};
    Texture3DAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
    document._file = MakeStoredExternalAssetPath(context._record->_source_reference, context._record->_uri);
    auto result = FinishAssetSave(context, document);
    result._source_reference = ResolveExternalAssetPath(context._record->_uri, document._file);
    return result;
}

// ============================================================
// MaterialAssetHandler
// ============================================================

const Type *MaterialAssetHandler::AssetType() const
{
    return Material::StaticType();
}

AssetLoadResult MaterialAssetHandler::Load(const AssetLoadContext &context)
{
    Path sys_path = context._system_path;
    MaterialAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    const Guid shader_guid(doc._shader_guid);
    Ref<Shader> shader_asset = shader_guid.IsEmpty() ? nullptr : context.ResolveDependency<Shader>(shader_guid);
    Shader *shader = shader_asset.get();
    if (shader == nullptr && !shader_guid.IsEmpty())
        LOG_WARNING("Load material with path: {} has missing shader reference {}", PathUtils::ToUtf8(sys_path),
                    doc._shader_guid);

    Ref<Material> mat = MakeRef<Material>(shader, doc._header._asset_name);
    mat->SetShaderGuid(shader_guid);

    mat->SavedKeyworkds().clear();
    for (auto &kw : doc._keywords)
    {
        if (!kw.empty())
        {
            mat->SavedKeyworkds().insert(kw);
        }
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
        Ref<Texture2D> texture = context.ResolveDependency<Texture2D>(texture_guid);
        if (texture)
            mat->SetTexture(prop._name, texture.get());
        else
            LOG_WARNING("Load material: {}, property {} has missing texture reference {}", mat->Name(), prop._name, prop._texture_guid);
    }

    if (mat->IsStandardLit())
    {
        mat->SurfaceType((ESurfaceType)mat->GetUint("_surface"));
        mat->MaterialID((EMaterialID)mat->GetUint("_MaterialID"));
    }
    result._object = mat;
    return result;
}

AssetSaveResult MaterialAssetHandler::Save(const AssetSaveContext &context)
{
    const Material *mat = dynamic_cast<const Material *>(context._snapshot.get());
    if (mat == nullptr)
    {
        LOG_ERROR("Save material to {} failed, asset is not a Material", PathUtils::ToUtf8(context._system_path));
        return {._error = "MaterialAssetHandler serialization failed"};
    }

    std::multimap<std::string, ShaderPropertyInfo *> props;
    for (auto &prop : mat->GetShaderProperty())
        props.insert(std::make_pair(prop->_value_name, prop));

    MaterialAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    Guid shader_guid = mat->ShaderGuid();
    if (shader_guid.IsEmpty() && mat->GetShader() != nullptr && context._registry != nullptr)
    {
        shader_guid = context._registry->FindCurrent(mat->GetShader()->ID())._guid;
    }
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
                const Guid current_guid = context._registry != nullptr ? context._registry->FindCurrent(tex->ID())._guid : Guid::EmptyGuid();
                const auto linked_record = context._database != nullptr ? context._database->Find(current_guid) : std::optional<AssetRecord>{};
                if (linked_record && linked_record->_type == Texture2D::StaticType())
                {
                    tex_guid = linked_record->_guid;
                }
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

    return FinishAssetSave(context, doc);
}

// ============================================================
// SkeletonAssetHandler
// ============================================================

const Type *SkeletonAssetHandler::AssetType() const
{
    return SkeletonAsset::StaticType();
}

AssetLoadResult SkeletonAssetHandler::Load(const AssetLoadContext &context)
{
    SkeletonAssetDocument document;
    if (!LoadAssetDocument(context, document))
        return {};
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
    {
        return result;
    }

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
    result._object = std::move(skeleton_asset);
    return result;
}

AssetSaveResult SkeletonAssetHandler::Save(const AssetSaveContext &context)
{
    const SkeletonAsset *skeleton_asset = dynamic_cast<const SkeletonAsset *>(context._snapshot.get());
    if (skeleton_asset == nullptr)
        return {._error = "SkeletonAssetHandler serialization failed"};

    SkeletonAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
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
    return FinishAssetSave(context, document);
}

// ============================================================
// MeshAssetHandler (handles Mesh)
// ============================================================

const Type *MeshAssetHandler::AssetType() const
{
    return Mesh::StaticType();
}

namespace
{
    struct PreparedMesh final : AssetPreparedData
    {
        MeshAssetDocument _document;
        MeshArtifact _artifact;
        AssetArtifactKey _artifact_key;
        std::optional<Skeleton> _source_skeleton;
        MeshImportSetting _setting;
        bool _store_remapped_artifact = false;
    };

    Ref<AssetPreparedData> FinishPreparedMesh(Ref<PreparedMesh> prepared, const char *kind)
    {
        prepared->_payload_kind = kind;
        const auto &artifact = prepared->_artifact;
        prepared->_prepared_payload_bytes = artifact._positions.size() * sizeof(Vector3f) + artifact._normals.size() * sizeof(Vector3f) +
                                            artifact._tangents.size() * sizeof(Vector4f) + artifact._triangle_data.size() * sizeof(TriangleData);
        for (const auto &submesh : artifact._submeshes)
            prepared->_prepared_payload_bytes += submesh._indices.size() * sizeof(u32);
        return prepared;
    }

    Ref<AssetPreparedData> PrepareMesh(const AssetPrepareContext &context, const Ref<AssetPreparedData> &document_data)
    {
        auto prepared = MakeRef<PreparedMesh>();
        static_cast<AssetPreparedData &>(*prepared) = *document_data;
        if (!prepared->_error.empty())
            return prepared;
        JsonArchive archive;
        auto &document = prepared->_document;
        if (!archive.LoadFromString(prepared->_document_text) || !AssetDocumentInternal::DeserializeAssetDocument(archive, document))
        {
            prepared->_error = "Mesh document could not be decoded";
            return prepared;
        }
        if (!context._record || Guid(document._header._guid) != context._record->_guid ||
            !context._record->_type || document._header._asset_type != context._record->_type->FullName())
        {
            prepared->_error = "Prepared document identity/type differs from the requested owner";
            return prepared;
        }
        if (document._material_identity_version > 1u)
        {
            prepared->_error = "Unsupported mesh material identity version";
            return prepared;
        }
        auto &setting = prepared->_setting;
        setting = document._import_setting;
        setting._import_flag |= MeshImportSetting::kImportFlagMesh;
        setting._mesh_name = document._inner_file_name;
        if (!document._skeleton.IsEmpty())
            setting._skeleton = document._skeleton;
        auto &key = prepared->_artifact_key;
        auto &artifact = prepared->_artifact;
        const Path source_path = context.ResolvePath(ResolveExternalAssetPath(context._record->_uri, document._file));
        Vector<u8> bytes;
        if (context._has_runtime_payload)
        {
            key = context._runtime_artifact_key;
            if (!ReadBinaryFile(context._runtime_payload_path, bytes) || !DeserializeMeshArtifact(bytes, key, artifact))
                prepared->_error = "Mesh cooked payload could not be hydrated";
            return FinishPreparedMesh(std::move(prepared), "artifact-hydration");
        }
        if (source_path.extension() == ".almesh")
        {
            AssetArtifactKey native_key;
            native_key._artifact_version = kMeshArtifactVersion;
            if (!ReadBinaryFile(source_path, bytes) || !DeserializeMeshArtifact(bytes, native_key, artifact))
                prepared->_error = "Durable mesh source could not be hydrated";
            return FinishPreparedMesh(std::move(prepared), "artifact-hydration");
        }
        key._importer_version = kMeshImporterVersion;
        key._artifact_version = kMeshArtifactVersion;
        key._import_setting_hash = HashMeshImportSetting(setting);
        key._dependency_hash = CalculateMeshDependencyHash(source_path);
        SourceFingerprint fingerprint;
        const bool has_fingerprint = CalculateSourceFingerprint(source_path, fingerprint);
        if (has_fingerprint)
            key._source_hash = fingerprint._content_hash;
        if (!context._force_reimport && has_fingerprint && context._derived_data_cache)
        {
            prepared->_artifact_lookup = EAssetArtifactLookupResult::kMiss;
            if (context._derived_data_cache->TryLoad(context._record->_guid, key, bytes) && DeserializeMeshArtifact(bytes, key, artifact))
            {
                prepared->_artifact_lookup = EAssetArtifactLookupResult::kHit;
                return FinishPreparedMesh(std::move(prepared), "artifact-hydration");
            }
        }
        const String extension = StringUtils::ToLower(PathUtils::ToUtf8(source_path.extension()));
        const auto loader = extension == ".fbx" ? std::optional<EMeshLoader>(EMeshLoader::kFbx) :
                            ((extension == ".gltf" || extension == ".glb") ? std::optional<EMeshLoader>(EMeshLoader::kGltf) : std::nullopt);
        if (!loader)
        {
            prepared->_error = "Unsupported native mesh format";
            return prepared;
        }
        List<Ref<Mesh>> meshes;
        {
            // The FBX SDK's cross-manager concurrency is not an established engine contract.
            // Reuse the authoring import guard only around its native parser, including SDK-owned file reads.
            std::unique_lock<std::mutex> parser_guard(g_mesh_load_mutex, std::defer_lock);
            if (*loader == EMeshLoader::kFbx)
                parser_guard.lock();
            auto parser = CreateMeshParser(*loader);
            parser->Parser(source_path.wstring(), setting);
            parser->GetMeshes(meshes);
            if (!setting._skeleton.IsEmpty())
            {
                if (const auto source_skeleton = parser->GetSkeletonAsset())
                    prepared->_source_skeleton = source_skeleton->GetSkeleton();
            }
        }
        auto selected = std::find_if(meshes.begin(), meshes.end(), [&](const Ref<Mesh> &mesh)
        {
            return mesh && (setting._is_combine_mesh || setting._mesh_name.empty() || mesh->Name() == setting._mesh_name);
        });
        if (selected == meshes.end() || !BuildMeshArtifact(**selected, artifact))
        {
            prepared->_error = "Native mesh import produced no requested geometry";
            return prepared;
        }
        prepared->_store_remapped_artifact = has_fingerprint && context._derived_data_cache && prepared->_source_skeleton.has_value();
        if (has_fingerprint && context._derived_data_cache && !prepared->_store_remapped_artifact && SerializeMeshArtifact(artifact, key, bytes))
            context._derived_data_cache->Store(context._record->_guid, key, bytes);
        return FinishPreparedMesh(std::move(prepared), "native-decode");
    }
}

Ref<AssetPreparedData> MeshAssetHandler::Prepare(const AssetPrepareContext &context)
{
    return PrepareMesh(context, IAssetHandler::Prepare(context));
}

bool MeshAssetHandler::ReadCatalogBounds(const AssetPrepareContext &context, AABB &bounds, AssetArtifactKey &key, u64 &geometry_hash, String &error)
{
    error.clear();
    auto fail = [&error](const char *message) { error = message; return false; };
    constexpr u64 kMaxDocumentBytes = 4ull * 1024ull * 1024ull;
    constexpr u64 kMaxSourceBytes = 16ull * 1024ull * 1024ull;
    constexpr u64 kMaxDependencyBytes = 64ull * 1024ull * 1024ull;
    if (!context._record || context._record->_type != Mesh::StaticType())
        return fail("A static Mesh owner is required");
    struct ReadLeases
    {
        Vector<HANDLE> _handles;
        ~ReadLeases()
        {
            for (const HANDLE handle : _handles)
                CloseHandle(handle);
        }
        bool Acquire(const Path &path, u64 limit, u64 &size)
        {
            const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
                return false;
            LARGE_INTEGER length{};
            if (!GetFileSizeEx(handle, &length) || length.QuadPart < 0 || static_cast<u64>(length.QuadPart) > limit)
            {
                CloseHandle(handle);
                return false;
            }
            _handles.push_back(handle);
            size = static_cast<u64>(length.QuadPart);
            return true;
        }
    } leases;
    leases._handles.reserve(66u);
    std::error_code ec;
    u64 document_size = 0u;
    if (!leases.Acquire(context._system_path, kMaxDocumentBytes, document_size))
        return fail("Mesh document is unavailable or exceeds the catalog budget");
    MeshAssetHandler handler;
    const auto base = handler.IAssetHandler::Prepare(context);
    if (!base || !base->_error.empty() || base->_document_text.size() > kMaxDocumentBytes)
        return fail("Mesh document could not be prepared");
    JsonArchive archive;
    MeshAssetDocument document;
    if (!archive.LoadFromString(base->_document_text) || !AssetDocumentInternal::DeserializeAssetDocument(archive, document))
        return fail("Mesh document could not be decoded");
    const Path source = context.ResolvePath(ResolveExternalAssetPath(context._record->_uri, document._file));
    if (source.extension() != ".gltf")
        return fail("Explicit catalog preparation currently supports glTF sources");
    const auto canonical_source = std::filesystem::canonical(source, ec);
    if (ec)
        return fail("glTF source could not be resolved");
    bool mounted = false;
    for (const auto &[scheme, root] : context._mount_roots)
    {
        const auto canonical_root = std::filesystem::canonical(root, ec);
        if (ec)
            continue;
        const auto relative = canonical_source.lexically_relative(canonical_root);
        if (!relative.empty() && !relative.is_absolute() && *relative.begin() != "..")
            mounted = true;
    }
    if (!mounted)
        return fail("glTF source is outside the mounted asset roots");
    u64 source_size = 0u;
    if (!leases.Acquire(source, kMaxSourceBytes, source_size))
        return fail("glTF source exceeds the catalog budget or is unavailable");
    const auto dependencies = GltfParser::CollectExternalDependencyUris(source.wstring());
    if (dependencies.size() > 64u)
        return fail("glTF dependency count exceeds the catalog budget");
    u64 dependency_bytes = 0u;
    u64 dependency_hash = Hash::kFnv1a64OffsetBasis;
    for (const auto &uri : dependencies)
    {
        Path dependency;
        if (!GltfParser::TryResolveExternalDependencyPath(source.wstring(), uri, dependency))
            return fail("glTF dependency path is outside the source directory");
        u64 size = 0u;
        if (!leases.Acquire(dependency, kMaxDependencyBytes - dependency_bytes, size))
            return fail("glTF dependencies exceed the catalog budget or are unavailable");
        dependency_bytes += size;
        SourceFingerprint fingerprint;
        fingerprint._file_size = size;
        fingerprint._last_write_time = static_cast<i64>(std::filesystem::last_write_time(dependency, ec).time_since_epoch().count());
        std::ifstream dependency_input(dependency, std::ios::binary);
        if (ec || !dependency_input)
            return fail("glTF dependency could not be fingerprinted");
        fingerprint._content_hash = Hash::kFnv1a64OffsetBasis;
        std::array<char, 65536> buffer{};
        while (dependency_input)
        {
            dependency_input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            fingerprint._content_hash = Hash::Fnv1a64(buffer.data(), static_cast<size_t>(dependency_input.gcount()), fingerprint._content_hash);
        }
        if (!dependency_input.eof() || dependency_input.bad())
            return fail("glTF dependency could not be fingerprinted");
        const u64 entry_hash = HashArtifactDependency(uri, fingerprint);
        for (u32 shift = 0u; shift < sizeof(entry_hash); ++shift)
            dependency_hash = Hash::Fnv1a64Byte(dependency_hash, static_cast<u8>(entry_hash >> (shift * 8u)));
    }
    // Bound declared accessor expansion before the existing parser allocates vertex/index arrays.
    std::ifstream input(source, std::ios::binary);
    String json(static_cast<size_t>(source_size), '\0');
    if (!input.read(json.data(), static_cast<std::streamsize>(json.size())))
        return fail("glTF source could not be read");
    if (!GltfParser::ValidateImportBudget(source.wstring(), error))
        return false;
    AssetPrepareContext inspection = context;
    inspection._derived_data_cache = nullptr;
    const auto prepared = std::dynamic_pointer_cast<PreparedMesh>(PrepareMesh(inspection, base));
    if (!prepared || !prepared->_error.empty() || prepared->_artifact._bounds.empty() || prepared->_artifact._is_skeleton ||
        prepared->_artifact._vertex_count > 1000000u || prepared->_artifact._triangle_count > 333333u ||
        prepared->_artifact_key._source_hash != Hash::Fnv1a64(json.data(), json.size()) ||
        prepared->_artifact_key._dependency_hash != dependency_hash)
        return fail("CPU mesh preparation failed or exceeded the catalog budget");
    bounds = prepared->_artifact._bounds[0];
    key = prepared->_artifact_key;
    geometry_hash = HashMeshGeometry(prepared->_artifact);
    return true;
}

Ref<AssetPreparedData> SkeletonMeshAssetHandler::Prepare(const AssetPrepareContext &context)
{
    return PrepareMesh(context, IAssetHandler::Prepare(context));
}

static AssetLoadResult LoadMeshImpl(const AssetLoadContext &context)
{
    const auto prepared = std::dynamic_pointer_cast<const PreparedMesh>(context._prepared);
    if (!prepared || !prepared->_error.empty())
        return {._error = prepared ? prepared->_error : "Mesh CPU preparation is required"};
    const auto &document = prepared->_document;
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
        return result;
    auto mesh = CreateMeshFromArtifact(prepared->_artifact);
    if (!mesh)
        return {._error = "Prepared mesh could not create a runtime object"};
    Vector<Guid> material_guids;
    material_guids.reserve(document._materials.size());
    for (const auto &value : document._materials)
        material_guids.emplace_back(value.empty() ? Guid::EmptyGuid() : Guid(value));
    for (u16 slot = 0u; slot < material_guids.size() && slot < mesh->GetCacheMaterials().size(); ++slot)
        mesh->SetCacheMaterialAssetGuid(slot, material_guids[slot]);
    String identity_error;
    if (!ResolveEmbeddedMaterialIdentities(mesh->GetMutableCacheMaterials(), document._embedded_materials,
                                          document._material_identity_version >= 1u, identity_error))
        return {._error = identity_error};
    bool store_remapped_artifact = prepared->_store_remapped_artifact;
    const Guid skeleton_guid = prepared->_setting._skeleton;
    if (!skeleton_guid.IsEmpty())
    {
        auto target = context.ResolveDependency<SkeletonAsset>(skeleton_guid);
        auto *skeleton_mesh = dynamic_cast<SkeletonMesh *>(mesh.get());
        if (!skeleton_mesh)
            return {._error = "Mesh references a SkeletonAsset but its geometry is not skinned"};
        if (!target)
        {
            LOG_WARNING("Mesh {} has missing SkeletonAsset reference {}; retaining source geometry without target remapping",
                        context._record->_uri, skeleton_guid.ToString());
            store_remapped_artifact = false;
        }
        if (target && prepared->_source_skeleton)
        {
            const auto &source = *prepared->_source_skeleton;
            const auto &destination = target->GetSkeleton();
            Vector<u16> bone_remap(source.JointNum(), Joint::kInvalidJointIndex);
            for (u32 index = 0u; index < source.JointNum(); ++index)
            {
                const i32 target_index = Skeleton::GetJointIndexByName(destination, source[index]._name);
                if (target_index >= 0)
                    bone_remap[index] = static_cast<u16>(target_index);
            }
            if (!skeleton_mesh->RemapBoneIndices(bone_remap))
                return {._error = "Mesh skeleton remap failed for a weighted bone"};
        }
        skeleton_mesh->SetSkeletonAsset(skeleton_guid, std::move(target));
    }
    if (store_remapped_artifact && context._derived_data_cache)
    {
        MeshArtifact artifact;
        Vector<u8> bytes;
        if (BuildMeshArtifact(*mesh, artifact) && SerializeMeshArtifact(artifact, prepared->_artifact_key, bytes))
            context._derived_data_cache->Store(context._record->_guid, prepared->_artifact_key, bytes);
    }
    mesh->Apply();
    result._object = mesh;
    result._source_reference = document._file;
    result._artifact_key = prepared->_artifact_key;
    result._import_setting = MakeRef<MeshImportSetting>(prepared->_setting);
    result._sub_assets = context._resource_mgr->BuildEmbeddedMaterialCandidates(*context._record, mesh, material_guids, context._dependencies, true);
    return result;
}

AssetLoadResult MeshAssetHandler::Load(const AssetLoadContext &context)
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
        doc._header = MakeAssetDocumentHeader(*context._record);
        if (doc._file.empty())
            doc._file = MakeStoredExternalAssetPath(context._record->_source_reference, context._record->_uri);
        doc._inner_file_name = context._snapshot->Name();

        if (const auto *setting = context._import_setting)
        {
            if (auto *mesh_setting = dynamic_cast<const MeshImportSetting *>(setting))
            {
                doc._import_setting = *mesh_setting;
            }
        }
        if (const auto *skeleton_mesh = dynamic_cast<const SkeletonMesh *>(context._snapshot.get()))
        {
            const Guid &skeleton_guid = skeleton_mesh->SkeletonGuid();
            doc._skeleton = skeleton_guid;
            if (!skeleton_guid.IsEmpty())
                doc._header._dependencies.emplace_back(skeleton_guid, EAssetDependencyType::kRuntime);
        }
        CollectMeshMaterialRefs(dynamic_cast<const Render::Mesh *>(context._snapshot.get()), doc);

    }
}

AssetSaveResult MeshAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *mesh = dynamic_cast<const Mesh *>(context._snapshot.get());
    if (mesh == nullptr)
    {
        return {._error = "Mesh snapshot is required"};
    }
    MeshAssetDocument document;
    document._material_identity_version = 1u;
    PopulateMeshAssetDocument(context, document);
    const auto extracted = ExtractMeshSubAssets(context._record->_guid, document);
    if (!extracted._errors.empty())
    {
        return {._error = extracted._errors.front()};
    }
    std::optional<Vector<u8>> sidecar;
    if (context._record->_source_reference.empty() || context._record->_source_reference.ends_with(".almesh"))
    {
        if (dynamic_cast<const SkeletonMesh *>(mesh) != nullptr)
        {
            return {._error = "A procedural SkeletonMesh requires an explicit durable source"};
        }
        MeshArtifact artifact;
        AssetArtifactKey native_key;
        native_key._artifact_version = kMeshArtifactVersion;
        sidecar.emplace();
        if (!BuildMeshArtifact(*mesh, artifact) || !SerializeMeshArtifact(artifact, native_key, *sidecar))
        {
            return {._error = "Durable mesh source serialization failed"};
        }
        document._file = MakeStoredExternalAssetPath(context._record->_uri + ".almesh", context._record->_uri);
    }
    auto result = FinishAssetSave(context, document);
    result._mesh_sidecar = std::move(sidecar);
    return result;
}

// ============================================================
// SkeletonMeshAssetHandler
// ============================================================

const Type *SkeletonMeshAssetHandler::AssetType() const
{
    return SkeletonMesh::StaticType();
}

AssetLoadResult SkeletonMeshAssetHandler::Load(const AssetLoadContext &context)
{
    return LoadMeshImpl(context);
}

AssetSaveResult SkeletonMeshAssetHandler::Save(const AssetSaveContext &context)
{
    if (dynamic_cast<const SkeletonMesh *>(context._snapshot.get()) == nullptr)
    {
        return {._error = "Skeleton mesh snapshot is required"};
    }
    MeshAssetDocument doc;
    PopulateMeshAssetDocument(context, doc);

    return FinishAssetSave(context, doc);
}

// ============================================================
// SceneAssetHandler
// ============================================================

const Type *SceneAssetHandler::AssetType() const
{
    return SceneAssetDocument::StaticType();
}

const Type *PrefabAssetHandler::AssetType() const
{
    return PrefabAssetDocument::StaticType();
}

AssetLoadResult PrefabAssetHandler::Load(const AssetLoadContext &context)
{
    auto prefab = MakeRef<PrefabAssetDocument>();
    if (!LoadAssetDocument(context, *prefab))
        return {};
    auto result = BeginAssetLoad(context, prefab->_header);
    if (!result._error.empty())
    {
        return result;
    }

    if (!ValidatePrefabPhysics3DHierarchy(*prefab))
    {
        return {._error = "Prefab contains invalid physics hierarchy"};
    }

    // Object initializes _name to object_xxx. Restore the persisted asset name after loading;
    // otherwise the Asset Browser changes the displayed name as soon as the prefab is loaded.
    const String prefab_name = !prefab->_header._asset_name.empty()
        ? prefab->_header._asset_name
        : PathUtils::GetFileName(context._record->_uri);
    prefab->Name(prefab_name);
    result._object = std::move(prefab);
    return result;
}

AssetSaveResult PrefabAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *prefab = dynamic_cast<const PrefabAssetDocument *>(context._snapshot.get());
    if (prefab == nullptr)
    {
        return {._error = "Prefab snapshot is required"};
    }
    if (!ValidatePrefabPhysics3DHierarchy(*prefab))
    {
        return {._error = "Prefab contains invalid physics hierarchy"};
    }
    PrefabAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
    document._root = prefab->_root;
    document._entities = prefab->_entities;
    for (auto &entity : document._entities)
    {
        auto &fields = entity._entity;
        if (fields._has_character_controller_3d_component)
        {
            ECS::CCharacterController3D component;
            fields._character_controller_3d_component.ApplyTo(component);
            fields._character_controller_3d_component.CaptureFrom(component);
        }
        if (fields._has_rigidbody_component)
        {
            ECS::CRigidBody component;
            fields._rigidbody_component.ApplyTo(component);
            fields._rigidbody_component.CaptureFrom(component);
        }
        if (fields._has_collider_component)
        {
            ECS::CCollider component;
            fields._collider_component.ApplyTo(component);
            fields._collider_component.CaptureFrom(component);
        }
    }
    return FinishAssetSave(context, document);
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

AssetLoadResult SceneAssetHandler::Load(const AssetLoadContext &context)
{
    auto document = MakeRef<SceneAssetDocument>();
    if (!LoadAssetDocument(context, *document))
        return {};
    auto result = BeginAssetLoad(context, document->_header);
    if (!result._error.empty())
    {
        return result;
    }
    String error;
    if (context._record != nullptr && context._storage != nullptr)
    {
        for (auto &entity_doc : document->_entities)
        {
            if (!entity_doc._has_foliage_component)
                continue;
            auto &foliage = entity_doc._foliage_component;
            if (foliage._payload_uri.empty())
                continue;
            const String resolved_uri = ResolveExternalAssetPath(context._record->_uri, foliage._payload_uri);
            const Path payload_path = context._storage->ResolvePath(resolved_uri);
            Vector<u8> bytes;
            if (payload_path.empty() || !ReadBinaryFile(payload_path, bytes))
                return {._error = "Foliage payload sidecar could not be read: " + resolved_uri};
            if (foliage._payload_bytes != 0u && bytes.size() != foliage._payload_bytes)
                return {._error = "Foliage payload sidecar length mismatch: " + resolved_uri};
            // Payload body checksum is verified inside ReadFoliagePayloadRuntimeData before use.
            Vector<ECS::FoliageChunkDesc> chunks;
            Vector<Render::FoliageInstanceData> instances;
            f32 chunk_size = foliage._chunk_size;
            if (!ReadFoliagePayloadRuntimeData(bytes, static_cast<u32>(foliage._layers.size()), chunks, instances, chunk_size, &error))
                return {._error = error.empty() ? "Foliage payload sidecar decode failed" : error};
            foliage._chunk_size = chunk_size;
            foliage._chunks.clear();
            foliage._chunks.reserve(chunks.size());
            for (const auto &chunk : chunks)
            {
                SceneFoliageChunkDocument chunk_doc{};
                chunk_doc._bounds_min = {chunk._bounds_min.x, chunk._bounds_min.y, chunk._bounds_min.z};
                chunk_doc._bounds_max = {chunk._bounds_max.x, chunk._bounds_max.y, chunk._bounds_max.z};
                chunk_doc._layer_index = chunk._layer_index;
                chunk_doc._instance_offset = chunk._instance_offset;
                chunk_doc._instance_count = chunk._instance_count;
                chunk_doc._cell_x = chunk._cell_x;
                chunk_doc._cell_z = chunk._cell_z;
                foliage._chunks.push_back(chunk_doc);
            }
            foliage._instances.clear();
            foliage._instances.reserve(instances.size());
            for (const auto &instance : instances)
            {
                SceneFoliageInstanceDocument inst_doc{};
                inst_doc._position = {instance._position.x, instance._position.y, instance._position.z};
                inst_doc._packed_rot_seed = instance._packed_rot_seed;
                inst_doc._scale = {instance._scale.x, instance._scale.y, instance._scale.z};
                inst_doc._packed_tint = instance._packed_tint;
                foliage._instances.push_back(inst_doc);
            }
        }
    }
    if (!EntitySerializer::ValidateDocuments(document->_entities, document->_scene_format_version, true, &error))
    {
        return {._error = error};
    }
    if (!ValidateScenePhysics3DHierarchy(*document))
    {
        return {._error = "Scene contains invalid physics hierarchy"};
    }
    Physics3DCollisionConfig collision_configuration;
    const auto collision_result = document->_physics3d_collision.ApplyTo(collision_configuration);
    if (!collision_result)
    {
        return {._error = "Scene Physics3D collision configuration: " + collision_result._message};
    }
    document->Name(result._name);
    result._object = std::move(document);
    return result;
}

AssetSaveResult SceneAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *snapshot = dynamic_cast<const SceneAssetDocument *>(context._snapshot.get());
    if (snapshot == nullptr)
    {
        return {._error = "Scene document snapshot is required"};
    }
    String error;
    if (!EntitySerializer::ValidateDocuments(snapshot->_entities, snapshot->_scene_format_version, true, &error))
    {
        return {._error = error};
    }
    if (!ValidateScenePhysics3DHierarchy(*snapshot))
    {
        return {._error = "Scene contains invalid physics hierarchy"};
    }
    Physics3DCollisionConfig collision_configuration;
    const auto collision_result = snapshot->_physics3d_collision.ApplyTo(collision_configuration);
    if (!collision_result)
    {
        return {._error = "Scene Physics3D collision configuration: " + collision_result._message};
    }
    SceneAssetDocument document(*snapshot);
    document._header = MakeAssetDocumentHeader(*context._record);
    if (!snapshot->_header._asset_type.empty() && FindAssetType(snapshot->_header._asset_type) == SceneAssetDocument::StaticType())
    {
        document._header._asset_type = snapshot->_header._asset_type;
    }
    Vector<AssetSaveSidecar> sidecars;
    if (!context._metadata_only && context._record != nullptr)
    {
        for (auto &entity_doc : document._entities)
        {
            if (!entity_doc._has_foliage_component)
                continue;
            auto &foliage = entity_doc._foliage_component;
            if (foliage._instances.size() < kFoliageInlineInstanceLimit && foliage._payload_uri.empty())
                continue;
            if (foliage._instances.size() < kFoliageInlineInstanceLimit)
            {
                // A raw document deserialized without sidecar expansion keeps its valid external reference.
                if (foliage._instances.empty() && foliage._chunks.empty())
                    continue;
                foliage._payload_uri.clear();
                foliage._payload_hash = 0u;
                foliage._payload_bytes = 0u;
                continue;
            }
            ECS::FoliageComponent payload_component{};
            payload_component._chunk_size = foliage._chunk_size;
            for (const auto &layer_doc : foliage._layers)
            {
                ECS::FoliageLayerDesc layer{};
                if (!layer_doc._mesh_guid.empty() && Guid(layer_doc._mesh_guid).IsValid())
                    layer._mesh.SetGuid(Guid(layer_doc._mesh_guid));
                if (!layer_doc._material_guid.empty() && Guid(layer_doc._material_guid).IsValid())
                    layer._material.SetGuid(Guid(layer_doc._material_guid));
                layer._submesh_index = layer_doc._submesh_index;
                for (const auto &lod_doc : layer_doc._lods)
                {
                    ECS::FoliageLodDesc lod{};
                    if (!lod_doc._mesh_guid.empty() && Guid(lod_doc._mesh_guid).IsValid())
                        lod._mesh.SetGuid(Guid(lod_doc._mesh_guid));
                    if (!lod_doc._material_guid.empty() && Guid(lod_doc._material_guid).IsValid())
                        lod._material.SetGuid(Guid(lod_doc._material_guid));
                    lod._submesh_index = lod_doc._submesh_index;
                    lod._screen_relative_transition = lod_doc._screen_relative_transition;
                    lod._max_distance = lod_doc._max_distance;
                    lod._cast_shadow = lod_doc._cast_shadow;
                    layer._lods.push_back(std::move(lod));
                }
                layer._cull_distance = layer_doc._cull_distance;
                layer._fade_range = layer_doc._fade_range;
                layer._shadow_cull_distance = layer_doc._shadow_cull_distance;
                layer._cast_shadow = layer_doc._cast_shadow;
                payload_component._layers.push_back(std::move(layer));
            }
            for (const auto &chunk_doc : foliage._chunks)
            {
                ECS::FoliageChunkDesc chunk{};
                chunk._bounds_min = {chunk_doc._bounds_min.x, chunk_doc._bounds_min.y, chunk_doc._bounds_min.z};
                chunk._bounds_max = {chunk_doc._bounds_max.x, chunk_doc._bounds_max.y, chunk_doc._bounds_max.z};
                chunk._layer_index = chunk_doc._layer_index;
                chunk._instance_offset = chunk_doc._instance_offset;
                chunk._instance_count = chunk_doc._instance_count;
                chunk._cell_x = chunk_doc._cell_x;
                chunk._cell_z = chunk_doc._cell_z;
                payload_component._chunks.push_back(chunk);
            }
            payload_component._instances.reserve(foliage._instances.size());
            for (const auto &inst_doc : foliage._instances)
            {
                Render::FoliageInstanceData instance{};
                instance._position = {inst_doc._position.x, inst_doc._position.y, inst_doc._position.z};
                instance._packed_rot_seed = inst_doc._packed_rot_seed;
                instance._scale = {inst_doc._scale.x, inst_doc._scale.y, inst_doc._scale.z};
                instance._packed_tint = inst_doc._packed_tint;
                payload_component._instances.push_back(instance);
            }
            Vector<u8> payload_bytes;
            u64 payload_hash = 0u;
            if (!SerializeFoliagePayload(payload_component, payload_bytes, &payload_hash, &error))
                return {._error = error.empty() ? "Foliage payload sidecar serialization failed" : error};
            String short_guid = entity_doc._entity_guid.ToString();
            short_guid.erase(std::remove(short_guid.begin(), short_guid.end(), '-'), short_guid.end());
            if (short_guid.size() > 8u)
                short_guid.resize(8u);
            if (short_guid.empty())
                short_guid = "entity";
            const String payload_uri = context._record->_uri + "." + short_guid + "." + std::format("{:016x}", payload_hash) +
                ".ailufoliage";
            foliage._payload_uri = MakeStoredExternalAssetPath(payload_uri, context._record->_uri);
            foliage._payload_hash = payload_hash;
            foliage._payload_bytes = payload_bytes.size();
            foliage._chunks.clear();
            foliage._instances.clear();
            sidecars.push_back({payload_uri, std::move(payload_bytes)});
        }
    }
    auto result = FinishAssetSave(context, document);
    if (!result)
        return result;
    result._native_sidecars = std::move(sidecars);
    return result;
}

// ============================================================
// AnimationClipAssetHandler
// ============================================================

const Type *AnimationClipAssetHandler::AssetType() const
{
    return AnimationClip::StaticType();
}

AssetLoadResult AnimationClipAssetHandler::Load(const AssetLoadContext &context)
{
    const auto load_start = std::chrono::steady_clock::now();
    EAssetArtifactLookupResult artifact_lookup = EAssetArtifactLookupResult::kNotAttempted;
    Path sys_path = context._system_path;
    AssetDocumentHeader header;
    AnimationClipAssetDocument header_document;
    const bool has_header = LoadAssetDocument(context, header_document);
    if (has_header)
        header = header_document._header;
    auto result = BeginAssetLoad(context, header);
    if (!has_header || !result._error.empty())
    {
        return result;
    }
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
            LOG_ERROR("Animation cooked payload failed: asset_path={}, payload_path={}", context._record->_uri,
                      PathUtils::ToUtf8(context._runtime_payload_path));
            return {};
        }
        Ref<AnimationClip> loaded_clip = CreateAnimationClipFromArtifact(artifact);
        if (loaded_clip == nullptr)
        {
            LOG_ERROR("Animation cooked payload created no runtime clip: asset_path={}, payload_path={}",
                      context._record->_uri, PathUtils::ToUtf8(context._runtime_payload_path));
            return {};
        }
        result._artifact_key = context._runtime_artifact_key;
        result._object = loaded_clip;
        return result;
    }

    if (!context._force_reimport && has_header && has_source_fingerprint && context._derived_data_cache != nullptr)
    {
        Vector<u8> artifact_data;
        artifact_lookup = EAssetArtifactLookupResult::kMiss;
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
                artifact_lookup = EAssetArtifactLookupResult::kHit;
                result._artifact_key = artifact_key;
                result._object = loaded_clip;
                result._artifact_lookup = artifact_lookup;
                LOG_MODULE_DEBUG(ELogModule::kAsset, "AnimationClip artifact cache hit: {} (read {} us, build {} us)",
                                 PathUtils::ToUtf8(sys_path), artifact_read_us, runtime_create_us);
                return result;
            }
            LOG_WARNING("AnimationClip artifact rejected, rebuilding from JSON: {}", PathUtils::ToUtf8(sys_path));
        }
    }

    AnimationClipAssetDocument doc;
    const auto json_load_start = std::chrono::steady_clock::now();
    if (!LoadAssetDocument(context, doc))
    {
        result._error = "Animation document could not be read";
        result._artifact_lookup = artifact_lookup;
        return result;
    }
    result = BeginAssetLoad(context, doc._header);
    result._artifact_lookup = artifact_lookup;
    if (!result._error.empty())
    {
        return result;
    }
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
    result._artifact_key = artifact_key;
    result._object = loaded_clip;
    return result;
}

AssetSaveResult AnimationClipAssetHandler::Save(const AssetSaveContext &context)
{
    const AnimationClip *clip = dynamic_cast<const AnimationClip *>(context._snapshot.get());
    if (clip == nullptr)
    {
        return {._error = "Animation clip snapshot is required"};
    }
    AnimationClipAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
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

    return FinishAssetSave(context, doc);
}

// ============================================================
// AnimationControllerAssetHandler
// ============================================================

const Type *AnimationControllerAssetHandler::AssetType() const
{
    return AnimationControllerAsset::StaticType();
}

AssetLoadResult AnimationControllerAssetHandler::Load(const AssetLoadContext &context)
{
    AnimationControllerAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    Ref<AnimationControllerAsset> controller = MakeRef<AnimationControllerAsset>(
        !doc._header._asset_name.empty() ? doc._header._asset_name : "AnimationControllerAsset");
    controller->Parameters() = doc._parameters;
    controller->States() = doc._states;
    controller->Transitions() = doc._transitions;
    controller->AnyStateTransitions() = doc._any_state_transitions;
    controller->EntryState(doc._entry_state);
    result._object = controller;
    return result;
}

AssetSaveResult AnimationControllerAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *controller = dynamic_cast<const AnimationControllerAsset *>(context._snapshot.get());
    if (controller == nullptr)
        return {._error = "AnimationControllerAssetHandler serialization failed"};

    AnimationControllerAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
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

    return FinishAssetSave(context, doc);
}

// ============================================================
// BlendSpaceAssetHandler
// ============================================================

const Type *BlendSpaceAssetHandler::AssetType() const
{
    return BlendSpaceAsset::StaticType();
}

AssetLoadResult BlendSpaceAssetHandler::Load(const AssetLoadContext &context)
{
    BlendSpaceAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    Ref<BlendSpaceAsset> blend_space = MakeRef<BlendSpaceAsset>(
        !doc._header._asset_name.empty() ? doc._header._asset_name : "BlendSpaceAsset");
    blend_space->Samples() = doc._samples;
    blend_space->XRange(doc._x_range);
    blend_space->YRange(doc._y_range);
    blend_space->Is2D(doc._is_2d);
    std::stable_sort(blend_space->Samples().begin(), blend_space->Samples().end(),
              [](const BlendSpaceSample &lhs, const BlendSpaceSample &rhs)
              { return lhs._position.x < rhs._position.x; });
    result._object = blend_space;
    return result;
}

AssetSaveResult BlendSpaceAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *blend_space = dynamic_cast<const BlendSpaceAsset *>(context._snapshot.get());
    if (blend_space == nullptr)
        return {._error = "BlendSpaceAssetHandler serialization failed"};

    BlendSpaceAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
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

    return FinishAssetSave(context, doc);
}

// ============================================================
// InputActionAssetHandler
// ============================================================

const Type *InputActionAssetHandler::AssetType() const
{
    return InputActionAsset::StaticType();
}

AssetLoadResult InputActionAssetHandler::Load(const AssetLoadContext &context)
{
    InputActionAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    auto input_asset = MakeRef<InputActionAsset>(doc._header._asset_name);
    for (const auto &action_map_doc : doc._action_maps)
        input_asset->AddActionMap(FromInputActionMapDocument(action_map_doc));
    for (const auto &context_doc : doc._contexts)
        input_asset->AddContext(FromInputContextDocument(context_doc));
    result._object = input_asset;
    return result;
}

AssetSaveResult InputActionAssetHandler::Save(const AssetSaveContext &context)
{
    const InputActionAsset *input_asset = dynamic_cast<const InputActionAsset *>(context._snapshot.get());
    if (input_asset == nullptr)
        return {._error = "InputActionAssetHandler serialization failed"};

    InputActionAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    for (const auto &action_map : input_asset->GetActionMaps())
        doc._action_maps.emplace_back(ToInputActionMapDocument(action_map));
    for (const auto &input_context : input_asset->GetContexts())
        doc._contexts.emplace_back(ToInputContextDocument(input_context));

    return FinishAssetSave(context, doc);
}

// ============================================================
// GraphAssetHandler
// ============================================================

const Type *GraphAssetHandler::AssetType() const
{
    return GraphAsset::StaticType();
}

AssetLoadResult GraphAssetHandler::Load(const AssetLoadContext &context)
{
    GraphAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    auto graph = MakeRef<GraphAsset>(doc._header._asset_name);
    graph->SchemaType(doc._schema_type.empty() ? "FlowGraphSchema" : doc._schema_type);
    graph->MutableNodes() = doc._nodes;
    graph->MutableLinks() = doc._links;
    graph->MutableComments() = doc._comments;
    result._object = graph;
    return result;
}

AssetSaveResult GraphAssetHandler::Save(const AssetSaveContext &context)
{
    const GraphAsset *graph = dynamic_cast<const GraphAsset *>(context._snapshot.get());
    if (graph == nullptr)
        return {._error = "GraphAssetHandler serialization failed"};

    GraphAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._version = graph->Version();
    doc._schema_type = graph->SchemaType();
    doc._nodes = graph->Nodes();
    doc._links = graph->Links();
    doc._comments = graph->Comments();

    return FinishAssetSave(context, doc);
}

// ============================================================
// WidgetAssetHandler
// ============================================================

const Type *StaticDiffuseProbeDataAssetHandler::AssetType() const
{
    return Render::StaticDiffuseProbeData::StaticType();
}

AssetLoadResult StaticDiffuseProbeDataAssetHandler::Load(const AssetLoadContext &context)
{
    StaticDiffuseProbeDataAssetDocument document;
    if (!LoadAssetDocument(context, document))
        return {};
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
    {
        return result;
    }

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
    result._object = std::move(data);
    return result;
}

AssetSaveResult StaticDiffuseProbeDataAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *data = dynamic_cast<const Render::StaticDiffuseProbeData *>(context._snapshot.get());
    if (data == nullptr)
        return {._error = "StaticDiffuseProbeDataAssetHandler serialization failed"};
    StaticDiffuseProbeDataAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
    document._grid = data->_grid;
    document._revision = data->_revision;
    document._coefficients.reserve(data->_probes.size() * Render::SphericalHarmonicsL2::kCoefficientCount);
    for (const auto &probe : data->_probes)
        for (const auto &coefficient : probe._coefficients)
            document._coefficients.emplace_back(coefficient);
    return FinishAssetSave(context, document);
}

// ============================================================
// WidgetAssetHandler
// ============================================================

const Type *WidgetAssetHandler::AssetType() const
{
    return WidgetAsset::StaticType();
}

AssetLoadResult WidgetAssetHandler::Load(const AssetLoadContext &context)
{
    Vector<WidgetValidationDiagnostic> diagnostics;
    if (!context._prepared || !ValidateWidgetDocumentJson(context._prepared->_document_text, context._system_path.wstring(), diagnostics))
    {
        for (const auto &diagnostic : diagnostics)
            LOG_ERROR("{}: {} at {} [{}], actual={}, expected={}", diagnostic._code, diagnostic._message,
                      PathUtils::ToUtf8(context._system_path), diagnostic._element_path, diagnostic._actual_type, diagnostic._expected_type);
        return {};
    }
    WidgetAssetDocument doc;
    if (!LoadAssetDocument(context, doc))
        return {};
    auto result = BeginAssetLoad(context, doc._header);
    if (!result._error.empty())
    {
        return result;
    }

    auto widget_asset = MakeRef<WidgetAsset>(doc._header._asset_name);
    widget_asset->SetDesignSize(doc._design_size);
    widget_asset->SetRoot(std::move(doc._root));
    result._object = std::move(widget_asset);
    return result;
}

AssetSaveResult WidgetAssetHandler::Save(const AssetSaveContext &context)
{
    const WidgetAsset *widget_asset = dynamic_cast<const WidgetAsset *>(context._snapshot.get());
    if (widget_asset == nullptr)
        return {._error = "WidgetAssetHandler serialization failed"};

    Vector<WidgetValidationDiagnostic> diagnostics;
    if (!ValidateWidgetAsset(*widget_asset, context._system_path.wstring(), diagnostics))
    {
        for (const auto &diagnostic : diagnostics)
            LOG_ERROR("{}: {} at {} [{}], actual={}, expected={}", diagnostic._code, diagnostic._message,
                      PathUtils::ToUtf8(context._system_path), diagnostic._element_path, diagnostic._actual_type, diagnostic._expected_type);
        return {._error = "WidgetAssetHandler serialization failed"};
    }

    WidgetAssetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._design_size = widget_asset->DesignSize();
    doc._root = widget_asset->RootRef();

    return FinishAssetSave(context, doc);
}

const Type *WeatherPresetHandler::AssetType() const
{
    return WeatherPreset::StaticType();
}

AssetLoadResult WeatherPresetHandler::Load(const AssetLoadContext &context)
{
    WeatherPresetDocument doc;
    if (!LoadAssetDocument(context,doc)) return {._error = "Weather preset document could not be decoded"};
    auto result = BeginAssetLoad(context,doc._header);
    if (!result._error.empty()) return result;
    auto object = MakeRef<WeatherPreset>(doc._header._asset_name);
    object->SetSettings(doc._settings);
    result._object = std::move(object);
    return result;
}

AssetSaveResult WeatherPresetHandler::Save(const AssetSaveContext &context)
{
    const auto *object = dynamic_cast<const WeatherPreset *>(context._snapshot.get());
    if (!object || !context._record) return {._error = "Weather preset save requires object and record"};
    WeatherPresetDocument doc;
    doc._header = MakeAssetDocumentHeader(*context._record);
    doc._settings = object->Settings();
    return FinishAssetSave(context,doc);
}

const Type *VfxAssetHandler::AssetType() const
{
    return VfxAsset::StaticType();
}

AssetLoadResult VfxAssetHandler::Load(const AssetLoadContext &context)
{
    VfxAssetDocument document;
    if (!LoadAssetDocument(context, document))
    {
        return {};
    }
    auto result = BeginAssetLoad(context, document._header);
    if (!result._error.empty())
    {
        return result;
    }
    VfxEffectDesc description;
    VfxCodecResult validation;
    if (!context._prepared || !DecodeVfxAssetDocument(context._prepared->_document_text, context._record->_guid, description, &validation))
        return {._error = validation._message.empty() ? "VFX document could not be decoded" : validation._message};
    const VfxDescriptionResolver resolver = [&](const Guid &guid, VfxEffectDesc &child, String &error)
    {
        if (!context._resource_mgr || !context._storage)
        {
            error = "VFX child validation requires the owner Catalog and Storage";
            return false;
        }
        return ReadVfxAssetDescription(context._resource_mgr->Database(), *context._storage, guid, child, error);
    };
    if (!ValidateVfxChildGraph(context._record->_guid, description, resolver, &validation))
        return {._error = validation._error_code + ": " + validation._message};
    result._dependencies = CollectVfxAssetDependencies(description);
    auto object = MakeRef<VfxAsset>(document._header._asset_name);
    object->SetDescription(std::move(description));
    result._object = std::move(object);
    return result;
}

AssetSaveResult VfxAssetHandler::Save(const AssetSaveContext &context)
{
    const auto *object = dynamic_cast<const VfxAsset *>(context._snapshot.get());
    if (object == nullptr || !ValidateVfxEffect(object->GetDescription()))
    {
        return {._error = "VfxAssetHandler serialization failed"};
    }
    if (!context._record || !context._database || !context._storage)
        return {._error = "VFX save requires an owner Catalog, record and Storage"};
    const VfxDescriptionResolver resolver = [&](const Guid &guid, VfxEffectDesc &child, String &error)
    {
        return ReadVfxAssetDescription(*context._database, *context._storage, guid, child, error);
    };
    VfxCodecResult validation;
    if (!ValidateVfxChildGraph(context._record->_guid, object->GetDescription(), resolver, &validation))
        return {._error = validation._error_code + ": " + validation._message};
    VfxAssetDocument document;
    document._header = MakeAssetDocumentHeader(*context._record);
    document._header._dependencies = CollectVfxAssetDependencies(object->GetDescription());
    document._body = EncodeVfxEffect(object->GetDescription());
    return FinishAssetSave(context, document);
}

} // namespace Ailu
