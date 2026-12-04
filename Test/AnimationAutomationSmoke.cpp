#include "Animation/AnimationControllerAsset.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"
#include "Assets/Asset.h"
#include "Assets/AssetDocument.h"
#include "Assets/AssetRegistry.h"
#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/2D/Sprite.h"
#include "Render/Texture.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"

#include <Windows.h>
#include <process.h>
#include <algorithm>
#include <cmath>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>
#include <limits>
#include <map>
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
        Require(result._success && !ResourceMgr::Get().GetAsset(uri)->IsDirty(), "public asset.save persists and clears dirty state for " + uri);
    }

    void RejectCreate(EditorAutomationService &service, const fs::path &root, Body arguments, StringView label,
                      const AutomationPermissionSet &policy = AutomationPermissionSet::All())
    {
        const auto before = Snapshot(root / "project");
        const auto count = ResourceMgr::Get().AssetNum();
        const String uri = arguments.at("asset_path").AsString();
        const auto result = Invoke(service, "asset.create", std::move(arguments), policy);
        Require(!result._success && ResourceMgr::Get().GetAsset(uri) == nullptr && ResourceMgr::Get().AssetNum() == count &&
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
        auto &resources = ResourceMgr::Get();
        WriteTextureSource(root / "project/Assets/Sprites/Sheet.bmp");
        Render::TextureDesc texture_description;
        texture_description._width = texture_description._height = 1u;
        texture_description._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        texture_description._mip_num = 1u;
        const auto texture = resources.CreateAndSaveAsset("project://Sprites/Sheet.alasset", MakeRef<Render::Texture2D>(texture_description));
        Require(texture._success && texture._asset != nullptr, "CPU ResourceMgr persists real Texture asset metadata");
        texture._asset->_external_asset_path = "Sheet.bmp";
        texture._asset->MarkModified();
        Require(resources.SaveAsset(texture._asset), "existing Texture handler saves the valid fixture source path");
        Vector<String> sprites;
        for (u32 index = 0u; index < 3u; ++index)
        {
            auto sprite = MakeRef<Render::Sprite>("Frame" + std::to_string(index));
            sprite->_texture.SetGuid(texture._asset->GetGuid());
            const String uri = "project://Sprites/Frame" + std::to_string(index) + ".alasset";
            const auto result = resources.CreateAndSaveAsset(uri, sprite);
            Require(result._success && result._asset != nullptr, "existing Sprite handler persists a real frame asset");
            sprites.emplace_back(result._asset->GetGuid().ToString());
            const auto handle = resources.GetOrCreateAssetHandle<Ailu::Object>(result._asset->GetGuid());
            Require(!resources.GetAssetRegistry().GetDependencies(handle).empty(), "Sprite publication installs Texture dependency metadata");
        }
        return sprites;
    }

    void TestPreviewDependencyHeader(EditorAutomationService &service, const Vector<String> &sprites)
    {
        auto &resources = ResourceMgr::Get();
        // An empty real SkeletonMesh supplies registered preview metadata only. This does not claim renderability, import validity or Cook acceptance.
        const auto preview = resources.CreateAndSaveAsset("project://Animation/PreviewHeaderMetadata.alasset",
                                                        MakeRef<Render::SkeletonMesh>("PreviewHeaderMetadata"));
        Require(preview._success && preview._asset != nullptr && preview._asset->_asset_type == Render::SkeletonMesh::StaticType(),
                "CPU handler persists real SkeletonMesh preview identity metadata for header classification only");
        const Guid preview_guid = preview._asset->GetGuid();
        const String uri = "project://Animation/PreviewDependency.alasset";
        Create(service, "animation_clip", uri, ClipBody(sprites));
        Asset *asset = resources.GetAsset(uri);
        auto *clip = asset != nullptr ? asset->As<AnimationClip>() : nullptr;
        Require(clip != nullptr && !preview_guid.IsEmpty(), "dedicated Sprite Clip and nonempty registered preview identity exist");
        const Guid clip_guid = asset->GetGuid();
        clip->PreviewMeshGuid(preview_guid);
        asset->MarkModified();
        for (u32 save_index = 0u; save_index < 2u; ++save_index)
        {
            Save(service, uri);
            const Path path = ResourceMgr::GetResSysPath(uri);
            AssetDocumentHeader header;
            Require(LoadAssetDocumentHeader(path.wstring(), header) && header._guid == clip_guid.ToString() &&
                        header._asset_type == AnimationClip::StaticType()->FullName(), "independent saved Clip header retains its original GUID and type");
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
                        ResourceMgr::Get().GetAsset(clips[2])->GetGuid().ToString(), "rename/remove/replace_motion changes intended named content");
        const auto &conditions = animation.at("transitions").AsArray()[0].AsObject().at("conditions").AsArray();
        Require(conditions[0].AsObject().at("parameter").AsString() == "Velocity" &&
                    std::abs(conditions[0].AsObject().at("value").AsFloat() - 0.3) < 0.0001, "update_transition preserves typed renamed condition");
        const auto *controller = ResourceMgr::Get().GetAsset(uri)->As<AnimationControllerAsset>();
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
        const auto original_object = ResourceMgr::Get().GetAsset(uri)->_p_obj;
        const auto original_revision = ResourceMgr::Get().GetAsset(uri)->GetRevision();
        const String original_file = Read(ResourceMgr::GetResSysPath(uri));
        const auto failed_batch = Invoke(service, "animation.patch", PatchArgs(current,
            Json(R"json([{"op":"rename_state","name":"Stand","replacement":"Discarded"},{"op":"remove_state","name":"Run"}])json").AsArray()), all);
        Require(!failed_batch._success && ResourceMgr::Get().GetAsset(uri)->_p_obj == original_object &&
                    ResourceMgr::Get().GetAsset(uri)->GetRevision() == original_revision && Read(ResourceMgr::GetResSysPath(uri)) == original_file,
                "late invalid operation discards full candidate without publishing/saving partial rename");
        Require(ResourceMgr::Get().ReloadAsset(ResourceMgr::Get().GetAsset(uri)), "existing Controller handler reloads saved patch");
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
        Require(samples.size() == 1u && samples[0].AsObject().at("clip").AsString() == ResourceMgr::Get().GetAsset(clips[2])->GetGuid().ToString(),
                "BlendSpace patch keeps actual Clip reference on remaining sample");
    }

    void TestAnimator(const String &controller_uri, const String &clip_uri)
    {
        const String type(ECS::AnimatorComponent::StaticTypeName());
        Require(ComponentDescriptorRegistry::Get().Find(type) != nullptr, "domain registration installs real Animator descriptor");
        ECS::AnimatorComponent animator;
        Require(WriteComponentField(&animator, type, "_controller", Value(controller_uri)) &&
                    WriteComponentField(&animator, type, "_clip", Value(clip_uri)), "Animator writers resolve both public URI bindings");
        Require(ReadComponentField(&animator, type, "_controller").AsString() == ResourceMgr::Get().GetAsset(controller_uri)->GetGuid().ToString() &&
                    ReadComponentField(&animator, type, "_clip").AsString() == ResourceMgr::Get().GetAsset(clip_uri)->GetGuid().ToString(),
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
            Asset *metadata = ResourceMgr::Get().GetAsset(uri);
            Require(metadata != nullptr && metadata->_p_obj == nullptr, "child starts with unloaded registered metadata for its requested asset: " + uri);
            const auto inspected = Inspect(service, uri);
            Require(ResourceMgr::Get().GetAsset(uri) == metadata && metadata->_p_obj != nullptr,
                    "public inspect cold-loads the requested registered asset without test-side reference prewarming: " + uri);
            Require(inspected.at("asset_guid") == fields.at("asset_guid") && inspected.at("kind") == fields.at("kind") &&
                        inspected.at("animation") == fields.at("animation") && !inspected.at("dirty").AsBool() && inspected.at("valid").AsBool(),
                    "new process loads same GUID and complete authored structure through existing handlers");
        }
        const Asset *texture = ResourceMgr::Get().GetAsset("project://Sprites/Sheet.alasset");
        const auto sprite = ResourceMgr::Get().Load<Render::Sprite>("project://Sprites/Frame0.alasset");
        Require(texture && texture->_asset_type == Render::Texture2D::StaticType() && sprite && sprite->_texture.GetGuid() == texture->GetGuid(),
                "new process retains Sprite-to-Texture persistent identity without GPU creation");
    }
}

int main(int argc, char **argv)
{
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    bool allocator_started = false, log_started = false, time_started = false, jobs_started = false, scene_started = false;
    const auto cleanup = [&]()
    {
        if (allocator_started)
            EditorCommandManager::Get().Clear();
        if (scene_started)
        {
            SceneManagement::SceneMgr::Shutdown();
            scene_started = false;
        }
        if (ResourceMgr::TryGet() != nullptr)
        {
            ResourceMgr::Get().BeginShutdown();
            ResourceMgr::Get().Drain();
            ResourceMgr::Get().ReleaseRuntimeResources();
            ResourceMgr::Shutdown();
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
        bool reload = false, expected_supplied = false;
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
            else if (argument == "--expected-tests")
            {
                if (expected_supplied || index + 1 >= argc)
                    throw std::invalid_argument("--expected-tests requires one explicit task manifest.tests path and cannot repeat");
                expected_supplied = true;
                expected_tests = argv[++index];
            }
            else if (!requested_root.empty() || argument.starts_with("--"))
                throw std::invalid_argument("usage: AnimationAutomationSmoke [--reload] <run> [--expected-tests <task-manifest.tests>]");
            else
                requested_root = argv[index];
        }
        if (requested_root.empty() || !expected_tests.is_absolute())
            throw std::invalid_argument("A run directory and absolute expected-tests root are required");
        const fs::path suite_tests = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204");
        const fs::path allowed = fs::weakly_canonical(expected_tests);
        const String task_name = allowed.lexically_relative(suite_tests).generic_string();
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
                  << " mode=" << (reload ? "reload" : "authoring") << '\n';
        if (!reload)
        {
            fs::create_directories(root / "Engine");
            fs::create_directories(root / "project/Assets");
            fs::create_directories(root / "project/Library");
            Write(root / "Engine/assetdb.alasset", "{\"assets\":[]}");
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
        ResourceMgr::Init();
        ResourceMgrInitConfig config;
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
        Require(ResourceMgr::Get().Initialize(config) == 0, "private CPU ResourceMgr initializes");
        SceneManagement::SceneMgr::Init();
        scene_started = true;
        {
            EditorAutomationService service;
            service.Initialize();
            AutomationContentService::Register(service.Registry());
            AutomationAssetService::Register(service.Registry());
            AutomationWriteService::Register(service.Registry());
            AutomationAnimationService::Register(service.Registry());
            Require(service.Registry().Contains("animation.inspect") && service.Registry().Contains("animation.patch") &&
                        service.Registry().Contains("animation.validate") && service.Registry().Contains("scene.set_property"), "real methods register");
            if (reload)
                TestReopened(service, root);
            else
            {
                const auto sprites = CreateSprites(root);
                const Vector<String> clips = {"project://Animation/Idle.alasset", "project://Animation/Run.alasset", "project://Animation/Attack.alasset"};
                for (const auto &uri : clips)
                    Create(service, "animation_clip", uri, ClipBody(sprites));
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
                TestPreviewDependencyHeader(service, sprites);
                Vector<String> uris = clips;
                uris.insert(uris.end(), {controller, blend1, blend2});
                RecordExpected(service, root, uris);
            }
            service.Finalize();
        }
        cleanup();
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
            const wchar_t *arguments[] = {executable, L"--reload", root_argument.c_str(), L"--expected-tests", tests_argument.c_str(), nullptr};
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
