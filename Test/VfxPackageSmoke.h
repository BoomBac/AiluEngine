#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"

#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetEditor.h"
#include "Assets/ScriptAsset.h"
#include "Automation/AutomationJson.h"
#include "BuildPipeline/CookPipeline.h"
#include "BuildPipeline/PackageManifest.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxDependencies.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace Ailu::Tests::VfxPackageSmoke
{
    namespace fs = std::filesystem;
    using Value = Editor::AutomationValue;
    using Body = Editor::AutomationObject;
    using Array = Editor::AutomationArray;

    inline void Check(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(String("VfxPackageSmoke: ") + message);
    }

    inline void CheckOwned(const fs::path &root, const fs::path &path)
    {
        const auto relative = fs::weakly_canonical(path).lexically_relative(fs::weakly_canonical(root));
        Check(!relative.empty() && !relative.is_absolute() && *relative.begin() != "..", "mutation must remain inside the fresh owned root");
    }

    inline void CheckFreshRoot(const fs::path &root)
    {
        CheckOwned(fs::path("F:/AiluEngine/TestArtifacts"), root);
        Check(!fs::exists(root), "package-only root must be fresh");
    }

    inline String Read(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        Check(input.is_open(), "fixture input missing");
        String text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        Check(!input.bad(), "fixture input read failed");
        return text;
    }

    inline void Write(const fs::path &root, const fs::path &path, StringView text)
    {
        CheckOwned(root, path);
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        Check(output.good(), "fixture write failed");
    }

    inline Value Json(StringView text)
    {
        Value value;
        Check(Editor::AutomationJson::Read(text, value) && value.IsObject(), "fixture JSON must be an object");
        return value;
    }

    inline Value Diagnostic(const Build::BuildDiagnostic &diagnostic)
    {
        Array chain;
        for (const auto &origin : diagnostic._reference_chain)
            chain.emplace_back(origin);
        return Value(Body{{"code", Value(diagnostic._code)}, {"message", Value(diagnostic._message)},
                          {"asset_guid", Value(diagnostic._asset_guid.ToString())},
                          {"source", Value(PathUtils::ToUtf8(fs::path(diagnostic._source)))},
                          {"severity", Value(diagnostic._severity == Build::EBuildDiagnosticSeverity::kError ? "error" : "warning")},
                          {"reference_chain", Value(std::move(chain))}});
    }

    inline Value Verification(const Build::PackageVerificationResult &result)
    {
        Array diagnostics;
        for (const auto &item : result._diagnostics)
            diagnostics.push_back(Diagnostic(item));
        return Value(Body{{"success", Value(result._success)}, {"structure", Value(result._structure)},
                          {"runtime_suite", Value(result._runtime_suite)}, {"dependencies", Value(result._dependencies)},
                          {"runtime", Value(result._runtime)}, {"diagnostics", Value(std::move(diagnostics))}});
    }

    inline void Run(const fs::path &root, const fs::path &suite_root, const fs::path &engine_root)
    {
        CheckOwned(root, root / "project");
        Build::RuntimeSuite suite;
        String error;
        const bool suite_loaded = Build::RuntimeSuiteReader::Load((suite_root / "RuntimeSuite.json").wstring(), suite, error);
        Check(suite_loaded, error.c_str());
        Check(suite._configuration == "Debug", "package-only accepts an official Debug runtime suite");
        Check(fs::is_regular_file(suite_root / "EngineConfig.json"), "official suite EngineConfig is required");
        AssetDocumentHeader shader_header;
        Check(LoadAssetDocumentHeader((engine_root / "Shaders/hlsl/vfx_particle.alasset").wstring(), shader_header), "read actual VFX shader metadata");
        const Guid source_shader_guid(shader_header._guid);
        Check(source_shader_guid.IsValid() && shader_header._asset_type == "Ailu::Render::Shader", "VFX shader metadata has correct identity/type");
        const auto save = [&](const String &uri, Ref<Object> object, StringView source = {})
        {
            const auto saved = AssetSystem::Get().Authoring().CreateAndSave(uri, std::move(object), false, source);
            Check(saved._success, (saved._code + ": " + saved._message).c_str());
            return saved._guid;
        };
        const fs::path assets = root / "project/Assets";
        // CPU Shader parses the real VFX pass metadata; Create/Compile would also create graphics resources.
        // Its ordinary engine include search paths resolve unchanged common/cbuffer/bindless includes in the compatibility package.
        const String shader_source = Read(engine_root / "Shaders/hlsl/vfx_particle.hlsl");
        const fs::path shader_source_path = assets / "Shaders/hlsl/vfx_particle.hlsl";
        Write(root, shader_source_path, shader_source);
        const Guid shader_guid = save("project://Shaders/hlsl/Package.alasset", MakeRef<Render::Shader>(shader_source_path.wstring()),
                                      "vfx_particle.hlsl");
        const std::array<u8, 34u> tga = {0u, 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 2u, 0u, 2u, 0u, 32u, 8u,
                                        0u, 0u, 255u, 255u, 0u, 255u, 0u, 255u, 255u, 0u, 0u, 255u, 255u, 255u, 255u, 255u};
        Write(root, assets / "Textures/Package.tga", StringView(reinterpret_cast<const char *>(tga.data()), tga.size()));
        Render::TextureDesc texture_desc;
        texture_desc._width = texture_desc._height = 2u;
        texture_desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        texture_desc._mip_num = 1u;
        const Guid texture = save("project://Textures/Package.alasset", MakeRef<Render::Texture2D>(texture_desc), "Package.tga");
        const auto mesh_object = MakeRef<Render::Mesh>("PackageTriangle");
        const std::array<Vector3f, 3u> positions = {{{-0.5f, -0.5f, 0.0f}, {0.5f, -0.5f, 0.0f}, {0.0f, 0.5f, 0.0f}}};
        const std::array<Vector3f, 3u> normals = {{{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}}};
        const std::array<Vector2f, 3u> uvs = {{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f}}};
        const std::array<u32, 3u> indices = {0u, 1u, 2u};
        const std::array<AABB, 2u> bounds = {AABB(Vector3f(-0.5f, -0.5f, 0.0f), Vector3f(0.5f, 0.5f, 0.0f)),
                                            AABB(Vector3f(-0.5f, -0.5f, 0.0f), Vector3f(0.5f, 0.5f, 0.0f))};
        mesh_object->SetVertices(std::span<const Vector3f>(positions));
        mesh_object->SetNormals(std::span<const Vector3f>(normals));
        mesh_object->SetUVs(std::span<const Vector2f>(uvs));
        mesh_object->AddSubmesh(std::span<const u32>(indices));
        mesh_object->SetBounds(std::span<const AABB>(bounds));
        mesh_object->BuildDerivedData();
        Check(mesh_object->GetVertexBuffer() == nullptr, "CPU fixture must not upload mesh geometry");
        const Guid mesh = save("project://Meshes/Package.alasset", mesh_object);
        const auto material_object = MakeRef<Render::Material>(nullptr, "PackagePrivateMaterial");
        material_object->SetShaderGuid(shader_guid);
        material_object->SetTextureGuid("_MainTex", texture);
        const Guid material = save("project://Materials/Package.alasset", material_object);
        VfxEffectDesc leaf;
        leaf._emitters.front()._emission._rate = 0.0f;
        leaf._emitters.front()._emission._bursts = {{0.0f, 1u}};
        auto &billboard = leaf._emitters.front()._renderers.front();
        billboard._material_guid = material;
        billboard._texture_guid = texture;
        VfxRendererDesc mesh_output;
        mesh_output._type = EVfxRendererType::kMesh;
        mesh_output._mesh_guid = mesh;
        mesh_output._material_guid = material;
        mesh_output._texture_guid = texture;
        leaf._emitters.front()._renderers.push_back(mesh_output);
        const auto save_vfx = [&](const String &uri, const VfxEffectDesc &description)
        {
            Check(ValidateVfxEffect(description), "fixture VFX must pass production validation");
            const auto object = MakeRef<VfxAsset>("PackageVfx");
            object->SetDescription(description);
            return save(uri, object);
        };
        const Guid grandchild = save_vfx("project://Vfx/Grandchild.alasset", leaf);
        VfxEffectDesc child_desc = leaf;
        VfxEventDesc child_event;
        child_event._trigger = EVfxEventTrigger::kEffectComplete;
        child_event._child_asset_guid = grandchild;
        child_desc._events.push_back(child_event);
        const Guid child = save_vfx("project://Vfx/Child.alasset", child_desc);
        VfxEffectDesc root_desc = leaf;
        VfxEventDesc gameplay;
        gameplay._trigger = EVfxEventTrigger::kGameplay;
        gameplay._child_asset_guid = child;
        root_desc._events.push_back(gameplay);
        const Guid effect = save_vfx("project://Vfx/Root.alasset", root_desc);
        const String lua_source = "local M = {}\n-- @property\nM.effect = VfxAsset('project://Vfx/Root.alasset')\nreturn M\n";
        const fs::path script_source = fs::absolute(assets / "Scripts/Package.lua");
        const fs::path script_document = assets / "Scripts/Package.alasset";
        Write(root, script_source, lua_source);
        // Match public asset.create(kind=script): its in-memory ScriptAsset starts with the physical absolute source path.
        const Guid script = save("project://Scripts/Package.alasset", MakeRef<ScriptAsset>(PathUtils::ToUtf8(script_source)));
        Check(Json(Read(script_document)).AsObject().at("_file").AsString() == "Package.lua" &&
                  AssetSystem::Get().Authoring().Save(script) && Read(script_source) == lua_source,
              "absolute ScriptAsset saves a portable sidecar without changing Lua bytes");
        const String portable_script_document = Read(script_document);
        Check(Json(portable_script_document).AsObject().at("_header").AsObject().at("_guid").AsString() == script.ToString(),
              "script source normalization preserves the existing asset GUID");
        const auto scene = MakeRef<SceneManagement::Scene>("VfxPackage", false);
        scene->GetRegister().AddComponent<ECS::ScriptComponent>(scene->AddObject("PackageController"), script);
        const auto scene_document = MakeRef<SceneAssetDocument>();
        const bool scene_serialized = SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *scene_document, &error);
        Check(scene_serialized, error.c_str());
        const Guid scene_guid = save("project://Scenes/Main.almap", scene_document);
        Check(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "persist exact project catalog");
        Write(root, root / "project/Package.ailuproject", R"json({"_file_version":1,"_project_name":"VFX package CPU fixture",
              "_project_guid":"ef21bb50-d22b-441d-a8c8-25373c71f55a","_startup_scene":"Assets/Scenes/Main.almap"})json");
        Write(root, root / "project/Config/BuildProfiles.json", R"json({"version":1,"profiles":{"vfx_package":{
              "platform":"windows_x64","configuration":"development","scenes":["project://Scenes/Main.almap"],
              "additionalAssets":[],"dynamicReferencePolicy":"strict","packageFormat":"loose","shaderPolicy":"compatibility"}}})json");
        Build::BuildGraphRequest graph_request;
        graph_request._project_file_path = (root / "project/Package.ailuproject").wstring();
        graph_request._profile_name = "vfx_package";
        graph_request._engine_asset_root = engine_root.wstring();
        graph_request._output_directory = (root / "graph").wstring();
        const auto graph = Build::BuildAssetGraphCollector::Collect(graph_request);
        Array graph_errors;
        for (const auto &diagnostic : graph._diagnostics)
            graph_errors.push_back(Diagnostic(diagnostic));
        Write(root, root / "graph-result.json", Editor::AutomationJson::Write(Value(Body{{"success", Value(graph._success)},
                                                                                       {"diagnostics", Value(std::move(graph_errors))}})));
        Check(graph._success, "strict full VFX dependency graph collection failed; see graph-result.json");
        Value legacy_script = Json(portable_script_document);
        legacy_script.Object().at("_file") = Value(PathUtils::ToUtf8(script_source));
        const String legacy_document = Editor::AutomationJson::Write(legacy_script);
        Write(root, script_document, legacy_document);
        auto source_request = graph_request;
        source_request._output_directory = (root / "graph-script-legacy").wstring();
        const auto legacy_graph = Build::BuildAssetGraphCollector::Collect(source_request);
        const auto legacy_node = std::find_if(legacy_graph._nodes.begin(), legacy_graph._nodes.end(),
                                             [&](const auto &node) { return node._guid == script; });
        const bool portable_input = legacy_node != legacy_graph._nodes.end() && legacy_node->_build_inputs.size() == 1u &&
            legacy_node->_build_inputs.front() == L"Scripts/Package.lua";
        const bool legacy_unchanged = Read(script_document) == legacy_document;
        const fs::path outside_source = root / "outside-script/Actual.lua";
        Write(root, outside_source, lua_source);
        legacy_script.Object().at("_file") = Value(PathUtils::ToUtf8(fs::absolute(outside_source)));
        Write(root, script_document, Editor::AutomationJson::Write(legacy_script));
        source_request._output_directory = (root / "graph-script-outside").wstring();
        const auto outside_graph = Build::BuildAssetGraphCollector::Collect(source_request);
        const bool outside_rejected = !outside_graph._success && std::any_of(outside_graph._diagnostics.begin(), outside_graph._diagnostics.end(),
            [](const auto &diagnostic) { return diagnostic._code == "SCRIPT_SOURCE_UNREADABLE"; });
        legacy_script.Object().at("_file") = Value(PathUtils::ToUtf8(script_source.parent_path() / ".." / "Scripts/Package.lua"));
        Write(root, script_document, Editor::AutomationJson::Write(legacy_script));
        source_request._output_directory = (root / "graph-script-traversal").wstring();
        const auto traversal_graph = Build::BuildAssetGraphCollector::Collect(source_request);
        Write(root, script_document, portable_script_document);
        source_request._output_directory = (root / "graph-script-restored").wstring();
        const auto restored_graph = Build::BuildAssetGraphCollector::Collect(source_request);
        Write(root, root / "script-source-contract.json", Editor::AutomationJson::Write(Value(Body{
            {"legacy_same_domain", Value(legacy_graph._success)}, {"legacy_portable_build_input", Value(portable_input)},
            {"legacy_document_unchanged", Value(legacy_unchanged)}, {"outside_existing_source_rejected", Value(outside_rejected)},
            {"traversal_rejected", Value(!traversal_graph._success)}, {"restored_portable_graph", Value(restored_graph._success)},
            {"lua_bytes_unchanged", Value(Read(script_source) == lua_source)}, {"scope", Value("CPU strict graph and portable package; Lua not executed")}})));
        Check(legacy_graph._success && portable_input && legacy_unchanged,
              "legacy same-domain absolute source is a graph-only portable-input compatibility path");
        Check(fs::is_regular_file(outside_source) && outside_rejected && !traversal_graph._success,
              "strict script declaration analysis rejects an actual outside source and absolute traversal");
        Check(restored_graph._success && Read(script_source) == lua_source,
              "restoring the portable document restores strict graph success without changing source");
        const auto has_edge = [&](const Guid &from, const Guid &to)
        {
            const auto node = std::find_if(graph._nodes.begin(), graph._nodes.end(), [&](const auto &item) { return item._guid == from; });
            return node != graph._nodes.end() && std::any_of(node->_references.begin(), node->_references.end(),
                                                            [&](const auto &reference) { return reference._guid == to; });
        };
        Check(has_edge(scene_guid, script) && has_edge(script, effect) && has_edge(effect, child) && has_edge(child, grandchild) &&
                      has_edge(effect, mesh) && has_edge(effect, texture) && has_edge(effect, material) && has_edge(material, shader_guid) &&
                      has_edge(material, texture), "typed graph must contain all actual Script/VFX/renderer/child dependencies");
        Build::CookRequest cook_request;
        cook_request._project_asset_root = assets.wstring();
        cook_request._project_library_root = (root / "project/Library").wstring();
        cook_request._engine_asset_root = engine_root.wstring();
        cook_request._intermediate_root = (root / "cpu-cook").wstring();
        cook_request._platform = "windows_x64";
        cook_request._configuration = "development";
        const auto cook = Build::CookPipeline::Execute(graph, cook_request);
        Check(cook._success, "real CPU cook failed");
        const auto cooked = [&](const Guid &guid, Build::ECookFormat format)
        {
            return std::any_of(cook._records.begin(), cook._records.end(), [&](const auto &record)
            {
                return record._guid == guid && record._format == format && record._payload_size > 0u &&
                       record._is_cooked == (format != Build::ECookFormat::kDocumentCompat);
            });
        };
        Check(cooked(mesh, Build::ECookFormat::kMeshPayload) && cooked(texture, Build::ECookFormat::kTexturePayload) &&
                      cooked(effect, Build::ECookFormat::kDocumentCompat) && cooked(child, Build::ECookFormat::kDocumentCompat) &&
                      cooked(script, Build::ECookFormat::kDocumentCompat), "typed Mesh/Texture and compatible VFX/Lua cook formats are explicit");
        Build::PackageBuildRequest package_request;
        package_request._project_file_path = graph_request._project_file_path;
        package_request._profile_name = graph_request._profile_name;
        package_request._engine_asset_root = engine_root.wstring();
        package_request._player_path = (suite_root / fs::u8path(suite._player_path)).wstring();
        package_request._engine_config_path = (suite_root / "EngineConfig.json").wstring();
        package_request._output_directory = (root / "package").wstring();
        package_request._build_id = "vfx-package-cpu";
        const auto package = Build::PackageBuilder::Execute(package_request);
        Array package_errors;
        for (const auto &diagnostic : package._diagnostics)
            package_errors.push_back(Diagnostic(diagnostic));
        Write(root, root / "package-result.json", Editor::AutomationJson::Write(Value(Body{{"success", Value(package._success)},
                {"verification", Verification(package._verification)}, {"diagnostics", Value(std::move(package_errors))}})));
        Check(package._success, "real package builder failed; see package-result.json");
        const fs::path package_root = package._package_path;
        CheckOwned(root, package_root);
        Build::PackageManifest manifest;
        const bool manifest_loaded = Build::PackageManifestReader::Load((package_root / "Data/manifest.json").wstring(),
                                                                       (package_root / "Data").wstring(), manifest, error);
        Check(manifest_loaded, error.c_str());
        Check(manifest._runtime_suite_id == suite._suite_id && !manifest._strict_shaders,
              "package retains official Debug suite and compatibility shader policy");
        const auto find_asset = [&](const Guid &guid) -> const Build::PackageAssetRecord &
        {
            const auto found = std::find_if(manifest._assets.begin(), manifest._assets.end(), [&](const auto &asset) { return asset._guid == guid; });
            Check(found != manifest._assets.end(), "package omitted an expected asset");
            return *found;
        };
        for (const Guid &guid : {scene_guid, script, effect, child, grandchild, material, mesh, texture, shader_guid})
            find_asset(guid);
        Check(find_asset(mesh)._format != "document-v1" && find_asset(texture)._format != "document-v1" &&
                      find_asset(effect)._format == "document-v1", "staged payloads retain real typed cook versus VFX document formats");
        Check(fs::is_regular_file(package_root / "Data/Project/Scripts/Package.lua"), "normal Lua source sidecar is staged");
        for (const char *name : {"terrain_height", "terrain_color"})
        {
            const String document_name = String(name) + ".alasset";
            const fs::path source_document = engine_root / "Textures" / document_name;
            const fs::path staged_document = package_root / "Data/Engine/Textures" / document_name;
            AssetDocumentHeader texture_header;
            Check(LoadAssetDocumentHeader(staged_document.wstring(), texture_header) && Guid(texture_header._guid).IsValid() &&
                          texture_header._asset_type == "Ailu::Render::Texture2D", "runtime support stages actual terrain texture metadata");
            Check(Read(staged_document) == Read(source_document), "runtime terrain texture documents retain exact source bytes");
            Check(fs::is_regular_file(staged_document.parent_path() / (String(name) + ".png")), "runtime terrain texture source PNG is staged");
        }
        Check(Read(package_root / "Data/Project/Shaders/hlsl/vfx_particle.hlsl") == shader_source,
              "registered project Shader stages the exact actual VFX source, not a substitute shader");
        for (const char *include_file : {"common.hlsli", "cbuffer.hlsli", "constants.hlsli", "sampler.hlsli", "bindless.hlsli"})
            Check(Read(package_root / "Data/Engine/Shaders/hlsl" / include_file) == Read(engine_root / "Shaders/hlsl" / include_file),
                  "compatibility package preserves actual engine shader include content and structure");
        const fs::path project = root / "project", unavailable = root / "project-unavailable";
        CheckOwned(root, project);
        CheckOwned(root, unavailable);
        Check(!fs::exists(unavailable), "source-free relocation destination is fresh");
        fs::rename(project, unavailable);
        try
        {
            const auto positive = Build::PackageVerifier::Verify(package_root.wstring());
            Write(root, root / "sourcefree-positive.json", Editor::AutomationJson::Write(Verification(positive)));
            Check(positive._success && positive._runtime == "not_run" && positive._runtime_suite_id == suite._suite_id,
                  "independent Verify must pass with the owned source project unavailable and leave Player unverified");
            const fs::path manifest_path = package_root / "Data/manifest.json";
            const String manifest_bytes = Read(manifest_path);
            const fs::path effect_path = package_root / "Data" / fs::u8path(find_asset(effect)._payload);
            const String effect_bytes = Read(effect_path);
            const Guid missing("d10fc288-2266-441f-8528-369a0d680fb3");
            Array negative_results;
            bool all_rejected = true;
            const auto negative = [&](const char *name, auto mutate)
            {
                VfxEffectDesc description = root_desc;
                mutate(description);
                auto document = Json(effect_bytes);
                document.Object().at("_body") = Value(EncodeVfxEffect(description));
                // Intentional semantic corruption of an isolated package, never a published authoring asset.
                Write(root, effect_path, Editor::AutomationJson::Write(document));
                auto changed_manifest = Json(manifest_bytes);
                u64 size = 0u;
                const String hash = Build::PackageManifestReader::HashFile(effect_path.wstring(), &size);
                for (auto &asset : changed_manifest.Object().at("assets").Array())
                {
                    if (asset.AsObject().at("guid").AsString() != effect.ToString())
                        continue;
                    asset.Object().at("size") = Value(size);
                    asset.Object().at("hash") = Value(hash);
                    for (auto &file : asset.Object().at("files").Array())
                    {
                        if (file.AsObject().at("path").AsString() != find_asset(effect)._payload)
                            continue;
                        file.Object().at("size") = Value(size);
                        file.Object().at("hash") = Value(hash);
                    }
                }
                Write(root, manifest_path, Editor::AutomationJson::Write(changed_manifest));
                const auto result = Build::PackageVerifier::Verify(package_root.wstring());
                const bool rejected = !result._success && result._structure == "passed" && result._runtime_suite == "passed" &&
                                      result._dependencies == "failed" && result._runtime == "not_run";
                negative_results.emplace_back(Body{{"case", Value(name)}, {"expected_semantic_rejection", Value(rejected)},
                                                   {"verification", Verification(result)}});
                all_rejected &= rejected;
                Write(root, effect_path, effect_bytes);
                Write(root, manifest_path, manifest_bytes);
            };
            negative("child-missing", [&](auto &description) { description._events.front()._child_asset_guid = missing; });
            negative("child-wrong-type", [&](auto &description) { description._events.front()._child_asset_guid = mesh; });
            negative("child-cycle", [&](auto &description) { description._events.front()._child_asset_guid = effect; });
            negative("renderer-mesh-missing", [&](auto &description) { description._emitters.front()._renderers.back()._mesh_guid = missing; });
            negative("renderer-mesh-wrong-type", [&](auto &description) { description._emitters.front()._renderers.back()._mesh_guid = texture; });
            negative("renderer-texture-missing", [&](auto &description) { description._emitters.front()._renderers.front()._texture_guid = missing; });
            negative("renderer-material-missing", [&](auto &description) { description._emitters.front()._renderers.front()._material_guid = missing; });
            const auto restored = Build::PackageVerifier::Verify(package_root.wstring());
            Check(Read(effect_path) == effect_bytes && Read(manifest_path) == manifest_bytes && restored._success,
                  "semantic negatives restore exact original package bytes and verified status");
            Write(root, root / "VfxPackageSmoke-report.json", Editor::AutomationJson::Write(Value(Body{
                    {"status", Value(all_rejected ? "PASS_CPU_PACKAGE_SOURCEFREE" : "FAIL_SEMANTIC_DEPENDENCY_VALIDATION")},
                    {"runtime", Value("NOT_RUN")}, {"graphics", Value("NOT_INITIALIZED")}, {"suite_id", Value(suite._suite_id)},
                    {"suite_path", Value(suite_root.generic_string())}, {"engine_resource_root", Value(engine_root.generic_string())},
                    {"source_shader_guid", Value(source_shader_guid.ToString())}, {"registered_shader_guid", Value(shader_guid.ToString())},
                    {"shader_policy", Value("compatibility")}, {"runtime_configuration", Value("Debug")},
                    {"profile_configuration", Value("development")}, {"source_project_unavailable", Value(!fs::exists(project))},
                    {"effect_guid", Value(effect.ToString())}, {"child_guid", Value(child.ToString())}, {"mesh_guid", Value(mesh.ToString())},
                    {"texture_guid", Value(texture.ToString())}, {"material_guid", Value(material.ToString())},
                    {"graph_nodes", Value(static_cast<u64>(graph._nodes.size()))}, {"cook_records", Value(static_cast<u64>(cook._records.size()))},
                    {"positive", Verification(positive)}, {"negative_cases", Value(std::move(negative_results))},
                    {"restored", Verification(restored)}})));
            Check(all_rejected, "semantic dependency validation gap; preserve report and do not accept package gate");
        }
        catch (...)
        {
            CheckOwned(root, project);
            CheckOwned(root, unavailable);
            fs::rename(unavailable, project);
            throw;
        }
        CheckOwned(root, project);
        CheckOwned(root, unavailable);
        fs::rename(unavailable, project);
    }
}
