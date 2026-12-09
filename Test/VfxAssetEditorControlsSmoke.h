#pragma once

#include "Assets/VfxAuthoring.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Editors/VfxAssetEditor.h"
#include "Framework/Common/KeyCode.h"
#include "UI/Basic.h"
#include "UI/Widget.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace Ailu::Tests::VfxAssetEditorControlsSmoke
{
    // Private initialized Editor fixture only. Synthetic public native-widget events/callbacks;
    // this does not claim Win32 routing, physical mouse input, rendering or disk-roundtrip acceptance.
    // Leaves two valid applied edits (curve and HDR RGBA) for the caller's Save/Close/Reload/Reopen check.
    inline Vector<String> Run(Editor::VfxAssetEditor &editor, const Guid &guid)
    {
        auto require = [](bool condition, const char *message)
        {
            if (!condition)
            {
                throw std::runtime_error(String("VfxAssetEditorControlsSmoke: ") + message);
            }
        };
        auto canonical = [&]
        {
            VfxEffectDesc description;
            String error;
            require(Editor::VfxAuthoring::ReadDescription(guid, description, error), "read registered VFX description");
            return EncodeVfxEffect(description);
        };
        auto json = [&](const String &text)
        {
            Editor::AutomationValue value;
            require(Editor::AutomationJson::Read(text, value), "parse canonical description");
            return value;
        };
        auto find = [&](const String &name)
        {
            UI::UIElement *found = nullptr;
            auto visit = [&](auto &&self, UI::UIElement *node) -> void
            {
                if (!node || found)
                {
                    return;
                }
                if (node->Name() == name)
                {
                    found = node;
                    return;
                }
                for (const auto &child: node->GetChildren())
                {
                    self(self, child.get());
                }
            };
            require(editor.ContentWidget() != nullptr, "editor must have its real content widget");
            visit(visit, editor.ContentWidget()->Root());
            require(found != nullptr, "named production control must exist");
            return found;
        };
        auto dispatch = [](UI::UIElement *control, UI::UIEvent::EType type, Vector2f point)
        {
            UI::UIEvent event{};
            event._type = type;
            event._mouse_position = point;
            event._key_code = EKey::kLBUTTON;
            event._target = control;
            event._current_target = control;
            control->OnEvent(event);
            return event._is_handled;
        };
        auto action = [&](const char *name)
        {
            require(dispatch(find(name), UI::UIEvent::EType::kMouseClick, {}), "real toolbar callback must handle click");
            // Normal public lifecycle rebuilds controls after ReadCurrent, never test-only private refresh.
            editor.Update(0.0f);
        };
        auto input = [&](const String &path, const String &text)
        {
            auto *control = dynamic_cast<UI::InputBlock *>(find("Vfx.Field." + path));
            require(control != nullptr, "numeric field must be the production InputBlock");
            control->SetContent(text, true);
        };
        auto update = [&]() -> const Editor::AutomationObject &
        {
            return editor.GetDraft().AsObject().at("emitters").AsArray().front().AsObject().at("update").AsObject();
        };
        auto &commands = Editor::EditorCommandManager::Get();
        require(editor.GetAssetGuid() == guid && !editor.HasDraft(), "caller must provide an open clean draft for this asset");
        editor.Update(0.0f);
        const String before = canonical();
        const auto history = commands.UndoCount();
        const auto redo_history = commands.RedoCount();
        const auto edit_revision = editor.EditState()._revision;
        const auto &keys = update().at("size_over_lifetime").AsArray();
        require(keys.size() == 2u, "fixture must have the first emitter's actual two-key size curve");
        const auto first_key = keys.front().AsObject();
        f32 range = 1.0f;
        for (const auto &key: keys)
        {
            range = std::max(range, static_cast<f32>(key.AsObject().at("value").AsFloat()));
        }
        auto *plot = find("Vfx.Curve.emitters/0/update/size_over_lifetime");
        plot->EnsureStyleResolved();
        plot->Arrange(20.0f, 30.0f, 400.0f, 100.0f);
        const auto rect = plot->GetArrangeRect();
        require(rect.z > 0.0f && rect.w > 0.0f, "production plot must accept public Arrange");
        const Vector2f point{rect.x + static_cast<f32>(first_key.at("t").AsFloat()) * rect.z,
                             rect.y + (1.0f - static_cast<f32>(first_key.at("value").AsFloat()) / range) * rect.w};
        require(dispatch(plot, UI::UIEvent::EType::kMouseDown, point) && plot->IsPressed(), "public down must select the real curve key");
        dispatch(plot, UI::UIEvent::EType::kMouseMove, {rect.x + 0.18f * rect.z, rect.y + 0.63f * rect.w});
        dispatch(plot, UI::UIEvent::EType::kMouseMove, {rect.x + 0.28f * rect.z, rect.y + 0.47f * rect.w});
        require(editor.HasDraft() && editor.GetDraft() != json(before), "curve moves must modify the GUI draft");
        require(canonical() == before && editor.EditState()._revision == edit_revision && commands.UndoCount() == history &&
                        commands.RedoCount() == redo_history,
                "curve moves must not publish an asset or history command");
        const auto &moved = update().at("size_over_lifetime").AsArray().front().AsObject();
        require(std::abs(moved.at("t").AsFloat() - 0.28) < 0.0001 &&
                        std::abs(moved.at("value").AsFloat() - 0.53 * range) < 0.0001,
                "real curve callback must preserve the final dragged time/value");
        dispatch(plot, UI::UIEvent::EType::kMouseUp, {rect.x + 0.28f * rect.z, rect.y + 0.47f * rect.w});
        const String released_draft = Editor::AutomationJson::Write(editor.GetDraft());
        dispatch(plot, UI::UIEvent::EType::kMouseMove, {rect.x + 0.4f * rect.z, rect.y + 0.2f * rect.w});
        require(!plot->IsPressed() && Editor::AutomationJson::Write(editor.GetDraft()) == released_draft,
                "released curve must stop responding to uncaptured moves");
        const auto validated_curve = Editor::VfxAuthoring::Validate(released_draft);
        require(validated_curve._success, "dragged curve draft must obey the production validator");
        action("Vfx.Apply");
        const String curve_after = canonical();
        require(!editor.HasDraft() && curve_after != before && curve_after == validated_curve._normalized_json &&
                        commands.UndoCount() == history + 1u && commands.RedoCount() == 0u,
                "curve Apply must publish exactly one shared command and the complete draft");
        action("Vfx.Undo");
        require(canonical() == before && commands.UndoCount() == history && commands.RedoCount() == 1u,
                "one toolbar Undo must restore the entire pre-curve asset");
        action("Vfx.Redo");
        require(canonical() == curve_after && commands.UndoCount() == history + 1u && commands.RedoCount() == 0u,
                "one toolbar Redo must restore the entire curve edit");

        const auto cancel_history = commands.UndoCount();
        input("emitters/0/update/size_over_lifetime/0/value", "0.333333");
        require(editor.HasDraft() && editor.GetDraft() != json(curve_after) && canonical() == curve_after &&
                        commands.UndoCount() == cancel_history,
                "real numeric widget callback must produce only a local cancellable draft");
        action("Vfx.Cancel");
        require(!editor.HasDraft() && editor.GetDraft() == json(curve_after) && canonical() == curve_after &&
                        commands.UndoCount() == cancel_history,
                "real Cancel toolbar callback must discard the draft without publishing");

        const auto original_rgba = update().at("color_over_lifetime").AsArray().front().AsObject().at("color").AsArray();
        require(original_rgba.size() == 4u, "fixture must expose a real four-component gradient key");
        const char *primary[] = {"2.5", "1.25", "0.75", "0.375"};
        const char *alternate[] = {"3.5", "1.75", "0.625", "0.625"};
        const f64 primary_values[] = {2.5, 1.25, 0.75, 0.375};
        f64 expected_rgba[4]{};
        for (u32 axis = 0u; axis < 4u; ++axis)
        {
            const String text = original_rgba[axis].AsFloat() == primary_values[axis] ? alternate[axis] : primary[axis];
            expected_rgba[axis] = std::stod(text);
            input("emitters/0/update/color_over_lifetime/0/color/" + std::to_string(axis), text);
        }
        const auto &draft_rgba = update().at("color_over_lifetime").AsArray().front().AsObject().at("color").AsArray();
        for (u32 axis = 0u; axis < 4u; ++axis)
        {
            require(draft_rgba[axis].AsFloat() == expected_rgba[axis], "RGBA widget callbacks must preserve every numeric component");
        }
        require(editor.HasDraft() && canonical() == curve_after && commands.UndoCount() == cancel_history && commands.RedoCount() == 0u,
                "HDR RGBA numeric edits must remain a separate local draft before Apply");
        const auto validated_rgba = Editor::VfxAuthoring::Validate(Editor::AutomationJson::Write(editor.GetDraft()));
        require(validated_rgba._success, "HDR RGB above one and independent alpha must validate");
        action("Vfx.Apply");
        const String rgba_after = canonical();
        require(!editor.HasDraft() && rgba_after != curve_after && rgba_after == validated_rgba._normalized_json &&
                        commands.UndoCount() == cancel_history + 1u,
                "HDR RGBA Apply must publish exactly one separate shared command without clamping RGB");
        action("Vfx.Undo");
        require(canonical() == curve_after && commands.UndoCount() == cancel_history && commands.RedoCount() == 1u,
                "one Undo must remove the complete RGBA edit while keeping the curve edit");
        action("Vfx.Redo");
        require(!editor.HasDraft() && canonical() == rgba_after && editor.GetDraft() == json(rgba_after) &&
                        commands.UndoCount() == cancel_history + 1u && commands.RedoCount() == 0u,
                "one Redo must restore the complete RGBA edit and leave a valid applied draft");
        return {"synthetic public CurvePlot drag changes draft only until one Apply command; one Undo/Redo restores full descriptions",
                "released CurvePlot stops editing without consulting physical mouse state",
                "real InputBlock callback and Cancel toolbar discard local numeric edits without asset/history mutation",
                "four HDR RGBA InputBlock callbacks preserve RGB above one and alpha; separate Apply and one Undo/Redo preserve complete values"};
    }
}// namespace Ailu::Tests::VfxAssetEditorControlsSmoke
