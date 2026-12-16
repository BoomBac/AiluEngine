#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/ColorPicker.h"
#include "UI/TreeView.h"
#include "UI/UIFramework.h"
#include "UI/Style/UITheme.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "Render/GraphicsContext.h"
#include "Render/CommandBuffer.h"
#include "Render/Texture.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Features/RenderFeature.h"
#include "Scene/Scene.h"
#include <iostream>
#include <stdexcept>
#include <cmath>
#include <Windows.h>

using namespace Ailu;

class PreviewSmokePipeline final : public Render::RenderPipeline
{
public:
    size_t CameraCount() const { return _cameras.size(); }
    const Render::Camera *PreviewCamera() const { return _preview_camera.get(); }
};

class LayoutSmokeScrollView final : public UI::ScrollView
{
public:
    void SetTargetOffset(Vector2f offset) { _target_offset = offset; }
    Vector4f ViewportRect() const { return GetScrollViewportRect(); }
    bool HasVerticalScrollbar() const { return HasVerticalBar(); }
};

class SmokeApplication final : public Application
{
public:
    void RenderUI()
    {
        BeginFrame();
        UpdateResources(1.0f / 60.0f);
        UpdateScenes(1.0f / 60.0f);
        RenderFrame();
        RenderEditor();
        PresentFrame();
        EndFrame();
    }
};

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void CheckHiddenLayout()
    {
        UI::Canvas root;
        auto *container = root.AddChild<UI::Canvas>();
        container->GetSlotAs<UI::CanvasSlot>().Position({20.0f, 30.0f}).Size({300.0f, 200.0f});
        auto *child = container->AddChild<UI::Border>();
        child->GetSlotAs<UI::CanvasSlot>().Position({0.0f, 0.0f}).Size({40.0f, 20.0f});
        child->SetVisible(false);
        root.Arrange(0.0f, 0.0f, 500.0f, 400.0f);
        root.Update(0.0f);
        child->GetSlotAs<UI::CanvasSlot>().Position({180.0f, 140.0f});
        child->SetVisible(true);
        root.Update(0.0f);
        auto rect = child->GetArrangeRect();
        Require(rect.x == 200.0f && rect.y == 170.0f, "first show must use the new slot position");
        container->SetVisible(false);
        root.Update(0.0f);
        child->GetSlotAs<UI::CanvasSlot>().Position({100.0f, 80.0f}).Size({60.0f, 35.0f});
        root.Update(0.0f);
        container->SetVisible(true);
        root.Update(0.0f);
        rect = child->GetArrangeRect();
        Require(rect.x == 120.0f && rect.y == 110.0f && rect.z == 60.0f && rect.w == 35.0f,
                "nested hidden subtree must use updated position and size on first show");
        child->SetVisible(false);
        root.Update(0.0f);
        container->GetSlotAs<UI::CanvasSlot>().Position({50.0f, 60.0f}).Size({350.0f, 250.0f});
        root.Arrange(0.0f, 0.0f, 700.0f, 500.0f);
        root.Update(0.0f);
        child->SetVisible(true);
        root.Update(0.0f);
        rect = child->GetArrangeRect();
        Require(rect.x == 150.0f && rect.y == 140.0f, "reshown child must use resized parent's current transform");
        std::cout << "Hidden layout first show, nested mutation and parent resize PASS\n" << std::flush;
    }

    void CheckLayoutMeasurements()
    {
        UI::VerticalBox mixed_policies;
        auto check_mixed_axes = [&](UI::UIElement *element)
        {
            auto &slot = element->GetSlotAs<UI::LinearSlot>();
            slot.SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kAuto);
            const Vector2f intrinsic = element->MeasureDesiredSize();
            slot.Size({123.0f, 456.0f}).SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kAuto);
            Vector2f size = element->MeasureDesiredSize();
            Require(size.x == 123.0f && size.y == intrinsic.y, "fixed width must not override auto height");
            slot.SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFixed);
            size = element->MeasureDesiredSize();
            Require(size.x == intrinsic.x && size.y == 456.0f, "fixed height must not override auto width");
        };
        check_mixed_axes(mixed_policies.AddChild<UI::Slider>());
        check_mixed_axes(mixed_policies.AddChild<UI::CheckBox>());
        check_mixed_axes(mixed_policies.AddChild<UI::InputBlock>());
        check_mixed_axes(mixed_policies.AddChild<UI::Image>());
        check_mixed_axes(mixed_policies.AddChild<UI::ColorPicker>());
        check_mixed_axes(mixed_policies.AddChild<UI::Canvas>());
        check_mixed_axes(mixed_policies.AddChild<UI::VerticalBox>());

        UI::Canvas anchor_canvas;
        auto *anchored = anchor_canvas.AddChild<UI::Border>();
        auto &anchor_slot = anchored->GetSlotAs<UI::CanvasSlot>();
        anchor_slot.Size({40.0f, 20.0f}).Anchor({0.5f, 0.5f})
                .Alignment(UI::EAlignment::kCenter, UI::EAlignment::kCenter);
        anchor_canvas.Arrange(0.0f, 0.0f, 200.0f, 100.0f);
        anchor_canvas.Update(0.0f);
        Require(anchored->GetArrangeRect().x == 80.0f && anchored->GetArrangeRect().y == 40.0f,
                "anchor and alignment must position the child relative to the canvas");
        anchor_canvas.Arrange(0.0f, 0.0f, 300.0f, 200.0f);
        anchor_canvas.Update(0.0f);
        Require(anchored->GetArrangeRect().x == 130.0f && anchored->GetArrangeRect().y == 90.0f,
                "anchored child must follow canvas resize");
        const String slot_name = "slot";
        JsonArchive anchor_writer;
        SerializerWrapper<UI::CanvasSlot>::Serialize(&anchor_slot, anchor_writer, &slot_name);
        JsonArchive anchor_reader;
        Require(anchor_reader.LoadFromString(anchor_writer.SaveToString()), "anchored canvas slot JSON must parse");
        UI::CanvasSlot restored_slot;
        SerializerWrapper<UI::CanvasSlot>::Deserialize(&restored_slot, anchor_reader, &slot_name);
        Require(restored_slot._use_anchor_layout && restored_slot._anchor.x == 0.5f,
                "anchored canvas slot must preserve its layout mode and anchor");

        UI::Canvas legacy_canvas;
        auto *legacy_child = legacy_canvas.AddChild<UI::Border>();
        auto &legacy_slot = legacy_child->GetSlotAs<UI::CanvasSlot>();
        JsonArchive legacy_reader;
        Require(legacy_reader.LoadFromString(
                    R"({"slot":{"_position":[10,20],"_size":[40,20],"_anchor":[0.5,0.5],"_alignment_v":"kCenter"}})"),
                "legacy canvas slot JSON must parse");
        SerializerWrapper<UI::CanvasSlot>::Deserialize(&legacy_slot, legacy_reader, &slot_name);
        legacy_canvas.Arrange(0.0f, 0.0f, 200.0f, 100.0f);
        legacy_canvas.Update(0.0f);
        Require(!legacy_slot._use_anchor_layout && legacy_child->GetArrangeRect().x == 10.0f &&
                    legacy_child->GetArrangeRect().y == 20.0f,
                "legacy canvas slots must retain their original position");
        legacy_canvas.SetPadding(UI::Padding(4.0f, 6.0f, 4.0f, 6.0f));
        legacy_canvas.Update(0.0f);
        const Vector4f legacy_rect = legacy_child->GetArrangeRect();
        const Vector2f anchor = {0.25f, 0.75f};
        const Vector4f parent_content = legacy_canvas.GetContentRect();
        const Vector2f offset = {legacy_rect.x - parent_content.x - anchor.x * parent_content.z,
                                 legacy_rect.y - parent_content.y - anchor.y * parent_content.w + 10.0f};
        legacy_slot.Position(offset).Anchor(anchor).UseAnchorLayout(true);
        legacy_canvas.Update(0.0f);
        Require(legacy_child->GetArrangeRect().x == legacy_rect.x && legacy_child->GetArrangeRect().y == legacy_rect.y,
                "converting legacy coordinates to anchors must preserve the child position");
        legacy_slot.Position({10.0f, 20.0f}).Anchor({0.5f, 0.5f}).UseAnchorLayout(false);
        legacy_canvas.Update(0.0f);
        Require(legacy_child->GetArrangeRect().x == legacy_rect.x && legacy_child->GetArrangeRect().y == legacy_rect.y,
                "restoring legacy mode must restore the original geometry");

        UI::Canvas canvas;
        auto *nested = canvas.AddChild<UI::Canvas>();
        nested->GetSlotAs<UI::CanvasSlot>().SizeToContent(true);
        auto *leaf = nested->AddChild<UI::Border>();
        leaf->GetSlotAs<UI::CanvasSlot>().Position({10.0f, 20.0f}).Size({30.0f, 40.0f});
        const Vector2f desired = canvas.MeasureDesiredSize();
        Require(desired.x == 40.0f && desired.y == 60.0f, "canvas must measure size-to-content children");

        UI::VerticalBox box;
        auto *check = box.AddChild<UI::CheckBox>();
        check->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kAuto)
                .Size({150.0f, 20.0f});
        Require(box.MeasureDesiredSize().x == 150.0f, "vertical box must measure fixed cross-axis width");

        UI::ListView list;
        list.AddItem(MakeRef<UI::Border>());
        list.AddItem(MakeRef<UI::Border>());
        list.SizeToContent(true);
        Require(list.MeasureDesiredSize().y == 40.0f, "list size-to-content must measure its items");
        list.SizeToContent(false);
        list.SetViewportHeight(75.0f);
        Require(list.MeasureDesiredSize().y == 75.0f, "list viewport height must apply when size-to-content is off");

        UI::Border border;
        auto *border_child = border.AddChild<UI::CheckBox>();
        border_child->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                .Size({30.0f, 15.0f}).Margin({5.0f, 3.0f, 7.0f, 4.0f});
        border.Arrange(0.0f, 0.0f, 100.0f, 50.0f);
        border.Update(0.0f);
        const Vector4f child_rect = border_child->GetArrangeRect();
        Require(child_rect.z == 30.0f && child_rect.w == 15.0f, "border must honor child fixed size");
        Require(child_rect.x >= 5.0f && child_rect.y >= 3.0f, "border must honor child margins");
        Require(child_rect.x == border.GetContentRect().x + 5.0f,
                "legacy border alignment must retain left positioning");
        border_child->GetSlotAs<UI::LinearSlot>().CrossAlignment(UI::EAlignment::kCenter);
        border.Update(0.0f);
        const f32 centered_x = border.GetContentRect().x + 5.0f + (border.GetContentRect().z - 12.0f - 30.0f) * 0.5f;
        Require(border_child->GetArrangeRect().x == centered_x, "explicit border center alignment must be honored");
        const String linear_name = "linear_slot";
        JsonArchive linear_writer;
        auto &linear_slot = border_child->GetSlotAs<UI::LinearSlot>();
        SerializerWrapper<UI::LinearSlot>::Serialize(&linear_slot, linear_writer, &linear_name);
        JsonArchive linear_reader;
        Require(linear_reader.LoadFromString(linear_writer.SaveToString()), "linear slot JSON must parse");
        UI::LinearSlot restored_linear;
        SerializerWrapper<UI::LinearSlot>::Deserialize(&restored_linear, linear_reader, &linear_name);
        Require(restored_linear._use_border_alignment, "explicit border alignment must survive serialization");
        JsonArchive legacy_linear_reader;
        Require(legacy_linear_reader.LoadFromString(R"({"linear_slot":{"_cross_align":"kCenter"}})"),
                "legacy linear slot JSON must parse");
        UI::LinearSlot legacy_linear;
        SerializerWrapper<UI::LinearSlot>::Deserialize(&legacy_linear, legacy_linear_reader, &linear_name);
        Require(!legacy_linear._use_border_alignment, "legacy linear slots must retain their border alignment mode");

        UI::Button button("a");
        const f32 short_width = button.MeasureDesiredSize().x;
        button.SetText("A considerably longer button label");
        Require(button.MeasureDesiredSize().x > short_width, "auto button must measure its text");

        UI::Border small;
        small.SetPadding(UI::Padding(10.0f));
        small.Arrange(0.0f, 0.0f, 5.0f, 5.0f);
        const Vector4f content = small.GetContentRect();
        Require(content.z == 0.0f && content.w == 0.0f, "content dimensions must not be negative");
        small.Update(0.0f);
        small.SetPadding(UI::Padding(1.0f));
        Require(small.GetContentRect().z == 3.0f, "changing padding must invalidate layout");

        UI::Dropdown dropdown({"first", "second"});
        dropdown.Arrange(0.0f, 0.0f, 160.0f, 30.0f);
        dropdown.Update(0.0f);
        UI::CollapsibleView collapsible("section");
        collapsible.Arrange(0.0f, 0.0f, 160.0f, 80.0f);
        collapsible.Update(0.0f);
        collapsible.SetCollapsed(true);
        collapsible.Update(0.0f);
        collapsible.SetCollapsed(false);
        collapsible.Update(0.0f);

        LayoutSmokeScrollView scroll;
        auto *scroll_content = scroll.AddChild<UI::Canvas>();
        auto *scroll_leaf = scroll_content->AddChild<UI::Border>();
        scroll_leaf->GetSlotAs<UI::CanvasSlot>().Size({40.0f, 200.0f});
        scroll_content->Translate({7.0f, 11.0f});
        scroll.Arrange(0.0f, 0.0f, 100.0f, 100.0f);
        scroll.Update(0.0f);
        scroll.SetTargetOffset({0.0f, -80.0f});
        scroll.PreUpdate(1.0f);
        scroll.Update(0.0f);
        Vector4f scroll_rect = scroll_content->GetArrangeRect();
        Require(scroll_rect.x == 7.0f && scroll_rect.y == -69.0f, "scroll must preserve child translation");
        scroll_leaf->GetSlotAs<UI::CanvasSlot>().Size({40.0f, 20.0f});
        scroll.Update(0.0f);
        scroll_rect = scroll_content->GetArrangeRect();
        Require(scroll_rect.x == 7.0f && scroll_rect.y == 11.0f, "shrinking content must clamp scroll immediately");

        LayoutSmokeScrollView clipped_scroll;
        auto *clipped_content = clipped_scroll.AddChild<UI::Canvas>();
        auto *large_child = clipped_content->AddChild<UI::Border>();
        large_child->GetSlotAs<UI::CanvasSlot>().Size({200.0f, 200.0f});
        clipped_scroll.SetPadding(UI::Padding(2.0f));
        clipped_scroll.Translate({30.0f, 40.0f});
        clipped_scroll.Arrange(0.0f, 0.0f, 104.0f, 104.0f);
        clipped_scroll.Update(0.0f);
        const Vector4f viewport_rect = clipped_scroll.ViewportRect();
        Require(viewport_rect.x == 32.0f && viewport_rect.y == 42.0f && viewport_rect.z == 94.0f &&
                    viewport_rect.w == 94.0f, "scroll clip must match the padded viewport after both bars");
        Require(clipped_scroll.HitTest({129.0f, 130.0f}) == &clipped_scroll,
                "scrollbar gutter must not pass hit tests to content");
        clipped_scroll.Arrange(0.0f, 0.0f, 4.0f, 4.0f);
        clipped_scroll.Rotate(45.0f);
        clipped_scroll.Update(0.0f);
        const Vector4f empty_viewport = clipped_scroll.ViewportRect();
        Require(empty_viewport.z == 0.0f && empty_viewport.w == 0.0f,
                "an empty rotated viewport must produce an empty clip");
    }

    void CheckTextAutoWrap()
    {
        Require(UI::UIManager::Get() != nullptr && UI::UIManager::Get()->GetFont(UI::EUIFontRole::kBody) != nullptr,
                "Text wrapping checks require the body font loaded by Application initialization");

        const String source_text =
            "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu\n"
            "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu\n"
            "UTF8: \xE4\xB8\xAD\xE6\x96\x87 alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu";
        UI::Text plain_text(source_text);
        Require(!plain_text.IsAutoWrapEnabled(), "Text must keep its legacy no-wrap default");
        const Vector2f plain_narrow = plain_text.MeasureDesiredSize(96.0f);
        const Vector2f plain_wide = plain_text.MeasureDesiredSize(640.0f);
        Require(std::abs(plain_narrow.y - plain_wide.y) < 0.1f,
                "default Text must keep the same line height under different available widths");
        Require(plain_text.GetText() == source_text, "measuring Text must preserve explicit LF and UTF-8 source text");

        auto configure_wrapped = [&](UI::Text *text)
        {
            text->SetText(source_text);
            text->SetAutoWrap(true);
            text->SetWrapWidth(0.0f);
        };

        UI::Text measured_text(source_text);
        measured_text.SetAutoWrap(true);
        measured_text.SetWrapWidth(0.0f);
        const Vector2f measured_narrow = measured_text.MeasureDesiredSize(96.0f);
        const Vector2f measured_wide = measured_text.MeasureDesiredSize(640.0f);
        Require(measured_narrow.y > measured_wide.y,
                "auto-wrapped Text must gain lines at narrow width and lose lines when widened");
        Require(measured_text.GetText() == source_text, "auto wrapping must not rewrite explicit LF or UTF-8 source text");

        UI::Text capped_text(source_text);
        capped_text.SetAutoWrap(true);
        capped_text.SetWrapWidth(173.0f);
        Require(std::abs(capped_text.WrapWidth() - 173.0f) < 0.001f, "Text must retain its explicit wrap width cap");
        const Vector2f capped_size = capped_text.MeasureDesiredSize(640.0f);
        capped_text.SetWrapWidth(0.0f);
        const Vector2f uncapped_size = capped_text.MeasureDesiredSize(640.0f);
        Require(capped_size.y > uncapped_size.y,
                "this explicit wrap width cap must produce more lines than the wider available parent width");

        auto require_final_width_measure = [&](UI::Text *text, const char *message)
        {
            const Vector4f rect = text->GetArrangeRect();
            const Vector2f measured = text->MeasureDesiredSize(rect.z);
            Require(rect.z > 0.0f && std::abs(rect.w - measured.y) < 0.1f, message);
        };

        UI::VerticalBox vertical;
        auto *vertical_text = vertical.AddChild<UI::Text>(source_text);
        configure_wrapped(vertical_text);
        vertical_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        vertical.Arrange(0.0f, 0.0f, 96.0f, 500.0f);
        vertical.Update(0.0f);
        const Vector4f vertical_narrow_rect = vertical_text->GetArrangeRect();
        require_final_width_measure(vertical_text, "VBox Text height must match its final width in the same layout pass");
        vertical.Arrange(0.0f, 0.0f, 640.0f, 500.0f);
        vertical.Update(0.0f);
        const Vector4f vertical_wide_rect = vertical_text->GetArrangeRect();
        require_final_width_measure(vertical_text, "resized VBox Text height must use its final arranged width");
        Require(vertical_narrow_rect.w > vertical_wide_rect.w && vertical_wide_rect.z > vertical_narrow_rect.z,
                "VBox Fill/Auto Text must reflow after its parent width changes");

        UI::HorizontalBox horizontal;
        auto *horizontal_text = horizontal.AddChild<UI::Text>(source_text);
        configure_wrapped(horizontal_text);
        horizontal_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        horizontal.AddChild<UI::Border>()->GetSlotAs<UI::LinearSlot>()
            .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({24.0f, 24.0f});
        horizontal.Arrange(0.0f, 0.0f, 120.0f, 300.0f);
        horizontal.Update(0.0f);
        const Vector4f horizontal_narrow_rect = horizontal_text->GetArrangeRect();
        require_final_width_measure(horizontal_text, "HBox Fill/Auto Text height must use its final allocated width");
        horizontal.Arrange(0.0f, 0.0f, 640.0f, 300.0f);
        horizontal.Update(0.0f);
        const Vector4f horizontal_wide_rect = horizontal_text->GetArrangeRect();
        require_final_width_measure(horizontal_text, "resized HBox Text height must use its final allocated width");
        Require(horizontal_narrow_rect.w > horizontal_wide_rect.w && horizontal_wide_rect.z > horizontal_narrow_rect.z,
                "HBox Fill/Auto Text must reflow using the final width allocated in the same pass");

        LayoutSmokeScrollView scroll;
        auto *scroll_text = scroll.AddChild<UI::Text>(source_text);
        configure_wrapped(scroll_text);
        scroll_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        const f32 scroll_height = scroll_text->MeasureDesiredSize(640.0f).y + 1.0f;
        scroll.Arrange(0.0f, 0.0f, 96.0f, scroll_height);
        scroll.Update(0.0f);
        Require(scroll.HasVerticalScrollbar(), "narrow wrapped Text must activate the ScrollView vertical bar");
        scroll.Arrange(0.0f, 0.0f, 640.0f, scroll_height);
        scroll.Update(0.0f);
        Require(!scroll.HasVerticalScrollbar(), "widening wrapped Text must clear a no-longer-needed vertical bar");
        Require(scroll_text->GetText() == source_text, "ScrollView wrapping must leave the original Text unchanged");

        const String text_name = "text";
        UI::Text persisted(source_text);
        persisted.SetAutoWrap(true);
        persisted.SetWrapWidth(173.0f);
        JsonArchive writer;
        SerializerWrapper<UI::Text>::Serialize(&persisted, writer, &text_name);
        JsonArchive reader;
        Require(reader.LoadFromString(writer.SaveToString()), "Text auto-wrap JSON must parse");
        UI::Text restored;
        SerializerWrapper<UI::Text>::Deserialize(&restored, reader, &text_name);
        Require(restored.IsAutoWrapEnabled() && std::abs(restored.WrapWidth() - 173.0f) < 0.001f,
                "Text auto-wrap and wrap width must survive serialization");
        Require(restored.GetText() == source_text, "Text serialization must preserve explicit LF and UTF-8 content");

        JsonArchive legacy_reader;
        Require(legacy_reader.LoadFromString(R"({"text":{"_text":"legacy"}})"),
                "legacy Text JSON without wrap fields must parse");
        UI::Text legacy;
        SerializerWrapper<UI::Text>::Deserialize(&legacy, legacy_reader, &text_name);
        Require(!legacy.IsAutoWrapEnabled() && legacy.WrapWidth() == 0.0f,
                "legacy Text JSON without wrap fields must retain defaults");
    }

    void CheckHiddenHitTesting()
    {
        UI::VerticalBox root;
        auto *button = root.AddChild<UI::Button>("hidden");
        button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                .Size({100.0f, 30.0f});
        root.Arrange(0.0f, 0.0f, 120.0f, 60.0f);
        root.Update(0.0f);
        const Vector2f before = root.MeasureDesiredSize();
        button->SetVisible(false);
        root.Update(0.0f);
        Require(root.MeasureDesiredSize().y == before.y, "hidden elements must retain their layout space");
        Require(root.HitTest({10.0f, 10.0f}) != button, "hidden button must not receive hit tests");
        Require(button->_visibility == UI::EVisibility::kHide, "visibility changes must update serialized state");
        bool clicked = false;
        button->OnMouseClick() += [&](UI::UIEvent &) { clicked = true; };
        UI::UIEvent event{};
        event._type = UI::UIEvent::EType::kMouseClick;
        event._target = event._current_target = button;
        button->OnEvent(event);
        Require(!clicked, "hidden controls must ignore captured events");

        UI::Border hidden_border;
        hidden_border.SetVisible(false);
        const String name = "element";
        JsonArchive writer;
        SerializerWrapper<UI::Border>::Serialize(&hidden_border, writer, &name);
        JsonArchive reader;
        Require(reader.LoadFromString(writer.SaveToString()), "hidden element JSON must parse");
        UI::Border restored_border;
        SerializerWrapper<UI::Border>::Deserialize(&restored_border, reader, &name);
        Require(!restored_border.IsVisible(), "serialized hidden element must remain hidden after loading");

        button->SetVisibility(UI::EVisibility::kCollapsed);
        root.Update(0.0f);
        Require(root.MeasureDesiredSize().y == 0.0f, "collapsed child must consume no layout space");
        button->SetVisible(true);
        root.Update(0.0f);
        Require(root.MeasureDesiredSize().y == before.y, "restoring a collapsed child must restore its space");

        UI::Border collapsed_border;
        collapsed_border.SetVisibility(UI::EVisibility::kCollapsed);
        JsonArchive collapsed_writer;
        SerializerWrapper<UI::Border>::Serialize(&collapsed_border, collapsed_writer, &name);
        JsonArchive collapsed_reader;
        Require(collapsed_reader.LoadFromString(collapsed_writer.SaveToString()), "collapsed element JSON must parse");
        UI::Border restored_collapsed;
        SerializerWrapper<UI::Border>::Deserialize(&restored_collapsed, collapsed_reader, &name);
        Require(restored_collapsed.IsLayoutCollapsed() && !restored_collapsed.IsVisible(),
                "collapsed visibility must survive serialization");

        UI::Canvas collapsed_canvas;
        auto *canvas_item = collapsed_canvas.AddChild<UI::Border>();
        canvas_item->GetSlotAs<UI::CanvasSlot>().Position({10.0f, 20.0f}).Size({30.0f, 40.0f});
        canvas_item->SetVisibility(UI::EVisibility::kCollapsed);
        Require(collapsed_canvas.MeasureDesiredSize().x == 0.0f && collapsed_canvas.MeasureDesiredSize().y == 0.0f,
                "canvas must ignore collapsed children when measuring");

        UI::SplitView split_layout;
        auto *first = split_layout.AddChild<UI::Border>();
        auto *second = split_layout.AddChild<UI::Border>();
        split_layout.Arrange(0.0f, 0.0f, 100.0f, 50.0f);
        split_layout.Update(0.0f);
        first->SetVisibility(UI::EVisibility::kCollapsed);
        split_layout.Update(0.0f);
        Require(second->GetArrangeRect().z == 100.0f, "remaining split child must fill when its sibling is collapsed");

        UI::CollapsibleView section("section");
        Require(section.MeasureDesiredSize().y > 0.0f, "section header must have a desired height");
        section.GetHeader()->SetVisibility(UI::EVisibility::kCollapsed);
        Require(section.MeasureDesiredSize().y == 0.0f, "collapsed section header must consume no height");

        UI::Canvas canvas;
        UI::Slider slider;
        UI::ScrollView scroll;
        UI::Dropdown dropdown;
        UI::SplitView split;
        UI::ColorPicker picker;
        UI::UIElement *elements[] = {&canvas, &slider, &scroll, &dropdown, &split, &picker};
        for (UI::UIElement *element: elements)
        {
            element->Arrange(0.0f, 0.0f, 100.0f, 100.0f);
            element->SetVisible(false);
            Require(element->HitTest({10.0f, 10.0f}) == nullptr, "hidden controls must not receive hit tests");
        }
    }

    void CheckContainerRoundTrips()
    {
        const String name = "element";
        UI::ListView source_list;
        source_list.AddItem(MakeRef<UI::Border>());
        source_list.SizeToContent(true);
        JsonArchive list_writer;
        SerializerWrapper<UI::ListView>::Serialize(&source_list, list_writer, &name);
        JsonArchive list_reader;
        Require(list_reader.LoadFromString(list_writer.SaveToString()), "list JSON must parse");
        UI::ListView restored_list;
        SerializerWrapper<UI::ListView>::Deserialize(&restored_list, list_reader, &name);
        Require(restored_list.MeasureDesiredSize().y == 20.0f, "loaded list must measure its restored item");
        restored_list.AddItem(MakeRef<UI::Border>());
        Require(restored_list.MeasureDesiredSize().y == 40.0f,
                "loaded list must add items to the restored content box");
        auto *first_item = restored_list.GetChildren()[0]->GetChildren()[0].get();
        first_item->SetVisibility(UI::EVisibility::kCollapsed);
        restored_list.Arrange(0.0f, 0.0f, 100.0f, 60.0f);
        restored_list.Update(0.0f);
        UI::UIEvent click{};
        click._type = UI::UIEvent::EType::kMouseClick;
        click._target = click._current_target = &restored_list;
        click._mouse_position = {10.0f, 10.0f};
        restored_list.OnEvent(click);
        Require(restored_list.GetSelectedIndices().size() == 1 && restored_list.GetSelectedIndices()[0] == 1,
                "collapsed list items must not intercept selection");

        UI::TreeView source_tree;
        JsonArchive tree_writer;
        SerializerWrapper<UI::TreeView>::Serialize(&source_tree, tree_writer, &name);
        JsonArchive tree_reader;
        Require(tree_reader.LoadFromString(tree_writer.SaveToString()), "tree JSON must parse");
        UI::TreeView restored_tree;
        SerializerWrapper<UI::TreeView>::Deserialize(&restored_tree, tree_reader, &name);
        restored_tree.SetDataSource(nullptr);
        restored_tree.Arrange(0.0f, 0.0f, 100.0f, 100.0f);
        restored_tree.Update(0.0f);

        UI::Dropdown source_dropdown({"one", "two"});
        JsonArchive dropdown_writer;
        SerializerWrapper<UI::Dropdown>::Serialize(&source_dropdown, dropdown_writer, &name);
        JsonArchive dropdown_reader;
        Require(dropdown_reader.LoadFromString(dropdown_writer.SaveToString()), "dropdown JSON must parse");
        UI::Dropdown restored_dropdown;
        SerializerWrapper<UI::Dropdown>::Deserialize(&restored_dropdown, dropdown_reader, &name);
        restored_dropdown.SetSelectedIndex(1, false);
        restored_dropdown.Arrange(0.0f, 0.0f, 120.0f, 30.0f);
        restored_dropdown.Update(0.0f);
        Require(restored_dropdown.GetSelectedText() == "two", "loaded dropdown must use its restored content");

        JsonArchive missing_dropdown_reader;
        Require(missing_dropdown_reader.LoadFromString(R"({"element":{"_children":[]}})"),
                "incomplete dropdown JSON must parse");
        UI::Dropdown missing_dropdown;
        SerializerWrapper<UI::Dropdown>::Deserialize(&missing_dropdown, missing_dropdown_reader, &name);
        missing_dropdown.SetItems({"recovered"});
        missing_dropdown.SetSelectedIndex(0, false);
        missing_dropdown.Arrange(0.0f, 0.0f, 120.0f, 30.0f);
        missing_dropdown.Update(0.0f);
        Require(missing_dropdown.GetSelectedText() == "recovered", "incomplete dropdown must rebuild usable content");
        JsonArchive repaired_writer;
        SerializerWrapper<UI::Dropdown>::Serialize(&missing_dropdown, repaired_writer, &name);
        JsonArchive repaired_reader;
        Require(repaired_reader.LoadFromString(repaired_writer.SaveToString()), "repaired dropdown JSON must parse");
        UI::Dropdown repaired_dropdown;
        SerializerWrapper<UI::Dropdown>::Deserialize(&repaired_dropdown, repaired_reader, &name);
        Require(repaired_dropdown.GetChildren().size() == 1, "reloading repaired dropdown must not duplicate content");
        JsonArchive foreign_child_reader;
        Require(foreign_child_reader.LoadFromString(
                    R"({"element":{"_children":[{"_type_name":"Ailu::UI::Text",)"
                    R"("_text":"unused long text","_children":[]}]}})"),
                "dropdown with unrelated child JSON must parse");
        UI::Dropdown foreign_child_dropdown;
        SerializerWrapper<UI::Dropdown>::Deserialize(&foreign_child_dropdown, foreign_child_reader, &name);
        Require(foreign_child_dropdown.GetChildren().size() == 2 &&
                    foreign_child_dropdown.GetChildren()[0]->As<UI::Text>() != nullptr,
                "dropdown recovery must retain unrelated serialized children");
        foreign_child_dropdown.SetItems({"recovered"});
        foreign_child_dropdown.SetSelectedIndex(0, false);
        Require(foreign_child_dropdown.MeasureDesiredSize().x == missing_dropdown.MeasureDesiredSize().x,
                "preserved unrelated children must not change dropdown measurement");
    }

    void CheckSlider()
    {
        UI::Slider slider;
        slider.Arrange(0.0f, 0.0f, 200.0f, 24.0f);
        slider.Update(0.0f);
        auto send_mouse = [&](UI::UIEvent::EType type, Vector2f position)
        {
            UI::UIEvent event{};
            event._type = type;
            event._target = event._current_target = &slider;
            event._mouse_position = position;
            event._key_code = EKey::kLBUTTON;
            slider.OnEvent(event);
        };
        Require(slider.HitTest({170.0f, 12.0f}) == &slider, "track must remain clickable");
        send_mouse(UI::UIEvent::EType::kMouseEnter, {170.0f, 12.0f});
        Require(slider.IsHovered() && !slider.IsThumbHovered(), "track hover must not highlight the thumb");
        send_mouse(UI::UIEvent::EType::kMouseMove, {7.0f, 12.0f});
        Require(slider.IsThumbHovered(), "moving from track to thumb must highlight it");
        send_mouse(UI::UIEvent::EType::kMouseMove, {170.0f, 12.0f});
        Require(!slider.IsThumbHovered(), "moving from thumb to track must clear thumb hover");
        send_mouse(UI::UIEvent::EType::kMouseDown, {170.0f, 12.0f});
        slider.Update(0.0f);
        Require(slider.GetValue() > 0.7f, "clicking track must still change the value");
        send_mouse(UI::UIEvent::EType::kMouseUp, {170.0f, 12.0f});
        send_mouse(UI::UIEvent::EType::kMouseExit, {220.0f, 12.0f});
        Require(!slider.IsThumbHovered(), "mouse exit must clear thumb hover");

        slider.SetValue(0.0f, false);
        slider.Translate({40.0f, 30.0f});
        slider.Update(0.0f);
        send_mouse(UI::UIEvent::EType::kMouseEnter, {47.0f, 42.0f});
        Require(slider.IsThumbHovered(), "thumb hover must respect the element transform");
        slider.SetInteractiveEnabled(false);
        slider.Update(0.0f);
        Require(!slider.IsThumbHovered(), "disabled thumb must not remain hovered");
    }

    void CheckImageCache(SmokeApplication &app)
    {
        using namespace Render;
        auto texture = Texture2D::Create(4u, 4u, ETextureFormat::kRGBA8UNorm);
        Vector<u8> pixels(4u * 4u * 4u, 255u);
        texture->SetPixelData(pixels.data(), 0u);
        texture->ApplySync();
        auto widget = MakeRef<UI::Widget>();
        auto root = MakeRef<UI::Canvas>();
        auto *image = root->AddChild<UI::Image>(texture.get());
        image->GetSlotAs<UI::CanvasSlot>().Size({40.0f, 40.0f});
        widget->SetSize({100.0f, 60.0f});
        widget->AddToWidget(root);
        widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kTexture);
        UI::UIManager::Get()->RegisterWidget(widget);
        auto *renderer = UI::UIRenderer::Get();
        for (u32 frame = 0u; frame < 10u; ++frame)
            app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u,
                "untracked image dependencies must fall back to Geometry");
        widget->SetTextureCacheStaticImage(texture);
        bool has_hit = false;
        for (u32 frame = 0u; frame < 80u && !has_hit; ++frame)
        {
            app.RenderUI();
            has_hit = renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u;
        }
        Require(has_hit, "declared static atlas must reach a steady cache hit without a broad owner contract");
        const u64 static_revision = texture->UploadRevision();
        pixels[1] = 0u;
        texture->SetPixelData(pixels.data(), 0u);
        texture->ApplySync();
        GraphicsContext::Get().WaitForGpu();
        Require(texture->UploadRevision() > static_revision, "static atlas upload revision must advance");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "static atlas reupload must repaint cached pixels");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "static atlas reupload must settle");
        auto unknown_image = Texture2D::Create(4u, 4u, ETextureFormat::kRGBA8UNorm);
        unknown_image->SetPixelData(pixels.data(), 0u);
        unknown_image->ApplySync();
        image->SetTexture(unknown_image.get());
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u,
                "declaring one atlas must not authorize another image");
        auto *second_image = root->AddChild<UI::Image>(texture.get());
        second_image->GetSlotAs<UI::CanvasSlot>().Position({50.0f, 0.0f}).Size({40.0f, 40.0f});
        const Vector<Ref<Texture2D>> atlases = {texture, unknown_image};
        widget->SetTextureCacheStaticImages(atlases);
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "declaring both visible atlases must repaint the cache");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "two declared visible atlases must reach a cache hit");
        widget->SetTextureCacheStaticImages(atlases);
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "reapplying the same atlases must preserve the cache hit");
        for (const auto &atlas : atlases)
        {
            const u64 atlas_revision = atlas->UploadRevision();
            pixels[2] ^= 255u;
            atlas->SetPixelData(pixels.data(), 0u);
            atlas->ApplySync();
            GraphicsContext::Get().WaitForGpu();
            Require(atlas->UploadRevision() > atlas_revision, "each declared atlas upload must advance its revision");
            app.RenderUI();
            Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "uploading either atlas must repaint the cache");
            app.RenderUI();
            Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "either atlas upload must settle to a cache hit");
        }
        auto third_image = Texture2D::Create(4u, 4u, ETextureFormat::kRGBA8UNorm);
        third_image->SetPixelData(pixels.data(), 0u);
        third_image->ApplySync();
        image->SetTexture(third_image.get());
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u, "multiple declarations must not authorize a third image");
        image->SetTexture(unknown_image.get());
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "returning from image fallback must repaint the cache");
        widget->SetTextureCacheStaticImages({unknown_image});
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u, "replacing the atlas list must revoke removed images");
        widget->SetTextureCacheStaticImages(atlases);
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "restoring the atlas list must repaint the cache");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "restored atlas declarations must settle to a cache hit");
        widget->SetTextureCacheStaticImages({});
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u, "clearing the atlas list must restore image fallback");
        widget->SetTextureCacheStaticImages(atlases);
        widget->SetTextureCacheStaticImage(texture);
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u, "single-atlas setter must replace the previous atlas list");
        std::cout << "Multiple static atlas cache hit, idempotence, upload, replacement, clear and unknown image checks PASS\n" << std::flush;
        auto live_preview = RenderTexture::Create(16u, 16u, "UIUntrackedPreview", ERenderTargetFormat::kDefault);
        auto preview_cmd = CommandBufferPool::Get("UIUntrackedPreview");
        preview_cmd->SetRenderTarget(live_preview.get());
        preview_cmd->ClearRenderTarget(Colors::kWhite);
        GraphicsContext::Get().ExecuteCommandBufferSync(preview_cmd);
        CommandBufferPool::Release(preview_cmd);
        image->SetTexture(live_preview.get());
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u,
                "static atlas declaration must not authorize a live RenderTexture");
        image->SetTexture(texture.get());
        widget->SetTextureCacheStaticImage(nullptr);
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_resident_bytes == 0u,
                "removing the atlas declaration must restore image fallback");
        widget->SetTextureCacheImageRevision(0u);
        has_hit = false;
        for (u32 frame = 0u; frame < 80u && !has_hit; ++frame)
        {
            app.RenderUI();
            has_hit = renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u;
        }
        Require(has_hit, "audited image widget must reach a steady texture cache hit");
        widget->SetTextureCacheImageRevision(1u);
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "owner revision must repaint the cache");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "owner repaint must settle to a cache hit");
        const u64 old_revision = texture->UploadRevision();
        pixels[0] = 0u;
        texture->SetPixelData(pixels.data(), 0u);
        texture->ApplySync();
        GraphicsContext::Get().WaitForGpu();
        Require(texture->UploadRevision() > old_revision, "texture reupload must advance its revision");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "texture reupload must repaint cached pixels");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "reuploaded image must settle to a cache hit");
        auto preview = RenderTexture::Create(16u, 16u, "UIStaticPreview", ERenderTargetFormat::kDefault);
        auto clear_preview = [&]()
        {
            auto cmd = CommandBufferPool::Get("UIStaticPreview");
            cmd->SetRenderTarget(preview.get());
            cmd->ClearRenderTarget(Colors::kWhite);
            GraphicsContext::Get().ExecuteCommandBufferSync(cmd);
            CommandBufferPool::Release(cmd);
        };
        clear_preview();
        image->SetTexture(preview.get());
        widget->SetTextureCacheImageRevision(2u);
        app.RenderUI();
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "published static preview RT must cache");
        clear_preview();
        widget->SetTextureCacheImageRevision(3u);
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_dirty_count == 1u, "preview publication must repaint cached pixels");
        app.RenderUI();
        Require(renderer->GetFrameStats()._ui_texture_cache_hit_count == 1u, "preview publication must settle to a cache hit");
        UI::UIManager::Get()->UnRegisterWidget(widget.get());
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 3)
        return 2;
    LogMgr::Init();
    InstallCrashHandler();
    Application::SetEngineConfigPath(argv[2]);
    SmokeApplication app;
    ApplicationInitContext init;
    init._project_file_path = argv[1];
    init._enable_audio = false;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320;
    desc._window_height = desc._gameview_height = 180;
    if (app.Initialize(desc, init) != 0)
        return 3;
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    int result = 0;
    UI::UITheme theme = UI::UITheme::DefaultDark();
    UI::UIManager::Get()->SetTheme(&theme);
    Render::Camera camera(16.0f / 9.0f, 0.1f, 100.0f);
    camera.OutputSize(320u, 180u);
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = &camera;
    auto pipeline = MakeScope<PreviewSmokePipeline>();
    Render::RenderPipeline::Register(pipeline.get());
    auto scene = MakeRef<SceneManagement::Scene>("UIInteractionSmoke");
    SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
    Render::Camera::sCurrent = &camera;
    for (auto *feature: pipeline->GetRenderer()->GetFeatures())
        feature->SetActive(false);
    try
    {
        CheckHiddenLayout();
        CheckLayoutMeasurements();
        CheckTextAutoWrap();
        CheckHiddenHitTesting();
        CheckContainerRoundTrips();
        CheckSlider();
        std::cout << "Slider track/thumb hover, click, exit, transform and disabled checks PASS\n" << std::flush;
        CheckImageCache(app);
        Render::Camera preview_camera;
        preview_camera.OutputSize(2400u, 1080u);
        auto source_target = Render::RenderTexture::Create(16u, 16u, "AuthoredCameraTargetSmoke");
        preview_camera.TargetTexture(source_target.get());
        auto preview_target = Render::RenderTexture::Create(64u, 36u, "OnDemandPreviewSmoke");
        pipeline->SetPreviewCamera(&preview_camera, preview_target.get());
        const u64 preview_id = pipeline->PreviewCamera()->RuntimeId();
        Require(preview_id != preview_camera.RuntimeId() && pipeline->PreviewCamera()->OutputSize() == Vector2UInt(64u, 36u),
                "preview must own an independent identity and target-sized output");
        Require(preview_camera.OutputSize() == Vector2UInt(2400u, 1080u) && preview_camera.TargetTexture() == source_target.get(),
                "selecting preview must not modify the source output size or authored target");
        app.RenderUI();
        Require(pipeline->CameraCount() == 2u, "selecting camera must render the preview once");
        pipeline->SetPreviewCamera(&preview_camera, preview_target.get());
        app.RenderUI();
        Require(pipeline->CameraCount() == 1u, "unchanged preview must skip rendering");
        Require(pipeline->PreviewCamera()->RuntimeId() == preview_id, "refresh must retain the preview view identity");
        scene->MarkEdited();
        app.RenderUI();
        Require(pipeline->CameraCount() == 2u, "scene edit must refresh preview");
        scene->MarkEdited();
        app.RenderUI();
        Require(pipeline->CameraCount() == 2u, "another unsaved edit must refresh preview again");
        app.RenderUI();
        Require(pipeline->CameraCount() == 1u, "preview must return to cached state");
        pipeline->SetPreviewCamera(nullptr, nullptr);
        pipeline->SetPreviewCamera(&preview_camera, preview_target.get());
        app.RenderUI();
        Require(pipeline->CameraCount() == 2u, "reselecting camera must refresh preview");
        auto resized_target = Render::RenderTexture::Create(80u, 45u, "ResizedPreviewSmoke");
        pipeline->SetPreviewCamera(&preview_camera, resized_target.get());
        app.RenderUI();
        Require(pipeline->CameraCount() == 2u, "replacing preview target must refresh preview");
        pipeline->SetPreviewCamera(nullptr, nullptr);
        Require(preview_camera.OutputSize() == Vector2UInt(2400u, 1080u) && preview_camera.TargetTexture() == source_target.get(),
                "resizing and cancelling preview must preserve the source output size and authored target");
        std::cout << "On-demand preview selection, idle, repeated edits, reselection and target replacement PASS\n";
        std::cout << "GPU image cache fallback, hit, owner revision, texture reupload and static preview RT checks PASS\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
    scene.reset();
    pipeline.reset();
    Render::RenderPipeline::Register(nullptr);
    UI::UIManager::Get()->SetTheme(nullptr);
    app.Finalize();
    return result;
}
