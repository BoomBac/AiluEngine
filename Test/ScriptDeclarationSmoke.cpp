#include "Framework/Script/ScriptDeclarations.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace
{
    using namespace Ailu;
    u32 s_checks = 0u;
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
        ++s_checks;
    }
    bool Diagnostic(const ScriptDeclarationAnalysis &analysis, StringView code)
    {
        return std::any_of(analysis._diagnostics.begin(), analysis._diagnostics.end(),
                           [&](const auto &diagnostic) { return diagnostic._code == code; });
    }
}

int main()
{
    using namespace Ailu;
    try
    {
        const auto ordinary = AnalyzeScriptDeclarations("local M = {}\nfunction M:on_create() error('must not execute') end\nreturn M\n");
        Require(!ordinary._has_dynamic_resources && ordinary._resources.empty(), "ordinary resource-free Lua is statically closed without execution");
        const auto simple = AnalyzeScriptDeclarations(R"(-- @property
M.hud = Widget('project://Widgets/HUD.alasset')
-- @property
M.actions = InputAction('10000000-0000-0000-0000-000000000001')
local menu = Widget('project://Widgets/Menu.alasset')
ui.create_widget(self.hud)
ui.create_widget(M.hud.path)
ui.create_widget(menu.path)
input:load_action_asset(self.actions.path)
return M
)");
        Require(simple._properties.size() == 2u && simple._resources.size() == 3u,
                "only marked declarations become properties; all fixed constructors become edges");
        Require(!simple._has_dynamic_resources && simple._diagnostics.empty(), "typed variables and path access satisfy both supported loaders");
        Require(simple._properties[0]._name == "hud" && simple._properties[0]._asset_type == "WidgetAsset" && simple._properties[0]._is_asset,
                "Widget property exposes its real asset type suffix");
        Require(simple._properties[1]._asset_type == "InputActionAsset" && simple._resources[1]._line == 4u,
                "InputAction GUID declaration retains type and source line");
        const auto empty = AnalyzeScriptDeclarations("-- @property\nM.page = Widget()\nui.create_widget(self.page.path)\n");
        Require(empty._properties.size() == 1u && empty._properties[0]._reference.empty() && empty._resources.empty() && !empty._has_dynamic_resources,
                "empty typed property remains assignable without creating a false dependency");
        for (const auto &[constructor, suffix] : {std::pair{"Sprite", "Sprite"}, {"Texture2D", "Texture2D"}, {"Material", "Material"},
                 {"Mesh", "Mesh"}, {"SkeletonMesh", "SkeletonMesh"}, {"AnimationClip", "AnimationClip"}, {"AudioClip", "AudioClip"},
                 {"Script", "ScriptAsset"}, {"Prefab", "PrefabAssetDocument"}, {"Widget", "WidgetAsset"}, {"InputAction", "InputActionAsset"}})
        {
            const auto typed = AnalyzeScriptDeclarations("-- @property\nM.value = " + String(constructor) + "('project://A.alasset')\n");
            Require(typed._resources.size() == 1u && typed._resources.front()._asset_type == suffix && !typed._has_dynamic_resources,
                    "every supported constructor maps to its persisted type suffix");
        }
        const auto fake = AnalyzeScriptDeclarations(R"lua(local message = "-- @property M.fake = Widget('project://fake')"
-- not a marker: @property
M.number = 7
--[==[
-- @property
M.commented = Widget('project://commented')
ui.create_widget(computed())
]==]
local text = [=[
-- @property
M.string = Widget('project://string')
input:load_action_asset(computed())
]=]
return M
)lua");
        Require(fake._properties.empty() && fake._resources.empty() && !fake._has_dynamic_resources,
                "quoted text, long strings and nested-level long comments cannot forge property markers or resource calls");
        const auto multiline = AnalyzeScriptDeclarations(R"lua(-- @property
M.hud =
  Widget -- comment between constructor and call
  (
    -- not an argument
    'project:\x2f\047Widgets/HUD.alasset'
  ) -- asset
ui.create_widget(
  self.hud.path -- argument comment
)
)lua");
        Require(multiline._resources.size() == 1u && multiline._resources[0]._reference == "project://Widgets/HUD.alasset" &&
                !multiline._has_dynamic_resources, "multiline constructors and loaders decode Lua hex and decimal escapes");
        Require(multiline._properties.size() == 1u && multiline._properties[0]._line == 2u && multiline._properties[0]._type_hint == "asset",
                "multiline property retains declaration line and trailing type hint");
        const auto unicode = AnalyzeScriptDeclarations(R"lua(local panel = Widget('project://UI/\u{754c}\u{9762}.alasset'))lua");
        Require(unicode._resources.size() == 1u && unicode._resources[0]._reference == "project://UI/\xe7\x95\x8c\xe9\x9d\xa2.alasset",
                "Lua Unicode escapes decode to UTF-8 without invoking Lua");
        const auto long_literal = AnalyzeScriptDeclarations("local page = Widget([=[project://UI/Page.alasset]=])\n");
        Require(long_literal._resources.size() == 1u && !long_literal._has_dynamic_resources, "Lua long-string literal argument is a static reference");
        const auto embedded = AnalyzeScriptDeclarations("local mat=Material('10000000-0000-0000-0000-000000000001:EmbeddedMaterial:source:123')\n");
        Require(embedded._resources.size() == 1u && embedded._resources[0]._asset_type == "Material" && !embedded._has_dynamic_resources,
                "owner-derived embedded material identity remains a typed candidate for registry validation");
        const auto loads = AnalyzeScriptDeclarations(R"(ui.create_widget('project://UI/HUD.alasset')
input:load_action_asset('10000000-0000-0000-0000-000000000002')
)");
        Require(loads._resources.size() == 2u && loads._resources[0]._asset_type == "WidgetAsset" &&
                loads._resources[1]._asset_type == "InputActionAsset" && !loads._has_dynamic_resources,
                "literal loader arguments become typed static resources");
        const auto qualified = AnalyzeScriptDeclarations(
            "-- @property\nM.page=ScriptAssetValue.widget('project://UI/A.alasset')\n"
            "local actions=ScriptAssetValue.input_action('10000000-0000-0000-0000-000000000001')\n"
            "ui.create_widget(self.page.path)\ninput:load_action_asset(actions.path)\n");
        Require(qualified._properties.size() == 1u && qualified._resources.size() == 2u &&
                qualified._resources[0]._asset_type == "WidgetAsset" && qualified._resources[1]._asset_type == "InputActionAsset" &&
                !qualified._has_dynamic_resources, "qualified ScriptAssetValue factories share global constructor and typed loader semantics");
        const auto qualified_dynamic = AnalyzeScriptDeclarations("local page=ScriptAssetValue.widget(prefix .. suffix)\n");
        Require(qualified_dynamic._has_dynamic_resources && Diagnostic(qualified_dynamic, "SCRIPT_RESOURCE_NONLITERAL"),
                "nonliteral qualified factory arguments cannot silently certify a closed resource set");
        const auto unexposed = AnalyzeScriptDeclarations(
            "-- @property\nlocal page=Widget('project://UI/A.alasset')\n-- @property\nactions=InputAction()\n");
        Require(unexposed._properties.empty() && unexposed._resources.size() == 1u && !unexposed._has_dynamic_resources &&
                Diagnostic(unexposed, "SCRIPT_PROPERTY_DECLARATION_UNSUPPORTED"),
                "local and bare-global markers retain fixed edges without inventing Inspector override fields");
        const auto nested_property = AnalyzeScriptDeclarations(
            "-- @property\nM.settings.hud=Widget('project://UI/A.alasset')\n-- @property\nM.page=Widget()\n");
        Require(nested_property._properties.size() == 1u && nested_property._properties.front()._name == "page" &&
                nested_property._resources.size() == 1u && nested_property._resources.front()._reference == "project://UI/A.alasset" &&
                !nested_property._has_dynamic_resources && Diagnostic(nested_property, "SCRIPT_PROPERTY_DECLARATION_UNSUPPORTED"),
                "nested member declarations retain resource edges while only direct module fields appear in Inspector");
        const auto member_names = AnalyzeScriptDeclarations(
            "M.Material=Material('project://M.alasset')\nM.Widget=Widget()\nfunction M:Widget() return self.Widget end\n");
        Require(member_names._resources.size() == 1u && !member_names._has_dynamic_resources,
                "module field and method names do not redefine global resource constructors");
        for (const char *factory : {"sprite", "texture2d", "material", "mesh", "skeleton_mesh", "animation_clip", "audio_clip", "script", "prefab"})
        {
            const auto qualified_empty = AnalyzeScriptDeclarations("-- @property\nM.value=ScriptAssetValue." + String(factory) + "()\n");
            Require(qualified_empty._properties.size() == 1u && qualified_empty._properties[0]._is_asset &&
                    qualified_empty._resources.empty() && !qualified_empty._has_dynamic_resources,
                    "all existing qualified factories retain empty typed properties");
        }
        for (const char *source : {"local p = Widget(path)\n", "local p = Widget('project://UI/' .. name)\n",
                 "local p = Widget('project://UI/A.alasset')\n .. suffix\n", "local p = Widget(make_path())\n",
                 "local p = Widget('project://UI/A.alasset', 2)\n", "local p = Widget('arbitrary relative path')\n",
                 "local p = Widget('00000000-0000-0000-0000-000000000000')\n"})
        {
            const auto dynamic = AnalyzeScriptDeclarations(source);
            Require(dynamic._has_dynamic_resources && Diagnostic(dynamic, "SCRIPT_RESOURCE_NONLITERAL"),
                    "nonliteral, concatenated, extra or invalid constructor arguments require dynamic handling");
        }
        for (const char *source : {"ui.create_widget('project://UI/' .. name)\n", "ui.create_widget(self.undeclared)\n",
                 "input:load_action_asset(resolve())\n", "ui.create_widget(nil)\n", "ui.create_widget()\n",
                 "local p = InputAction()\nui.create_widget(p.path)\n", "ui.create_widget(Widget('project://UI/A.alasset'))\n"})
        {
            const auto dynamic = AnalyzeScriptDeclarations(source);
            Require(dynamic._has_dynamic_resources && Diagnostic(dynamic, "SCRIPT_RESOURCE_LOAD_DYNAMIC"),
                    "unsupported or mismatched loader expressions cannot claim a static resource closure");
        }
        const auto conflict = AnalyzeScriptDeclarations("local page=Widget('project://A.alasset')\npage=Widget('project://B.alasset')\n");
        Require(conflict._has_dynamic_resources && Diagnostic(conflict, "SCRIPT_RESOURCE_DECLARATION_CONFLICT"),
                "contradictory assignments retain a source diagnostic");
        const auto same = AnalyzeScriptDeclarations("local page=Widget('project://A.alasset')\npage=Widget('project://A.alasset')\n");
        Require(!same._has_dynamic_resources, "identical repeated resource declaration does not create a conflict");
        const auto commented_continuation = AnalyzeScriptDeclarations(
            "local page=Widget('project://A.alasset')\n-- a separate line comment\n.. suffix\n");
        Require(commented_continuation._has_dynamic_resources && Diagnostic(commented_continuation, "SCRIPT_RESOURCE_NONLITERAL"),
                "an intervening line comment cannot hide a continued dynamic constructor expression");
        for (const char *source : {"local page=Widget('project://A.alasset')\nfunction M:open(page)\nui.create_widget(page.path)\nend\n",
                 "function M:open(Widget)\nlocal page=Widget('project://A.alasset')\nui.create_widget(page.path)\nend\n",
                 "local Widget=custom_constructor\nlocal page=Widget('project://A.alasset')\n",
                 "Widget=custom_constructor\nlocal page=Widget('project://A.alasset')\n",
                 "function M:open(ui)\nui.create_widget('project://A.alasset')\nend\n"})
        {
            const auto shadowed = AnalyzeScriptDeclarations(source);
            Require(shadowed._has_dynamic_resources && Diagnostic(shadowed, "SCRIPT_RESOURCE_SHADOWED"),
                    "parameter and constructor shadowing cannot certify a closed resource set");
        }
        const auto reassigned = AnalyzeScriptDeclarations("local page=Widget('project://A.alasset')\npage=compute()\nui.create_widget(page)\n");
        Require(reassigned._has_dynamic_resources && Diagnostic(reassigned, "SCRIPT_RESOURCE_DECLARATION_CONFLICT"),
                "overwriting a typed resource invalidates its supported loader use");
        const auto ambiguous = AnalyzeScriptDeclarations("A.page=Widget()\nB.page=Widget()\nui.create_widget(self.page)\n");
        Require(ambiguous._has_dynamic_resources, "ambiguous self property aliases are not resolved arbitrarily");
        const auto scalar = AnalyzeScriptDeclarations(R"(-- @property
M.count = 3
-- @property
M.speed = -3.0
-- @property
M.title = 'hello\nworld'
-- @property
M.enabled = true
-- @property
M.offset = Vector2(2, -4)
-- @property
M.tint = Color(1, .5, 0, 1)
-- @property
M.target = nil -- entity
-- @property
M.custom = side_effect() -- float
)");
        Require(scalar._properties.size() == 8u && scalar._resources.empty() && !scalar._has_dynamic_resources,
                "scalar defaults and an unsupported scalar expression never execute or invent resource edges");
        Require(scalar._properties[0]._type_hint == "int" && scalar._properties[1]._type_hint == "float" &&
                scalar._properties[2]._type_hint == "string" && scalar._properties[3]._type_hint == "bool",
                "scalar literal inference preserves integer, float, string and boolean types");
        Require(scalar._properties[4]._type_hint == "vec2" && scalar._properties[5]._type_hint == "color" &&
                scalar._properties[6]._type_hint == "entity", "vector/color inference and explicit type hints remain available to Inspector");
        Require(scalar._properties[2]._default_value == "'hello\\nworld'" && scalar._properties[7]._default_value.empty() &&
                Diagnostic(scalar, "SCRIPT_PROPERTY_DEFAULT_UNSUPPORTED"), "only supported literal RHS defaults are exposed without Lua execution");
        const auto delimiters = AnalyzeScriptDeclarations("-- @property\nM.text = 'local'\n-- @property\nM.other = ')'\n");
        Require(delimiters._properties.size() == 2u && !delimiters._has_dynamic_resources, "string contents cannot become structural Lua tokens");
        for (const char *source : {"local p=Widget('project://bad\\q')\n", "local text=[==[unterminated\n", "--[=[unterminated comment\n"})
        {
            const auto malformed = AnalyzeScriptDeclarations(source);
            Require(malformed._has_dynamic_resources && Diagnostic(malformed, "SCRIPT_DECLARATION_LEX_INVALID"),
                    "malformed lexical input fails conservatively with a line diagnostic");
        }
        const auto bom = AnalyzeScriptDeclarations("\xef\xbb\xbf#!/usr/bin/lua\n-- @property\nM.page=Widget()\n");
        Require(bom._properties.size() == 1u && bom._properties[0]._line == 3u, "BOM and interpreter line preserve source line accounting");
        std::cout << "ScriptDeclarationSmoke PASS (" << s_checks << " checks)\n";
        return 0;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "ScriptDeclarationSmoke FAIL after " << s_checks << " checks: " << exception.what() << '\n';
        return 1;
    }
}
