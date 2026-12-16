#include "Animation/AnimationEvent.h"
#include "Animation/RootMotion.h"
#include "Animation/AnimationControllerAsset.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Animation/AnimationEvaluation.h"
#include "AnimationImportedClipSmoke.h"
#include "AssetHandlerFixture.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/AnimationDocuments.h"
#include "Assets/Documents/SpriteDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetHandlers.h"
#include "Assets/PrefabAsset.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "Assets/AssetRegistry.h"
#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Project/ProjectManager.h"
#include "Render/2D/Sprite.h"
#include "Render/GraphicsContext.h"
#include "Render/Texture.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/PrefabSystem.h"

#include <Windows.h>
#include <process.h>
#include <algorithm>
#include <cmath>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    namespace fs = std::filesystem;
    using Value = AutomationValue;
    using Body = AutomationObject;
    using Array = AutomationArray;
    u32 s_checks = 0u;

    void Require(bool condition, const String &message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
        std::cout << "PASS " << message << '\n';
    }

    String Read(const fs::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            throw std::runtime_error("Cannot read artifact: " + path.string());
        return String(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    void Write(const fs::path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file.good())
            throw std::runtime_error("Cannot write artifact: " + path.string());
    }

    Value Json(StringView text)
    {
        Value value;
        Require(AutomationJson::Read(text, value), "fixture JSON parses");
        return value;
    }

    std::map<fs::path, String> Snapshot(const fs::path &root)
    {
        std::map<fs::path, String> files;
        for (const auto &entry : fs::recursive_directory_iterator(root))
        {
            if (entry.is_regular_file())
                files.emplace(entry.path().lexically_relative(root), Read(entry.path()));
        }
        return files;
    }

    AutomationResult Invoke(EditorAutomationService &service, StringView method, Body arguments, const AutomationPermissionSet &policy)
    {
        AutomationRequest request;
        request._method = method;
        request._arguments = std::move(arguments);
        EditorAutomationContext context;
        context._request = &request._context;
        context._policy = &policy;
        context._registry = &service.Registry();
        return service.Registry().Invoke(method, context, request._arguments);
    }

    Body Inspect(EditorAutomationService &service, const String &uri)
    {
        const auto result = Invoke(service, "animation.inspect", {{"asset_path", Value(uri)}}, AutomationPermissionSet::ReadOnly());
        Require(result._success && result._data.IsObject(),
                "public animation.inspect resolves " + uri + " code=" + result._error._code + " message=" + result._error._message);
        return result._data.AsObject();
    }

    Body CreateArgs(const String &kind, const String &uri, Value animation)
    {
        return {{"kind", Value(kind)}, {"asset_path", Value(uri)}, {"animation", std::move(animation)}};
    }

    void Create(EditorAutomationService &service, const String &kind, const String &uri, Value animation)
    {
        const auto result = Invoke(service, "asset.create", CreateArgs(kind, uri, std::move(animation)), AutomationPermissionSet::All());
        Require(result._success && result._data.IsObject(), "public asset.create creates " + kind + " at " + uri);
    }

    Value Motion(const String &uri) { return Value(Body{{"kind", Value("clip")}, {"asset", Value(uri)}}); }

    Value ClipBody(const Vector<String> &sprites)
    {
        Array frames;
        for (const auto &sprite : sprites)
            frames.emplace_back(Value(sprite));
        return Value(Body{{"sprites", Value(std::move(frames))}, {"fps", Value(3.0f)},
                          {"events", Json(R"json([{"time":0.33333334,"name":"Hit","kind":"gameplay"}])json")}});
    }

    Value ControllerBody(const Vector<String> &clips)
    {
        Array states;
        for (size_t index = 0u; index < 4u; ++index)
        {
            const String name = index == 0u ? "Unused" : index == 1u ? "Idle" : index == 2u ? "Run" : "Attack";
            states.emplace_back(Value(Body{{"name", Value(name)}, {"motion", Motion(clips[index == 0u ? 0u : index - 1u])},
                                           {"loop", Value(index != 3u)}, {"speed", Value(1.0f)}}));
        }
        return Value(Body{{"parameters", Json(R"json([{"name":"Unused","type":"bool"},{"name":"Speed","type":"float"},
            {"name":"Attack","type":"trigger"}])json")}, {"states", Value(std::move(states))}, {"entry", Value("Idle")},
            {"transitions", Json(R"json([{"from":"Idle","to":"Run","duration":0.1,"conditions":[{"parameter":"Speed","op":"greater","value":0.1}]},
            {"from":"","to":"Attack","duration":0,"conditions":[{"parameter":"Attack","op":"triggered"}]},
            {"from":"Attack","to":"Idle","duration":0,"has_exit_time":true,"exit_time":1}])json")}});
    }

    Value BlendBody(const Vector<String> &clips, bool is_2d)
    {
        Array samples{Value(Body{{"clip", Value(clips[0])}, {"position", Json("[0,0]")}}),
                      Value(Body{{"clip", Value(clips[1])}, {"position", Json("[1,0]")}})};
        Body body{{"dimensions", Value(is_2d ? 2u : 1u)}, {"x_range", Json("[0,1]")}};
        if (is_2d)
        {
            samples.emplace_back(Value(Body{{"clip", Value(clips[2])}, {"position", Json("[0,1]")}}));
            body.emplace("y_range", Json("[0,1]"));
        }
        body.emplace("samples", Value(std::move(samples)));
        return Value(std::move(body));
    }

    Body PatchArgs(const Body &inspected, Array operations)
    {
        return {{"asset_guid", inspected.at("asset_guid")}, {"expected_revision", inspected.at("revision")},
                {"expected_snapshot_revision", inspected.at("snapshot_revision")}, {"operations", Value(std::move(operations))}};
    }

    void Save(EditorAutomationService &service, const String &uri)
    {
        const auto inspected = Inspect(service, uri);
        const auto result = Invoke(service, "asset.save", {{"asset_path", Value(uri)}, {"expected_revision", inspected.at("revision")}},
                                   AutomationPermissionSet::All());
        Require(result._success &&
            !AssetSystem::Get().Authoring().EditState(AssetSystem::Get().Database().Find(uri)->_guid).IsDirty(), "public asset.save persists and clears dirty state for " + uri);
    }

    void RejectCreate(EditorAutomationService &service, const fs::path &root, Body arguments, StringView label,
                      const AutomationPermissionSet &policy = AutomationPermissionSet::All())
    {
        const auto before = Snapshot(root / "project");
        const auto count = AssetSystem::Get().AssetNum();
        const String uri = arguments.at("asset_path").AsString();
        const auto result = Invoke(service, "asset.create", std::move(arguments), policy);
        Require(!result._success && !AssetSystem::Get().Database().Find(uri) && AssetSystem::Get().AssetNum() == count &&
                    Snapshot(root / "project") == before, String(label) + " rejects with no document, database or registered asset residue");
    }

    void WriteTextureSource(const fs::path &path)
    {
        // Valid one-pixel 24-bit BMP: persistent metadata/reference fixture, not GPU upload or visual evidence.
        String bytes;
        const auto word = [&bytes](u16 value)
        {
            bytes.push_back(static_cast<char>(value & 255u));
            bytes.push_back(static_cast<char>(value >> 8u));
        };
        const auto dword = [&word](u32 value)
        {
            word(static_cast<u16>(value & 65535u));
            word(static_cast<u16>(value >> 16u));
        };
        bytes += "BM";
        dword(58u);
        dword(0u);
        dword(54u);
        dword(40u);
        dword(1u);
        dword(1u);
        word(1u);
        word(24u);
        dword(0u);
        dword(4u);
        for (u32 index = 0u; index < 4u; ++index)
            dword(0u);
        bytes.append(4u, static_cast<char>(255u));
        Write(path, bytes);
    }

    Vector<String> CreateSprites(const fs::path &root)
    {
        auto &resources = AssetSystem::Get();
        WriteTextureSource(root / "project/Assets/Sprites/Sheet.bmp");
        Render::TextureDesc texture_description;
        texture_description._width = texture_description._height = 1u;
        texture_description._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        texture_description._mip_num = 1u;
        const auto texture = resources.Authoring().CreateAndSave("project://Sprites/Sheet.alasset",
            MakeRef<Render::Texture2D>(texture_description), false, "Sheet.bmp");
        Require(texture._success && !texture._guid.IsEmpty(), "CPU ResourceMgr persists real Texture asset metadata");
        Require(resources.Database().Find(texture._guid)->_source_reference == "Sheet.bmp",
                "existing Texture handler saves the valid fixture source path");
        Vector<String> sprites;
        for (u32 index = 0u; index < 3u; ++index)
        {
            auto sprite = MakeRef<Render::Sprite>("Frame" + std::to_string(index));
            sprite->SetTexture(texture._guid, resources.GetHandle<Render::Texture2D>(texture._guid).ResolveMutableSnapshot());
            const String uri = "project://Sprites/Frame" + std::to_string(index) + ".alasset";
            const auto result = resources.Authoring().CreateAndSave(uri, sprite);
            Require(result._success && !result._guid.IsEmpty(), "existing Sprite handler persists a real frame asset");
            sprites.emplace_back(result._guid.ToString());
            const auto handle = resources.GetHandle<Ailu::Object>(result._guid);
            const auto texture_dependency = [&](const AssetDependency &dependency)
            {
                return dependency._guid == texture._guid && dependency._type == EAssetDependencyType::kRuntime;
            };
            const auto catalog_dependencies = resources.Database().GetDependencies(result._guid);
            const auto published_dependencies = resources.GetAssetRegistry().GetDependencies(handle);
            Require(sprite->TextureGuid() == texture._guid && sprite->Texture() == resources.GetHandle<Render::Texture2D>(texture._guid).ResolveMutableSnapshot() &&
                        std::any_of(catalog_dependencies._dependencies.begin(), catalog_dependencies._dependencies.end(), texture_dependency) &&
                        std::any_of(published_dependencies.begin(), published_dependencies.end(), texture_dependency),
                    "Sprite publication retains the actual Texture identity and matching Catalog/Registry runtime dependency metadata");
            JsonArchive archive;
            Require(archive.LoadFromString(Read(AssetSystem::GetResSysPath(uri))), "published Sprite document independently parses");
            SpriteAssetDocument persisted;
            archive >> persisted;
            Require(persisted._texture == texture._guid &&
                        std::any_of(persisted._header._dependencies.begin(), persisted._header._dependencies.end(), texture_dependency),
                    "persisted Sprite GUID field and runtime dependency header agree on the real Texture identity");
        }
        return sprites;
    }

    void TestPreviewDependencyHeader(EditorAutomationService &service, const Vector<String> &sprites)
    {
        auto &resources = AssetSystem::Get();
        // An empty real SkeletonMesh supplies registered preview metadata only. This does not claim renderability, import validity or Cook acceptance.
        const auto preview = resources.Authoring().CreateAndSave("project://Animation/PreviewHeaderMetadata.alasset",
                                                        MakeRef<Render::SkeletonMesh>("PreviewHeaderMetadata"));
        Require(preview._success && !preview._guid.IsEmpty() && resources.Database().Find(preview._guid)->_type == Render::SkeletonMesh::StaticType(),
                "CPU handler persists real SkeletonMesh preview identity metadata for header classification only");
        const Guid preview_guid = preview._guid;
        const String uri = "project://Animation/PreviewDependency.alasset";
        Create(service, "animation_clip", uri, ClipBody(sprites));
        const auto asset = resources.Database().Find(uri);
        const auto clip_edit = asset ? resources.Authoring().BeginEdit(asset->_guid) : nullptr;
        const auto clip = clip_edit ? std::dynamic_pointer_cast<AnimationClip>(clip_edit->_working) : nullptr;
        Require(clip != nullptr && !preview_guid.IsEmpty(), "dedicated Sprite Clip and nonempty registered preview identity exist");
        const Guid clip_guid = asset->_guid;
        clip->PreviewMeshGuid(preview_guid);
        String error;
        Require(resources.Authoring().PublishEdit(*clip_edit, error), "publish the explicit authored Clip preview metadata edit");
        for (u32 save_index = 0u; save_index < 2u; ++save_index)
        {
            Save(service, uri);
            const Path path = AssetSystem::GetResSysPath(uri);
            AssetDocumentHeader header;
            Require(LoadAssetDocumentHeader(path.wstring(), header) && header._guid == clip_guid.ToString() &&
                        header._asset_type == AssetTypeName(AnimationClip::StaticType()), "independent saved Clip header retains its original GUID and type");
            JsonArchive archive;
            Require(archive.LoadFromString(Read(path)), "independent full Clip document parses after handler save");
            AnimationClipAssetDocument document;
            archive >> document;
            Require(document._header._guid == clip_guid.ToString() && document._preview_mesh_guid == preview_guid &&
                        document._sprite_frames.size() == sprites.size(), "saved document retains PreviewMesh GUID separately from Sprite frames");
            std::map<Guid, EAssetDependencyType> dependencies;
            for (const auto &dependency : header._dependencies)
                Require(dependencies.emplace(dependency._guid, dependency._type).second, "handler save does not duplicate Clip header dependency identities");
            Require(dependencies.size() == sprites.size() + 1u, "first and repeated saves retain exactly three Sprite dependencies and one preview dependency");
            for (size_t index = 0u; index < sprites.size(); ++index)
            {
                const Guid sprite_guid(sprites[index]);
                const auto dependency = dependencies.find(sprite_guid);
                Require(document._sprite_frames[index]._sprite == sprite_guid && dependency != dependencies.end() &&
                            dependency->second == EAssetDependencyType::kRuntime, "real Sprite frame reference remains a runtime dependency after every save");
            }
            const auto preview_dependency = dependencies.find(preview_guid);
            Require(preview_dependency != dependencies.end() && preview_dependency->second == EAssetDependencyType::kBuild,
                    "AnimationClip handler saves PreviewMesh as build-only dependency (S2-IR-003 regression)");
        }
    }
    Value BlendPriorityEvaluation(const BlendSpaceAsset &blend)
    {
        AnimationEvaluation evaluated;
        blend.AddSamples(Vector2f(0.0f, 0.0f), 0.25f, 1.0f, false, evaluated, true);
        Require(evaluated._sample_count == 4u, "real 2D evaluation selects exactly four equal-distance samples");
        Array result;
        for (u32 index = 0u; index < evaluated._sample_count; ++index)
        {
            const auto &sample = evaluated._samples[index];
            Require(std::abs(sample._weight - 0.25f) < 0.000001f, "exact integer-radius blend fixture has independent quarter-weight oracle");
            result.emplace_back(Value(Body{{"clip", Value(sample._clip.ToString())}, {"weight", Value(sample._weight)},
                                          {"time", Value(sample._time)}, {"loop", Value(sample._loop)},
                                          {"normalized", Value(sample._normalized_time)}}));
        }
        return Value(std::move(result));
    }

    void TestBlendSamplePriority(EditorAutomationService &service, const fs::path &root, const Vector<String> &clips)
    {
        auto &resources = AssetSystem::Get();
        const String uri = "project://Animation/BlendPriority.alasset";
        const String legacy_uri = "project://Animation/BlendPriorityLegacy.alasset";
        Array samples;
        const Vector<Vector2f> near_points = {{-13.0f, 0.0f}, {-12.0f, -5.0f}, {-12.0f, 5.0f}, {-5.0f, -12.0f}, {-5.0f, 12.0f}};
        const auto add = [&](Vector2f position, size_t clip_index)
        {
            samples.emplace_back(Value(Body{{"clip", Value(resources.Database().Find(clips[clip_index])->_guid.ToString())},
                                            {"position", Value(Array{Value(position.x), Value(position.y)})}}));
        };
        for (size_t index = 0u; index < near_points.size(); ++index)
            add(near_points[index], index == 0u ? 0u : (index % 2u == 0u ? 2u : 1u));
        for (size_t index = 0u; index < 40u; ++index)
            add(Vector2f(10.0f, 100.0f + static_cast<f32>(index)), (index + 5u) % 3u);
        const Body body{{"dimensions", Value(2u)}, {"x_range", Value(Array{Value(-13.0f), Value(11.0f)})},
                        {"y_range", Value(Array{Value(-140.0f), Value(140.0f)})}, {"samples", Value(samples)}};
        Create(service, "blend_space", uri, Value(body));
        auto inspected = Inspect(service, uri);
        Require(inspected.at("animation").AsObject().at("samples") == Value(samples), "public Blend creation preserves equal-X input order");
        const Value original_evaluation = BlendPriorityEvaluation(*resources.GetHandle<BlendSpaceAsset>(uri).ResolveMutableSnapshot());
        const auto &chosen = original_evaluation.AsArray();
        Require(chosen[0].AsObject().at("clip").AsString() == resources.Database().Find(clips[0])->_guid.ToString() &&
                    chosen[1].AsObject().at("clip").AsString() == resources.Database().Find(clips[1])->_guid.ToString() &&
                    chosen[2].AsObject().at("clip").AsString() == resources.Database().Find(clips[2])->_guid.ToString() &&
                    chosen[3].AsObject().at("clip").AsString() == resources.Database().Find(clips[1])->_guid.ToString(),
                "five exact radius13 points independently pin the fourth winning Clip before patch");
        samples.back().Object()["clip"] = Value(resources.Database().Find(clips[0])->_guid.ToString());
        const auto patched = Invoke(service, "animation.patch", PatchArgs(inspected,
            {Value(Body{{"op", Value("replace_sample")}, {"position", Value(Array{Value(10.0f), Value(139.0f)})},
                        {"sample", samples.back()}})}), AutomationPermissionSet::All());
        Require(patched._success, "public Blend patch changes only a farther sample outside the selected four");
        inspected = Inspect(service, uri);
        Require(inspected.at("animation").AsObject().at("samples") == Value(samples) &&
                    BlendPriorityEvaluation(*resources.GetHandle<BlendSpaceAsset>(uri).ResolveMutableSnapshot()) == original_evaluation,
                "far-sample patch retains every other equal-X priority and real selected weights");
        Save(service, uri);
        const Value animation = inspected.at("animation");
        Require(resources.ReloadAsset(resources.Database().Find(uri)->_guid) && Inspect(service, uri).at("animation") == animation &&
                    BlendPriorityEvaluation(*resources.GetHandle<BlendSpaceAsset>(uri).ResolveMutableSnapshot()) == original_evaluation,
                "normal handler reload preserves ordered Blend samples and real evaluation");

        const auto source = resources.GetHandle<BlendSpaceAsset>(uri).ResolveMutableSnapshot();
        auto legacy = MakeRef<BlendSpaceAsset>("BlendPriorityLegacy");
        legacy->Is2D(true);
        legacy->XRange(source->XRange());
        legacy->YRange(source->YRange());
        legacy->Samples() = source->Samples();
        const auto saved = resources.Authoring().CreateAndSave(legacy_uri, legacy);
        Require(saved._success, "legacy Blend fixture starts with a real saved handler document");
        const Path path = AssetSystem::GetResSysPath(legacy_uri);
        BlendSpaceAssetDocument document;
        JsonArchive reader;
        Require(reader.LoadFromString(Read(path)), "legacy Blend document independently parses before input interleave");
        reader >> document;
        const auto ordered = document._samples;
        document._samples.clear();
        document._samples.insert(document._samples.end(), ordered.begin() + 5, ordered.begin() + 25);
        document._samples.insert(document._samples.end(), ordered.begin(), ordered.begin() + 5);
        document._samples.insert(document._samples.end(), ordered.begin() + 25, ordered.end());
        JsonArchive writer;
        writer << document; // Normal serializer emits an existing-format interleaved-X legacy fixture; equal-X relative order is unchanged.
        const String legacy_bytes = writer.SaveToString();
        Write(path, legacy_bytes);
        Require(resources.ReloadAsset(saved._guid) && Read(path) == legacy_bytes && Inspect(service, legacy_uri).at("animation") == animation &&
                    BlendPriorityEvaluation(*resources.GetHandle<BlendSpaceAsset>(saved._guid).ResolveMutableSnapshot()) == original_evaluation,
                "legacy handler stable-sorts X without rewriting source or changing any equal-X sample/weight priority");
        Write(root / "blend-priority.expected.json", AutomationJson::Write(Value(Body{{"animation", animation}, {"evaluation", original_evaluation}})));
    }

    void TestBlendPriorityReopened(EditorAutomationService &service, const fs::path &root)
    {
        const auto expected = Json(Read(root / "blend-priority.expected.json")).AsObject();
        for (const String uri : {String("project://Animation/BlendPriority.alasset"), String("project://Animation/BlendPriorityLegacy.alasset")})
        {
            Require(Inspect(service, uri).at("animation") == expected.at("animation") &&
                        BlendPriorityEvaluation(*AssetSystem::Get().GetHandle<BlendSpaceAsset>(uri).ResolveMutableSnapshot()) == expected.at("evaluation"),
                    "independent child handler preserves complete equal-X sample order and real four-nearest evaluation: " + uri);
        }
    }

    Vector<u8> SpriteClipBytes(const AnimationClip &clip)
    {
        AnimationClipArtifact artifact;
        Require(BuildAnimationClipArtifact(clip, artifact), "Sprite preservation builds the official Clip artifact");
        AssetArtifactKey key;
        key._importer_version = kAnimationClipImporterVersion;
        key._artifact_version = kAnimationClipArtifactVersion;
        Vector<u8> bytes;
        Require(SerializeAnimationClipArtifact(artifact, key, bytes), "Sprite preservation serializes the existing artifact format");
        return bytes;
    }

    void TestSpritePatchPreservation(EditorAutomationService &service, const fs::path &root, const Vector<String> &sprites)
    {
        auto &resources = AssetSystem::Get();
        const String uri = "project://Animation/SpritePreservation.alasset";
        Create(service, "animation_clip", uri, ClipBody(sprites));
        const auto asset = resources.Database().Find(uri);
        const Guid guid = asset->_guid;
        const auto source_edit = resources.Authoring().BeginEdit(asset->_guid);
        auto source = source_edit ? std::dynamic_pointer_cast<AnimationClip>(source_edit->_working) : nullptr;
        const auto preview = resources.Database().Find("project://Animation/PreviewHeaderMetadata.alasset");
        Require(source != nullptr && bool(preview), "Sprite preservation fixture uses existing Clip and registered preview identity");
        source->Name("PreservedSprite");
        source->PreviewMeshGuid(preview->_guid);
        source->Duration(1.75f);
        source->FrameRate(8.0f);
        source->FrameDuration(0.125f);
        source->StartTime(0.25f);
        source->EndTime(2.0f);
        source->IsLooping(false);
        source->SpriteTrack().Frames()[1]._time = 0.3f;
        source->SpriteTrack().Frames()[2]._time = 1.1f;
        RootMotionSettings root_motion;
        root_motion._enabled = true;
        root_motion._root_bone_name = "PreservedRoot";
        root_motion._translation_mode = ERootMotionTranslationMode::kXYZ;
        root_motion._rotation_mode = ERootMotionRotationMode::kFull;
        source->SetRootMotionSettings(root_motion);
        String error;
        Require(resources.Authoring().PublishEdit(*source_edit, error), "publish the independent Sprite preservation working copy");
        Save(service, uri);
        source = resources.GetHandle<AnimationClip>(asset->_guid).ResolveMutableSnapshot();
        Require(source != nullptr, "saved Sprite preservation fixture retains its current Clip owner");
        auto expected = MakeRef<AnimationClip>();
        expected->CopyFrom(*source);
        expected->Events().clear();
        for (const AnimationEvent &event : {AnimationEvent{0.25f, 31u, EAnimationEventKind::kGameplay},
                                           AnimationEvent{0.125f, 32u, EAnimationEventKind::kCosmetic},
                                           AnimationEvent{0.125f, 33u, EAnimationEventKind::kGameplay}})
            expected->AddEvent(event);
        const auto assert_preserved = [&](const AnimationClip &wanted, const String &target_uri, const String &phase)
        {
            const auto actual = resources.GetHandle<AnimationClip>(target_uri).ResolveMutableSnapshot();
            Require(actual != nullptr && SpriteClipBytes(*actual) == SpriteClipBytes(wanted),
                    phase + " changes only its target; all official Clip metadata, frames and events match independently expected content");
            Require(actual->GetStartTime() == wanted.GetStartTime() && actual->GetEndTime() == wanted.GetEndTime(),
                    phase + " preserves native start/end values unless FPS explicitly retimes them");
        };
        Array events{Value(Body{{"time", Value(0.25f)}, {"event_id", Value(31u)}, {"kind", Value("gameplay")}}),
                     Value(Body{{"time", Value(0.125f)}, {"event_id", Value(32u)}, {"kind", Value("cosmetic")}}),
                     Value(Body{{"time", Value(0.125f)}, {"event_id", Value(33u)}, {"kind", Value("gameplay")}})};
        const auto event_patch = Invoke(service, "animation.patch", PatchArgs(Inspect(service, uri),
            {Value(Body{{"op", Value("set_events")}, {"events", Value(std::move(events))}})}), AutomationPermissionSet::All());
        Require(event_patch._success && asset->_guid == guid, "event-only Sprite patch succeeds without changing persistent identity");
        assert_preserved(*expected, uri, "event-only Sprite patch");
        const auto &ordered = resources.GetHandle<AnimationClip>(asset->_guid).ResolveMutableSnapshot()->Events();
        Require(ordered.size() == 3u && ordered[0]._event_id == 32u && ordered[1]._event_id == 33u && ordered[2]._event_id == 31u &&
                    ordered[0]._kind == EAnimationEventKind::kCosmetic && ordered[1]._kind == EAnimationEventKind::kGameplay,
                "Sprite event patch uses ascending times and stable equal-time identities/kinds");
        Save(service, uri);
        expected->SpriteTrack().Frames()[1]._sprite = Guid(sprites[2]);
        const auto frame_patch = Invoke(service, "animation.patch", PatchArgs(Inspect(service, uri),
            {Value(Body{{"op", Value("replace_frame")}, {"frame", Value(1u)}, {"sprite", Value(sprites[2])}})}), AutomationPermissionSet::All());
        Require(frame_patch._success && asset->_guid == guid, "replace_frame Sprite patch retains asset identity");
        assert_preserved(*expected, uri, "replace_frame Sprite patch");
        Save(service, uri);
        AnimationClipAssetDocument document;
        JsonArchive archive;
        Require(archive.LoadFromString(Read(AssetSystem::GetResSysPath(uri))), "nonuniform Sprite saved document independently parses");
        archive >> document;
        Require(document._preview_mesh_guid == preview->_guid && document._duration == 1.75f && !document._is_looping &&
                    document._sprite_frames.size() == 3u && document._sprite_frames[1]._time == 0.3f && document._sprite_frames[2]._time == 1.1f &&
                    document._root_motion._enabled && document._root_motion._root_bone_name == root_motion._root_bone_name,
                "saved Sprite document preserves nonuniform frame times, original duration, preview and RootMotion after local patches");
        const auto baseline = SpriteClipBytes(*expected);
        std::ofstream output(root / "sprite-preservation.expected.bin", std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char *>(baseline.data()), static_cast<std::streamsize>(baseline.size()));
        Require(output.good(), "nonuniform Sprite official artifact baseline is written only under manifest.tests");
        output.close();

        auto retimed = MakeRef<AnimationClip>();
        retimed->CopyFrom(*expected);
        retimed->Name("SpriteRetime");
        const String retime_uri = "project://Animation/SpriteRetime.alasset";
        const auto created = resources.Authoring().CreateAndSave(retime_uri, retimed);
        Require(created._success, "retime regression uses a separate real Clip so nonuniform source remains available to cold child");
        auto retime_expected = MakeRef<AnimationClip>();
        retime_expected->CopyFrom(*retimed);
        retime_expected->FrameRate(6.0f);
        retime_expected->FrameDuration(1.0f / 6.0f);
        retime_expected->Duration(0.5f);
        retime_expected->StartTime(0.0f);
        retime_expected->EndTime(0.5f);
        for (size_t index = 0u; index < retime_expected->SpriteTrack().Frames().size(); ++index)
            retime_expected->SpriteTrack().Frames()[index]._time = static_cast<f32>(index) / 6.0f;
        const auto fps_patch = Invoke(service, "animation.patch", PatchArgs(Inspect(service, retime_uri),
            {Value(Body{{"op", Value("set_fps")}, {"fps", Value(6.0f)}})}), AutomationPermissionSet::All());
        Require(fps_patch._success, "set_fps explicitly retimes only the separate Sprite candidate");
        assert_preserved(*retime_expected, retime_uri, "explicit FPS retime");
        Save(service, retime_uri);
        Require(resources.ReloadAsset(created._guid), "existing handler reloads explicit Sprite retime");
        assert_preserved(*retime_expected, retime_uri, "saved/reloaded FPS retime");
    }

    void TestSpritePreservationReopened(EditorAutomationService &service, const fs::path &root)
    {
        const String uri = "project://Animation/SpritePreservation.alasset";
        const auto metadata = AssetSystem::Get().Database().Find(uri);
        Require(metadata && !AssetSystem::Get().GetHandle<Object>(uri).ResolveMutableSnapshot(), "nonuniform Sprite starts as unloaded metadata in the independent child");
        const auto inspected = Inspect(service, uri);
        Require(bool(AssetSystem::Get().GetHandle<Object>(uri).ResolveMutableSnapshot()) && inspected.at("track_kind").AsString() == "sprite" && inspected.at("valid").AsBool(),
                "public inspect independently cold-loads patched nonuniform Sprite");
        const String bytes = Read(root / "sprite-preservation.expected.bin");
        const Vector<u8> expected(bytes.begin(), bytes.end());
        Require(SpriteClipBytes(*AssetSystem::Get().GetHandle<AnimationClip>(metadata->_guid).ResolveMutableSnapshot()) == expected,
                "cold Sprite handler retains nonuniform times, preview, RootMotion, duration, event order and kinds byte-for-byte");
    }

    void TestCreation(EditorAutomationService &service, const fs::path &root, const Vector<String> &sprites, const Vector<String> &clips)
    {
        RejectCreate(service, root, CreateArgs("animation_clip", "project://Animation/ReadOnly.alasset", ClipBody(sprites)), "read-only creation",
                     AutomationPermissionSet::ReadOnly());
        auto unknown = CreateArgs("animation_clip", "project://Animation/Unknown.alasset", ClipBody(sprites));
        unknown.emplace("source_path", Value("project://Ignored.lua"));
        RejectCreate(service, root, std::move(unknown), "unknown top-level field");
        auto body = ClipBody(sprites);
        body.Object().emplace("unknown", Value(true));
        RejectCreate(service, root, CreateArgs("animation_clip", "project://Animation/UnknownBody.alasset", std::move(body)), "unknown animation field");
        body = ClipBody(sprites);
        body.Object()["fps"] = Value(std::numeric_limits<f64>::quiet_NaN());
        RejectCreate(service, root, CreateArgs("animation_clip", "project://Animation/NaN.alasset", std::move(body)), "nonfinite FPS");
        body = ClipBody(sprites);
        body.Object()["fps"] = Value("3");
        RejectCreate(service, root, CreateArgs("animation_clip", "project://Animation/WrongNumber.alasset", std::move(body)), "wrong FPS type");
        body = ClipBody(sprites);
        body.Object().at("sprites").Array()[0] = Value(clips[0]);
        RejectCreate(service, root, CreateArgs("animation_clip", "project://Animation/WrongRef.alasset", std::move(body)), "wrong Sprite asset type");
        body = ControllerBody(clips);
        body.Object().at("states").Array()[1].Object()["name"] = Value("Run");
        RejectCreate(service, root, CreateArgs("animation_controller", "project://Animation/Duplicate.alasset", std::move(body)), "duplicate state identity");
        body = ControllerBody(clips);
        body.Object().at("transitions").Array()[0].Object().at("conditions").Array()[0].Object()["value"] = Value(true);
        RejectCreate(service, root, CreateArgs("animation_controller", "project://Animation/ConditionType.alasset", std::move(body)),
                     "typed condition mismatch");
        body = BlendBody(clips, true);
        body.Object().at("samples").Array()[1].Object()["position"] = Json("[0,0]");
        RejectCreate(service, root, CreateArgs("blend_space", "project://Animation/DuplicateSample.alasset", std::move(body)), "duplicate blend point");
        for (const auto &uri : clips)
        {
            const auto inspected = Inspect(service, uri);
            Require(inspected.at("track_kind").AsString() == "sprite" && inspected.at("animation").AsObject().at("sprites").AsArray().size() == 3u &&
                        inspected.at("events").AsArray()[0].AsObject().at("event_id").AsUInt() == AnimationEventNameHash("Hit"),
                    "created Clip exposes three frames and a stable hashed event identity");
        }
        const auto generic = Invoke(service, "asset.inspect", {{"asset_path", Value(clips[0])}}, AutomationPermissionSet::ReadOnly());
        Require(generic._success, "existing generic asset.inspect remains usable for the new animation asset");
    }

    void TestControllerPatch(EditorAutomationService &service, const String &uri, const Vector<String> &clips)
    {
        const auto all = AutomationPermissionSet::All();
        const auto initial = Inspect(service, uri);
        auto operations = Json(R"json([{"op":"rename_state","name":"Idle","replacement":"Stand"},
            {"op":"rename_parameter","name":"Speed","replacement":"Velocity"}, {"op":"remove_state","name":"Unused"},
            {"op":"remove_parameter","name":"Unused"}, {"op":"replace_motion","state":"Run","motion":{"kind":"clip","asset":"PLACEHOLDER"}},
            {"op":"update_transition","from":"Stand","to":"Run","transition":{"from":"Stand","to":"Run","duration":0.2,
            "conditions":[{"parameter":"Velocity","op":"greater","value":0.3}]}}])json").AsArray();
        operations[4].Object().at("motion").Object()["asset"] = Value(clips[2]);
        const auto arguments = PatchArgs(initial, operations);
        const String operations_before = AutomationJson::Write(Value(operations));
        const auto readonly = Invoke(service, "animation.patch", arguments, AutomationPermissionSet::ReadOnly());
        Require(!readonly._success && readonly._error._code == AutomationErrors::kPermissionDenied, "read-only caller cannot patch animation");
        const auto safe_only = Invoke(service, "animation.patch", arguments, AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
        Require(!safe_only._success && safe_only._error._code == AutomationErrors::kPermissionDenied,
                "safe-write grant cannot perform destructive asset patch");
        const auto patched = Invoke(service, "animation.patch", arguments, all);
        Require(patched._success && AutomationJson::Write(Value(operations)) == operations_before, "patch succeeds without mutating caller operations");
        const auto after = Inspect(service, uri);
        const auto &animation = after.at("animation").AsObject();
        Require(animation.at("entry").AsString() == "Stand" && animation.at("states").AsArray().size() == 3u &&
                    animation.at("states").AsArray()[1].AsObject().at("motion").AsObject().at("asset").AsString() ==
                        AssetSystem::Get().Database().Find(clips[2])->_guid.ToString(), "rename/remove/replace_motion changes intended named content");
        const auto &conditions = animation.at("transitions").AsArray()[0].AsObject().at("conditions").AsArray();
        Require(conditions[0].AsObject().at("parameter").AsString() == "Velocity" &&
                    std::abs(conditions[0].AsObject().at("value").AsFloat() - 0.3) < 0.0001, "update_transition preserves typed renamed condition");
        const auto controller = AssetSystem::Get().GetHandle<AnimationControllerAsset>(uri).ResolveMutableSnapshot();
        Require(controller && controller->EntryState() == 0u && controller->Transitions()[0]._from_state == 0u &&
                    controller->Transitions()[0]._to_state == 1u && controller->Transitions()[0]._conditions[0]._parameter_index == 0u &&
                    controller->Transitions()[1]._conditions[0]._parameter_index == 1u, "production candidate remaps indices after named removals");
        const String wire = AutomationJson::Write(after.at("animation"));
        Require(wire.find("_from_state") == String::npos && wire.find("_parameter_index") == String::npos && wire.find("_entry_state") == String::npos,
                "public inspect exposes names without private u16 storage indices");
        const auto dirty = Invoke(service, "animation.patch", PatchArgs(after,
            {Value(Body{{"op", Value("set_state")}, {"name", Value("Stand")}, {"speed", Value(2.0f)}})}), all);
        Require(!dirty._success && dirty._error._code == "asset_conflict", "patch refuses dirty asset even with current revisions");
        const auto denied_save = Invoke(service, "asset.save", {{"asset_path", Value(uri)}, {"expected_revision", after.at("revision")}},
                                        AutomationPermissionSet::ReadOnly());
        Require(!denied_save._success && denied_save._error._code == AutomationErrors::kPermissionDenied, "read-only asset.save rejects");
        Save(service, uri);
        auto stale_edit = PatchArgs(after, {Value(Body{{"op", Value("set_entry")}, {"name", Value("Stand")}})});
        stale_edit["expected_revision"] = initial.at("revision");
        const auto edit_conflict = Invoke(service, "animation.patch", stale_edit, all);
        Require(!edit_conflict._success && edit_conflict._error._code == "asset_revision_conflict", "actual stale edit revision refuses patch");
        auto stale_snapshot = PatchArgs(after, {Value(Body{{"op", Value("set_entry")}, {"name", Value("Stand")}})});
        stale_snapshot["expected_snapshot_revision"] = initial.at("snapshot_revision");
        const auto published_conflict = Invoke(service, "animation.patch", stale_snapshot, all);
        Require(!published_conflict._success && published_conflict._error._code == "asset_revision_conflict", "actual stale published revision refuses patch");
        const auto invalid_save = Invoke(service, "asset.save", {{"asset_path", Value(uri)}, {"expected_revision", initial.at("revision")}}, all);
        Require(!invalid_save._success && invalid_save._error._code == "asset_revision_conflict", "asset.save refuses stale edit revision");
        const auto current = Inspect(service, uri);
        const auto original_object = AssetSystem::Get().GetHandle<Object>(uri).ResolveMutableSnapshot();
        const auto original_revision = AssetSystem::Get().Authoring().EditState(AssetSystem::Get().Database().Find(uri)->_guid)._revision;
        const String original_file = Read(AssetSystem::GetResSysPath(uri));
        const auto failed_batch = Invoke(service, "animation.patch", PatchArgs(current,
            Json(R"json([{"op":"rename_state","name":"Stand","replacement":"Discarded"},{"op":"remove_state","name":"Run"}])json").AsArray()), all);
        Require(!failed_batch._success && AssetSystem::Get().GetHandle<Object>(uri).ResolveMutableSnapshot() == original_object &&
                    AssetSystem::Get().Authoring().EditState(AssetSystem::Get().Database().Find(uri)->_guid)._revision == original_revision &&
                    Read(AssetSystem::GetResSysPath(uri)) == original_file,
                "late invalid operation discards full candidate without publishing/saving partial rename");
        Require(AssetSystem::Get().ReloadAsset(AssetSystem::Get().Database().Find(uri)->_guid), "existing Controller handler reloads saved patch");
        Require(Inspect(service, uri).at("animation") == current.at("animation"), "saved/reloaded Controller has identical named structure");
    }

    void TestClipBlendPatch(EditorAutomationService &service, const String &clip_uri, const String &blend_uri,
                           const Vector<String> &sprites, const Vector<String> &clips)
    {
        auto operations = Json(R"json([{"op":"replace_frame","frame":1,"sprite":"PLACEHOLDER"},{"op":"set_fps","fps":6},
            {"op":"set_events","events":[{"time":0.25,"name":"Footstep","kind":"cosmetic"}]}])json").AsArray();
        operations[0].Object()["sprite"] = Value(sprites[2]);
        const auto patched = Invoke(service, "animation.patch", PatchArgs(Inspect(service, clip_uri), operations), AutomationPermissionSet::All());
        Require(patched._success, "Sprite patch replaces one frame, FPS and events in one candidate");
        Save(service, clip_uri);
        const auto inspected = Inspect(service, clip_uri);
        Require(std::abs(inspected.at("duration_seconds").AsFloat() - 0.5) < 0.0001 &&
                    inspected.at("animation").AsObject().at("sprites").AsArray()[1].AsString() == sprites[2], "Sprite patch preserves duration/frame data");
        const auto sample = Value(Body{{"clip", Value(clips[2])}, {"position", Json("[0,0]")}});
        const auto blend_patch = Invoke(service, "animation.patch", PatchArgs(Inspect(service, blend_uri),
            {Value(Body{{"op", Value("replace_sample")}, {"position", Json("[0,0]")}, {"sample", sample}}),
             Value(Body{{"op", Value("remove_sample")}, {"position", Json("[1,0]")}})}), AutomationPermissionSet::All());
        Require(blend_patch._success, "BlendSpace point patch replaces and removes intended samples");
        Save(service, blend_uri);
        const auto blend = Inspect(service, blend_uri);
        const auto &samples = blend.at("animation").AsObject().at("samples").AsArray();
        Require(samples.size() == 1u && samples[0].AsObject().at("clip").AsString() == AssetSystem::Get().Database().Find(clips[2])->_guid.ToString(),
                "BlendSpace patch keeps actual Clip reference on remaining sample");
    }

    void TestAnimator(const String &controller_uri, const String &clip_uri)
    {
        const String type(ECS::AnimatorComponent::StaticTypeName());
        Require(ComponentDescriptorRegistry::Get().Find(type) != nullptr, "domain registration installs real Animator descriptor");
        ECS::AnimatorComponent animator;
        Require(WriteComponentField(&animator, type, "_controller", Value(controller_uri)) &&
                    WriteComponentField(&animator, type, "_clip", Value(clip_uri)), "Animator writers resolve both public URI bindings");
        Require(ReadComponentField(&animator, type, "_controller").AsString() == AssetSystem::Get().Database().Find(controller_uri)->_guid.ToString() &&
                    ReadComponentField(&animator, type, "_clip").AsString() == AssetSystem::Get().Database().Find(clip_uri)->_guid.ToString(),
                "Animator readers return persistent binding GUIDs");
        const Guid previous = animator._controller;
        Require(!WriteComponentField(&animator, type, "_controller", Value(clip_uri)) && animator._controller == previous,
                "Animator rejects wrong asset type without mutating binding");
        Require(!WriteComponentField(&animator, type, "_speed", Value(std::numeric_limits<f64>::infinity())) &&
                    WriteComponentField(&animator, type, "_speed", Value(0.5f)) && std::abs(animator._speed - 0.5f) < 0.0001f,
                "Animator speed writer rejects nonfinite input and accepts finite speed");
        Require(WriteComponentField(&animator, type, "_play_on_awake", Value(false)) && !animator._play_on_awake,
                "Animator bool writer updates native component");
    }

    String TestAnimatorEntityPersistence(EditorAutomationService &service, const fs::path &root,
                                       const String &clip_uri, const String &blend1_uri, const String &blend2_uri)
    {
        using namespace SceneManagement;
        // Owner-thread CPU authoring only. Keep every Scene alive through command cleanup and its explicit Shutdown.
        struct SceneOwners
        {
            Vector<Ref<Scene>> _scenes;
            ~SceneOwners()
            {
                EditorCommandManager::Get().Clear();
                SceneMgr::Get().CloseTemporaryScene();
                SceneShutdownContext context;
                for (const auto &scene : _scenes)
                    scene->Shutdown(context);
            }
        } owners;
        auto &resources = AssetSystem::Get();
        const String scene_uri = "project://Animation/Binding.almap";
        const String prefab_uri = "project://Animation/Binding.alprefab";
        Require(!resources.Database().Find(scene_uri) && !resources.Database().Find(prefab_uri),
                "Animator persistence fixtures have fresh private asset paths");
        auto initial_document = MakeRef<SceneAssetDocument>();
        initial_document->Name("AnimatorBinding");
        const auto created = resources.Authoring().CreateAndSave(scene_uri, initial_document);
        Require(created._success && !created._guid.IsEmpty(), "real handler creates CPU Animator Scene document");
        const auto scene = SceneMgr::Get().OpenScene(scene_uri);
        Require(scene && scene->AssetGuid() == created._guid, "manager opens an independent editing instance from its Scene document");
        owners._scenes.push_back(scene);
        const ECS::Entity entity = scene->AddObject("AnimatorBinding");
        scene->GetRegister().AddComponent<ECS::AnimatorComponent>(entity);
        const Guid entity_guid = scene->GetEntityGuid(entity);
        const String controller_uri = "project://Animation/BindingController.alasset";
        Array states{Value(Body{{"name", Value("Direct")}, {"motion", Motion(clip_uri)}})};
        for (const auto &[name, uri] : Body{{"Blend1D", Value(blend1_uri)}, {"Blend2D", Value(blend2_uri)}})
        {
            Body motion{{"kind", Value("blend_space")}, {"asset", uri}, {"parameter", Value("BlendX")}};
            if (name == "Blend2D")
                motion.emplace("parameter_y", Value("BlendY"));
            states.emplace_back(Value(Body{{"name", Value(name)}, {"motion", Value(std::move(motion))}}));
        }
        Create(service, "animation_controller", controller_uri,
               Value(Body{{"parameters", Json(R"json([{"name":"BlendX","type":"float"},{"name":"BlendY","type":"float"}])json")},
                          {"states", Value(std::move(states))}, {"entry", Value("Direct")}, {"transitions", Value(Array{})}}));
        const Guid controller_guid = resources.Database().Find(controller_uri)->_guid;
        const Guid clip_guid = resources.Database().Find(clip_uri)->_guid;
        const Value target(Body{{"kind", Value("component")}, {"scene_guid", Value(scene->AssetGuid().ToString())},
                                {"entity_guid", Value(entity_guid.ToString())},
                                {"component_type", Value(String(ECS::AnimatorComponent::StaticTypeName()))}});
        const auto set_property = [&](const String &path, Value value, u64 revision)
        {
            return Invoke(service, "scene.set_property", {{"target", target}, {"property_path", Value(path)},
                          {"value", std::move(value)}, {"expected_scene_revision", Value(revision)}}, AutomationPermissionSet::All());
        };
        for (const auto &[path, value] : Body{{"_controller", Value(controller_uri)}, {"_clip", Value(clip_uri)},
                                             {"_speed", Value(0.625f)}, {"_play_on_awake", Value(false)}})
        {
            const u64 previous_revision = scene->EditRevision();
            const auto result = set_property(path, value, previous_revision);
            Require(result._success && scene->EditRevision() > previous_revision,
                    "public scene.set_property updates real Animator " + path + " code=" + result._error._code + " message=" + result._error._message);
        }
        const auto assert_component = [&](const Scene &actual_scene, ECS::Entity actual_entity, StringView phase)
        {
            const auto *actual = actual_scene.GetRegister().GetComponent<ECS::AnimatorComponent>(actual_entity);
            Require(actual != nullptr && actual->_controller == controller_guid && actual->_clip == clip_guid &&
                        std::abs(actual->_speed - 0.625f) < 0.0001f && !actual->_play_on_awake &&
                        actual->_root_motion_mode == ERootMotionMode::kDisabled,
                    String(phase) + " preserves real Animator configuration and persistent GUID bindings");
            Require(actual->_instance == kInvalidAnimationInstanceHandle && !actual->_started,
                    String(phase) + " has no copied or deserialized runtime instance");
        };
        assert_component(*scene, entity, "public entity write");
        const auto snapshot = [&]()
        {
            const auto *actual = scene->GetRegister().GetComponent<ECS::AnimatorComponent>(entity);
            return Value(Body{{"controller", Value(actual->_controller.ToString())}, {"clip", Value(actual->_clip.ToString())},
                              {"speed", Value(actual->_speed)}, {"awake", Value(actual->_play_on_awake)},
                              {"scene_revision", Value(scene->EditRevision())},
                    {"asset_revision", Value(resources.Authoring().EditState(created._guid)._revision)}});
        };
        const Value before_rejection = snapshot();
        const auto wrong_type = set_property("_controller", Value(clip_uri), scene->EditRevision());
        Require(!wrong_type._success && snapshot() == before_rejection,
                "public Animator wrong asset type rejects without component or Scene/asset revision mutation");
        const auto stale = set_property("_speed", Value(9.0f), scene->EditRevision() - 1u);
        Require(!stale._success && stale._error._code == AutomationErrors::kSceneRevisionConflict && snapshot() == before_rejection,
                "public Animator stale Scene revision rejects atomically");
        const auto saved = Invoke(service, "asset.save", {{"asset_path", Value(scene_uri)},
                                  {"expected_revision", Value(resources.Authoring().EditState(created._guid)._revision)}}, AutomationPermissionSet::All());
        Require(saved._success && !resources.Authoring().EditState(created._guid).IsDirty(),
                "public asset.save persists bound Animator Scene code=" + saved._error._code + " message=" + saved._error._message +
                    " details=" + AutomationJson::Write(Value(saved._error._details)));
        SceneAssetDocument scene_document;
        JsonArchive scene_archive;
        Require(scene_archive.LoadFromString(Read(AssetSystem::GetResSysPath(scene_uri))), "saved Animator Scene JSON independently parses");
        scene_document.Deserialize(scene_archive);
        bool found_entity = false;
        for (const auto &document_entity : scene_document._entities)
        {
            if (document_entity._has_animator_component)
            {
                const auto &animator = document_entity._animator_component;
                Require(document_entity._entity_guid == entity_guid, "saved Animator retains real persistent entity identity");
                Require(animator._controller_guid == controller_guid.ToString() && animator._clip_guid == clip_guid.ToString() &&
                            std::abs(animator._speed - 0.625f) < 0.0001f && !animator._play_on_awake,
                        "saved Scene document stores actual Animator GUIDs and authored fields");
                found_entity = true;
            }
        }
        Require(found_entity, "saved Scene contains a real serialized Animator component");
        AssetLoadContext load_context;
        const auto scene_record = resources.Database().Find(created._guid);
        load_context._resource_mgr = &resources;
        load_context._storage = &resources.Storage();
        load_context._record = &*scene_record;
        load_context._system_path = AssetSystem::GetResSysPath(scene_uri);
        SceneAssetHandler scene_handler;
        auto reopened_asset = Test::LoadFixtureCandidate(scene_handler, load_context);
        const auto reopened_document = std::dynamic_pointer_cast<SceneAssetDocument>(reopened_asset._object);
        Require(reopened_asset && reopened_document, "real Scene handler reloads the CPU document independently: " + reopened_asset._error);
        const auto reopened_scene = SceneMgr::InstantiateDocument(*reopened_document, false);
        Require(reopened_scene != nullptr, "explicit shared restoration creates the independent runtime Scene");
        owners._scenes.push_back(reopened_scene);
        Require(reopened_scene.get() != scene.get() && reopened_scene->AssetGuid() == scene->AssetGuid(),
                "reopened Scene is a different owner with the saved asset identity");
        assert_component(*reopened_scene, reopened_scene->FindEntity(entity_guid), "Scene handler reload");

        // Exercise clone reset of the started bit; the instance handle remains invalid throughout this CPU authoring fixture.
        auto *source = scene->GetRegister().GetComponent<ECS::AnimatorComponent>(entity);
        source->_started = true;
        ECS::Entity cloned = ECS::kInvalidEntity;
        try
        {
            cloned = EntitySerializer::CloneEntity(*scene, entity);
        }
        catch (...)
        {
            source = scene->GetRegister().GetComponent<ECS::AnimatorComponent>(entity);
            source->_started = false;
            throw;
        }
        source = scene->GetRegister().GetComponent<ECS::AnimatorComponent>(entity);
        source->_started = false;
        Require(cloned != ECS::kInvalidEntity && cloned != entity && scene->GetEntityGuid(cloned) != entity_guid,
                "CloneEntity creates distinct persistent entity identity");
        assert_component(*scene, cloned, "CloneEntity");
        assert_component(*scene, entity, "clone source");

        const auto prefab = PrefabSystem::CreatePrefabDocument(*scene, entity);
        Require(prefab != nullptr && !prefab->_root.IsEmpty(), "real Prefab capture serializes Animator subtree");
        const auto prefab_created = resources.Authoring().CreateAndSave(prefab_uri, prefab);
        Require(prefab_created._success && !prefab_created._guid.IsEmpty(), "real Prefab handler saves bound Animator document");
        const auto prefab_record = resources.Database().Find(prefab_created._guid);
        load_context._record = &*prefab_record;
        load_context._system_path = AssetSystem::GetResSysPath(prefab_uri);
        PrefabAssetHandler prefab_handler;
        // The shared fixture runs real IO-worker Prepare, then owner Load with the resulting immutable input.
        auto reopened_prefab_asset = Test::LoadFixtureCandidate(prefab_handler, load_context);
        const auto reopened_prefab = std::dynamic_pointer_cast<PrefabAssetDocument>(reopened_prefab_asset._object);
        Require(reopened_prefab != nullptr && reopened_prefab.get() != prefab.get() &&
                    reopened_prefab->_header._guid == prefab_created._guid.ToString(),
                "real Prefab handler independently loads document and preserves saved asset identity: " + reopened_prefab_asset._error);
        owners._scenes.push_back(MakeRef<Scene>("AnimatorPrefabInstance", false));
        const auto prefab_scene = owners._scenes.back();
        const auto instantiated = PrefabSystem::Instantiate(*prefab_scene, *reopened_prefab);
        Require(instantiated._root != ECS::kInvalidEntity && prefab_scene->GetEntityGuid(instantiated._root) != entity_guid,
                "real Prefab instantiate creates a new Scene entity identity");
        assert_component(*prefab_scene, instantiated._root, "Prefab document instantiate");

        // Reuse the production typed source collector, following only runtime references; this is closure evidence, not a package build.
        std::map<String, Build::BuildAssetNode> nodes;
        Vector<Guid> pending{created._guid, prefab_created._guid};
        for (size_t index = 0u; index < pending.size(); ++index)
        {
            const Guid guid = pending[index];
            if (nodes.contains(guid.ToString()))
                continue;
            const auto asset = resources.Database().Find(guid);
            Require(asset && asset->_type != nullptr, "Animator source closure resolves registered identity " + guid.ToString());
            Build::BuildAssetNode node;
            node._guid = guid;
            node._type = AssetTypeName(asset->_type);
            node._logical_path = AssetSystem::GetResSysPath(asset->_uri).wstring();
            Vector<Build::BuildDiagnostic> diagnostics;
            Require(Build::BuildAssetGraphCollector::CollectDocumentReferences(node._logical_path, node, diagnostics),
                    "production source collector reads Animator closure document " + asset->_uri);
            for (const auto &diagnostic : diagnostics)
                Require(diagnostic._severity != Build::EBuildDiagnosticSeverity::kError, "Animator closure: " + diagnostic._code);
            for (const auto &reference : node._references)
            {
                if (reference._kind == EAssetReferenceKind::kRuntimeRequired)
                    pending.push_back(reference._guid);
            }
            nodes.emplace(guid.ToString(), std::move(node));
        }
        const auto has_reference = [&](const Guid &owner, const Guid &target_guid, StringView origin)
        {
            const auto &node = nodes.at(owner.ToString());
            return std::any_of(node._references.begin(), node._references.end(), [&](const auto &reference)
            {
                return reference._guid == target_guid && reference._kind == EAssetReferenceKind::kRuntimeRequired &&
                       reference._origin_field.find(origin) != String::npos;
            });
        };
        for (const Guid &root_guid : {created._guid, prefab_created._guid})
        {
            Require(has_reference(root_guid, controller_guid, ".Animator.Controller") && has_reference(root_guid, clip_guid, ".Animator.Clip"),
                    "Scene and Prefab typed collectors retain runtime Animator controller and direct Clip edges");
        }
        const Guid blend1_guid = resources.Database().Find(blend1_uri)->_guid;
        const Guid blend2_guid = resources.Database().Find(blend2_uri)->_guid;
        Require(has_reference(controller_guid, clip_guid, "States[") && has_reference(controller_guid, blend1_guid, "States[") &&
                    has_reference(controller_guid, blend2_guid, "States["),
                "bound Controller closure reaches direct Clip and both real BlendSpace motions");
        for (const Guid &blend_guid : {blend1_guid, blend2_guid})
        {
            const auto inspected = Inspect(service, resources.Database().Find(blend_guid)->_uri);
            const auto &samples = inspected.at("animation").AsObject().at("samples").AsArray();
            Require(!samples.empty(), "bound BlendSpace has real persisted samples");
            for (const auto &sample : samples)
            {
                const Guid sampled_clip(sample.AsObject().at("clip").AsString());
                Require(nodes.contains(sampled_clip.ToString()) && has_reference(blend_guid, sampled_clip, "Samples["),
                        "production BlendSpace sample edge reaches its actual Clip in the transitive closure");
            }
        }
        bool found_motion = false, found_sprite = false;
        const Guid texture_guid = resources.Database().Find("project://Sprites/Sheet.alasset")->_guid;
        for (const auto &[guid, node] : nodes)
        {
            for (const auto &reference : node._references)
            {
                if (reference._kind != EAssetReferenceKind::kRuntimeRequired)
                    continue;
                if (node._guid == controller_guid && reference._origin_field.starts_with("States["))
                    found_motion = true;
                if (reference._origin_field.starts_with("SpriteFrames["))
                {
                    Require(has_reference(reference._guid, texture_guid, "Texture"), "Clip runtime Sprite edge reaches its real Texture identity");
                    found_sprite = true;
                }
            }
        }
        Require(found_motion && found_sprite && nodes.contains(texture_guid.ToString()),
                "production source closure reaches Controller motion, Clip frames, Sprite and Texture from persisted Animator roots");
        Write(root / "animator-binding.json", AutomationJson::Write(Value(Body{{"scene_asset_guid", Value(scene->AssetGuid().ToString())},
              {"entity_guid", Value(entity_guid.ToString())}, {"prefab_asset_guid", Value(prefab_created._guid.ToString())},
              {"controller_guid", Value(controller_guid.ToString())}, {"clip_guid", Value(clip_guid.ToString())},
              {"source_closure_nodes", Value(static_cast<u64>(nodes.size()))}})));
        return controller_uri;
    }

    void RecordExpected(EditorAutomationService &service, const fs::path &root, const Vector<String> &uris)
    {
        Array records;
        for (const auto &uri : uris)
        {
            const auto inspected = Inspect(service, uri);
            records.emplace_back(Value(Body{{"asset_path", Value(uri)}, {"asset_guid", inspected.at("asset_guid")},
                                            {"animation", inspected.at("animation")}, {"kind", inspected.at("kind")}}));
        }
        Write(root / "expected.json", AutomationJson::Write(Value(std::move(records))));
    }

    void TestReopened(EditorAutomationService &service, const fs::path &root)
    {
        const auto expected = Json(Read(root / "expected.json"));
        for (const auto &record : expected.AsArray())
        {
            const auto &fields = record.AsObject();
            const String uri = fields.at("asset_path").AsString();
            const auto metadata = AssetSystem::Get().Database().Find(uri);
            Require(metadata && !AssetSystem::Get().GetHandle<Object>(uri).ResolveMutableSnapshot(), "child starts with unloaded registered metadata for its requested asset: " + uri);
            const auto inspected = Inspect(service, uri);
            Require(AssetSystem::Get().Database().Find(uri)->_guid == metadata->_guid && bool(AssetSystem::Get().GetHandle<Object>(uri).ResolveMutableSnapshot()) &&
                        AssetSystem::Get().GetHandle<Object>(metadata->_guid).ReadState()._state == EAssetLoadState::kReady,
                    "public inspect cold-loads the requested registered asset to actual Ready without test-side reference prewarming: " + uri);
            Require(inspected.at("asset_guid") == fields.at("asset_guid") && inspected.at("kind") == fields.at("kind") &&
                        inspected.at("animation") == fields.at("animation") && !inspected.at("dirty").AsBool() && inspected.at("valid").AsBool(),
                    "new process loads same GUID and complete authored structure through existing handlers");
        }
        const auto texture = AssetSystem::Get().Database().Find("project://Sprites/Sheet.alasset");
        const auto sprite = AssetSystem::Get().LoadSnapshot<Render::Sprite>("project://Sprites/Frame0.alasset");
        const auto gpu_texture = texture ? AssetSystem::Get().GetHandle<Render::Texture2D>(texture->_guid).ResolveMutableSnapshot() : nullptr;
        Require(texture && texture->_type == Render::Texture2D::StaticType() && sprite && sprite->TextureGuid() == texture->_guid &&
                    gpu_texture && sprite->Texture() == gpu_texture && gpu_texture->IsReady() && gpu_texture->CreationFence() == 0u &&
                    gpu_texture->GetBindlessSRVIndex() >= 0 &&
                    AssetSystem::Get().GetHandle<Object>(texture->_guid).ReadState()._state == EAssetLoadState::kReady,
                "native child publishes the real GPU-usable Texture after its upload fence and retains the same-GUID Sprite binding");
    }
}

int main(int argc, char **argv)
{
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    bool allocator_started = false, log_started = false, time_started = false, jobs_started = false, scene_started = false, io_started = false;
    std::unique_ptr<Ailu::Application> native_application;
    const auto cleanup = [&]()
    {
        if (native_application)
        {
            // Application owns every runtime subsystem in the native child, including allocator, IO/jobs, graphics and ResourceMgr.
            if (Ailu::Application::Instance() == native_application.get())
            {
                EditorCommandManager::Get().Clear();
                native_application->Finalize();
            }
            native_application.reset();
            if (log_started)
            {
                LogMgr::Shutdown();
                log_started = false;
            }
            return;
        }
        if (allocator_started)
            EditorCommandManager::Get().Clear();
        if (scene_started)
        {
            SceneManagement::SceneMgr::Shutdown();
            scene_started = false;
        }
        if (AssetSystem::TryGet() != nullptr)
        {
            AssetSystem::Get().BeginShutdown();
            AssetSystem::Get().Drain();
            AssetSystem::Get().ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
        if (io_started)
        {
            Core::ThreadPool::Shutdown();
            io_started = false;
        }
        if (jobs_started)
        {
            JobSystem::Shutdown();
            jobs_started = false;
        }
        if (time_started)
        {
            TimeMgr::Get().Finalize();
            TimeMgr::Shutdown();
            time_started = false;
        }
        // Standalone reflection registrations may retain baseline TypeInfo allocations; all fixture-owned objects are already released.
        if (allocator_started)
        {
            Allocator::Shutdown();
            allocator_started = false;
        }
        if (log_started)
        {
            LogMgr::Shutdown();
            log_started = false;
        }
    };
    try
    {
        bool reload = false, expected_supplied = false, blend_priority_only = false;
        fs::path requested_root;
        fs::path expected_tests = L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-animation";
        for (int index = 1; index < argc; ++index)
        {
            const StringView argument(argv[index]);
            if (argument == "--reload")
            {
                if (reload)
                    throw std::invalid_argument("--reload cannot repeat");
                reload = true;
            }
            else if (argument == "--blend-priority-only")
            {
                if (blend_priority_only)
                    throw std::invalid_argument("--blend-priority-only cannot repeat");
                blend_priority_only = true;
            }
            else if (argument == "--expected-tests")
            {
                if (expected_supplied || index + 1 >= argc)
                    throw std::invalid_argument("--expected-tests requires one explicit task manifest.tests path and cannot repeat");
                expected_supplied = true;
                expected_tests = argv[++index];
            }
            else if (!requested_root.empty() || argument.starts_with("--"))
                throw std::invalid_argument("usage: AnimationAutomationSmoke [--reload] [--blend-priority-only] <run> "
                                            "[--expected-tests <task-manifest.tests>]");
            else
                requested_root = argv[index];
        }
        if (requested_root.empty() || !expected_tests.is_absolute())
            throw std::invalid_argument("A run directory and absolute expected-tests root are required");
        const fs::path suite_tests = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204");
        const fs::path allowed = fs::weakly_canonical(expected_tests);
        const auto merge_suite = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01");
        const auto selected_suite = allowed.parent_path() == merge_suite ? merge_suite : suite_tests;
        const String task_name = allowed.lexically_relative(selected_suite).generic_string();
        const bool task_valid = !task_name.empty() && task_name.size() <= 40u && task_name.front() >= 'a' && task_name.front() <= 'z' &&
            std::all_of(task_name.begin(), task_name.end(), [](unsigned char value)
                { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-'; });
        if (!task_valid || !fs::is_directory(allowed))
            throw std::invalid_argument("expected-tests must canonically name an existing standard suite/<single-task> test root");
        const fs::path root = fs::weakly_canonical(fs::absolute(requested_root));
        const auto relative = root.lexically_relative(allowed);
        const auto project_relative = root.lexically_relative(allowed / "project");
        const bool in_project = !project_relative.empty() && !project_relative.is_absolute() && *project_relative.begin() != "..";
        if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || root == allowed || in_project ||
            (!reload && fs::exists(root)) || (reload && (!fs::is_directory(root) || !fs::is_regular_file(root / "expected.json"))))
            throw std::invalid_argument("Run must stay below expected-tests outside project; reload requires its existing completed authoring fixture");
        std::cout << "AnimationAutomationSmoke expected_tests=" << allowed.generic_string() << " run_root=" << root.generic_string()
                  << " mode=" << (reload ? "reload" : "authoring") << " group=" << (blend_priority_only ? "blend-priority" : "full") << '\n';
        if (!reload)
        {
            fs::create_directories(root / "Engine");
            fs::create_directories(root / "project/Assets");
            fs::create_directories(root / "project/Library");
            Write(root / "Engine/assetdb.alasset", "{\"assets\":[]}");
            Write(root / "project/AnimationAutomation.ailuproject",
                  R"({"_file_version":1,"_project_name":"AnimationAutomationColdReopen",
                      "_project_guid":"7f264ab7-d91b-469d-8d5b-7b0faf2d69a3","_startup_scene":""})");
        }
        const auto log_root = reload ? root / "reload-process" : root;
        if (reload && fs::exists(log_root))
            throw std::runtime_error("reload-process directory already exists; preserve previous evidence.");
        fs::create_directories(log_root);
        fs::current_path(log_root);
        wchar_t executable[MAX_PATH];
        const DWORD executable_size = GetModuleFileNameW(nullptr, executable, MAX_PATH);
        if (executable_size == 0u || executable_size == MAX_PATH)
            throw std::runtime_error("Cannot resolve owned smoke executable.");
        if (reload)
        {
            const auto project_file = root / "project/AnimationAutomation.ailuproject";
            Require(fs::is_regular_file(project_file), "cold native child uses the parent's persisted project descriptor");
            const auto configuration = log_root / "EngineConfig.json";
            Write(configuration, R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,
                "MaxRenderObjectPerTask":512,"isMultiThreadRender":true,"enable_graphics_job":true,"_enable_async_pso_compilation":true,
                "_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})");
            fs::create_directories(log_root / "temp");
            Require(_putenv_s("TEMP", (log_root / "temp").string().c_str()) == 0 &&
                        _putenv_s("TMP", (log_root / "temp").string().c_str()) == 0 &&
                        _putenv_s("AILU_D3D12_VALIDATION_REPORT", (log_root / "d3d12-validation.json").string().c_str()) == 0 &&
                        _putenv_s("AILU_D3D12_GBV", "1") == 0,
                    "native child sets independent F-drive temporary storage and the real built-in GPU validation report before device creation");
            LogMgr::Init();
            log_started = true;
            Application::SetAppCachePath((log_root / "Cache").wstring());
            Application::SetEngineConfigPath(configuration.wstring());
            native_application = std::make_unique<Application>();
            ApplicationInitContext init;
            init._project_file_path = project_file.wstring();
            init._runtime_engine_root = (fs::path(Application::GetAiluRoot()) / "Engine/Res").wstring();
            init._enable_audio = false;
            init._batch = true;
            init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
            ApplicationDesc description;
            description._window_width = description._gameview_width = 64u;
            description._window_height = description._gameview_height = 64u;
            Require(native_application->Initialize(description, init) == 0, "ordinary hidden-compat Application initializes the native cold child");
            native_application->SetMultiThreadRendering(true);
            Require(!AssetSystem::Get().IsCpuOnly() && g_engine_config.isMultiThreadRender && g_engine_config.enable_graphics_job &&
                        native_application->_is_multi_thread_rendering.load() && g_engine_config._enable_async_pso_compilation &&
                        g_engine_config._enable_d3d12_debug_layer && !g_engine_config._enable_rdc && !g_engine_config._enable_pix,
                    "native cold child retains real graphics, multithread submission, graphics jobs, asynchronous PSO and GPU validation");
            Require(ProjectManager::Get().CurrentProject().Descriptor()._startup_scene.empty(),
                    "the persisted native child project has no startup Scene or Editor startup action that could prewarm requested assets");
            u32 project_asset_count = 0u, project_ready_count = 0u;
            for (const auto &record : AssetSystem::Get().Database().Query(AssetQuery{EAssetDomain::kProject}))
            {
                ++project_asset_count;
                if (AssetSystem::Get().GetHandle<Object>(record._guid).ResolveMutableSnapshot())
                    ++project_ready_count;
            }
            Require(project_asset_count != 0u && project_ready_count == 0u,
                    "normal native startup leaves every persisted project asset unloaded before any public animation inspect");
            Write(log_root / "native-startup.json", AutomationJson::Write(Value(Body{
                {"project_descriptor", Value(project_file.generic_string())}, {"startup_scene_empty", Value(true)},
                {"engine_root", Value(fs::path(init._runtime_engine_root).generic_string())},
                {"project_asset_count", Value(project_asset_count)}, {"project_ready_before", Value(project_ready_count)},
                {"multithread_render", Value(g_engine_config.isMultiThreadRender)}, {"graphics_jobs", Value(g_engine_config.enable_graphics_job)},
                {"async_pso", Value(g_engine_config._enable_async_pso_compilation)}, {"debug_layer", Value(g_engine_config._enable_d3d12_debug_layer)},
                {"capture_backends_disabled", Value(!g_engine_config._enable_rdc && !g_engine_config._enable_pix)}})));
        }
        else
        {
            std::cout << "PHASE allocator initialization\n";
            Allocator::Init();
            allocator_started = true;
            LogMgr::Init();
            log_started = true;
            std::cout << "PHASE time initialization\n";
            TimeMgr::Init();
            time_started = true;
            std::cout << "PHASE enum registration\n";
            Enum::InitTypeInfo();
            Require(TimeMgr::Get().Initialize() == 0, "TimeMgr initializes");
            JobSystem::Init(2u);
            jobs_started = true;
            Core::ThreadPool::Init(2u, "AnimationAutomationIO");
            io_started = true;
            AssetSystem::Init();
            AssetSystemInitConfig config;
            config._engine_root = root / "Engine";
            config._project_root = root / "project";
            config._project_asset_root = config._project_root / "Assets";
            config._project_library_root = config._project_root / "Library";
            config._project_database_path = config._project_library_root / "AssetDatabase.json";
            config._cache_root = config._project_library_root;
            config._mount_project = true;
            config._mount_editor = false;
            config._cpu_only = true;
            config._validate_builtin_roots = true;
            std::cout << "PHASE ResourceMgr initialization\n";
            Require(AssetSystem::Get().Initialize(config) == 0, "private CPU ResourceMgr initializes");
            SceneManagement::SceneMgr::Init();
            scene_started = true;
        }
        {
            EditorAutomationService service;
            service.Initialize();
            AutomationContentService::Register(service.Registry());
            AutomationAssetService::Register(service.Registry());
            AutomationWriteService::Register(service.Registry());
            AutomationAnimationService::Register(service.Registry());
            AutomationAdapterRegistry::Get().Initialize();
            Require(service.Registry().Contains("animation.inspect") && service.Registry().Contains("animation.patch") &&
                        service.Registry().Contains("animation.validate") && service.Registry().Contains("scene.set_property"), "real methods register");
            if (reload)
            {
                TestReopened(service, root);
                TestBlendPriorityReopened(service, root);
                if (!blend_priority_only)
                {
                    TestSpritePreservationReopened(service, root);
                    Ailu::Tests::AnimationImportedClipSmoke::CheckReopened(service, root, allowed, Require);
                }
            }
            else
            {
                const auto sprites = CreateSprites(root);
                const Vector<String> clips = {"project://Animation/Idle.alasset", "project://Animation/Run.alasset", "project://Animation/Attack.alasset"};
                for (const auto &uri : clips)
                    Create(service, "animation_clip", uri, ClipBody(sprites));
                if (blend_priority_only)
                {
                    TestBlendSamplePriority(service, root, clips);
                    RecordExpected(service, root, {"project://Animation/BlendPriority.alasset", "project://Animation/BlendPriorityLegacy.alasset"});
                }
                else
                {
                    const String controller = "project://Animation/Controller.alasset";
                    const String blend1 = "project://Animation/Blend1.alasset";
                    const String blend2 = "project://Animation/Blend2.alasset";
                    Create(service, "animation_controller", controller, ControllerBody(clips));
                    Create(service, "blend_space", blend1, BlendBody(clips, false));
                    Create(service, "blend_space", blend2, BlendBody(clips, true));
                    TestCreation(service, root, sprites, clips);
                    TestControllerPatch(service, controller, clips);
                    TestClipBlendPatch(service, clips[0], blend1, sprites, clips);
                    TestAnimator(controller, clips[0]);
                    const String binding_controller = TestAnimatorEntityPersistence(service, root, clips[0], blend1, blend2);
                    TestPreviewDependencyHeader(service, sprites);
                    TestSpritePatchPreservation(service, root, sprites);
                    TestBlendSamplePriority(service, root, clips);
                    Vector<String> uris = clips;
                    uris.insert(uris.end(), {controller, blend1, blend2, binding_controller,
                                             "project://Animation/BlendPriority.alasset", "project://Animation/BlendPriorityLegacy.alasset"});
                    RecordExpected(service, root, uris);
                    Ailu::Tests::AnimationImportedClipSmoke::Run(service, root, allowed, Require);
                }
            }
            service.Finalize();
        }
        cleanup();
        if (reload)
        {
            // Finalize has joined CPU submission and drained GPU retirement before the built-in report is parsed.
            const auto validation = Json(Read(log_root / "d3d12-validation.json"));
            const auto &fields = validation.AsObject();
            Require(fields.at("completed").AsBool() && fields.at("gbv").AsBool() && fields.at("errors").AsUInt() == 0u,
                    "native cold child completes the real GBV report with zero errors through ordinary Application Finalize");
            std::cout << "NATIVE_COLD_REOPEN errors=" << fields.at("errors").AsUInt() << " warnings=" << fields.at("warnings").AsUInt()
                      << " completed=true gbv=true\n";
            Write(log_root / "native-reload-oracle.json", AutomationJson::Write(Value(Body{
                {"passed", Value(true)}, {"host", Value("ordinary Application hidden-compat")}, {"validation", validation},
                {"startup", Json(Read(log_root / "native-startup.json"))}, {"gpu_texture_binding_verified", Value(true)},
                {"application_finalized", Value(true)}, {"visual_acceptance", Value("NOT_RUN")}})));
        }
        if (!reload)
        {
            // CRT spawn joins arguments into a command line: quote paths and duplicate trailing backslashes before the closing quote.
            const auto quote_path = [](const fs::path &path)
            {
                const WString native = path.native();
                WString quoted = L"\"" + native;
                for (size_t index = native.size(); index > 0u && native[index - 1u] == L'\\'; --index)
                    quoted.push_back(L'\\');
                quoted.push_back(L'"');
                return quoted;
            };
            const WString root_argument = quote_path(root);
            const WString tests_argument = quote_path(allowed);
            const wchar_t *arguments[] = {executable, L"--reload", root_argument.c_str(), L"--expected-tests", tests_argument.c_str(),
                                          blend_priority_only ? L"--blend-priority-only" : nullptr, nullptr};
            errno = 0;
            const intptr_t result = _wspawnv(_P_WAIT, executable, arguments);
            const int spawn_errno = errno;
            std::cout << "CHILD exit=" << result << " hex=0x" << std::hex << static_cast<uintptr_t>(result) << std::dec
                      << " spawn_errno=" << spawn_errno << '\n';
            Require(result == 0, "independent child process reopens all persisted animation assets; exit=" + std::to_string(result) +
                                     " spawn_errno=" + std::to_string(spawn_errno));
        }
        std::cout << "AnimationAutomationSmoke checks=" << s_checks << " result=PASS mode=" << (reload ? "reload" : "authoring") << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AnimationAutomationSmoke result=FAIL: " << error.what() << '\n';
        cleanup();
        return 1;
    }
}
