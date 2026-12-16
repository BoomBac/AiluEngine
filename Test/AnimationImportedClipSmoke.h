#pragma once
#include "Framework/Math/Guid.h"

#include "Animation/Clip.h"
#include "Framework/Interface/ImportSettings.h"
#include "Assets/AssetDatabase.h"
#include "Animation/SkeletonAsset.h"
#include "Assets/AnimationClipArtifact.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Parser/FbxParser.h"
#include "Scene/Scene.h"
#include "Scene/Components/AnimationComponents.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace Ailu::Tests::AnimationImportedClipSmoke
{
    namespace fs = std::filesystem;
    using Check = void (*)(bool, const String &);
    using Value = Editor::AutomationValue;
    using Body = Editor::AutomationObject;
    using Array = Editor::AutomationArray;
    inline constexpr const char *kClipUri = "project://Animation/ImportedWalking.alasset";
    inline constexpr const char *kSkeletonUri = "project://Animation/ImportedWalkingSkeleton.alasset";

    inline Body Invoke(Editor::EditorAutomationService &service, StringView method, Body arguments, Check check)
    {
        Editor::AutomationRequest request;
        request._method = method;
        request._arguments = std::move(arguments);
        const auto policy = Editor::AutomationPermissionSet::All();
        Editor::EditorAutomationContext context;
        context._request = &request._context;
        context._policy = &policy;
        context._registry = &service.Registry();
        const auto result = service.Registry().Invoke(method, context, request._arguments);
        check(result._success && (result._data.IsObject() || method == "scene.set_property"), String(method) + " imported Clip code=" + result._error._code +
                                                       " message=" + result._error._message);
        return result._data.IsObject() ? result._data.AsObject() : Body{};
    }

    inline fs::path CheckedRoot(const fs::path &fresh_root, const fs::path &expected_tests, Check check)
    {
        check(fresh_root.is_absolute() && expected_tests.is_absolute(), "imported Clip uses explicit absolute artifact paths");
        const auto merge_suite = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01");
        const bool merge_route = fs::weakly_canonical(expected_tests).parent_path() == merge_suite;
        const fs::path standard_tests = (merge_route ? merge_suite :
            fs::path(L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204")) / expected_tests.filename();
        check(fs::is_directory(expected_tests) && fs::equivalent(expected_tests, standard_tests), "imported Clip artifacts use standard task tests root");
        const auto root = fs::canonical(fresh_root);
        const auto relative = root.lexically_relative(fs::canonical(expected_tests));
        check(!relative.empty() && relative != fs::path(".") && *relative.begin() != fs::path(".."),
              "imported Clip run is a private descendant of manifest.tests");
        return root;
    }

    inline void WriteBytes(const fs::path &path, const Vector<u8> &bytes, Check check)
    {
        check(!fs::exists(path), "imported Clip evidence never overwrites " + path.filename().string());
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        check(output.good(), "imported Clip evidence writes " + path.filename().string());
    }

    inline Vector<u8> ReadBytes(const fs::path &path, Check check)
    {
        std::ifstream input(path, std::ios::binary);
        check(input.good(), "imported Clip evidence reads " + path.filename().string());
        return Vector<u8>(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    inline Vector<u8> MotionBytes(const AnimationClip &clip, Check check)
    {
        AnimationClipArtifact artifact;
        check(BuildAnimationClipArtifact(clip, artifact), "real imported Clip builds official artifact");
        artifact._events.clear();
        artifact._desc._event_count = 0u;
        AssetArtifactKey key;
        key._importer_version = kAnimationClipImporterVersion;
        key._artifact_version = kAnimationClipArtifactVersion;
        Vector<u8> bytes;
        check(SerializeAnimationClipArtifact(artifact, key, bytes), "official imported Clip motion artifact serializes");
        return bytes;
    }

    inline Body Metadata(const Body &inspected)
    {
        Body result;
        for (const char *field : {"asset_guid", "kind", "track_kind", "duration_seconds", "skeleton_guid", "track_count", "events", "valid", "dirty"})
            result.emplace(field, inspected.at(field));
        return result;
    }

    inline void Run(Editor::EditorAutomationService &service, const fs::path &fresh_root, const fs::path &expected_tests, Check check)
    {
        const auto root = CheckedRoot(fresh_root, expected_tests, check);
        const fs::path header(__FILE__);
        check(header.is_absolute(), "imported Clip fixture __FILE__ is an absolute compiler source path");
        const auto source_root = fs::canonical(header).parent_path().parent_path();
        const auto merge_suite = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01");
        const bool merge_route = fs::canonical(expected_tests).parent_path() == merge_suite;
        const fs::path expected_worktree = merge_route
            ? fs::path(L"C:/Users/BoomBac/.codex/worktrees/asset-system-main-merge/AiluEngine")
            : fs::path(L"F:/AiluEngine/Parallel/ai-native-gameplay-20261204/worktrees") / expected_tests.filename();
        check(fs::equivalent(source_root, expected_worktree), "imported Clip reads only its task worktree");
        const auto source = source_root / "Engine/Res/AnimClips/Walking.fbx";
        check(fs::is_regular_file(source), "real own-tree Walking FBX exists");
        SourceFingerprint source_before;
        check(CalculateSourceFingerprint(source.wstring(), source_before), "read-only source FBX fingerprint records");
        const auto input_directory = root / "import-source";
        check(!fs::exists(input_directory), "imported Clip has a fresh private SDK input directory");
        fs::create_directory(input_directory);
        const auto input = input_directory / "Walking.fbx";
        check(fs::copy_file(source, input), "real FBX is copied to artifact root before SDK parsing");
        SourceFingerprint input_fingerprint;
        check(CalculateSourceFingerprint(input.wstring(), input_fingerprint) && input_fingerprint._file_size == source_before._file_size &&
                  input_fingerprint._content_hash == source_before._content_hash, "private SDK input is byte-identical to the real source FBX");
        // SDK embedded-media extraction has no public parser switch; the SDK receives only this private copy, never the source-tree path.
        FbxParser parser;
        MeshImportSetting settings;
        settings._import_flag = MeshImportSetting::kImportFlagAnimation | MeshImportSetting::kImportFlagSkeleton;
        settings._is_copy = false;
        parser.Parser(input.wstring(), settings);
        List<Ref<Render::Mesh>> meshes;
        parser.GetMeshes(meshes);
        const auto skeleton = parser.GetSkeletonAsset();
        const auto &clips = parser.GetAnimationClips();
        check(meshes.empty() && skeleton != nullptr && skeleton->GetSkeleton().JointNum() > 0u && !clips.empty(),
              "animation/skeleton-only FBX parse produces real joints and clips with no Mesh objects");
        const auto clip = clips.front();
        check(clip != nullptr && clip->Size() > 0u && clip->SpriteTrack().Empty() && std::isfinite(clip->Duration()) && clip->Duration() > 0.0f &&
                  std::isfinite(clip->FrameRate()) && clip->FrameRate() > 0.0f &&
                  std::isfinite(clip->FrameDuration()) && clip->FrameDuration() > 0.0f,
              "real FBX Clip contains skeletal tracks with finite positive timing");
        SourceFingerprint source_after;
        check(CalculateSourceFingerprint(source.wstring(), source_after) && source_before._file_size == source_after._file_size &&
                  source_before._content_hash == source_after._content_hash && source_before._last_write_time == source_after._last_write_time,
              "original own-tree FBX remains byte- and timestamp-identical after private-copy SDK parse");
        auto &resources = AssetSystem::Get();
        check(!resources.Database().Find(kSkeletonUri) && !resources.Database().Find(kClipUri), "imported Clip project asset identities are fresh");
        const auto saved_skeleton = resources.Authoring().CreateAndSave(kSkeletonUri, skeleton);
        check(saved_skeleton._success && !saved_skeleton._guid.IsEmpty(), "existing Skeleton handler saves real imported joints");
        clip->SkeletonGuid(saved_skeleton._guid);
        const auto saved_clip = resources.Authoring().CreateAndSave(kClipUri, clip);
        check(saved_clip._success && !saved_clip._guid.IsEmpty(), "existing Clip handler saves real FBX tracks with stable Skeleton identity");
        const Guid clip_guid = saved_clip._guid;
        const Guid skeleton_guid = saved_skeleton._guid;
        const auto original_motion = MotionBytes(*clip, check);
        auto inspected = Invoke(service, "animation.inspect", {{"asset_path", Value(kClipUri)}}, check);
        const auto validated = Invoke(service, "animation.validate", {{"asset_guid", Value(clip_guid.ToString())}}, check);
        check(inspected.at("valid").AsBool() && validated.at("valid").AsBool() && inspected.at("track_kind").AsString() == "skeleton" &&
                  inspected.at("skeleton_guid").AsString() == skeleton_guid.ToString() && inspected.at("track_count").AsUInt() == clip->Size(),
              "public inspect and validate query real imported Clip and Skeleton identity");

        {
            struct SceneOwner
            {
                Ref<SceneManagement::Scene> _scene;
                ~SceneOwner()
                {
                    Editor::EditorCommandManager::Get().Clear();
                    SceneManagement::SceneMgr::Get().CloseTemporaryScene();
                    SceneManagement::SceneShutdownContext context;
                    _scene->Shutdown(context);
                }
            } owner{MakeRef<SceneManagement::Scene>("ImportedClipBinding", false)};
            const ECS::Entity entity = owner._scene->AddObject("WalkingClipBinding");
            owner._scene->GetRegister().AddComponent<ECS::AnimatorComponent>(entity);
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(owner._scene);
            Invoke(service, "scene.set_property", {{"target", Value(Body{{"kind", Value("component")},
                   {"entity_guid", Value(owner._scene->GetEntityGuid(entity).ToString())},
                   {"component_type", Value(String(ECS::AnimatorComponent::StaticTypeName()))}})},
                   {"property_path", Value("_clip")}, {"value", Value(kClipUri)},
                   {"expected_scene_revision", Value(owner._scene->EditRevision())}}, check);
            const auto *animator = owner._scene->GetRegister().GetComponent<ECS::AnimatorComponent>(entity);
            check(animator != nullptr && animator->_clip == clip_guid && animator->_instance == kInvalidAnimationInstanceHandle && !animator->_started,
                  "public real-entity Animator binding accepts imported skeletal Clip without creating runtime instance");
        }

        const f32 early = clip->Duration() * 0.25f;
        const f32 late = clip->Duration() * 0.75f;
        check(early > 0.0f && early < late && late < clip->Duration() &&
                  AnimationEventNameHash("WalkingTieFirst") != AnimationEventNameHash("WalkingTieSecond"),
              "real imported duration supplies distinct in-range event times and distinct tie identities");
        const auto event = [](f32 time, const char *name, const char *kind)
        {
            return Value(Body{{"time", Value(time)}, {"name", Value(name)}, {"kind", Value(kind)}});
        };
        Array events{event(late, "WalkingLate", "gameplay"), event(early, "WalkingTieFirst", "cosmetic"),
                     event(0.0f, "WalkingStart", "gameplay"), event(early, "WalkingTieSecond", "gameplay")};
        const auto expected_event = [](f32 time, const char *name, const char *kind)
        {
            return Value(Body{{"time", Value(time)}, {"event_id", Value(AnimationEventNameHash(name))}, {"kind", Value(kind)}});
        };
        const Value expected_events(Array{expected_event(0.0f, "WalkingStart", "gameplay"), expected_event(early, "WalkingTieFirst", "cosmetic"),
                                          expected_event(early, "WalkingTieSecond", "gameplay"), expected_event(late, "WalkingLate", "gameplay")});
        const auto original_events = clip->Events().size();
        Invoke(service, "animation.patch", {{"asset_guid", Value(clip_guid.ToString())}, {"expected_revision", inspected.at("revision")},
               {"expected_snapshot_revision", inspected.at("snapshot_revision")},
               {"operations", Value(Array{Value(Body{{"op", Value("set_events")}, {"events", Value(std::move(events))}})})}}, check);
        inspected = Invoke(service, "animation.inspect", {{"asset_path", Value(kClipUri)}}, check);
        const auto published_clip = resources.GetHandle<AnimationClip>(kClipUri).ResolveMutableSnapshot();
        check(inspected.at("events") == expected_events && published_clip != nullptr && published_clip.get() != clip.get() &&
                  clip->Events().size() == original_events && MotionBytes(*clip, check) == original_motion &&
                  MotionBytes(*published_clip, check) == original_motion,
              "public imported Clip set_events sorts ascending with stable ties, preserves old owner and every real motion byte");
        check(published_clip->Events().size() == 4u && published_clip->Events()[1]._kind == EAnimationEventKind::kCosmetic &&
                  published_clip->Events()[2]._kind == EAnimationEventKind::kGameplay,
              "imported Clip tied events retain distinct stable identities and both native enum kinds");
        Invoke(service, "asset.save", {{"asset_path", Value(kClipUri)}, {"expected_revision", inspected.at("revision")}}, check);
        inspected = Invoke(service, "animation.inspect", {{"asset_path", Value(kClipUri)}}, check);
        check(!inspected.at("dirty").AsBool() && inspected.at("events") == expected_events &&
                  MotionBytes(*resources.GetHandle<AnimationClip>(kClipUri).ResolveMutableSnapshot(), check) == original_motion,
              "public save persists imported Clip events without changing motion");
        WriteBytes(root / "imported-clip.motion.bin", original_motion, check);
        const Value expected(Body{{"inspect", Value(Metadata(inspected))}, {"skeleton_guid", Value(skeleton_guid.ToString())},
                                  {"joint_count", Value(skeleton->GetSkeleton().JointNum())},
                                  {"source_content_hash", Value(std::to_string(source_before._content_hash))}});
        const String json = Editor::AutomationJson::Write(expected);
        WriteBytes(root / "imported-clip.expected.json", Vector<u8>(json.begin(), json.end()), check);
    }

    inline void CheckReopened(Editor::EditorAutomationService &service, const fs::path &fresh_root,
                               const fs::path &expected_tests, Check check)
    {
        const auto root = CheckedRoot(fresh_root, expected_tests, check);
        const auto bytes = ReadBytes(root / "imported-clip.expected.json", check);
        const String json(bytes.begin(), bytes.end());
        Value expected;
        check(Editor::AutomationJson::Read(json, expected) && expected.IsObject(), "child imported Clip expected metadata parses");
        const auto &fields = expected.AsObject();
        const Guid skeleton_guid(fields.at("skeleton_guid").AsString());
        auto &resources = AssetSystem::Get();
        const auto clip_metadata = resources.Database().Find(kClipUri);
        const auto skeleton_metadata = resources.Database().Find(kSkeletonUri);
        check(clip_metadata && skeleton_metadata && !resources.GetHandle<AnimationClip>(kClipUri).ResolveMutableSnapshot() && !resources.GetHandle<SkeletonAsset>(kSkeletonUri).ResolveMutableSnapshot(),
              "child imported Clip and Skeleton begin as unloaded metadata after prior cold asset checks");
        const auto inspected = Invoke(service, "animation.inspect", {{"asset_path", Value(kClipUri)}}, check);
        check(resources.Database().Find(kClipUri)->_guid == clip_metadata->_guid &&
                  resources.Database().Find(kSkeletonUri)->_guid == skeleton_metadata->_guid &&
                  resources.GetHandle<AnimationClip>(kClipUri).ResolveMutableSnapshot() && resources.GetHandle<SkeletonAsset>(kSkeletonUri).ResolveMutableSnapshot(),
              "public inspect cold-loads real imported Clip and referenced Skeleton without test-side prewarming");
        check(Value(Metadata(inspected)) == fields.at("inspect") && inspected.at("track_kind").AsString() == "skeleton" &&
                  inspected.at("skeleton_guid").AsString() == skeleton_guid.ToString(),
              "cold imported Clip preserves GUID, real track count, timing and stably ordered event identities/kinds");
        const auto clip = resources.GetHandle<AnimationClip>(clip_metadata->_guid).ResolveMutableSnapshot();
        const auto skeleton = resources.GetHandle<SkeletonAsset>(skeleton_metadata->_guid).ResolveMutableSnapshot();
        check(clip != nullptr && skeleton != nullptr && skeleton_metadata->_guid == skeleton_guid &&
                  skeleton->GetSkeleton().JointNum() == fields.at("joint_count").AsUInt() && clip->SkeletonGuid() == skeleton_guid,
              "cold Skeleton handler preserves actual imported joint count and Clip identity binding");
        const auto validated = Invoke(service, "animation.validate", {{"asset_path", Value(kClipUri)}}, check);
        check(validated.at("valid").AsBool() && MotionBytes(*clip, check) == ReadBytes(root / "imported-clip.motion.bin", check),
              "independent child validates real imported Clip and matches every persisted motion byte without source FBX access");
    }
}
