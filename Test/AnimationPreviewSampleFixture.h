#pragma once

#include "AnimationRuntimeFixture.h"
#include "Objects/Object.h"
#include "Framework/Interface/ImportSettings.h"
#include "Animation/AnimationPreviewSample.h"
#include "Assets/AnimationClipArtifact.h"
#include "Framework/Parser/FbxParser.h"
#include "BuildPipeline/RuntimeSuite.h"

#include <limits>

namespace Ailu::Tests::AnimationPreviewFixture
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    using namespace Ailu::Tests::AnimationRuntimeFixture;

    inline Vector<u8> ClipBytes(const AnimationClip &clip)
    {
        AnimationClipArtifact artifact;
        AssetArtifactKey key;
        key._importer_version = kAnimationClipImporterVersion;
        key._artifact_version = kAnimationClipArtifactVersion;
        Vector<u8> bytes;
        Check(BuildAnimationClipArtifact(clip, artifact), "existing artifact builds the native preview source");
        Check(SerializeAnimationClipArtifact(artifact, key, bytes), "existing artifact serializes the preview source");
        return bytes;
    }

    inline void ImportedMeshPreflight()
    {
        namespace fs = std::filesystem;
        const auto tree = fs::canonical(fs::path(__FILE__)).parent_path().parent_path();
        const auto original = tree / "Engine/Res/WaterTest/YBot_Walking_M.fbx";
        Check(fs::is_regular_file(original), "owned existing real YBot FBX is available for no-material metadata preflight");
        const String original_hash = Build::RuntimeSuiteReader::Sha256File(original.wstring());
        const auto directory = fs::current_path() / "no-material-preflight";
        Check(!fs::exists(directory), "mesh metadata preflight has a fresh private source directory");
        fs::create_directory(directory);
        const auto input = directory / original.filename();
        Check(fs::copy_file(original, input) && Build::RuntimeSuiteReader::Sha256File(input.wstring()) == original_hash,
              "SDK sees only a byte-identical private FBX copy, never the preserved source tree file");
        MeshImportSetting settings;
        settings._is_copy = false;
        settings._import_all_animation_stacks = true;
        settings._import_flag = MeshImportSetting::kImportFlagMesh | MeshImportSetting::kImportFlagAnimation | MeshImportSetting::kImportFlagSkeleton;
        // CPU fixture uses the same underlying parser without LoadExternalMesh's final Mesh::Apply GPU upload.
        // The public Editor importer separately exercises LoadExternalMesh and its guarded source-cache reuse on an actual graphics context.
        FbxParser parser;
        parser.Parser(input.wstring(), settings);
        List<Ref<Render::Mesh>> meshes;
        parser.GetMeshes(meshes);
        Check(!meshes.empty() && parser.GetSkeletonAsset() != nullptr && !parser.GetAnimationClips().empty(),
              "real no-material FBX parse yields native Mesh, Skeleton and all animation takes");
        u64 material_count = 0u, skeletal_count = 0u;
        for (const auto &mesh : meshes)
        {
            Check(mesh != nullptr && !mesh->GetVertices().empty(), "real parsed FBX mesh has actual vertex geometry");
            skeletal_count += std::dynamic_pointer_cast<Render::SkeletonMesh>(mesh) != nullptr ? 1u : 0u;
            for (const auto &material : mesh->GetCacheMaterials())
            {
                ++material_count;
                for (const auto &texture : material._textures)
                    Check(texture.empty(), "no-material YBot metadata contains no external texture path in any slot");
            }
        }
        Check(skeletal_count > 0u && Build::RuntimeSuiteReader::Sha256File(original.wstring()) == original_hash &&
              Build::RuntimeSuiteReader::Sha256File(input.wstring()) == original_hash,
              "actual skeletal geometry exists and both source hashes remain unchanged");
        std::ofstream("mesh-preflight.json") << "{\"mesh_count\":" << meshes.size() << ",\"skeletal_count\":" << skeletal_count <<
            ",\"material_count\":" << material_count << ",\"external_texture_count\":0,\"takes\":" << parser.GetAnimationClips().size() << "}";
    }

    inline void PreviewChecks(const Assets &assets)
    {
        const AnimationAuthoring::AssetResolver resolve = [](const Guid &guid) -> Ref<Object>
        {
            return AssetSystem::Get().GetHandle<Object>(guid).ResolveMutableSnapshot();
        };
        const auto skeletal = std::dynamic_pointer_cast<AnimationClip>(resolve(assets._skeleton_clip));
        const auto sprite = std::dynamic_pointer_cast<AnimationClip>(resolve(assets._idle));
        const auto source_bytes = ClipBytes(*skeletal);
        const auto sprite_bytes = ClipBytes(*sprite);
        Actor runtime(assets._controller, false);
        runtime.Tick(3u);
        const auto runtime_before = runtime.Snapshot();
        const u64 scene_revision = runtime._scene->EditRevision();
        const size_t event_count = runtime._events.size();
        AnimationPreviewOptions options;
        options._normalized = true;
        AnimationPreviewSample actual;
        String code, error;
        const u32 expected_sprites[] = {0u, 0u, 1u, 2u, 2u};
        for (u32 index = 0u; index <= 4u; ++index)
        {
            const f32 time = static_cast<f32>(index) / 4.0f;
            Check(SampleAnimationPreview(*skeletal, assets._skeleton_clip, options, time, resolve,
                  &assets._skeleton_object->GetSkeleton(), actual, code, error), "actual Skeleton binding produces a preview sample");
            Check(Near(actual._seconds, time) && Near(actual._duration_seconds, 1.0f) && actual._pose.Size() == 1u &&
                  Near(actual._pose.GetLocalTransform(0u)._position.x, time),
                  "five fixed samples match independent x=t position oracle including nonloop terminal");
            Check(actual._skeleton == assets._skeleton && actual._evaluation._sample_count == 1u &&
                  actual._evaluation._samples[0u]._clip == assets._skeleton_clip && !actual._evaluation._samples[0u]._loop,
                  "actual sample records matching source binding and explicit nonloop policy");
            Check(SampleAnimationPreview(*sprite, assets._idle, options, time, resolve, nullptr, actual, code, error),
                  "actual Sprite binding produces a preview sample");
            Check(actual._sprite == assets._sprites[expected_sprites[index]], "five Sprite indices match independent frame boundary oracle");
        }
        options._loop = true;
        Check(SampleAnimationPreview(*sprite, assets._idle, options, 1.0f, resolve, nullptr, actual, code, error) &&
              actual._sprite == assets._sprites[0u], "explicit loop100 percent wraps through the native sampler");
        options._loop = false;
        options._state = "Run";
        AnimationParameterSnapshot speed;
        speed._name = "Speed";
        speed._type = EAnimationParameterType::kFloat;
        speed._float_value = 0.875f;
        options._parameters = {speed};
        const auto controller = resolve(assets._controller);
        Check(SampleAnimationPreview(*controller, assets._controller, options, 0.5f, resolve, nullptr, actual, code, error) &&
              actual._state == "Run" && actual._controller_clock && actual._parameters.size() == 4u &&
              Near(actual._parameters[0u]._float_value, 0.875f) && actual._evaluation._samples[0u]._clip == assets._run &&
              actual._sprite == assets._sprites[1u], "explicit state/typed parameters use a private real Controller evaluation");
        options._state = "Blend";
        speed._name = "BlendX";
        speed._float_value = 0.25f;
        options._parameters = {speed};
        const auto blended = resolve(assets._blend_controller);
        Check(SampleAnimationPreview(*blended, assets._blend_controller, options, 0.5f, resolve, nullptr, actual, code, error) &&
              actual._evaluation._sample_count == 2u && Near(actual._evaluation._samples[0u]._weight, 0.75f) &&
              Near(actual._evaluation._samples[1u]._weight, 0.25f), "Controller BlendSpace preserves native0.75/0.25 weights");
        options._state.clear();
        options._parameters.clear();
        options._blend_position = {0.25f, 0.0f};
        const auto blend = resolve(assets._blend);
        Check(SampleAnimationPreview(*blend, assets._blend, options, 0.5f, resolve, nullptr, actual, code, error) &&
              actual._evaluation._sample_count == 2u && Near(actual._evaluation._samples[0u]._weight, 0.75f) &&
              Near(actual._evaluation._samples[1u]._weight, 0.25f), "direct BlendSpace position uses the same native weights");
        AnimationPreviewSample sentinel;
        sentinel._state = "unchanged";
        sentinel._seconds = 123.0f;
        const auto rejected = [&](const Object &source, const Guid &guid, const AnimationPreviewOptions &input, f32 time, const Skeleton *skeleton)
        {
            const bool success = SampleAnimationPreview(source, guid, input, time, resolve, skeleton, sentinel, code, error);
            Check(!success && !code.empty() && sentinel._state == "unchanged" && Near(sentinel._seconds, 123.0f),
                  "invalid preview has explicit error and leaves owning output unchanged");
        };
        rejected(*controller, assets._controller, options, 0.0f, nullptr);
        options._state = "Absent";
        rejected(*controller, assets._controller, options, 0.0f, nullptr);
        options._state = "Run";
        speed._name = "Speed";
        speed._type = EAnimationParameterType::kInt;
        options._parameters = {speed};
        rejected(*controller, assets._controller, options, 0.0f, nullptr);
        options._parameters.clear();
        options._state.clear();
        rejected(*skeletal, assets._skeleton_clip, options, 0.5f, nullptr);
        rejected(*sprite, assets._run, options, 0.5f, nullptr);
        for (const f32 invalid : {-1.0f, 1.01f, std::numeric_limits<f32>::quiet_NaN()})
            rejected(*sprite, assets._idle, options, invalid, nullptr);
        Check(ClipBytes(*skeletal) == source_bytes && ClipBytes(*sprite) == sprite_bytes,
              "preview does not mutate real source asset bytes");
        const auto runtime_after = runtime.Snapshot();
        Check(runtime_after._current_state == runtime_before._current_state && runtime_after._next_state == runtime_before._next_state &&
              runtime_after._state_seconds == runtime_before._state_seconds && runtime_after._next_state_seconds == runtime_before._next_state_seconds &&
              runtime_after._pending_commands == runtime_before._pending_commands && runtime_after._sprite == runtime_before._sprite &&
              runtime_after._bound_asset_revision == runtime_before._bound_asset_revision && runtime._scene->EditRevision() == scene_revision &&
              runtime._events.size() == event_count, "preview does not advance a running Animator, Scene revision or event history");
        Check(runtime_after._parameters.size() == runtime_before._parameters.size(), "runtime parameter list is preserved");
        for (size_t index = 0u; index < runtime_before._parameters.size(); ++index)
        {
            const auto &before = runtime_before._parameters[index];
            const auto &after = runtime_after._parameters[index];
            Check(before._name == after._name && before._type == after._type && before._float_value == after._float_value &&
                  before._int_value == after._int_value && before._bool_value == after._bool_value, "runtime typed parameter value is preserved");
        }
    }
}
