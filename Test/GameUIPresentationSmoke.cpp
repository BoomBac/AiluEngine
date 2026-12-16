#include "Assets/WidgetAsset.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Script/ScriptUI.h"
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/WidgetEditing.h"
#include "UI/WidgetObservation.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Ailu;
namespace fs = std::filesystem;

namespace
{
    u32 s_checks = 0u;

    void Check(bool passed, const char *message)
    {
        std::ofstream("checks.txt", std::ios::app) << (passed ? "PASS " : "FAIL ") << message << std::endl;
        if (!passed)
        {
            throw std::runtime_error(message);
        }
        ++s_checks;
    }

    Ref<WidgetAsset> MakeRow()
    {
        auto asset = MakeRef<WidgetAsset>("TypedRow");
        asset->SetDesignSize({300.0f, 48.0f});
        auto *root = dynamic_cast<UI::Canvas *>(asset->Root());
        auto *label = root->AddChild<UI::Text>("Row");
        label->Name("RowLabel");
        label->GetSlotAs<UI::CanvasSlot>().Size({80.0f, 32.0f});
        auto *button = root->AddChild<UI::Button>("Use");
        button->Name("RowButton");
        button->GetSlotAs<UI::CanvasSlot>().Position({90.0f, 0.0f}).Size({80.0f, 32.0f});
        return asset;
    }

    String JsonText(const rapidjson::Value &value)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        value.Accept(writer);
        return {buffer.GetString(), buffer.GetSize()};
    }

    void ValidateAuthoringControls()
    {
        rapidjson::Document schema;
        const String described = DescribeWidgetAuthoringSchema();
        schema.Parse(described.data(), described.size());
        bool slider_described = false, check_described = false;
        for (const auto &control : schema["controls"].GetArray())
        {
            const String type = control["type"].GetString();
            if (type == "Ailu::UI::Slider")
            {
                slider_described = control["max_children"].GetInt() == 0 && control["defaults"]["_range"][0].GetFloat() == 0.0f &&
                    control["defaults"]["_range"][1].GetFloat() == 1.0f && control["defaults"]["_value"].GetFloat() == 0.0f &&
                    control["properties"]["_value"].HasMember("minimum_from");
            }
            if (type == "Ailu::UI::CheckBox")
            {
                check_described = control["max_children"].GetInt() == 0 && !control["defaults"]["_is_checked"].GetBool();
            }
        }
        Check(slider_described && check_described, "public authoring schema exposes exact native Slider/CheckBox defaults and leaf/range constraints");
        auto asset = MakeRef<WidgetAsset>("TypedAuthoring");
        auto *root = dynamic_cast<UI::Canvas *>(asset->Root());
        auto *slider = root->AddChild<UI::Slider>();
        slider->Name("AuthoredSlider");
        slider->_range = {-10.0f, 10.0f};
        slider->SetValue(7.0f, false);
        auto *check = root->AddChild<UI::CheckBox>();
        check->Name("AuthoredCheck");
        check->SetChecked(true, false);
        const Guid slider_guid = slider->GuidValue(), check_guid = check->GuidValue();
        const String valid = SerializeWidgetAuthoringBody(*asset);
        Vector<WidgetValidationDiagnostic> diagnostics;
        Check(ValidateWidgetAuthoringJson(valid, L"", diagnostics), "strict authoring accepts custom non-normalized Slider range and checked boolean");
        const auto document = [&]()
        {
            rapidjson::Document parsed;
            parsed.Parse(valid.data(), valid.size());
            return parsed;
        };
        const auto rejected = [&](rapidjson::Document &bad, const String &code)
        {
            diagnostics.clear();
            Check(!ValidateWidgetAuthoringJson(JsonText(bad), L"", diagnostics) && !diagnostics.empty() && diagnostics.front()._code == code,
                  "invalid typed-control authoring rejects with exact diagnostic before deserialization");
        };
        auto bad = document();
        bad["_root"]["_children"][0]["_range"][1].SetFloat(-10.0f);
        rejected(bad, "WIDGET_SLIDER_RANGE");
        bad = document();
        bad["_root"]["_children"][0]["_range"][0].SetFloat(20.0f);
        rejected(bad, "WIDGET_SLIDER_RANGE");
        bad = document();
        bad["_root"]["_children"][0]["_value"].SetFloat(11.0f);
        rejected(bad, "WIDGET_NUMBER_RANGE");
        bad = document();
        bad["_root"]["_children"][0]["_value"].SetString("invalid", bad.GetAllocator());
        rejected(bad, "WIDGET_NUMBER_INVALID");
        bad = document();
        bad["_root"]["_children"][0]["_range"].SetInt(1);
        rejected(bad, "WIDGET_PROPERTY_TYPE");
        bad = document();
        bad["_root"]["_children"][0]["_range"][0].SetDouble(-3.0e38);
        bad["_root"]["_children"][0]["_range"][1].SetDouble(3.0e38);
        rejected(bad, "WIDGET_SLIDER_RANGE");
        bad = document();
        bad["_root"]["_children"][0]["_value"].SetDouble(1.0e100);
        rejected(bad, "WIDGET_NUMBER_INVALID");
        bad = document();
        bad["_root"]["_children"][1]["_is_checked"].SetString("true", bad.GetAllocator());
        rejected(bad, "WIDGET_PROPERTY_TYPE");
        for (u32 index = 0u; index < 2u; ++index)
        {
            bad = document();
            rapidjson::Value child(bad["_root"]["_children"][1u - index], bad.GetAllocator());
            auto &children = bad["_root"]["_children"][index]["_children"];
            children.SetArray();
            children.PushBack(std::move(child), bad.GetAllocator());
            rejected(bad, "WIDGET_LEAF_CHILDREN_INVALID");
        }
        bad = document();
        bad["_root"]["_children"][0]["_type_name"].SetString("Ailu::UI::ListView", bad.GetAllocator());
        rejected(bad, "WIDGET_AUTHORING_TYPE");
        auto omitted = document();
        omitted["_root"]["_children"][0].RemoveMember("_range");
        omitted["_root"]["_children"][0].RemoveMember("_value");
        omitted["_root"]["_children"][1].RemoveMember("_is_checked");
        diagnostics.clear();
        Check(ValidateWidgetAuthoringJson(JsonText(omitted), L"", diagnostics) && ValidateWidgetDocumentJson(JsonText(omitted), L"", diagnostics),
              "legacy omitted typed-control fields retain native defaults without a new asset format");
        const auto saved = AssetSystem::Get().Authoring().CreateAndSave("project://Controls/TypedControls.alasset", asset);
        Check(saved._success && AssetSystem::Get().ReloadAsset(saved._guid), "real handler create/save/reload for typed controls");
        const auto reopened = AssetSystem::Get().LoadSnapshot<WidgetAsset>("project://Controls/TypedControls.alasset");
        auto *reopened_slider = reopened != nullptr ? dynamic_cast<UI::Slider *>(reopened->Root()->FindChildByGuid(slider_guid)) : nullptr;
        auto *reopened_check = reopened != nullptr ? dynamic_cast<UI::CheckBox *>(reopened->Root()->FindChildByGuid(check_guid)) : nullptr;
        Check(reopened != asset && reopened_slider != nullptr && reopened_check != nullptr && reopened_slider->_range == Vector2f(-10.0f, 10.0f) &&
              reopened_slider->GetValue() == 7.0f && reopened_check->IsChecked(), "reopened native fields and authored element identities persist exactly");
    }

    void Validate()
    {
        auto *service = UI::GameUIService::Get();
        auto *manager = UI::UIManager::Get();
        Check(service != nullptr && manager != nullptr, "actual Application owns GameUI and UIManager");
        auto asset = MakeRef<WidgetAsset>("TypedHud");
        asset->SetDesignSize({640.0f, 360.0f});
        auto *root = dynamic_cast<UI::Canvas *>(asset->Root());
        root->AddChild<UI::Text>("Ready")->Name("Label");
        root->AddChild<UI::Image>()->Name("Image");
        root->AddChild<UI::ProgressBar>()->Name("Progress");
        root->AddChild<UI::Button>("Action")->Name("Action");
        root->AddChild<UI::Slider>()->Name("Slider");
        root->AddChild<UI::CheckBox>()->Name("Check");
        root->AddChild<UI::VerticalBox>()->Name("Rows");
        const String source_before = SerializeWidgetAuthoringBody(*asset);
        const auto widget = service->CreateWidget(asset, UI::EGameUIOwnership::kPersistent, UI::EGameUILayer::kHud);
        ScriptUIHud hud{widget, {}};
        Check(hud.IsValid(), "native WidgetAsset clone mounted independently");
        auto text = hud.FindText("Label");
        auto image = hud.FindImage("Image");
        auto progress = hud.FindProgressBar("Progress");
        auto button = hud.FindButton("Action");
        auto slider = hud.FindSlider("Slider");
        auto check = hud.FindCheckBox("Check");
        Check(text.IsValid() && image.IsValid() && progress.IsValid() && button.IsValid() && slider.IsValid() && check.IsValid(), "typed native lookups");
        text.SetEnabled(false);
        image.SetEnabled(false);
        progress.SetEnabled(false);
        button.SetEnabled(false);
        slider.SetEnabled(false);
        check.SetEnabled(false);
        Check(!text.IsEnabled() && !image.IsEnabled() && !progress.IsEnabled() && !button.IsEnabled() && !slider.IsEnabled() && !check.IsEnabled(),
              "typed enabled setters use actual native state");
        button.SetEnabled(true);
        Check(button.IsEnabled() && hud.FindButtonByGuid(button._element.ToString()).IsValid(), "GUID lookup and enabled restoration");
        Check(!hud.FindSliderByGuid(button._element.ToString()).IsValid() && !hud.FindElementByGuid("invalid").IsValid(), "wrong type and invalid GUID reject");
        Check(slider.SetValue(2.0f) && slider.GetValue() == 1.0f && !slider.SetValue(std::numeric_limits<f32>::quiet_NaN()),
              "typed Slider clamp and finite guard");
        auto *native_slider = dynamic_cast<UI::Slider *>(service->FindElement(widget, slider._element));
        const f32 retained_value = slider.GetValue();
        const auto invalid_range_observed = [&]()
        {
            const auto observed = UI::InspectWidgetLayout(*service->GetWidget(widget), {640.0f, 360.0f});
            return std::any_of(observed._diagnostics.begin(), observed._diagnostics.end(), [&](const auto &diagnostic)
                { return diagnostic._element == slider._element && diagnostic._code == "UI_VALUE_RANGE_INVALID"; });
        };
        native_slider->_range = {1.0f, 1.0f};
        Check(!slider.SetValue(1.0f) && slider.GetValue() == retained_value && invalid_range_observed(),
              "typed setter rejects legacy/native equal range without mutating its value");
        native_slider->_range = {-std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
        Check(!slider.SetValue(0.0f) && slider.GetValue() == retained_value && invalid_range_observed(),
              "typed setter rejects finite native endpoints with an overflowing f32 span without mutating its value");
        native_slider->_range = {0.0f, 1.0f};

        Check(check.SetChecked(true) && check.IsChecked(), "typed CheckBox native data setter");
        auto element = hud.FindElement("Action");
        auto translate = element.TranslateTo(100.0f, 40.0f, 1.0f, "linear");
        Check(translate.IsPlaying() && translate.State() == "playing", "typed tween reports native active handle");
        manager->Animations().Tick(0.5f);
        Check(element.GetTranslationOffset() == Vector2f(50.0f, 20.0f), "typed translate follows actual presentation midpoint");
        auto replacement = element.TranslateTo(-50.0f, 20.0f, 1.0f, "linear");
        Check(!translate.IsPlaying() && translate.State() == "inactive" && !translate.Cancel(),
              "restart retires old generation without inventing terminal history");
        manager->Animations().Tick(0.5f);
        Check(element.GetTranslationOffset() == Vector2f(0.0f, 20.0f), "restart interpolates from current presentation");
        Check(replacement.Cancel() && !replacement.Cancel(), "typed cancel is safe and idempotent");
        manager->Animations().Tick(1.0f);
        Check(element.GetTranslationOffset() == Vector2f(0.0f, 20.0f), "cancel holds actual presentation");
        auto fade = element.FadeTo(0.25f, 1.0f, "linear");
        auto scale = element.ScaleTo(2.0f, 3.0f, 1.0f, "linear");
        Check(fade.Complete() && scale.Complete() && element.GetOpacityMultiplier() == 0.25f && element.GetScaleMultiplier() == Vector2f(2.0f, 3.0f),
              "typed fade and scale complete to exact independent endpoints");
        Check(element.IsVisible() && element.IsEnabled(), "opacity presentation does not fabricate hidden or disabled input state");
        Check(!element.FadeTo(2.0f, 1.0f, "linear").IsPlaying() && !element.ScaleTo(0.0f, 1.0f, 1.0f, "linear").IsPlaying() &&
              !element.TranslateTo(0.0f, 0.0f, 1.0f, "unknown").IsPlaying(), "invalid presentation requests reject before mutation");
        Check(element.ResetPresentation("fade") && element.ResetPresentation("scale") && element.ResetPresentation("translate") &&
              element.GetOpacityMultiplier() == 1.0f && element.GetScaleMultiplier() == Vector2f::kOne && element.GetTranslationOffset() == Vector2f::kZero,
              "explicit reset returns neutral runtime presentation");
        auto row = MakeRow();
        const auto saved = AssetSystem::Get().Authoring().CreateAndSave("project://Rows/TypedRow.alasset", row);
        Check(saved._success, "row uses actual project WidgetAsset publication");
        auto row_reference = ScriptAssetValue::FromReference("WidgetAsset", "project://Rows/TypedRow.alasset");
        auto list = hud.CreateList("Rows", row_reference);
        Check(list.IsValid() && list.SetKeys({"alpha", "beta"}), "typed reference creates bounded native template list");
        auto alpha = list.FindItem("alpha");
        auto beta = list.FindItem("beta");
        auto old_alpha_text = alpha.FindText("RowLabel");
        auto beta_text = beta.FindText("RowLabel");
        Check(alpha.IsValid() && beta.IsValid() && old_alpha_text.IsValid() && beta_text.IsValid() && old_alpha_text._element != beta_text._element,
              "each row receives scoped independent element identity");
        old_alpha_text.SetText("Alpha");
        beta_text.SetText("Beta");
        Check(old_alpha_text.GetText() == "Alpha" && beta_text.GetText() == "Beta", "scoped text setters never cross row keys");
        const Guid beta_guid = beta_text._element;
        Check(!list.SetKeys({"beta", "beta"}) && list.FindItem("beta").FindText("RowLabel")._element == beta_guid,
              "duplicate-key rejection preserves current list");
        Check(list.SetKeys({"beta", "gamma"}) && list.FindItem("beta").FindText("RowLabel")._element == beta_guid,
              "key diff retains unchanged row identity");
        Check(!alpha.IsValid() && !old_alpha_text.IsValid(), "deleted item and borrowed typed element reject stale identity");
        Check(list.SetKeys({"alpha", "beta"}) && list.FindItem("alpha").FindText("RowLabel")._element != old_alpha_text._element,
              "readded key cannot alias removed row element");
        Check(list.Destroy() && !list.IsValid() && !beta.IsValid(), "list destroy invalidates scoped wrappers");
        Check(SerializeWidgetAuthoringBody(*asset) == source_before, "all runtime edits preserve original WidgetAsset tree");
        auto pending = element.FadeTo(0.0f, 10.0f, "linear");
        Check(hud.Destroy() && !text.IsValid() && !slider.IsValid() && !check.IsValid() && !element.IsValid(),
              "actual owner destroy invalidates every typed view");
        Check(!pending.IsPlaying() && pending.State() == "invalid_target" && !pending.Cancel() && !pending.Complete(),
              "destroyed target cancels tween and rejects stale operations");
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        return 2;
    }
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if ((!root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-ui/") &&
         !root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/") &&
         !root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01/")) ||
        fs::exists(root))
    {
        return 2;
    }
    fs::create_directories(root / "project/Assets");
    fs::current_path(root);
    const auto project = root / "project/Presentation.ailuproject", config = root / "EngineConfig.json";
    std::ofstream(project) << R"({"_file_version":1,"_project_name":"Presentation","_project_guid":"d43d341a-6277-4b85-bc07-27af94ff0860"})";
    std::ofstream(config) << R"({"None":0,"Default":1,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false})";
    LogMgr::Init();
    Application::SetEngineConfigPath(config.wstring());
    Application app;
    ApplicationInitContext init;
    init._project_file_path = project.wstring();
    init._enable_audio = false;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 640u;
    desc._window_height = desc._gameview_height = 360u;
    if (app.Initialize(desc, init) != 0)
    {
        LogMgr::Shutdown();
        return 3;
    }
    String failure;
    try
    {
        ValidateAuthoringControls();
        Validate();
    }
    catch (const std::exception &error)
    {
        failure = error.what();
    }
    app.Finalize();
    LogMgr::Shutdown();
    std::ofstream(root / "report.txt") << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks << " error=" << failure << std::endl;
    std::cout << "GameUIPresentationSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks << std::endl;
    return failure.empty() ? 0 : 1;
}
