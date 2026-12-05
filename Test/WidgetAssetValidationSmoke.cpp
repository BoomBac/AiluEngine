#include "AssetHandlerFixture.h"
#include "Assets/AssetHandlers.h"
#include "Assets/WidgetAsset.h"
#include "Assets/WidgetAssetValidation.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Objects/JsonArchive.h"
#include "UI/Basic.h"
#include "UI/Container.h"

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
        if (!condition)
            throw std::runtime_error(message);
        s_checks.emplace_back(message);
    }

    String JsonText(const rapidjson::Document &document)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        document.Accept(writer);
        return String(buffer.GetString(), buffer.GetSize());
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
        ResourceMgr resources;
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
