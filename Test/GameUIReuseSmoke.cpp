#include "AssetHandlerFixture.h"
#include "Objects/Type.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetHandlers.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/WidgetEditing.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace Ailu;

namespace
{
    namespace fs = std::filesystem;
    Vector<String> s_checks;

    void Check(bool condition, const char *message)
    {
        std::ofstream("checks.txt", std::ios::app) << (condition ? "PASS " : "FAIL ") << message << std::endl;
        if (!condition)
        {
            throw std::runtime_error(message);
        }
        s_checks.emplace_back(message);
    }

    String Json(const rapidjson::Value &value)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        value.Accept(writer);
        return {buffer.GetString(), buffer.GetSize()};
    }

    rapidjson::Document Body(const WidgetAsset &asset)
    {
        const String body = SerializeWidgetAuthoringBody(asset);
        rapidjson::Document document;
        document.Parse(body.data(), body.size());
        return document;
    }

    String Slot(const WidgetAsset &asset)
    {
        auto body = Body(asset);
        return Json(body["_root"]["_children"][0]["_slot_obj"]);
    }

    void CollectGuids(const UI::UIElement *element, std::set<Guid> &guids)
    {
        Check(element != nullptr && element->GuidValue().IsValid() && guids.insert(element->GuidValue()).second,
            "copied tree contains valid unique element identities");
        for (const auto &child : element->GetChildren())
        {
            CollectGuids(child.get(), guids);
        }
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        return 2;
    }
    const fs::path root = fs::absolute(argv[1]);
    if (!root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/") || fs::exists(root))
    {
        return 2;
    }
    fs::create_directories(root);
    fs::current_path(root);
    LogMgr::Init();
    Allocator::Init();
    Enum::InitTypeInfo();
    String failure;
    int exit_code = 0;
    try
    {
        Core::ThreadPool workers(2u, "GameUIReuseFixture");
        AssetSystem resources;
        auto source = MakeRef<WidgetAsset>("ReusableControls");
        auto *source_button = source->Root()->AddChild<UI::Button>("Inventory row");
        auto *source_label = source->Root()->AddChild<UI::Text>("Title preset");
        source_label->GetStyleOverride().SetFontSize(26.0f);
        source_label->GetStyleOverride().SetContentColor(Color(0.2f, 0.8f, 0.3f, 1.0f));
        UI::UIControlVisual normal, hovered;
        normal._content_color = Color(0.2f, 0.6f, 0.8f, 1.0f);
        hovered._content_color = Color(0.9f, 0.7f, 0.1f, 1.0f);
        source_button->GetStyleOverride().SetNormal(normal);
        source_button->GetStyleOverride().SetHovered(hovered);
        auto destination = MakeRef<WidgetAsset>("Inventory");
        auto *target_label = destination->Root()->AddChild<UI::Text>("Local label");
        target_label->GetStyleOverride().SetContentColor(Color(0.9f, 0.1f, 0.2f, 1.0f));
        const Guid parent = destination->Root()->GuidValue(), label_guid = target_label->GuidValue();
        const String original_source = SerializeWidgetAuthoringBody(*source), original_target = SerializeWidgetAuthoringBody(*destination);
        String operations, mapping;
        Vector<WidgetValidationDiagnostic> diagnostics;
        Check(PrepareWidgetTemplateCopy(*source, source_button->GuidValue(), *destination, parent, 1u, Slot(*destination), operations, mapping, diagnostics),
            "native template copy prepares one validated destination add");
        auto copied = PrepareWidgetAssetPatch(*destination, operations, diagnostics);
        Check(copied != nullptr && copied->Root()->GetChildren().size() == 2u, "prepared add uses the normal Widget patch path");
        rapidjson::Document guid_map;
        guid_map.Parse(mapping.data(), mapping.size());
        Check(guid_map.IsArray() && guid_map.Size() >= 2u &&
            String(guid_map[0]["source_guid"].GetString()) == source_button->GuidValue().ToString(), "copy receipt retains source-to-new GUID provenance");
        const Guid first_copy(guid_map[0]["copied_guid"].GetString());
        Check(first_copy != source_button->GuidValue() && copied->Root()->FindChildByGuid(first_copy) != nullptr,
            "template root receives a fresh addressable identity");
        Check(PrepareWidgetTemplateCopy(*source, source_button->GuidValue(), *copied, parent, 2u, Slot(*copied), operations, mapping, diagnostics),
            "the same row template can be copied twice into one Widget");
        copied = PrepareWidgetAssetPatch(*copied, operations, diagnostics);
        Check(copied != nullptr && copied->Root()->GetChildren().size() == 3u, "second copy preserves the existing destination children");
        std::set<Guid> identities;
        CollectGuids(copied->Root(), identities);
        Check(copied->Root()->FindChildByGuid(source_button->GuidValue()) == nullptr, "source identities never alias either copied row");
        Check(SerializeWidgetAuthoringBody(*source) == original_source && SerializeWidgetAuthoringBody(*destination) == original_target,
            "copy preparation and patch candidates leave both source assets immutable");
        diagnostics.clear();
        Check(!PrepareWidgetTemplateCopy(*source, source_button->GuidValue(), *destination, Guid::Generate(), 0u, Slot(*destination),
            operations, mapping, diagnostics) && !diagnostics.empty(), "missing parent fails without a partial copy");
        diagnostics.clear();
        Check(!PrepareWidgetTemplateCopy(*source, source_button->GuidValue(), *destination, parent, 1u, "{}", operations, mapping, diagnostics),
            "template insertion rejects an incompatible parent-owned slot");
        diagnostics.clear();
        Check(!PrepareWidgetTemplateCopy(*source, source_button->GuidValue(), *destination, parent, 100u, Slot(*destination),
            operations, mapping, diagnostics), "template insertion rejects an out-of-range index");
        diagnostics.clear();
        Check(PrepareWidgetStyleCopy(*source, source_label->GuidValue(), *destination, label_guid, operations, diagnostics),
            "copy visual preset fills only previously unspecified local override fields");
        auto styled = PrepareWidgetAssetPatch(*destination, operations, diagnostics);
        Check(styled != nullptr, "copied style uses the normal property patch validation");
        const String inspected = InspectWidgetStyle(*styled, label_guid, diagnostics);
        rapidjson::Document style;
        style.Parse(inspected.data(), inspected.size());
        const auto &override_value = style["style_override"];
        Check(override_value["_font_size"].GetDouble() == 26.0, "preset font size reaches the copied control");
        const String original_inspected = InspectWidgetStyle(*destination, label_guid, diagnostics);
        rapidjson::Document original_style;
        original_style.Parse(original_inspected.data(), original_inspected.size());
        Check(Json(override_value["_content_color"]) == Json(original_style["style_override"]["_content_color"]),
            "explicit local content color wins over copied preset color");
        Check(PrepareWidgetStyleCopy(*source, source_label->GuidValue(), *styled, label_guid, operations, diagnostics) && operations == "[]",
            "applying the same baked preset again is a no-op without new overrides");
        diagnostics.clear();
        Check(!PrepareWidgetStyleCopy(*source, source_button->GuidValue(), *destination, label_guid, operations, diagnostics),
            "button state presets cannot be misapplied as generic visual overrides");
        auto button_destination = MakeRef<WidgetAsset>("ButtonPreset");
        auto *local_button = button_destination->Root()->AddChild<UI::Button>("Local");
        UI::UIControlVisual local_normal;
        local_normal._opacity = 0.65f;
        local_button->GetStyleOverride().SetNormal(local_normal);
        diagnostics.clear();
        Check(PrepareWidgetStyleCopy(*source, source_button->GuidValue(), *button_destination, local_button->GuidValue(), operations, diagnostics),
            "button state preset prepares with state-granularity precedence");
        auto button_styled = PrepareWidgetAssetPatch(*button_destination, operations, diagnostics);
        Check(button_styled != nullptr, "button preset candidate validates");
        const String button_inspected = InspectWidgetStyle(*button_styled, local_button->GuidValue(), diagnostics);
        rapidjson::Document button_style;
        button_style.Parse(button_inspected.data(), button_inspected.size());
        Check(button_style["style_override"]["_normal"]["_opacity"].GetDouble() > 0.64 &&
            button_style["style_override"]["_normal"]["_opacity"].GetDouble() < 0.66 &&
            (button_style["style_override"]["_override_mask"].GetUint() & static_cast<u32>(UI::EUIButtonStyleOverride::kHovered)) != 0u,
            "local button normal state survives while preset hover state is copied");
        Check(SerializeWidgetAuthoringBody(*source) == original_source, "style operations never mutate the reusable preset asset");
        auto deep_destination = MakeRef<WidgetAsset>("DepthBoundary");
        UI::UIElement *deep_parent = deep_destination->Root();
        for (u32 depth = 0u; depth < 127u; ++depth)
        {
            deep_parent = deep_parent->AddChild<UI::Canvas>();
        }
        auto *deep_slot_probe = deep_parent->AddChild<UI::Text>("Slot probe");
        auto shallow = Body(*destination);
        const String canvas_slot = Json(shallow["_root"]["_children"][0]["_slot_obj"]);
        diagnostics.clear();
        Check(!PrepareWidgetTemplateCopy(*source, source_button->GuidValue(), *deep_destination, deep_parent->GuidValue(), 1u, canvas_slot,
            operations, mapping, diagnostics) && !diagnostics.empty(), "copy validates the complete resulting destination depth");
        Check(deep_slot_probe != nullptr, "depth fixture retains its original leaf after rejected insertion");
        AssetRecord saved_record;
        saved_record._guid = Guid::Generate();
        saved_record._type = WidgetAsset::StaticType();
        saved_record._uri = "project://Inventory.alasset";
        saved_record._name = styled->Name();
        WidgetAssetHandler typed_handler;
        IAssetHandler &handler = typed_handler;
        AssetSaveContext save;
        save._record = &saved_record;
        save._snapshot = styled;
        save._system_path = root / "Inventory.alasset";
        save._storage = &resources.Storage();
        save._database = &resources.Database();
        save._registry = &resources.GetAssetRegistry();
        Check(Test::WriteFixtureDocument(save._system_path, handler.Save(save)), "baked preset saves through the normal Widget handler");
        AssetLoadContext load;
        load._record = &saved_record;
        load._system_path = save._system_path;
        load._resource_mgr = &resources;
        load._storage = &resources.Storage();
        const auto reloaded = Test::LoadFixtureCandidate(handler, load);
        const auto snapshot = std::dynamic_pointer_cast<WidgetAsset>(reloaded._object);
        Check(snapshot != nullptr && InspectWidgetStyle(*snapshot, label_guid, diagnostics) == inspected,
            "baked style identity and fields survive handler save/reload");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        exit_code = 1;
    }
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(exit_code == 0);
    writer.Key("checks"); writer.Uint64(s_checks.size());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("details"); writer.StartArray();
    for (const auto &check : s_checks)
    {
        writer.String(check.c_str());
    }
    writer.EndArray(); writer.EndObject();
    std::ofstream(root / "report.json", std::ios::binary) << buffer.GetString() << '\n';
    LogMgr::Shutdown();
    std::cout << "GameUIReuseSmoke " << (exit_code == 0 ? "PASS" : "FAIL") << " (" << s_checks.size() << " checks)\n";
    return exit_code;
}
