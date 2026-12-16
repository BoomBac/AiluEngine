#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Math/Guid.h"
#include "Render/Mesh.h"
#include "Scene/Components/ScriptComponents.h"
#include "Framework/Common/ThreadPool.h"
#include "Objects/Object.h"
#include "Assets/AssetEditor.h"
#include "Assets/ScriptAsset.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Script/ScriptSystem.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "Input/InputActionAsset.h"

#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    Vector<String> s_checks;

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
        s_checks.emplace_back(message);
    }

    void Write(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output.good()) throw std::runtime_error("Cannot write fixture: " + path.string());
    }

    void InitializeResources(const fs::path &root)
    {
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Require(AssetSystem::Get().Initialize(config) == 0 && AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject),
                "real CPU-only ResourceMgr initialized with a normal project index");
    }

    void Shutdown()
    {
        if (auto *scripts = ScriptSystem::TryGet(); scripts != nullptr)
        {
            scripts->Finalize();
            ScriptSystem::Shutdown();
        }
        if (auto *resources = AssetSystem::TryGet(); resources != nullptr)
        {
            resources->BeginShutdown();
            resources->Drain();
            resources->ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
    }

    ECS::ScriptPropertyData &Property(ECS::ScriptComponent &component, StringView name)
    {
        const auto found = std::find_if(component._properties.begin(), component._properties.end(),
                                        [&](const auto &property) { return property._name == name; });
        if (found == component._properties.end()) throw std::runtime_error("Missing synchronized property: " + String(name));
        return *found;
    }

    bool Near(f32 left, f32 right) { return std::abs(left - right) < 0.0001f; }

    Guid RegisterMeshMetadata(const String &uri, const Type *type)
    {
        MeshAssetDocument document;
        const Guid guid = Guid::Generate();
        document._header._guid = guid.ToString();
        document._header._asset_type = type->FullName();
        document._header._asset_name = "MetadataOnlyMesh";
        const fs::path path = AssetSystem::GetResSysPath(uri);
        fs::create_directories(path.parent_path());
        JsonArchive archive;
        for (const auto &property : document.GetType()->GetProperties()) property.Serialize(&document, archive);
        Require(archive.Save(path.wstring()), "real MeshAssetDocument fixture saved with its concrete reflected type");
        const auto asset = AssetSystem::Get().Authoring().RegisterDocument(uri, type);
        Require(asset._success && !AssetSystem::Get().GetHandle<Object>(guid).ResolveMutableSnapshot(), "Mesh metadata fixture registered without instantiating Mesh or SkeletonMesh");
        return asset._guid;
    }
}

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    if (argc != 2) return 2;
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || fs::exists(root)) return 2;
    fs::create_directories(root / "EngineRes");
    fs::create_directories(root / "project/Assets/Scripts");
    fs::create_directories(root / "project/Library");
    fs::current_path(root);
    Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
    LogMgr::Init();
    Allocator::Init();
    TimeMgr::Init();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    String failure;
    try
    {
        InitializeResources(root);
        auto &resources = AssetSystem::Get();
        const String page_a_uri = "project://Widgets/PageA.alasset";
        const String page_b_uri = "project://Widgets/PageB.alasset";
        const String input_uri = "project://Input/Actions.alasset";
        const auto page_a = resources.Authoring().CreateAndSave(page_a_uri, MakeRef<WidgetAsset>("PageA"));
        const auto page_b = resources.Authoring().CreateAndSave(page_b_uri, MakeRef<WidgetAsset>("PageB"));
        const auto input = resources.Authoring().CreateAndSave(input_uri, MakeRef<InputActionAsset>("Actions"));
        Require(page_a._success && page_b._success && input._success, "real Widget and Input targets created through common asset authoring");
        const Guid page_a_guid = page_a._guid;
        const Guid page_b_guid = page_b._guid;
        const Guid input_guid = input._guid;
        const Guid skinned_mesh = RegisterMeshMetadata("project://Meshes/Skinned.alasset", Render::SkeletonMesh::StaticType());
        const Guid static_mesh = RegisterMeshMetadata("project://Meshes/Static.alasset", Render::Mesh::StaticType());
        Require(resources.Authoring().SaveDatabase(EAssetDomain::kProject), "Mesh metadata-only targets use the ordinary persistent project index");
        ScriptSystem::Init();
        auto &scripts = ScriptSystem::Get();
        Require(scripts.Initialize() == 0 && scripts.IsEnabled(), "real Lua ScriptSystem initialized without Application or a GPU scene");
        Require(scripts.RunString(R"lua(
local names = {'Sprite','Texture2D','Material','Mesh','SkeletonMesh','AnimationClip','AudioClip','Script','Prefab','Widget','InputAction'}
local methods = {'sprite','texture2d','material','mesh','skeleton_mesh','animation_clip','audio_clip','script','prefab','widget','input_action'}
for i,name in ipairs(names) do
    local value = _G[name]()
    assert(value.valid == false, name .. '() must remain an empty typed reference')
    assert(value.path == nil and value.guid == nil and value._guid == nil and value._asset_type == nil)
    local method_value = ScriptAssetValue[methods[i]]()
    assert(method_value.valid == false and method_value.path == nil and method_value.guid == nil)
end
reference_top_level_counter = 0
)lua", "empty_asset_factories"), "all eleven global and ScriptAssetValue factories retain their no-argument form without loading textures");
        const String factory_script =
            "reference_widget=Widget('" + page_a_uri + "')\n" +
            "reference_actions=InputAction('" + input_guid.ToString() + "')\n" +
            "reference_alias_widget=ScriptAssetValue.widget('" + page_b_uri + "')\n" +
            "reference_alias_actions=ScriptAssetValue.input_action('" + input_guid.ToString() + "')\n" +
            "for _,value in ipairs({reference_widget,reference_actions,reference_alias_widget,reference_alias_actions}) do\n" +
            " assert(value.valid and value.path==nil and value.guid==nil and value._guid==nil and value._asset_type==nil)\n" +
            " assert(value.get_path==nil and value.get_guid==nil)\nend\n";
        Require(scripts.RunString(factory_script, "typed_reference_factories"),
                "Widget URI/InputAction GUID and both ScriptAssetValue aliases remain valid opaque Lua handles");
        Require(scripts.RunString("reference_derived_mesh=Mesh('project://Meshes/Skinned.alasset')\n"
                                  "assert(reference_derived_mesh.valid and reference_derived_mesh.guid==nil)\n"
                                  "assert(not pcall(function() SkeletonMesh('project://Meshes/Static.alasset') end))\n",
                                  "derived_mesh_factories"),
                "Lua Mesh factory accepts SkeletonMesh metadata while the reverse SkeletonMesh-to-Mesh assignment is rejected");
        Require(ScriptAssetValue::FromReference("Mesh", "project://Meshes/Skinned.alasset")._guid == skinned_mesh &&
                !resources.GetHandle<Object>(skinned_mesh).ResolveMutableSnapshot() && !resources.GetHandle<Object>(static_mesh).ResolveMutableSnapshot(),
                "native base Mesh reference retains the concrete SkeletonMesh GUID without loading either mesh");
        Require(ScriptAssetValue::FromReference("WidgetAsset", page_a_uri)._guid == page_a_guid &&
                ScriptAssetValue::FromReference("InputActionAsset", input_guid.ToString())._guid == input_guid,
                "native typed factories resolve URI/GUID identity while Lua handles remain opaque");
        Require(scripts.RunString("local hud=ui.create_widget(reference_widget)\nassert(hud.valid==false)\n"
                                  "assert(input:load_action_asset(reference_actions)==false)\n", "typed_reference_consumers"),
                "typed Widget/Input loader overloads safely return invalid/false without Application or GPU initialization");
        const String bad_factories =
            "assert(not pcall(function() Widget('project://Widgets/Missing.alasset') end))\n" +
            String("assert(not pcall(function() Widget('") + input_uri + "') end))\n" +
            "assert(not pcall(function() InputAction('" + page_a_guid.ToString() + "') end))\n" +
            "assert(not pcall(function() Widget('" + page_a_uri + "' .. string.char(0)) end))\n" +
            "assert(not pcall(function() ScriptAssetValue.input_action('missing-guid') end))\n";
        Require(scripts.RunString(bad_factories, "rejected_reference_factories"),
                "NUL, missing URI/GUID and wrong asset types are rejected by real Lua reference factories");

        const fs::path source_path = root / "project/Assets/Scripts/Defaults.lua";
        const auto source = [&](const String &page_default, const String &empty_default)
        {
            return String("reference_top_level_counter = (reference_top_level_counter or 0) + 1\nlocal M={}\n") +
                "-- @property\nM.page=Widget(" + page_default + ")\n" +
                "-- @property\nM.actions=ScriptAssetValue.input_action('" + input_guid.ToString() + "')\n" +
                "-- @property\nM.empty_page=Widget(" + empty_default + ")\n" +
                "-- @property\nM.legacy_page=Widget('" + page_a_uri + "')\n" +
                R"lua(-- @property
M.enabled=false
-- @property
M.count=- 7
-- @property
M.speed=- 2.5
-- @property
M.title='\u{754c}\u{9762}\nline'
-- @property
M.long_text=[==[
long -- @property
literal text
]==]
-- @property
M.offset=Vec2(1, -- numeric comment
 - 2)
-- @property
M.direction=Vector3(-1, 2, 3)
-- @property
M.tint=Color(1, .5, 0, 1)
error('static inspection must not execute this valid Lua chunk')
return M
)lua";
        };
        const String initial_source = source("'" + page_a_uri + "'", "");
        String syntax_error;
        Require(scripts.ValidateScriptSource(initial_source, "static_defaults", syntax_error),
                "fixture is valid Lua, including its unexecuted top-level error");
        Require(scripts.GetGlobalInt("reference_top_level_counter", -1) == 0, "compile-only validation leaves the top-level counter untouched");
        Write(source_path, initial_source);
        const auto script = resources.Authoring().CreateAndSave("project://Scripts/Defaults.alasset", MakeRef<ScriptAsset>("project://Scripts/Defaults.lua"));
        Require(script._success && scripts.GetGlobalInt("reference_top_level_counter", -1) == 0,
                "common Script asset creation derives references without running source top-level code");
        ECS::ScriptComponent component(script._guid);
        ECS::ScriptPropertyData legacy;
        legacy._name = "legacy_page";
        legacy._type = ECS::EScriptPropertyType::kAsset;
        legacy._guid_value = page_b_guid;
        legacy._asset_type = "Widget";
        Require(legacy._is_override, "legacy property without an explicit flag defaults to an authored override");
        component._properties.emplace_back(legacy);
        Require(scripts.SynchronizeComponentProperties(component), "Inspector synchronization reads safe static declarations from a real ScriptAsset");
        Require(scripts.GetGlobalInt("reference_top_level_counter", -1) == 0 && component._properties.size() == 12u,
                "all four typed fields and eight scalar fields remain visible despite the unexecuted top-level error");
        Require(Property(component, "page")._guid_value == page_a_guid && !Property(component, "page")._is_override &&
                Property(component, "actions")._guid_value == input_guid && !Property(component, "actions")._is_override,
                "new typed properties start from source defaults with override false");
        Require(Property(component, "empty_page")._guid_value.IsEmpty() && !Property(component, "empty_page")._is_override,
                "empty typed constructor appears as an unassigned source default");
        Require(Property(component, "legacy_page")._guid_value == page_b_guid && Property(component, "legacy_page")._is_override &&
                !Property(component, "legacy_page")._is_orphan, "legacy authored reference survives a conflicting source default");
        Require(!Property(component, "enabled")._bool_value && Property(component, "count")._int_value == -7 &&
                Near(Property(component, "speed")._float_value, -2.5f), "boolean and spaced negative numeric defaults decode without executing Lua");
        Require(Property(component, "title")._string_value == "\xe7\x95\x8c\xe9\x9d\xa2\nline" &&
                Property(component, "long_text")._string_value == "long -- @property\nliteral text\n",
                "Unicode escapes and long string literals retain their exact static string values");
        const auto &offset = Property(component, "offset")._vector_value;
        const auto &direction = Property(component, "direction")._vector_value;
        const auto &tint = Property(component, "tint")._vector_value;
        Require(Near(offset[0], 1.0f) && Near(offset[1], -2.0f) && Near(direction[0], -1.0f) && Near(direction[2], 3.0f) &&
                Near(tint[1], 0.5f) && Near(tint[3], 1.0f), "Vec/Vector/Color static numeric defaults accept whitespace and inline comments");

        Property(component, "page")._guid_value = page_b_guid;
        Property(component, "page")._is_override = true;
        Write(source_path, source("'" + page_a_uri + "'", "'" + page_b_uri + "'"));
        Require(scripts.SynchronizeComponentProperties(component) && Property(component, "empty_page")._guid_value == page_b_guid &&
                !Property(component, "empty_page")._is_override, "non-overridden empty field follows a new source default B");
        Require(Property(component, "page")._guid_value == page_b_guid && Property(component, "page")._is_override,
                "manually authored override B survives source default A");
        Write(source_path, source("", ""));
        Require(scripts.SynchronizeComponentProperties(component) && Property(component, "empty_page")._guid_value.IsEmpty() &&
                !Property(component, "empty_page")._is_override, "non-overridden typed field clears when its source constructor becomes empty");
        Require(Property(component, "page")._guid_value == page_b_guid && Property(component, "page")._is_override &&
                Property(component, "legacy_page")._guid_value == page_b_guid && Property(component, "legacy_page")._is_override,
                "new and legacy authored overrides survive source default removal");
        Require(scripts.GetGlobalInt("reference_top_level_counter", -1) == 0,
                "all static Inspector synchronizations preserve the zero top-level execution counter");
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "FAIL: " << failure << '\n';
    }
    Shutdown();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(failure.empty());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("checks"); writer.Uint64(s_checks.size());
    writer.Key("scope"); writer.String("CPU ResourceMgr/Lua factories/static Inspector synchronization; no Application, GPU scene or texture resource load");
    writer.Key("details"); writer.StartArray();
    for (const auto &check : s_checks) writer.String(check.c_str());
    writer.EndArray(); writer.EndObject();
    Write(root / "report.json", String(buffer.GetString(), buffer.GetSize()));
    std::cout << "ScriptAssetReferenceSmoke " << (failure.empty() ? "PASS" : "FAIL") << " (" << s_checks.size() << " checks)\n";
    return failure.empty() ? 0 : 1;
}
