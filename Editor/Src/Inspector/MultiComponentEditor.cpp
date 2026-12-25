#include "Inspector/MultiComponentEditor.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "UI/ObjectAssetDropdown.h"
#include "Framework/Common/Input.h"
#include "UI/ColorPicker.h"
#include "UI/UIFramework.h"
#include <cmath>
#include <charconv>
#include <cctype>

namespace Ailu::Editor
{
    namespace
    {
        class InspectorColorPicker final : public UI::ColorPicker
        {
        public:
            InspectorColorPicker(Color color, std::function<void()> finish)
                : UI::ColorPicker(color), _finish(std::move(finish)) {}
            ~InspectorColorPicker() override { _finish(); }
        private:
            std::function<void()> _finish;
        };

        bool EqualValue(const InspectorValue &lhs, const InspectorValue &rhs)
        {
            if (lhs.index() != rhs.index())
                return false;
            if (const auto *number = std::get_if<double>(&lhs))
                return std::abs(*number - std::get<double>(rhs)) <= 0.000001;
            return lhs == rhs;
        }

        bool IsGuidText(const String &text)
        {
            if (text.empty()) return true;
            if (text.size() != 36) return false;
            for (u32 index = 0; index < text.size(); ++index)
                if (index == 8 || index == 13 || index == 18 || index == 23)
                {
                    if (text[index] != '-') return false;
                }
                else if (!std::isxdigit(static_cast<unsigned char>(text[index]))) return false;
            return true;
        }

        String FormatValue(const InspectorValue &value)
        {
            return std::visit([](const auto &data) -> String
            {
                using TValue = std::decay_t<decltype(data)>;
                if constexpr (std::is_same_v<TValue, String>)
                    return data;
                else if constexpr (std::is_same_v<TValue, Guid>)
                    return data.IsEmpty() ? String{} : data.ToString();
                else if constexpr (std::is_same_v<TValue, Vector4f>)
                    return FormatColorButtonText(data, true);
                else if constexpr (std::is_same_v<TValue, double>)
                    return std::format("{:.4f}", data);
                else
                    return std::format("{}", data);
            }, value);
        }
    }

    InspectorAggregate ReadInspectorAggregate(const InspectorField &field, InspectorScene &scene,
                                              const Vector<Guid> &guids)
    {
        InspectorAggregate aggregate;
        for (const auto &guid : guids)
        {
            const auto entity = scene.FindEntity(guid);
            const auto value = scene.IsValidEntity(entity) && field._read ? field._read(scene, entity) : std::nullopt;
            if (!value)
            {
                aggregate._available = false;
                continue;
            }
            if (!aggregate._value)
                aggregate._value = value;
            else
                aggregate._mixed |= !EqualValue(*aggregate._value, *value);
        }
        aggregate._available &= !guids.empty() && aggregate._value.has_value();
        return aggregate;
    }

    InspectorPropertyCommand::InspectorPropertyCommand(const Ref<InspectorScene> &scene, Vector<Guid> guids,
                                                       InspectorField field) : _scene(scene), _field(std::move(field))
    {
        if (scene == nullptr || !_field._capture)
            return;
        for (const auto &guid : guids)
        {
            const auto entity = scene->FindEntity(guid);
            if (scene->IsValidEntity(entity) && _field._read(*scene, entity))
                _targets.push_back({guid, _field._capture(*scene, entity), {}});
        }
    }

    bool InspectorPropertyCommand::Preview(const InspectorValue &value)
    {
        const auto scene = _scene.lock();
        if (scene == nullptr || !_field._write || _field._read_only)
            return false;
        if (const auto *number = std::get_if<double>(&value); number != nullptr && !std::isfinite(*number))
            return false;
        // Validate every selected target before publishing any value.
        for (const auto &target : _targets)
        {
            const auto entity = scene->FindEntity(target._guid);
            if (!scene->IsValidEntity(entity)) continue;
            if ((_field._enabled && !_field._enabled(*scene, entity)) ||
                (_field._validate && !_field._validate(*scene, entity, value).empty())) return false;
        }
        bool changed = false;
        for (auto &target : _targets)
        {
            const auto entity = scene->FindEntity(target._guid);
            if (!scene->IsValidEntity(entity))
                continue;
            const auto before = _field._read(*scene, entity);
            if (!before || before->index() != value.index() || (!_field._action && EqualValue(*before, value)))
                continue;
            _field._write(*scene, entity, value);
            target._after = _field._capture(*scene, entity);
            const auto after = _field._read(*scene, entity);
            changed |= _field._action || (after && !EqualValue(*before, *after));
        }
        _changed |= changed;
        if (changed && _field._persistent)
            scene->MarkEdited();
        return changed;
    }

    EditorCommandResult InspectorPropertyCommand::Validate(EditorCommandContext &context)
    {
        const auto scene = _scene.lock();
        if (scene == nullptr || (context._scene != nullptr && context._scene != scene.get()))
            return {false, "scene_revision_conflict", "The original component target is unavailable"};
        return {true, {}, {}};
    }

    EditorCommandResult InspectorPropertyCommand::Apply(bool undo)
    {
        const auto scene = _scene.lock();
        if (scene == nullptr)
            return {false, "scene_revision_conflict", "The original component target is unavailable"};
        if (!_field._restore)
            return {false, "command_failed", "The component field does not support restore"};
        bool applied = false;
        for (const auto &target : _targets)
        {
            const auto entity = scene->FindEntity(target._guid);
            const auto &state = undo ? target._before : target._after;
            if (target._after.has_value() && state.has_value() && scene->IsValidEntity(entity) &&
                !scene->IsEntityPendingDelete(entity))
            {
                _field._restore(*scene, entity, state);
                applied = true;
            }
        }
        if (applied && _field._persistent)
            scene->MarkEdited();
        return {true, {}, {}};
    }

    EditorCommandResult InspectorPropertyCommand::Execute(EditorCommandContext &)
    {
        if (_initially_applied)
        {
            _initially_applied = false;
            return {true, {}, {}};
        }
        return Apply(false);
    }

    EditorCommandResult InspectorPropertyCommand::Undo(EditorCommandContext &)
    {
        return Apply(true);
    }

    EditorCommandResult InspectorPropertyCommand::Execute()
    {
        EditorCommandContext context;
        return Execute(context);
    }

    EditorCommandResult InspectorPropertyCommand::Undo()
    {
        EditorCommandContext context;
        return Undo(context);
    }

    MultiComponentEditor::~MultiComponentEditor()
    {
        _lifetime.reset();
        if (_history_subscription != 0u)
        {
            EditorCommandManager::Get().BeforeHistoryChange().Unsubscribe(_history_subscription);
            _history_subscription = 0u;
        }
        FinishEdit();
    }

    InspectorScene *MultiComponentEditor::ResolveScene() const
    {
        if (const auto scene = _scene.lock())
            return scene.get();
        const auto lifetime = _runtime_lifetime.lock();
        return lifetime && lifetime->_scene == _runtime_scene && (!_context._is_current || _context._is_current()) ?
            _runtime_scene : nullptr;
    }

    void MultiComponentEditor::FinishEdit()
    {
        for (u32 index = 0; index < _bindings.size(); ++index)
            if (_bindings[index]._input_dirty && _bindings[index]._input)
                ReadInput(index, _bindings[index]._input->GetContent(), true);
        if (_pending_command != nullptr && _pending_command->HasChanges())
            EditorCommandManager::Get().ExecuteCommand(std::move(_pending_command));
        _pending_command.reset();
        _editing_binding = -1;
    }

    bool MultiComponentEditor::BeginBindings(ComponentEditorContext &context)
    {
        FinishEdit();
        _context = context;
        if (context._scene == nullptr || context._content == nullptr)
            return false;
        _lifetime = MakeRef<int>(0);
        const auto owner = std::dynamic_pointer_cast<InspectorScene>(context._scene->SharedFromThis());
        _scene = owner;
        _runtime_scene = owner == nullptr ? context._scene : nullptr;
        _runtime_lifetime = context._scene->LifetimeReference();
        _guids.clear();
        _bindings.clear();
        const auto entities = context._entities.empty() ? Vector<ECS::Entity>{context._entity} : context._entities;
        for (auto entity : entities)
            if (const auto *guid = context._scene->FindEntityGuid(entity))
                _guids.push_back(*guid);
        if (_history_subscription == 0u)
        {
            _history_subscription = EditorCommandManager::Get().BeforeHistoryChange().Subscribe([this]()
            {
                UI::InputBlock *input = _editing_binding < 0 ? nullptr : _bindings[_editing_binding]._input;
                FinishEdit();
                if (input != nullptr && UI::UIManager::Get() != nullptr)
                    UI::UIManager::Get()->ClearFocus(input);
            });
        }
        return true;
    }

    void MultiComponentEditor::Build(ComponentEditorContext &context)
    {
        if (!BeginBindings(context))
            return;
        for (auto &field : BuildComponentInspectorFields(context))
            if (ReadInspectorAggregate(field, *context._scene, _guids)._available)
                BuildField(std::move(field), context._content);
        _schema_signature = InspectorSchemaSignature(context);
        if (_bindings.empty())
            context._content->AddChild<UI::Text>("This component has no editable properties");
        Refresh(context);
    }

    void MultiComponentEditor::BindControls(ComponentEditorContext &context, std::initializer_list<FieldControl> controls)
    {
        if (!BeginBindings(context))
            return;
        for (auto &field : BuildComponentInspectorFields(context))
        {
            const auto it = std::find_if(controls.begin(), controls.end(), [&](const FieldControl &item) { return item._key == field._key; });
            if (it == controls.end() || !it->_control)
                continue;
            it->_control->Name(field._key);
            auto &binding = _bindings.emplace_back();
            binding._field = std::move(field);
            binding._input = dynamic_cast<UI::InputBlock *>(it->_control);
            binding._dropdown = dynamic_cast<UI::Dropdown *>(it->_control);
            binding._checkbox = dynamic_cast<UI::CheckBox *>(it->_control);
            binding._format_number = it->_format_number;
            if (binding._dropdown && !binding._field._choices.empty())
                binding._dropdown->SetItems(binding._field._choices);
            ConnectValueControl(static_cast<u32>(_bindings.size() - 1));
        }
        Refresh(context);
    }

    void MultiComponentEditor::Write(u32 index, const InspectorValue &value, bool continuous)
    {
        if (_refreshing || index >= _bindings.size() || (_context._is_current && !_context._is_current()))
            return;
        auto *scene = ResolveScene();
        auto &field = _bindings[index]._field;
        if (scene == nullptr || field._read_only || !ReadInspectorAggregate(field, *scene, _guids)._available)
            return;
        if (const auto *number = std::get_if<double>(&value); number != nullptr && !std::isfinite(*number))
            return;
        for (const auto &guid : _guids)
        {
            const auto entity = scene->FindEntity(guid);
            if (field._enabled && !field._enabled(*scene, entity)) return;
            if (field._validate)
                if (const auto error = field._validate(*scene, entity, value); !error.empty())
                {
                    _bindings[index]._input_error = error;
                    if (_bindings[index]._error)
                    {
                        _bindings[index]._error->SetText(error);
                        _bindings[index]._error->SetVisibility(UI::EVisibility::kVisible);
                    }
                    return;
                }
        }
        _bindings[index]._input_error.clear();
        if (_bindings[index]._error) _bindings[index]._error->SetVisibility(UI::EVisibility::kCollapsed);
        if (_editing_binding != static_cast<i32>(index))
            FinishEdit();
        if (field._action && !field._persistent)
        {
            for (const auto &guid : _guids)
                field._write(*scene, scene->FindEntity(guid), value);
        }
        else if (const auto owner = _scene.lock())
        {
            if (_pending_command == nullptr)
            {
                _pending_command = MakeScope<InspectorPropertyCommand>(owner, _guids, field);
                _editing_binding = static_cast<i32>(index);
            }
            _pending_command->Preview(value);
        }
        else
        {
            for (const auto &guid : _guids)
                field._write(*scene, scene->FindEntity(guid), value);
            if (field._persistent)
                scene->MarkEdited();
        }
        if (!continuous || field._rebuild)
            FinishEdit();
        if (field._rebuild)
            _context.RequestRebuild();
        Refresh(_context);
    }

    void MultiComponentEditor::BuildField(InspectorField field, UI::VerticalBox *parent)
    {
        const u32 index = static_cast<u32>(_bindings.size());
        _bindings.push_back({std::move(field)});
        auto &binding = _bindings.back();
        const auto aggregate = ReadInspectorAggregate(binding._field, *_context._scene, _guids);
        const auto value = *aggregate._value;
        UI::HorizontalBox *value_box = nullptr;
        auto *row = AddPropertyRow(parent, binding._field._label, &value_box);
        row->Name(binding._field._key);
        const auto write = [this, weak = Weak<int>(_lifetime), index](const InspectorValue &value, bool continuous)
        {
            if (!weak.expired())
                Write(index, value, continuous);
        };
        if (binding._field._read_only)
            binding._text = value_box->AddChild<UI::Text>();
        else if (binding._field._action)
        {
            binding._button = value_box->AddChild<UI::Button>(binding._field._label);
            binding._button->OnMouseClick() += [write](UI::UIEvent &) { write(true, false); };
        }
        else if (binding._field._asset_type != nullptr)
        {
            binding._dropdown = value_box->AddChild<UI::ObjectAssetDropdown>(binding._field._asset_type);
        }
        else if (!binding._field._choices.empty())
        {
            binding._dropdown = value_box->AddChild<UI::Dropdown>(binding._field._choices);
        }
        else if (std::holds_alternative<bool>(value))
        {
            binding._checkbox = value_box->AddChild<UI::CheckBox>();
        }
        else if (std::holds_alternative<Vector4f>(value))
        {
            binding._button = value_box->AddChild<UI::Button>();
            binding._button->OnMouseClick() += [this, weak = Weak<int>(_lifetime), index, write](UI::UIEvent &event)
            {
                if (weak.expired() || ResolveScene() == nullptr)
                    return;
                const auto aggregate = ReadInspectorAggregate(_bindings[index]._field, *ResolveScene(), _guids);
                if (!aggregate._available || !aggregate._value)
                    return;
                FinishEdit();
                auto picker = MakeRef<InspectorColorPicker>(std::get<Vector4f>(*aggregate._value), [this, weak]
                    { if (!weak.expired()) FinishEdit(); });
                picker->GetSlot()->Size({320.0f, 240.0f});
                picker->OnValueChanged() += [write](Vector4f color) { write(color, true); };
                const auto rect = event._current_target->GetArrangeRect();
                UI::UIManager::Get()->ShowPopupAt(rect.x, rect.y + rect.w, picker);
            };
        }
        else
        {
            auto *input = value_box->AddChild<UI::InputBlock>();
            binding._input = input;
            input->SetIntegerMode(std::holds_alternative<i64>(value));
            if (std::holds_alternative<i64>(value) || std::holds_alternative<double>(value))
                input->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
            if (binding._field._commit_on_finish)
            {
                binding._error = parent->AddChild<UI::Text>();
                binding._error->Name(binding._field._key + ":error");
                ApplyEditorTextColor(binding._error, true);
                binding._error->FontSize(10.f);
                binding._error->SetVisibility(UI::EVisibility::kCollapsed);
            }
        }
        ConnectValueControl(index);
        for (const auto &child : value_box->GetChildren())
            child->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin)
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        if (binding._field._validate && !binding._error)
        {
            binding._error = parent->AddChild<UI::Text>();
            binding._error->Name(binding._field._key + ":error");
            ApplyEditorTextColor(binding._error, true);
            binding._error->FontSize(10.f);
            binding._error->SetVisibility(UI::EVisibility::kCollapsed);
        }
    }

    void MultiComponentEditor::ConnectValueControl(u32 index)
    {
        auto &binding = _bindings[index];
        const auto write = [this, weak = Weak<int>(_lifetime), index](const InspectorValue &value, bool continuous)
        {
            if (!weak.expired())
                Write(index, value, continuous);
        };
        if (auto *input = binding._input)
        {
            input->_on_content_changed += [this, weak = Weak<int>(_lifetime), index](String content)
            {
                if (!weak.expired()) ReadInput(index, content, false);
            };
            const auto finish = [this, weak = Weak<int>(_lifetime)] { if (!weak.expired()) FinishEdit(); };
            input->_on_focus_lost += [finish] { finish(); };
            input->OnMouseUp() += [input, finish](UI::UIEvent &) { if (!input->IsEditing()) finish(); };
            input->OnKeyDown() += [finish](UI::UIEvent &event) { if (event._key_code == EKey::kRETURN) finish(); };
        }
        else if (auto *dropdown = dynamic_cast<UI::ObjectAssetDropdown *>(binding._dropdown))
        {
            dropdown->_on_object_asset_selected += [write](const Guid &guid, const Ref<Object> &) { write(guid, false); };
        }
        else if (binding._dropdown)
        {
            binding._dropdown->_on_selected_changed += [write, values = binding._field._choice_values,
                strings = binding._field._choice_strings, count = binding._field._choices.size()](i32 choice)
            {
                if (choice < 0 || static_cast<u32>(choice) >= count)
                    return;
                if (!strings.empty())
                    write(strings[choice], false);
                else
                    write(values.empty() ? static_cast<i64>(choice) : values[choice], false);
            };
        }
        else if (binding._checkbox)
        {
            binding._checkbox->_on_click += [write](bool checked) { write(checked, false); };
        }
    }

    void MultiComponentEditor::ReadInput(u32 index, const String &content, bool commit)
    {
        if (index >= _bindings.size() || _refreshing) return;
        auto &binding = _bindings[index];
        auto *scene = ResolveScene();
        if (!scene || (_context._is_current && !_context._is_current()))
        {
            binding._input_dirty = false;
            return;
        }
        const auto aggregate = ReadInspectorAggregate(binding._field, *scene, _guids);
        if (!aggregate._value || !aggregate._available) return;
        const auto type = aggregate._value->index();
        std::optional<InspectorValue> value;
        if (type == InspectorValue(i64{}).index())
        {
            i64 number = 0;
            const auto result = std::from_chars(content.data(), content.data() + content.size(), number);
            if (result.ec == std::errc{} && result.ptr == content.data() + content.size()) value = number;
        }
        else if (type == InspectorValue(double{}).index())
        {
            double number = 0;
            const auto result = std::from_chars(content.data(), content.data() + content.size(), number);
            if (result.ec == std::errc{} && result.ptr == content.data() + content.size() && std::isfinite(number)) value = number;
        }
        else if (type == InspectorValue(Guid{}).index())
        {
            if (IsGuidText(content)) value = Guid(content);
        }
        else value = content;
        binding._input_error = value || !binding._field._commit_on_finish ? String{} : String("Invalid value");
        if (value && binding._field._validate)
            for (const auto &guid : _guids)
            {
                const auto error = binding._field._validate(*scene, scene->FindEntity(guid), *value);
                if (!error.empty()) { binding._input_error = error; break; }
            }
        if (binding._error)
        {
            binding._error->SetText(binding._input_error);
            binding._error->SetVisibility(binding._input_error.empty() ? UI::EVisibility::kCollapsed : UI::EVisibility::kVisible);
        }
        binding._input_dirty = binding._field._commit_on_finish && !commit;
        if (binding._input_error.empty() && value && (!binding._field._commit_on_finish || commit))
            Write(index, *value, !commit);
    }

    void MultiComponentEditor::Refresh(ComponentEditorContext &)
    {
        auto *scene = ResolveScene();
        if (scene == nullptr)
            return;
        _refreshing = true;
        for (auto &binding : _bindings)
        {
            const auto aggregate = ReadInspectorAggregate(binding._field, *scene, _guids);
            if (!aggregate._value)
                continue;
            const auto &value = *aggregate._value;
            const String text = aggregate._mixed ? "Multiple values" :
                binding._format_number ? binding._format_number(std::get<double>(value)) : FormatValue(value);
            if (binding._text)
                binding._text->SetText(text);
            bool enabled = aggregate._available;
            if (binding._field._enabled)
                for (const auto &guid : _guids)
                    enabled &= binding._field._enabled(*scene, scene->FindEntity(guid));
            for (auto *control : {static_cast<UI::UIElement *>(binding._input), static_cast<UI::UIElement *>(binding._checkbox),
                static_cast<UI::UIElement *>(binding._dropdown), static_cast<UI::UIElement *>(binding._button)})
                if (control) control->SetInteractiveEnabled(enabled);
            if (binding._input && binding._input_error.empty() && !binding._input_dirty &&
                !binding._input->IsEditing() && !binding._input->IsDragAdjusting())
                binding._input->SetContent(aggregate._mixed ? "--" : text, false);
            if (binding._checkbox)
            {
                binding._checkbox->SetChecked(std::get<bool>(value), false);
                binding._checkbox->SetMixed(aggregate._mixed);
            }
            if (binding._dropdown)
            {
                if (auto *asset = dynamic_cast<UI::ObjectAssetDropdown *>(binding._dropdown))
                    asset->SetSelectedGuid(std::get<Guid>(value), false);
                else
                {
                    i32 selected = -1;
                    if (!binding._field._choice_strings.empty())
                    {
                        const auto &strings = binding._field._choice_strings;
                        const auto it = std::find(strings.begin(), strings.end(), std::get<String>(value));
                        selected = it == strings.end() ? -1 : static_cast<i32>(std::distance(strings.begin(), it));
                    }
                    else if (!binding._field._choice_values.empty())
                    {
                        const auto &values = binding._field._choice_values;
                        const auto it = std::find(values.begin(), values.end(), std::get<i64>(value));
                        selected = it == values.end() ? -1 : static_cast<i32>(std::distance(values.begin(), it));
                    }
                    else
                        selected = static_cast<i32>(std::get<i64>(value));
                    binding._dropdown->SetSelectedIndex(selected, false);
                }
                binding._dropdown->SetMixed(aggregate._mixed);
            }
            if (binding._button && !binding._field._action)
                binding._button->SetText(text);
        }
        _refreshing = false;
    }

    bool MultiComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
    {
        return _schema_signature != InspectorSchemaSignature(context);
    }
}
