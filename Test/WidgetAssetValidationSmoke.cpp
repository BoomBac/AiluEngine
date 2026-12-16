#include "AssetHandlerFixture.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetHandlers.h"
#include "Assets/WidgetAsset.h"
#include "Assets/WidgetAssetValidation.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/WidgetEditing.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <filesystem>
#include <fstream>
#include <iostream>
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
            throw std::runtime_error(message);
        s_checks.emplace_back(message);
    }

    String SerializeJsonValue(const rapidjson::Value &document)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        document.Accept(writer);
        return String(buffer.GetString(), buffer.GetSize());
    }

    String JsonText(const rapidjson::Document &document)
    {
        return SerializeJsonValue(document);
    }

    String Read(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        return String(std::istreambuf_iterator<char>(input), {});
    }

    void Write(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary);
        output << text;
        Check(output.good(), "fixture write succeeded");
    }

    String Serialize(const WidgetAsset &widget)
    {
        WidgetAssetDocument document;
        document._header._guid = "687627e0-c18f-43ee-9efb-08dde94eaa03";
        document._header._asset_type = "Ailu::WidgetAsset";
        document._header._asset_name = "WidgetValidation";
        document._design_size = widget.DesignSize();
        document._root = widget.RootRef();
        JsonArchive archive;
        for (const auto &property : document.GetType()->GetProperties())
            property.Serialize(&document, archive);
        return archive.SaveToString();
    }

    void RemoveGuids(rapidjson::Value &element)
    {
        element.RemoveMember("_guid");
        if (element.HasMember("_children"))
            for (auto &child : element["_children"].GetArray())
                RemoveGuids(child);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: WidgetAssetValidationSmoke <new-artifact-directory>\n";
        return 2;
    }
    const auto root = fs::u8path(argv[1]);
    if (!root.is_absolute() || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    LogMgr::Init();
    Allocator::Init();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    int exit_code = 0;
    String failure;
    try
    {
        AssetSystem resources;
        auto widget = MakeRef<WidgetAsset>("WidgetValidation");
        auto *canvas = dynamic_cast<UI::Canvas *>(widget->Root());
        auto *border = canvas->AddChild<UI::Border>();
        auto *button = border->AddChild<UI::Button>("Continue");
        auto *label = dynamic_cast<UI::Text *>(button->GetChildren().front().get());
        Check(label != nullptr, "Button has a real Text child");
        Check(canvas->ChildSlotType() == UI::CanvasSlot::StaticType() && button->ChildSlotType() == UI::LinearSlot::StaticType(),
              "validation queries actual parent slot factories");
        Vector<WidgetValidationDiagnostic> diagnostics;
        Check(ValidateWidgetAsset(*widget, L"project://Widgets/Valid.alasset", diagnostics) && diagnostics.empty(), "valid memory tree accepted");
        const String valid = Serialize(*widget);
        auto document = [&]()
        {
            rapidjson::Document parsed;
            parsed.Parse(valid.data(), valid.size());
            return parsed;
        };
        auto expect_failure = [&](rapidjson::Document &bad, const char *code)
        {
            diagnostics.clear();
            Check(!ValidateWidgetDocumentJson(JsonText(bad), L"project://Widgets/Invalid.alasset", diagnostics), "invalid document rejected");
            Check(diagnostics.size() == 1u && diagnostics.front()._code == code &&
                  diagnostics.front()._asset_path == L"project://Widgets/Invalid.alasset", "failure has deterministic code and asset path");
        };

        auto bad_slot = document();
        auto &wrong_label = bad_slot["_root"]["_children"][0]["_children"][0]["_children"][0];
        wrong_label["_slot_obj"]["_type_name"].SetString("Ailu::UI::CanvasSlot", bad_slot.GetAllocator());
        expect_failure(bad_slot, "WIDGET_SLOT_TYPE_MISMATCH");
        Check(diagnostics.front()._element_path == "_root._children[0]._children[0]._children[0]._slot_obj" &&
              diagnostics.front()._actual_type == "Ailu::UI::CanvasSlot" && diagnostics.front()._expected_type == "Ailu::UI::LinearSlot",
              "wrong Button label slot reports exact tree position and actual/expected types");

        const auto path = root / "Widget.alasset";
        WidgetAssetHandler typed_handler;
        IAssetHandler &handler = typed_handler;
        AssetRecord record;
        record._guid = Guid("687627e0-c18f-43ee-9efb-08dde94eaa03");
        record._uri = "project://Widgets/Widget.alasset";
        record._type = WidgetAsset::StaticType();
        AssetLoadContext load;
        load._record = &record;
        load._resource_mgr = &resources;
        load._storage = &resources.Storage();
        load._system_path = path;
        Write(path, JsonText(bad_slot));
        const String bad_bytes = Read(path);
        diagnostics.clear();
        Check(!ValidateWidgetDocumentFile(path.wstring(), diagnostics), "invalid existing file rejected before import");
        Check(!Test::LoadFixtureCandidate(handler, load) && Read(path) == bad_bytes, "handler load rejects wrong slot without asserting or rewriting");
        Write(path, valid);
        auto loaded = Test::LoadFixtureCandidate(handler, load);
        Check(loaded && loaded._document_guid.ToString() == "687627e0-c18f-43ee-9efb-08dde94eaa03", "corrected file loads with stable GUID");
        auto instance = std::dynamic_pointer_cast<WidgetAsset>(loaded._object)->CreateInstance();
        Check(instance != nullptr && instance->Root() != nullptr && instance->Root() != widget->Root(), "corrected Widget instantiates isolated runtime tree");

        AssetSaveContext save;
        save._record = &record;
        save._snapshot = widget;
        save._system_path = path;
        save._storage = &resources.Storage();
        save._database = &resources.Database();
        save._registry = &resources.GetAssetRegistry();
        const String before_save_failure = Read(path);
        label->SetSlot(MakeRef<UI::CanvasSlot>());
        Check(!handler.Save(save) && Read(path) == before_save_failure, "invalid memory slot rejected before save and old file preserved");
        label->SetSlot(MakeRef<UI::LinearSlot>());
        label->SetText("Updated");
        Check(Test::WriteFixtureDocument(path, handler.Save(save)), "corrected memory tree saves normally");
        loaded = Test::LoadFixtureCandidate(handler, load);
        Check(loaded && loaded._document_guid == record._guid, "text edit and save keep asset identity");

        auto duplicate = document();
        duplicate["_root"]["_children"][0]["_guid"].CopyFrom(duplicate["_root"]["_guid"], duplicate.GetAllocator());
        expect_failure(duplicate, "WIDGET_ELEMENT_GUID_CONFLICT");
        auto invalid_guid = document();
        invalid_guid["_root"]["_guid"].SetString("not-a-guid", invalid_guid.GetAllocator());
        expect_failure(invalid_guid, "WIDGET_ELEMENT_GUID_INVALID");
        auto unknown = document();
        unknown["_root"]["_type_name"].SetString("Ailu::UI::MissingControl", unknown.GetAllocator());
        expect_failure(unknown, "WIDGET_CONTROL_TYPE_INVALID");
        auto non_ui = document();
        non_ui["_root"]["_type_name"].SetString("Ailu::WidgetAsset", non_ui.GetAllocator());
        expect_failure(non_ui, "WIDGET_CONTROL_TYPE_INVALID");
        auto unknown_slot = document();
        unknown_slot["_root"]["_slot_obj"]["_type_name"].SetString("Ailu::UI::MissingSlot", unknown_slot.GetAllocator());
        expect_failure(unknown_slot, "WIDGET_SLOT_TYPE_INVALID");
        auto null_child = document();
        null_child["_root"]["_children"][0].SetNull();
        expect_failure(null_child, "WIDGET_ELEMENT_INVALID");
        auto bad_children = document();
        bad_children["_root"]["_children"].SetObject();
        expect_failure(bad_children, "WIDGET_CHILDREN_INVALID");
        auto leaf_children = document();
        auto &leaf = leaf_children["_root"]["_children"][0]["_children"][0]["_children"][0];
        leaf["_children"].PushBack(rapidjson::Value().CopyFrom(leaf_children["_root"], leaf_children.GetAllocator()), leaf_children.GetAllocator());
        expect_failure(leaf_children, "WIDGET_LEAF_CHILDREN_INVALID");
        Check(diagnostics.front()._element_path == "_root._children[0]._children[0]._children[0]._children",
              "nonempty leaf reports its exact children field");
        auto border_children = document();
        auto &border_array = border_children["_root"]["_children"][0]["_children"];
        border_array.PushBack(rapidjson::Value().CopyFrom(border_array[0], border_children.GetAllocator()), border_children.GetAllocator());
        expect_failure(border_children, "WIDGET_CHILD_COUNT_INVALID");
        Check(diagnostics.front()._element_path == "_root._children[0]._children[1]", "extra Border content reports the second child");
        auto missing_leaf_children = document();
        missing_leaf_children["_root"]["_children"][0]["_children"][0]["_children"][0].RemoveMember("_children");
        diagnostics.clear();
        Check(ValidateWidgetDocumentJson(JsonText(missing_leaf_children), L"project://Widgets/LegacyLeaf.alasset", diagnostics),
              "legacy omitted leaf children accepted");
        Write(path, JsonText(missing_leaf_children));
        Check(static_cast<bool>(Test::LoadFixtureCandidate(handler, load)), "legacy omitted leaf children loads through handler");
        auto null_root = document();
        null_root["_root"]["_has_value"].SetBool(false);
        expect_failure(null_root, "WIDGET_ROOT_INVALID");
        auto negative_size = document();
        negative_size["_design_size"][0].SetInt(-1);
        expect_failure(negative_size, "WIDGET_DESIGN_SIZE_INVALID");
        auto overflow_size = document();
        overflow_size["_design_size"][0].SetDouble(1e100);
        expect_failure(overflow_size, "WIDGET_DESIGN_SIZE_INVALID");

        // AI-native authoring is stricter than legacy document load and stages edits without touching the source.
        auto authored = MakeRef<WidgetAsset>("Authoring");
        auto *authored_canvas = dynamic_cast<UI::Canvas *>(authored->Root());
        auto *authored_label = authored_canvas->AddChild<UI::Text>("Before");
        authored_label->Name("Health");
        auto *authored_box = authored_canvas->AddChild<UI::VerticalBox>();
        authored_box->Name("Menu");
        auto *authored_other = authored_canvas->AddChild<UI::Text>("Other");
        const String authored_body = SerializeWidgetAuthoringBody(*authored);
        diagnostics.clear();
        Check(ValidateWidgetAuthoringJson(authored_body, {}, diagnostics), "strict native authoring accepts the actual serialized controls and slots");
        rapidjson::Document schema;
        const String schema_json = DescribeWidgetAuthoringSchema();
        schema.Parse(schema_json.data(), schema_json.size());
        Check(schema.IsObject() && schema["controls"].Size() == 11u, "discovery returns eleven native whitelisted controls and real defaults");
        Check(schema["controls"][0]["child_slot"]["_type_name"] == "Ailu::UI::CanvasSlot", "discovery reports the parent factory CanvasSlot");
        Check(schema["controls"][0]["properties"]["_visibility"]["enum"].Size() == 3u &&
              schema["controls"][0]["child_slot_properties"].HasMember("_position"), "discovery includes inherited enum choices and parent-owned slot fields");
        auto strict_body = [&]()
        {
            rapidjson::Document parsed;
            parsed.Parse(authored_body.data(), authored_body.size());
            return parsed;
        };
        auto expect_strict_failure = [&](rapidjson::Document &bad, const char *code)
        {
            diagnostics.clear();
            Check(!ValidateWidgetAuthoringJson(JsonText(bad), {}, diagnostics), "strict malformed authoring rejected before construction");
            Check(!diagnostics.empty() && diagnostics.front()._code == code, "strict failure reports its stable diagnostic code");
        };
        auto unknown_property = strict_body();
        unknown_property["_root"].AddMember("_not_a_property", true, unknown_property.GetAllocator());
        expect_strict_failure(unknown_property, "WIDGET_PROPERTY_UNKNOWN");
        auto invalid_number = strict_body();
        invalid_number["_root"]["_opacity"].SetString("opaque", invalid_number.GetAllocator());
        expect_strict_failure(invalid_number, "WIDGET_NUMBER_INVALID");
        auto invalid_opacity = strict_body();
        invalid_opacity["_root"]["_opacity"].SetDouble(1.5);
        expect_strict_failure(invalid_opacity, "WIDGET_NUMBER_RANGE");
        auto invalid_enum = strict_body();
        invalid_enum["_root"]["_visibility"].SetString("kImaginary", invalid_enum.GetAllocator());
        expect_strict_failure(invalid_enum, "WIDGET_ENUM_INVALID");
        auto wrong_vector = strict_body();
        wrong_vector["_root"]["_scale"].PopBack();
        expect_strict_failure(wrong_vector, "WIDGET_PROPERTY_TYPE");
        auto invalid_slot_field = strict_body();
        invalid_slot_field["_root"]["_children"][0]["_slot_obj"].AddMember("_fill_rate", 1.0, invalid_slot_field.GetAllocator());
        expect_strict_failure(invalid_slot_field, "WIDGET_PROPERTY_UNKNOWN");
        auto oversized_design = strict_body();
        oversized_design["_design_size"][0].SetDouble(16384.0);
        expect_strict_failure(oversized_design, "WIDGET_NUMBER_RANGE");
        auto unapproved_control = strict_body();
        unapproved_control["_root"]["_type_name"].SetString("Ailu::UI::InputBlock", unapproved_control.GetAllocator());
        expect_strict_failure(unapproved_control, "WIDGET_AUTHORING_TYPE");
        auto texture_widget = MakeRef<WidgetAsset>("MissingTexture");
        auto *image = dynamic_cast<UI::Canvas *>(texture_widget->Root())->AddChild<UI::Image>();
        image->_texture_guid = "7d08d833-62a5-4a28-8021-6371da453333";
        diagnostics.clear();
        Check(!ValidateWidgetAuthoringJson(SerializeWidgetAuthoringBody(*texture_widget), {}, diagnostics) &&
              diagnostics.front()._code == "WIDGET_RESOURCE_INVALID", "missing texture GUID rejected without instantiating an input tree");
        const String label_guid = authored_label->GuidValue().ToString();
        const String box_guid = authored_box->GuidValue().ToString();
        const String other_guid = authored_other->GuidValue().ToString();
        const String root_guid = authored->Root()->GuidValue().ToString();
        auto prepare = [&](const String &operations)
        {
            diagnostics.clear();
            auto result = PrepareWidgetAssetPatch(*authored, operations, diagnostics);
            Check(SerializeWidgetAuthoringBody(*authored) == authored_body, "patch preparation leaves source and authored GUIDs unchanged");
            return result;
        };
        auto changed = prepare("[{\"op\":\"set_property\",\"guid\":\"" + label_guid + "\",\"property\":\"_text\",\"value\":\"After\"}]");
        Check(changed != nullptr && dynamic_cast<UI::Text *>(changed->Root()->FindChildByGuid(authored_label->GuidValue()))->GetText() == "After",
              "property patch returns a distinct tree with updated text and stable GUID");
        Check(changed->Root() != authored->Root() && changed->Root()->GuidValue() == authored->Root()->GuidValue(), "patch tree ownership is isolated");
        auto failed_atomic = prepare("[{\"op\":\"rename\",\"guid\":\"" + label_guid + "\",\"value\":\"Changed\"},"
                                    "{\"op\":\"set_property\",\"guid\":\"" + label_guid + "\",\"property\":\"_missing\",\"value\":1}]");
        Check(failed_atomic == nullptr && authored_label->Name() == "Health", "later operation failure cannot partially commit earlier operations");
        auto reordered = prepare("[{\"op\":\"reorder\",\"guid\":\"" + other_guid + "\",\"index\":0}]");
        Check(reordered != nullptr && reordered->Root()->GetChildren()[0]->GuidValue() == authored_other->GuidValue(),
              "reorder uses stable identity and final index");
        rapidjson::StringBuffer slot_buffer;
        rapidjson::Writer<rapidjson::StringBuffer> slot_writer(slot_buffer);
        schema["controls"][3]["child_slot"].Accept(slot_writer);
        const String linear_slot(slot_buffer.GetString(), slot_buffer.GetSize());
        auto reparented = prepare("[{\"op\":\"reparent\",\"guid\":\"" + label_guid + "\",\"parent_guid\":\"" + box_guid +
                                  "\",\"index\":0,\"slot\":" + linear_slot + "}]");
        auto *moved_label = reparented == nullptr ? nullptr : reparented->Root()->FindChildByGuid(authored_label->GuidValue());
        Check(moved_label != nullptr && moved_label->GetParent()->GuidValue() == authored_box->GuidValue() &&
              moved_label->GetSlot()->GetType() == UI::LinearSlot::StaticType(), "reparent preserves identity and uses explicit destination slot");
        auto cycle = prepare("[{\"op\":\"reparent\",\"guid\":\"" + box_guid + "\",\"parent_guid\":\"" + box_guid +
                             "\",\"index\":0,\"slot\":" + linear_slot + "}]");
        Check(cycle == nullptr, "self cycle is rejected");
        auto foreign = prepare("[{\"op\":\"rename\",\"guid\":\"687627e0-c18f-43ee-9efb-08dde94eaa03\",\"value\":\"Foreign\"}]");
        Check(foreign == nullptr, "cross Widget element identity rejected");
        auto removed = prepare("[{\"op\":\"remove\",\"guid\":\"" + box_guid + "\"}]");
        Check(removed != nullptr && removed->Root()->FindChildByGuid(authored_box->GuidValue()) == nullptr, "remove returns a staged deletion");
        auto root_remove = prepare("[{\"op\":\"remove\",\"guid\":\"" + root_guid + "\",\"subtree\":true}]");
        Check(root_remove == nullptr, "root removal rejected");
        auto duplicate_add = prepare("[{\"op\":\"add\",\"parent_guid\":\"" + root_guid + "\",\"index\":0,\"node\":" +
                                     SerializeJsonValue(strict_body()["_root"]["_children"][0]) + "}]");
        Check(duplicate_add == nullptr, "add rejects an identity already present in the source tree");

        auto add_body = strict_body();
        auto &new_node = add_body["_root"]["_children"][0];
        new_node.RemoveMember("_guid");
        auto added = prepare("[{\"op\":\"add\",\"parent_guid\":\"" + root_guid + "\",\"index\":1,\"node\":" +
                             SerializeJsonValue(new_node) + "}]");
        Check(added != nullptr && added->Root()->GetChildren().size() == 4u && added->Root()->GetChildren()[1]->GuidValue().IsValid() &&
              added->Root()->GetChildren()[1]->GuidValue() != authored_label->GuidValue(), "add generates a new persistent element GUID");
        auto slot_body = strict_body();
        auto &canvas_slot = slot_body["_root"]["_children"][0]["_slot_obj"];
        canvas_slot["_position"][0].SetDouble(48.0);
        rapidjson::Value anonymous_canvas_node(schema["controls"][0]["defaults"], slot_body.GetAllocator());
        anonymous_canvas_node.RemoveMember("_guid");
        anonymous_canvas_node["_slot_obj"].CopyFrom(canvas_slot, slot_body.GetAllocator());
        for (const String invalid_parent : {String{}, String("malformed"), String("00000000-0000-0000-0000-000000000000")})
        {
            const String anonymous_canvas = "{\"op\":\"add\",\"parent_guid\":\"" + root_guid +
                "\",\"index\":0,\"node\":" + SerializeJsonValue(anonymous_canvas_node) + "}";
            Check(prepare("[" + anonymous_canvas + "]") != nullptr, "anonymous Canvas first operation is independently valid");
            auto invalid_add = prepare("[" + anonymous_canvas + ",{\"op\":\"add\",\"parent_guid\":\"" + invalid_parent +
                "\",\"index\":0,\"node\":{\"_type_name\":\"Ailu::UI::Text\"}}]");
            Check(invalid_add == nullptr, "anonymous staged Canvas cannot match an invalid add parent GUID");
            auto invalid_move = prepare("[" + anonymous_canvas + ",{\"op\":\"reparent\",\"guid\":\"" + label_guid +
                "\",\"parent_guid\":\"" + invalid_parent + "\",\"index\":0,\"slot\":" + SerializeJsonValue(canvas_slot) + "}]");
            Check(invalid_move == nullptr, "anonymous staged Canvas cannot match an invalid reparent GUID");
        }
        auto slot_patched = prepare("[{\"op\":\"set_slot\",\"guid\":\"" + label_guid + "\",\"slot\":" + SerializeJsonValue(canvas_slot) + "}]");
        Check(slot_patched != nullptr && slot_patched->Root()->FindChildByGuid(authored_label->GuidValue())->GetSlotAs<UI::CanvasSlot>()._position.x == 48.0f,
              "slot patch stages actual CanvasSlot layout fields");
        auto no_subtree = PrepareWidgetAssetPatch(*reparented, "[{\"op\":\"remove\",\"guid\":\"" + box_guid + "\"}]", diagnostics);
        Check(no_subtree == nullptr, "nonempty subtree deletion requires explicit consent in the operation");
        diagnostics.clear();
        auto subtree = PrepareWidgetAssetPatch(*reparented, "[{\"op\":\"remove\",\"guid\":\"" + box_guid + "\",\"subtree\":true}]", diagnostics);
        Check(subtree != nullptr && subtree->Root()->FindChildByGuid(authored_label->GuidValue()) == nullptr,
              "explicit remove deletes the complete staged subtree");
        auto huge_number = strict_body();
        huge_number["_root"]["_opacity"].SetDouble(1e100);
        expect_strict_failure(huge_number, "WIDGET_NUMBER_INVALID");

        auto reused_identity = prepare("[{\"op\":\"remove\",\"guid\":\"" + label_guid + "\"},"
                                      "{\"op\":\"add\",\"parent_guid\":\"" + root_guid + "\",\"index\":0,\"node\":" +
                                      SerializeJsonValue(strict_body()["_root"]["_children"][0]) + "}]");
        Check(reused_identity == nullptr, "add cannot recycle a removed source identity in the same patch");
        auto oversized_tree = strict_body();
        auto &oversized_children = oversized_tree["_root"]["_children"];
        oversized_children.Clear();
        for (u32 index = 0u; index < 16385u; ++index)
        {
            rapidjson::Value leaf(rapidjson::kObjectType);
            leaf.AddMember("_type_name", "Ailu::UI::Text", oversized_tree.GetAllocator());
            oversized_children.PushBack(std::move(leaf), oversized_tree.GetAllocator());
        }
        expect_strict_failure(oversized_tree, "WIDGET_TREE_LIMIT");

        auto legacy = document();
        RemoveGuids(legacy["_root"]);
        diagnostics.clear();
        Check(ValidateWidgetDocumentJson(JsonText(legacy), L"project://Widgets/Legacy.alasset", diagnostics),
              "legacy missing element GUIDs retain constructor defaults");
        Write(path, JsonText(legacy));
        loaded = Test::LoadFixtureCandidate(handler, load);
        Check(loaded && std::dynamic_pointer_cast<WidgetAsset>(loaded._object)->Root()->GuidValue().IsValid(), "legacy Widget load creates valid control identity");
        save._snapshot = loaded._object;
        Check(Test::WriteFixtureDocument(path, handler.Save(save)), "legacy Widget can be saved again");
        Check(ValidateWidgetDocumentFile(path.wstring(), diagnostics), "saved legacy Widget validates with persisted identity");
        diagnostics.clear();
        Check(!ValidateWidgetDocumentJson("{", path.wstring(), diagnostics) && diagnostics.front()._code == "WIDGET_DOCUMENT_INVALID",
              "malformed JSON returns a diagnostic");
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << "FAIL: " << failure << '\n';
        exit_code = 1;
    }
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(exit_code == 0);
    writer.Key("checks"); writer.Uint64(s_checks.size());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("details"); writer.StartArray();
    for (const auto &check : s_checks) writer.String(check.c_str());
    writer.EndArray(); writer.EndObject();
    std::ofstream(root / "report.json", std::ios::binary) << buffer.GetString() << '\n';
    Core::ThreadPool::Shutdown();
    LogMgr::Shutdown();
    std::cout << "WidgetAssetValidationSmoke " << (exit_code == 0 ? "PASS" : "FAIL") << " (" << s_checks.size() << " checks)\n";
    return exit_code;
}
