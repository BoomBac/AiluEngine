#include "Render/RenderingData.h"
#include "UI/ObjectAssetDropdown.h"
#include "Editors/VfxAssetEditor.h"
#include "Assets/AssetEditor.h"
#include "Assets/VfxAuthoring.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Common/EditorIconButton.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/AssetSystem.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "UI/Style/UITheme.h"
#include "Project/ProjectManager.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "Render/Vfx/VfxRenderFeature.h"
#include "UI/UIElement.h"
#include "UI/UIFramework.h"
#include "Vfx/VfxEditorTimeline.h"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
namespace Ailu::Editor
{
    struct VfxEditorRenderState
    {
        std::mutex _mutex;
        Render::VfxRenderDiagnostics _diagnostics;
        bool _available = false;
    };

    namespace
    {
        using namespace UI;
        void KeepHistoryFocusOnSubmit(UI::InputBlock *input, UI::UIElement *root)
        {
            input->OnKeyDown() += [root](UI::UIEvent &event)
            {
                if (event._key_code == EKey::kRETURN)
                {
                    root->RequestFocus();
                }
            };
        }

        UI::Button *Action(UIElement *parent, const String &name, std::function<void()> callback, f32 width = 62.0f)
        {
            EEditorIcon icon = EEditorIcon::None;
            if (name == "Play")
            {
                icon = EEditorIcon::Play;
            }
            else if (name == "Pause")
            {
                icon = EEditorIcon::Pause;
            }
            else if (name == "Restart" || name == "Camera")
            {
                icon = EEditorIcon::Reset;
            }
            auto *button = parent->AddChild<EditorIconButton>(icon, name, 13.0f);
            ApplyEditorButtonStyle(button);
            button->Name("Vfx." + name);
            button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 26.0f}).Margin({2, 0, 2, 0});
            button->OnMouseClick() += [callback = std::move(callback)](UIEvent &event)
            {
                callback();
                event._is_handled = true;
            };
            return button;
        }
        AutomationValue *At(AutomationValue &root, StringView path)
        {
            auto *value = &root;
            size_t start = 0u;
            while (start < path.size())
            {
                const size_t end = path.find('/', start);
                const String part(path.substr(start, end == StringView::npos ? path.size() - start : end - start));
                if (value->IsObject())
                {
                    auto found = value->Object().find(part);
                    if (found == value->Object().end())
                    {
                        return nullptr;
                    }
                    value = &found->second;
                }
                else if (value->IsArray())
                {
                    size_t index = 0u;
                    const auto parsed = std::from_chars(part.data(), part.data() + part.size(), index);
                    if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size() || index >= value->Array().size())
                    {
                        return nullptr;
                    }
                    value = &value->Array()[index];
                }
                else
                {
                    return nullptr;
                }
                if (end == StringView::npos)
                {
                    break;
                }
                start = end + 1u;
            }
            return value;
        }
        const AutomationValue *FieldSchema(const AutomationValue &schema, StringView path)
        {
            const AutomationValue *node = &schema;
            auto root = node->AsObject().find("schema");
            if (root == node->AsObject().end())
            {
                return nullptr;
            }
            node = &root->second;
            size_t start = 0u;
            while (start < path.size())
            {
                const size_t end = path.find('/', start);
                const String part(path.substr(start, end == StringView::npos ? path.size() - start : end - start));
                const auto &object = node->AsObject();
                if (auto items = object.find("items"); items != object.end())
                {
                    node = &items->second;
                }
                else
                {
                    auto properties = object.find("properties");
                    if (properties == object.end())
                    {
                        return nullptr;
                    }
                    auto field = properties->second.AsObject().find(part);
                    if (field == properties->second.AsObject().end())
                    {
                        return nullptr;
                    }
                    node = &field->second;
                }
                if (end == StringView::npos)
                {
                    break;
                }
                start = end + 1u;
            }
            return node;
        }
        class PreviewImage final : public UI::Image
        {
        public:
            std::function<void(f32)> _on_frontend_update;
            void Update(f32 dt) override
            {
                UI::Image::Update(dt);
                if (_on_frontend_update)
                {
                    _on_frontend_update(dt);
                }
            }
        };

        class CurvePlot final : public UIElement
        {
        public:
            AutomationValue _keys;
            std::function<void(AutomationValue)> _changed;
            explicit CurvePlot(AutomationValue keys) : _keys(std::move(keys))
            {
                SetWantsMouseEvents(true);
                OnMouseDown() += [this](UIEvent &event)
                {
                    if (event._key_code != EKey::kLBUTTON)
                    {
                        return;
                    }
                    _drag = -1;
                    _range = Range();
                    f32 distance = 100.0f;
                    for (size_t index = 0u; index < _keys.AsArray().size(); ++index)
                    {
                        const auto delta = Point(_keys.AsArray()[index]) - event._mouse_position;
                        const f32 squared = delta.x * delta.x + delta.y * delta.y;
                        if (squared < distance)
                        {
                            distance = squared;
                            _drag = static_cast<i32>(index);
                        }
                    }
                    event._is_handled = _drag >= 0;
                };
                OnMouseMove() += [this](UIEvent &event)
                {
                    if (_drag < 0 || !IsPressed())
                    {
                        _drag = -1;
                        return;
                    }
                    auto &keys = _keys.Array();
                    auto &key = keys[_drag].Object();
                    const auto rect = GetArrangeRect();
                    const f32 lower = _drag == 0 ? 0.0f : static_cast<f32>(keys[_drag - 1].AsObject().at("t").AsFloat()) + 0.0001f;
                    const f32 upper = _drag + 1 == keys.size() ? 1.0f : static_cast<f32>(keys[_drag + 1].AsObject().at("t").AsFloat()) - 0.0001f;
                    if (lower <= upper)
                    {
                        key["t"] = AutomationValue(std::clamp((event._mouse_position.x - rect.x) / std::max(1.0f, rect.z), lower, upper));
                        if (key.contains("value"))
                        {
                            key["value"] = AutomationValue(std::clamp(1.0f - (event._mouse_position.y - rect.y) / std::max(1.0f, rect.w), 0.0f, 1.0f) * _range);
                        }
                        if (_changed)
                        {
                            _changed(_keys);
                        }
                        InvalidatePaint();
                    }
                    event._is_handled = true;
                };
                OnMouseUp() += [this](UIEvent &) { _drag = -1; };
            }

        private:
            f32 Range() const
            {
                f32 maximum = 1.0f;
                for (const auto &key: _keys.AsArray())
                {
                    const auto value = key.AsObject().find("value");
                    if (value != key.AsObject().end())
                    {
                        maximum = std::max(maximum, static_cast<f32>(value->second.AsFloat()));
                    }
                }
                return maximum;
            }
            Vector2f Point(const AutomationValue &key) const
            {
                const auto rect = GetArrangeRect();
                const auto &object = key.AsObject();
                const f32 value = object.contains("value") ? static_cast<f32>(object.at("value").AsFloat()) / Range() : 0.5f;
                return {rect.x + static_cast<f32>(object.at("t").AsFloat()) * rect.z, rect.y + (1.0f - value) * rect.w};
            }
            void RenderImpl(UIRenderer &renderer) override
            {
                const auto rect = GetArrangeRect();
                renderer.DrawLine({rect.x, rect.y + rect.w}, {rect.x + rect.z, rect.y + rect.w}, 1.0f, EditorBorderColor());
                const auto &keys = _keys.AsArray();
                if (!keys.empty() && keys.front().AsObject().contains("color"))
                {
                    VfxGradient gradient;
                    gradient._keys.clear();
                    for (const auto &key: keys)
                    {
                        const auto &rgba = key.AsObject().at("color").AsArray();
                        if (rgba.size() != 4u)
                        {
                            continue;
                        }
                        gradient._keys.push_back({static_cast<f32>(key.AsObject().at("t").AsFloat()),
                                                  {static_cast<f32>(rgba[0].AsFloat()), static_cast<f32>(rgba[1].AsFloat()),
                                                   static_cast<f32>(rgba[2].AsFloat()), static_cast<f32>(rgba[3].AsFloat())}});
                    }
                    for (u32 pixel = 0u; pixel < 128u; ++pixel)
                    {
                        auto rgba = EvaluateVfxGradient(gradient, static_cast<f32>(pixel) / 127.0f);
                        // Display-only HDR compression; the authored linear RGBA values remain untouched.
                        for (u32 axis = 0u; axis < 3u; ++axis)
                        {
                            rgba[axis] = rgba[axis] / (1.0f + std::max(0.0f, rgba[axis]));
                        }
                        UI::UIBrush brush;
                        brush._tint = Color(rgba.x, rgba.y, rgba.z, 1.0f);
                        renderer.DrawQuad({rect.x + rect.z * pixel / 128.0f, rect.y, rect.z / 128.0f + 1.0f, rect.w * 0.4f}, brush);
                        const f32 alpha_y = rect.y + rect.w * (1.0f - rgba.w * 0.4f);
                        renderer.DrawLine({rect.x + rect.z * pixel / 128.0f, alpha_y}, {rect.x + rect.z * (pixel + 1u) / 128.0f, alpha_y}, 2.0f,
                                          EditorSecondaryTextColor());
                    }
                }
                for (size_t index = 0u; index < keys.size(); ++index)
                {
                    const auto point = Point(keys[index]);
                    if (index > 0u)
                    {
                        renderer.DrawLine(Point(keys[index - 1u]), point, 2.0f, EditorSecondaryTextColor());
                    }
                    renderer.DrawLine({point.x - 3, point.y}, {point.x + 3, point.y}, 5.0f, EditorSecondaryTextColor());
                }
            }
            i32 _drag = -1;
            f32 _range = 1.0f;
        };
    }// namespace

    VfxAssetEditor::VfxAssetEditor() : AssetEditor("VFX Editor", {1220, 780})
    {
        SetPosition({60, 40});
        _content_root->OnKeyDown() += [this](UI::UIEvent &event)
        {
            if (event._key_code != EKey::kZ || !Input::IsKeyDownAccurate(EKey::kCONTROL))
            {
                return;
            }
            event._is_handled = true;
            _content_root->RequestFocus();
            CancelDraft();
            const auto result = Input::IsKeyDownAccurate(EKey::kSHIFT) ? EditorCommandManager::Get().Redo() : EditorCommandManager::Get().Undo();
            SetError(result._success ? "" : result._message);
            ReadCurrent();
        };
        _render_state = std::make_shared<VfxEditorRenderState>();
        AutomationJson::Read(DescribeVfxSchema(), _schema);
        auto *root = _content_root->AddChild<UI::VerticalBox>();
        root->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *toolbar_scroll = root->AddChild<UI::ScrollView>();
        toolbar_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 36});
        auto *toolbar = toolbar_scroll->AddChild<UI::HorizontalBox>();
        toolbar->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kAuto);
        Action(toolbar, "Save",
               [this]
               {
                   if (ApplyDraft())
                   {
                       Save();
                   }
               });
        Action(toolbar, "Apply", [this] { ApplyDraft(); });
        Action(toolbar, "Cancel", [this] { CancelDraft(); });
        Action(toolbar, "Undo",
               [this]
               {
                   CancelDraft();
                   const auto result = EditorCommandManager::Get().Undo();
                   SetError(result._success ? "" : result._message);
                   ReadCurrent();
               });
        Action(toolbar, "Redo",
               [this]
               {
                   CancelDraft();
                   const auto result = EditorCommandManager::Get().Redo();
                   SetError(result._success ? "" : result._message);
                   ReadCurrent();
               });
        Action(toolbar, "Play", [this] { QueuePreviewControl("play"); });
        Action(toolbar, "Pause", [this] { QueuePreviewControl("pause"); });
        Action(toolbar, "Step", [this] { QueuePreviewControl("step"); });
        Action(toolbar, "Restart", [this] { QueuePreviewControl("restart"); });
        Action(toolbar, "Stop", [this] { QueuePreviewControl("stop"); });
        Action(toolbar, "Clear", [this] { QueuePreviewControl("stop_clear"); });
        Action(toolbar, "Capture", [this] { StartCapture(); }, 76);
        Action(toolbar, "Camera",
               [this]
               {
                   _orbit.SetOrbit({0, 0, 0}, 0, 0, 8);
                   UpdateCamera();
               });
        auto *main = root->AddChild<UI::SplitView>();
        main->SetRatio(0.19f);
        main->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *left_border = main->AddChild<UI::Border>();
        ApplyEditorSurface(left_border);
        auto *left_scroll = left_border->AddChild<UI::ScrollView>();
        left_scroll->Name("Vfx.EmittersScroll");
        left_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _emitters = left_scroll->AddChild<UI::VerticalBox>();
        _emitters->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *center_right = main->AddChild<UI::SplitView>();
        center_right->SetRatio(0.56f);
        auto *center_border = center_right->AddChild<UI::Border>();
        ApplyEditorSurface(center_border, true);
        auto *center = center_border->AddChild<UI::VerticalBox>();
        center->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *preview_image = center->AddChild<PreviewImage>();
        preview_image->_on_frontend_update = [this](f32 dt) { UpdatePreview(dt); };
        _image = preview_image;
        _image->Name("Vfx.Preview");
        _image->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _image->SetWantsMouseEvents(true);
        _image->OnMouseDown() += [this](UI::UIEvent &event)
        {
            if (event._key_code == EKey::kLBUTTON)
            {
                _orbit.BeginOrbit(event._mouse_position);
            }
            else if (event._key_code == EKey::kRBUTTON)
            {
                _orbit.BeginPan(event._mouse_position);
            }
            event._is_handled = true;
        };
        _image->OnMouseMove() += [this](UI::UIEvent &event)
        {
            const auto rect = _image->GetArrangeRect();
            if (Input::IsKeyDown(EKey::kLBUTTON))
            {
                _orbit.Orbit(event._mouse_position);
                UpdateCamera();
            }
            if (Input::IsKeyDown(EKey::kRBUTTON))
            {
                _orbit.Pan(event._mouse_position, {rect.z, rect.w}, _settings._camera_fov);
                UpdateCamera();
            }
        };
        _image->OnMouseUp() += [this](UI::UIEvent &)
        {
            _orbit.EndOrbit();
            _orbit.EndPan();
        };
        _image->OnMouseScroll() += [this](UI::UIEvent &event)
        {
            _orbit.Zoom(event._scroll_delta);
            UpdateCamera();
            event._is_handled = true;
        };
        _status = center->AddChild<EditorText>("Preview");
        _status->Name("Vfx.Status");
        _status->SetAutoWrap(true);
        _status->SetFontRole(UI::EUIFontRole::kMonospace);
        _status->FontSize(11);
        // Feedback must not resize the producer surface: a newly visible pending/error line would cancel its own capture.
        _status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 44});
        auto *right = center_right->AddChild<UI::Border>();
        ApplyEditorSurface(right);
        auto *scroll = right->AddChild<UI::ScrollView>();
        scroll->Name("Vfx.ModulesScroll");
        scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _modules = scroll->AddChild<UI::VerticalBox>();
        _modules->SetPadding(UI::Padding(8));
        _modules->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        _timeline = root->AddChild<VfxEditorTimeline>();
        _timeline->Name("Vfx.Timeline");
        _timeline->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 120});
        _timeline->_on_seek = [this](f64 time) { QueuePreviewControl("seek", Guid::EmptyGuid(), time); };
        _timeline->_on_timing_changed = [this](Guid id, f32 delay, f32 duration)
        {
            auto &emitters = _draft.Object().at("emitters").Array();
            for (size_t index = 0u; index < emitters.size(); ++index)
            {
                if (emitters[index].AsObject().at("id").AsString() == id.ToString())
                {
                    const String prefix = "emitters/" + std::to_string(index) + "/";
                    SetDraftValue(prefix + "start_delay", AutomationValue(delay));
                    SetDraftValue(prefix + "duration", AutomationValue(duration));
                    _rebuild = true;
                    break;
                }
            }
        };
        _timeline->_on_bursts_changed = [this](Guid id, Vector<VfxBurstDesc> bursts)
        {
            auto &emitters = _draft.Object().at("emitters").Array();
            for (size_t index = 0u; index < emitters.size(); ++index)
            {
                if (emitters[index].AsObject().at("id").AsString() == id.ToString())
                {
                    AutomationArray values;
                    for (const auto &burst: bursts)
                    {
                        values.emplace_back(AutomationValue(AutomationObject{{"time", AutomationValue(burst._time)},
                                                                              {"count", AutomationValue(burst._count)}}));
                    }
                    SetDraftValue("emitters/" + std::to_string(index) + "/emission/bursts", AutomationValue(std::move(values)));
                    _rebuild = true;
                    break;
                }
            }
        };
        auto *time_scroll = root->AddChild<UI::ScrollView>();
        time_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 120});
        auto *time = time_scroll->AddChild<UI::VerticalBox>();
        time->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *seek = AddFloatInputRow(time, "Seek (s)", "0",
                                      [this](f32 value) { QueuePreviewControl("seek", Guid::EmptyGuid(), value); });
        KeepHistoryFocusOnSubmit(seek, _content_root);
        seek->Name("Vfx.Seek");
        seek->SetTooltip("CPU-only bounded fixed-step seek, 0..30 seconds. GPU M3 does not support seek; status shows actual tick/time.");
        auto *preview_speed = AddFloatInputRow(time, "Preview speed", "1",
                         [this](f32 value)
                         {
                             if (std::isfinite(value) && value >= 0.0f && value <= 16.0f)
                             {
                                 _settings._playback_speed = value;
                                 RebindPreview();
                             }
                             else
                             {
                                 SetError("Preview speed must be finite, 0..16");
                             }
                         });
        KeepHistoryFocusOnSubmit(preview_speed, _content_root);
        preview_speed->Name("Vfx.PreviewSpeed");
        auto *seed_row = AddAssetPropertyRow(time, "Preview seed", 120);
        auto *seed_input = seed_row->AddChild<UI::InputBlock>("1");
        seed_input->Name("Vfx.PreviewSeed");
        KeepHistoryFocusOnSubmit(seed_input, _content_root);
        ApplyEditorInputStyle(seed_input);
        seed_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 24});
        seed_input->_on_content_changed += [this](String text)
        {
            u64 seed = 0u;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), seed);
            if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size())
            {
                _settings._seed = seed;
                _settings._use_seed_override = true;
                RebindPreview();
            }
            else
            {
                SetError("Preview seed must be u64");
            }
        };
        const char *motion_labels[] = {"Motion X", "Motion Y", "Motion Z"};
        const char *motion_names[] = {"Vfx.MotionX", "Vfx.MotionY", "Vfx.MotionZ"};
        for (u32 axis = 0u; axis < 3u; ++axis)
        {
            auto *motion = AddFloatInputRow(time, motion_labels[axis], std::format("{:.6g}", _settings._emitter_velocity[axis]),
                                           [this, axis](f32 value)
                                           {
                                               if (!std::isfinite(value) || std::abs(value) > 1000.0f)
                                               {
                                                   SetError("Preview world velocity must be finite, -1000..1000 units/s");
                                                   return;
                                               }
                                               if (_settings._emitter_velocity[axis] != value)
                                               {
                                                   _settings._emitter_velocity[axis] = value;
                                                   RebindPreview();
                                               }
                                           });
            motion->Name(motion_names[axis]);
            motion->SetTooltip("Preview-only world velocity (units/s), sampled at simulation ticks. Changes restart the independent preview.");
            KeepHistoryFocusOnSubmit(motion, _content_root);
        }
        auto *preview_options = time->AddChild<UI::HorizontalBox>();
        Action(preview_options, "Loop",
               [this]
               {
                   _loop_preview = !_loop_preview;
                   SetError(_loop_preview ? "Preview loop enabled" : "Preview loop disabled");
               });
        Action(preview_options, "Ground",
               [this]
               {
                   _settings._ground = !_settings._ground;
                   RebindPreview();
               });
        Action(
                preview_options, "Background",
                [this]
                {
                    const bool light = _settings._background_name != "light";
                    _settings._background_name = light ? "light" : "dark";
                    _settings._background = light ? Vector4f(0.7f, 0.7f, 0.7f, 1) : Vector4f(0.035f, 0.035f, 0.045f, 1);
                    RebindPreview();
                },
                96);
        Action(preview_options, "Solo",
               [this]
               {
                   CancelCapture();
                   _settings._isolate_emitter_ids = _settings._isolate_emitter_ids.empty() ? Vector<Guid>{_selected} : Vector<Guid>{};
                   QueuePreviewControl("filter");
               });
        _message = root->AddChild<EditorText>("Draft edits: Apply once to publish / Undo. Escape cancels. CPU default; GPU M3 is opt-in; Linear curves.");
        _message->Name("Vfx.Message");
        _message->SetAutoWrap(true);
        _message->FontSize(11);
        _message->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 28});
        _orbit.SetOrbit({0, 0, 0}, 0, 0, 8);
    }
    VfxAssetEditor::~VfxAssetEditor() { OnClose(); }
    bool VfxAssetEditor::OnOpen()
    {
        // VFX publishes through VfxAuthoring. A generic mutable session clone must never overwrite that snapshot on Save.
        _draft = AutomationValue{};
        const auto record = GetAssetRecord();
        if (!record || record->_type != VfxAsset::StaticType())
        {
            return false;
        }
        _lifetime = std::make_shared<u8>(0u);
        GetEditSession()->_working.reset();
        ReadCurrent();
        return _draft.IsObject();
    }
    void VfxAssetEditor::OnClose()
    {
        _lifetime.reset();
        _control_requests.clear();
        _parameter_requests.clear();
        _draft = AutomationValue{};
        _rebind_pending = false;
        _draft_dirty = false;
        _invalid_inputs.clear();
        if (auto *manager = UI::UIManager::Get(); manager && ContentWidget())
        {
            manager->ClosePopups(const_cast<Window *>(ContentWidget()->Parent()));
        }
        CancelCapture();
        _image->SetTexture(nullptr);
        if (_preview)
        {
            _preview->Close();
            _preview.reset();
        }
    }
    void VfxAssetEditor::OnBeforeSave() { GetEditSession()->_working.reset(); }
    void VfxAssetEditor::OnAssetReloaded()
    {
        GetEditSession()->_working.reset();
        if (_draft_dirty)
        {
            _conflict = true;
            SetError("asset_revision_conflict: external publication changed this asset. Cancel refreshes; draft was retained.");
        }
        else
        {
            ReadCurrent();
        }
    }
    void VfxAssetEditor::ReadCurrent()
    {
        VfxEffectDesc description;
        if (!VfxAuthoring::ReadDescription(GetAssetGuid(), description, _error))
        {
            SetError(_error);
            return;
        }
        _settings._parameter_overrides.clear();
        _parameter_requests.clear();
        _control_requests.clear();
        AutomationJson::Read(EncodeVfxEffect(description), _draft);
        _revision = AssetSystem::Get().Authoring().EditState(GetAssetGuid())._revision;
        _snapshot_revision = AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid()).GetRevision();
        _draft_dirty = false;
        _invalid_inputs.clear();
        _conflict = false;
        _rebuild = true;
        RebindPreview();
    }
    bool VfxAssetEditor::IsDirty() const { return _draft_dirty || !_invalid_inputs.empty() || AssetEditor::IsDirty(); }
    bool VfxAssetEditor::Save() { return ApplyDraft() && AssetEditor::Save(); }
    bool VfxAssetEditor::DiscardChanges()
    {
        if (AssetEditor::IsDirty())
        {
            const auto result = VfxAuthoring::DiscardChanges(GetAssetGuid(), _revision, _snapshot_revision);
            if (!result._success)
            {
                SetError(result._code + ": " + result._message);
                return false;
            }
        }
        CancelDraft();
        return true;
    }
    void VfxAssetEditor::CancelDraft()
    {
        ReadCurrent();
        SetError("");
    }
    void VfxAssetEditor::SetError(String message)
    {
        _error = std::move(message);
        _message->SetText(_error);
        _message->SetTooltip(_error);
    }
    bool VfxAssetEditor::SetDraftValue(StringView path, AutomationValue value)
    {
        auto *target = At(_draft, path);
        if (!target)
        {
            return false;
        }
        _invalid_inputs.erase(String(path));
        *target = std::move(value);
        _draft_dirty = true;
        return true;
    }
    bool VfxAssetEditor::ApplyDraft()
    {
        if (!_invalid_inputs.empty())
        {
            SetError("Invalid input: " + *_invalid_inputs.begin());
            return false;
        }
        if (!_draft_dirty)
        {
            return true;
        }
        const auto result = VfxAuthoring::CommitPatch(GetAssetGuid(), AutomationJson::Write(_draft), _revision, _snapshot_revision);
        if (!result._success)
        {
            if (result._code == "vfx_patch_no_change" && AssetSystem::Get().Authoring().EditState(GetAssetGuid())._revision == _revision &&
                AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid()).GetRevision() == _snapshot_revision)
            {
                _draft_dirty = false;
                ReadCurrent();
                return true;
            }
            SetError(result._code + ": " + result._message);
            return false;
        }
        _draft_dirty = false;
        ReadCurrent();
        SetError("Applied through VfxAuthoring (one Undo command)");
        return true;
    }
    VfxPreviewStatus VfxAssetEditor::PreviewStatus() const { return _preview ? _preview->GetStatus() : VfxPreviewStatus{}; }
    void VfxAssetEditor::RebindPreview()
    {
        CancelCapture();
        _rebind_pending = true;
    }
    void VfxAssetEditor::CreatePreview()
    {
        _rebind_pending = false;
        CancelCapture();
        VfxPreviewSettings creation_settings = _settings;
        if (!_parameter_requests.empty())
        {
            creation_settings._parameter_overrides.clear();
            if (_preview)
                creation_settings._parameter_overrides = _preview->GetSettings()._parameter_overrides;
        }
        size_t initial_parameter_count = 0u;
        for (const auto &request: _control_requests)
        {
            if (request._action != "parameter")
                break;
            if (request._parameter_index >= _parameter_requests.size())
            {
                SetError("invalid_preview_parameter_request");
                return;
            }
            // Only leading setters belong to zero-time births. Setters beyond Step/Restart remain deferred in their FIFO positions.
            const auto &parameter = _parameter_requests[request._parameter_index];
            std::erase_if(creation_settings._parameter_overrides,
                          [&](const auto &value) { return value._parameter_id == parameter._parameter_id; });
            if (!parameter._value_json.empty())
                creation_settings._parameter_overrides.push_back(parameter);
            ++initial_parameter_count;
        }
        _image->SetTexture(nullptr);
        if (_preview)
        {
            _preview->Close();
            _preview.reset();
        }
        auto handle = AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid());
        auto asset = handle.Resolve();
        if (!asset)
        {
            return;
        }
        std::erase_if(_settings._isolate_emitter_ids,
                      [&asset](const Guid &id)
                      {
                          return std::none_of(asset->GetDescription()._emitters.begin(), asset->GetDescription()._emitters.end(),
                                              [&id](const auto &emitter) { return emitter._id == id; });
                      });
        creation_settings._isolate_emitter_ids = _settings._isolate_emitter_ids;
        _error.clear();
        _preview = VfxPreview::Create(GetAssetGuid(), AssetSystem::Get().Authoring().EditState(GetAssetGuid())._revision, asset, handle.GetRevision(),
                                      creation_settings, _error);
        if (_preview)
        {
            // Keep payload indices stable; consume the leading controls only after successful initial-boundary application.
            _control_requests.erase(_control_requests.begin(), _control_requests.begin() + initial_parameter_count);
            if (_playing)
            {
                _preview->Play(_error);
            }
            _image->SetTexture(_preview->GetRenderTexture());
            _settle_frames = 4;
        }
        else
        {
            SetError(_error);
        }
    }
    void VfxAssetEditor::UpdateCamera()
    {
        CancelCapture();
        _settings._camera_auto_fit = false;
        _settings._camera_position = _orbit.GetCameraPosition();
        _settings._camera_target = _orbit.GetTarget();
        _camera_dirty = true;
    }
    void VfxAssetEditor::OnUpdate(f32 dt)
    {
        const auto *manager = UI::UIManager::Get();
        const auto *theme = manager ? manager->GetTheme() : nullptr;
        if (theme && theme->Revision() != _theme_revision)
        {
            _theme_revision = theme->Revision();
            _settle_frames = std::max(_settle_frames, 4u);
        }
        if (Input::IsKeyDownAccurate(EKey::kESCAPE))
        {
            CancelDraft();
        }
        const auto revision = AssetSystem::Get().Authoring().EditState(GetAssetGuid())._revision;
        const auto snapshot = AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid()).GetRevision();
        if (revision != _revision || snapshot != _snapshot_revision)
        {
            if (_draft_dirty)
            {
                if (!_conflict)
                {
                    OnAssetReloaded();
                }
            }
            else
            {
                ReadCurrent();
            }
        }
        if (_preview && !_rebind_pending && !_preview->ArePinnedAssetsCurrent() && !_preview->GetStatus()._stale)
        {
            _preview->MarkStale();
            _playing = false;
            _control_requests.clear();
            _parameter_requests.clear();
            _settings._parameter_overrides = _preview->GetSettings()._parameter_overrides;
            _rebuild = true;
            _conflict = true;
            CancelCapture();
            SetError("Preview child asset revision changed. Cancel refreshes the pinned composition; the draft was retained.");
        }
        if (_rebuild)
        {
            _rebuild = false;
            BuildPanels();
        }
        if (_rebind_pending || !_parameter_requests.empty() || !_control_requests.empty() || _playing || _settle_frames > 0u ||
            _camera_dirty || _capture_id != 0u ||
            (_preview && _preview->GetStatus()._seek_state == EVfxPreviewSeekState::kRunning))
        {
            ContentWidget()->RequestUpdate();
        }
    }
    void VfxAssetEditor::UpdatePreview(f32 dt)
    {
        if (!HasAsset())
        {
            return;
        }
        auto *context = Render::g_pGfxContext;
        const bool can_create_resources = context && Render::FrameResourceManager::IsFrontendUploadPhaseOpen();
        if (!can_create_resources)
        {
            return;
        }
        const u64 frame = Application::Get().GetFrameCount();
        if (context->HasSubmissionFrameProtocol() && _last_preview_frame == frame)
        {
            return;
        }
        _last_preview_frame = frame;
        if (_rebind_pending)
        {
            CreatePreview();
        }
        if (!_preview || _rebind_pending)
        {
            return;
        }
        if (_preview->GetStatus()._stale)
        {
            for (const auto &request: _control_requests)
                if (request._action == "stop_clear")
                    _preview->Stop(true, _error);
            _control_requests.clear();
            _parameter_requests.clear();
            _settings._parameter_overrides = _preview->GetSettings()._parameter_overrides;
            _rebuild = true;
            return;
        }
        const auto rect = _image->GetArrangeRect();
        const f32 scale = std::min(1.0f, 512.0f / std::max({rect.z, rect.w, 1.0f}));
        const auto width = static_cast<u16>(std::clamp(rect.z * scale, 8.0f, 512.0f));
        const auto height = static_cast<u16>(std::clamp(rect.w * scale, 8.0f, 512.0f));
        if (width != _settings._width || height != _settings._height)
        {
            CancelCapture();
            _settings._width = width;
            _settings._height = height;
            _camera_dirty = true;
        }
        if (_camera_dirty && can_create_resources)
        {
            _camera_dirty = false;
            _preview->SetCamera(_settings, _error);
            _image->SetTexture(_preview->GetRenderTexture());
            _settle_frames = 3;
        }
        for (const auto &request: _control_requests)
        {
            const auto &action = request._action;
            bool success = false;
            if (action == "parameter")
            {
                if (request._parameter_index >= _parameter_requests.size())
                    _error = "invalid_preview_parameter_request";
                else
                {
                    const auto &parameter = _parameter_requests[request._parameter_index];
                    success = parameter._value_json.empty() ? _preview->ClearParameter(parameter._parameter_id, _error) :
                                                              _preview->SetParameter(parameter._parameter_id, parameter._value_json, _error);
                }
            }
            else if (action == "trigger")
                success = _preview->Trigger(request._event_id, _error);
            else if (action == "play")
                success = _preview->Play(_error);
            else if (action == "pause")
                success = _preview->Pause(_error);
            else if (action == "step")
            {
                success = _preview->Step(_error);
                const auto state = _preview->GetStatus()._playback_state;
                if (success && (state == EVfxInstanceState::kPlaying || state == EVfxInstanceState::kDraining))
                    success = _preview->Pause(_error);
            }
            else if (action == "restart")
                success = _preview->Restart(_error);
            else if (action == "seek")
                success = _preview->Seek(request._time, _error);
            else if (action == "filter")
                success = _preview->SetFilter(_settings._isolate_emitter_ids, _error);
            else
                success = _preview->Stop(action == "stop_clear", _error);
            if (!success)
            {
                _control_requests.clear();
                _parameter_requests.clear();
                _settings._parameter_overrides = _preview->GetSettings()._parameter_overrides;
                _rebuild = true;
                SetError("Preview request rejected: " + _error);
                return;
            }
            if (action == "stop" || action == "stop_clear")
                _loop_preview = false;
            const auto state = _preview->GetStatus()._playback_state;
            _playing = state == EVfxInstanceState::kPlaying || state == EVfxInstanceState::kDraining;
            _settle_frames = std::max(_settle_frames, 3u);
        }
        _control_requests.clear();
        _parameter_requests.clear();
        _preview->Update(dt, _error);
        auto status = _preview->GetStatus();
        _timeline->SetTime(status._actual_time);
        if (_loop_preview && _playing && status._playback_state == EVfxInstanceState::kFinished)
        {
            _preview->Restart(_error);
            _preview->Play(_error);
        }
        if (_capture_id != 0u)
        {
            if (++_capture_age > 1200u)
            {
                Render::ImageCaptureService::ReportError(_capture_id, "VFX capture timed out waiting for a ready render");
            }
            const auto capture = Render::ImageCaptureService::GetStatus(_capture_id);
            if (capture._state == Render::EImageCaptureState::kCompleted || capture._state == Render::EImageCaptureState::kFailed ||
                capture._state == Render::EImageCaptureState::kCancelled)
            {
                SetError(capture._state == Render::EImageCaptureState::kCompleted ? "PNG capture: " + _capture_directory : capture._error);
                Render::ImageCaptureService::ReleaseSession(_capture_id);
                _capture_id = 0u;
            }
        }
        if (_playing || _capture_id != 0u || _settle_frames > 0u || status._seek_state == EVfxPreviewSeekState::kRunning)
        {
            SubmitPreview();
            _image->InvalidatePaint();
            if (_settle_frames > 0u)
            {
                --_settle_frames;
            }
        }
        u64 root_alive = 0u, root_capacity = 0u;
        for (const auto &emitter: status._runtime._emitters)
        {
            root_alive += emitter._alive;
            root_capacity += emitter._capacity;
        }
        const auto &diagnostics = status._runtime._diagnostics;
        const bool composition = diagnostics._event_requests > 0u || status._runtime._children_spawned > 0u;
        String summary;
        if (status._runtime._gpu_backend)
        {
            summary = std::format("GPU | Owner tick {} {:.3f}s | Capacity {}", status._tick, status._actual_time, root_capacity);
            const auto &gpu_emitters = status._runtime._gpu_emitters;
            if (gpu_emitters.empty())
                summary += "\nNo GPU receipt";
            for (const auto &gpu : gpu_emitters)
            {
                const String scheduled = gpu._scheduled_valid ? std::to_string(gpu._scheduled_tick) : "pending";
                const String submitted = gpu._submitted_valid ? std::to_string(gpu._submitted_tick) : "pending";
                const String completed = gpu._completed_valid ? std::to_string(gpu._completed_tick) : "pending";
                summary += std::format("\n{} | scheduled {} / submitted {} / complete {}", gpu._emitter_id.ToString().substr(0, 8), scheduled, submitted, completed);
                if (gpu._completed_valid && gpu._actual_counts_available)
                    summary += std::format(" | Alive {}/{} Free {} Drop {}", gpu._alive, gpu._capacity, gpu._free_count, gpu._dropped);
                else
                    summary += " | Live counts pending";
                if (!gpu._fallback_reason.empty())
                    summary += " | " + gpu._fallback_reason;
                if (!gpu._last_lifecycle_event.empty())
                    summary += " | " + gpu._last_lifecycle_event;
                const String compute_revision = gpu._compute_shader_revision != 0u ? std::to_string(gpu._compute_shader_revision) : "unknown";
                const String graphics_revision = gpu._graphics_shader_revision != 0u ? std::to_string(gpu._graphics_shader_revision) : "unknown";
                summary += std::format("\n  Asset rev {}/{} | Shader compute {} / graphics {}", gpu._asset_revision, gpu._snapshot_revision,
                                       compute_revision, graphics_revision);
                for (const auto &view : gpu._views)
                {
                    if (view._counts_available)
                        summary += std::format("\n  View {} @{} | visible {} / args {}", view._view_id, view._completed_tick, view._visible, view._args_count);
                }
            }
        }
        else if (composition)
        {
            summary = std::format("Tick {} {:.3f}s | Alive {} (root {}/{}) Child {} | Trail {}/{} | Drop {}", status._tick, status._actual_time,
                    diagnostics._alive, root_alive, root_capacity, status._runtime._children.size(), diagnostics._trail_points,
                    diagnostics._trail_capacity, diagnostics._dropped_spawn);
        }
        else
        {
            summary = std::format("Tick {} {:.3f}s | Alive {}/{} Trail {}/{} | Drop {}", status._tick, status._actual_time,
                    diagnostics._alive, root_capacity, diagnostics._trail_points, diagnostics._trail_capacity, diagnostics._dropped_spawn);
        }
        _status->SetText(summary + std::format("\n{}{}{}", status._render_pending ? "Render pending " : "", _draft_dirty ? "Draft " : "",
                                              status._runtime._error_message));
        if (status._runtime._gpu_backend)
            _status->SetTooltip(summary);
        else
            _status->SetTooltip(summary + std::format("\nEvents pending {} / dropped {}: {}", status._runtime._pending_events,
                                                status._runtime._dropped_events, status._runtime._last_event_error_code));
        std::lock_guard lock(_render_state->_mutex);
        if (_render_state->_available)
        {
            const auto &render = _render_state->_diagnostics;
            if (render._pending_materials > 0u)
            {
                _settle_frames = std::max(_settle_frames, 2u);
            }
            if (status._runtime._gpu_backend)
                _status->SetText(_status->GetText() + std::format("\nCPU packet draws {} / particles {} | GPU visible in completed receipts | Resources pending {} / invalid {} / missing {}",
                        render._draws, render._particles, render._pending_materials, render._invalid_materials, render._missing_resources));
            else
                _status->SetText(_status->GetText() + std::format("\nDraws {} / particles {} | Resources pending {} / invalid {} / missing {}", render._draws,
                                                                  render._particles, render._pending_materials, render._invalid_materials,
                                                                  render._missing_resources));
        }
    }
    void VfxAssetEditor::CancelCapture()
    {
        if (_capture_id != 0u)
        {
            Render::ImageCaptureService::Cancel(_capture_id);
            Render::ImageCaptureService::ReleaseSession(_capture_id);
            _capture_id = 0u;
            SetError("Capture cancelled: preview state changed");
        }
    }
    void VfxAssetEditor::StartCapture()
    {
        if (!_preview || _rebind_pending || !_control_requests.empty() || !ProjectManager::Get().HasOpenedProject() || _capture_id != 0u)
        {
            SetError("Capture requires a ready preview; wait for queued controls and the current capture.");
            return;
        }
        if (_preview->GetStatus()._seek_state == EVfxPreviewSeekState::kRunning)
        {
            SetError("Wait for the seek to complete before capturing");
            return;
        }
        _preview->Pause(_error);
        _playing = false;
        Render::ImageCaptureSequenceDesc capture;
        const auto directory =
                std::filesystem::path(ProjectManager::Get().CurrentProject().RootDirectory()) / ".ailu" / "VfxEditorCaptures" / Guid::Generate().ToString();
        capture._output_directory = directory.wstring();
        capture._file_prefix = "preview";
        capture._output_format = Render::EImageCaptureOutputFormat::kPng;
        capture._tone_map_hdr = false;
        _capture_directory = directory.generic_string();
        _capture_id = Render::ImageCaptureService::BeginSequence(capture);
        _capture_age = 0u;
        if (_capture_id == 0u)
        {
            SetError("ImageCaptureService rejected the capture");
            return;
        }
        const auto status = _preview->GetStatus();
        std::filesystem::create_directories(directory);
        const AutomationObject metadata{{"asset_guid", AutomationValue(GetAssetGuid().ToString())},
                                        {"asset_revision", AutomationValue(status._asset_revision)},
                                        {"snapshot_revision", AutomationValue(status._snapshot_revision)},
                                        {"tick", AutomationValue(status._tick)},
                                        {"actual_time", AutomationValue(status._actual_time)},
                                        {"seed", AutomationValue(_preview->GetEffectiveSeed())},
                                        {"capture_stage", AutomationValue("final_postprocess_output")}};
        std::ofstream(directory / "preview.json") << AutomationJson::Write(AutomationValue(metadata));
        _settle_frames = 4u;
        SetError("Capture pending");
    }
    void VfxAssetEditor::SubmitPreview()
    {
        auto *pipeline = Render::RenderPipeline::Instance();
        if (!pipeline)
        {
            return;
        }
        const auto state = _render_state;
        const auto capture_id = _capture_id;
        const bool settled = _settle_frames == 0u;
        _preview->SubmitRender(
                *pipeline,
                [state, capture_id, settled](Render::RDG::RenderGraph &graph, Render::RDG::RGHandle color, Render::RenderPassContext &context)
                {
                    const u64 view_id = context._view._view_id;
                    graph.AddPass(
                            "VfxEditorFeedback", Render::RDG::PassDesc{Render::RDG::EPassType::kCopy},
                            [color](Render::RDG::RenderGraphBuilder &builder) { builder.Read(color, Render::EResourceUsage::kCopySrc); },
                            [state, capture_id, settled, color, view_id](Render::RDG::RenderGraph &render_graph, Render::CommandBuffer *commands,
                                                                         const Render::RenderPassContext &)
                            {
                                auto *pipeline = Render::RenderPipeline::Instance();
                                auto *renderer = pipeline ? pipeline->GetRenderer() : nullptr;
                                auto *feature = renderer ? dynamic_cast<Render::VfxRenderFeature *>(renderer->FindFeature("VfxRenderFeature")) : nullptr;
                                if (!feature)
                                {
                                    return;
                                }
                                const auto diagnostics = feature->Diagnostics();
                                if (diagnostics._view_id != view_id)
                                {
                                    return;
                                }
                                {
                                    std::lock_guard lock(state->_mutex);
                                    state->_diagnostics = diagnostics;
                                    state->_available = true;
                                }
                                if (capture_id != 0u && settled && diagnostics._pending_materials == 0u)
                                {
                                    if (diagnostics._invalid_materials != 0u || diagnostics._missing_resources != 0u)
                                    {
                                        Render::ImageCaptureService::ReportError(capture_id, "VFX resources are missing or invalid");
                                        return;
                                    }
                                    Render::ImageCaptureTextureDesc texture;
                                    texture._debug_name = "VfxEditorPreview";
                                    texture._has_explicit_restore_state = true;
                                    texture._restore_state = Render::EResourceState::kAllShaderResource;
                                    Render::ImageCaptureService::TryCapture(capture_id, *commands, render_graph.Resolve<Render::Texture>(color), texture);
                                }
                            });
                });
    }

    void VfxAssetEditor::EditEmitters(StringView action)
    {
        auto &emitters = _draft.Object().at("emitters").Array();
        auto found = std::find_if(emitters.begin(), emitters.end(),
                                  [this](const auto &emitter) { return emitter.AsObject().at("id").AsString() == _selected.ToString(); });
        if (action == "Add")
        {
            VfxEffectDesc description;
            AutomationValue body;
            AutomationJson::Read(EncodeVfxEffect(description), body);
            emitters.push_back(body.Object().at("emitters").Array().front());
            _selected = description._emitters.front()._id;
        }
        else if (found != emitters.end())
        {
            if (action == "Delete")
            {
                emitters.erase(found);
                _selected = Guid::EmptyGuid();
            }
            else if (action == "Duplicate")
            {
                AutomationValue copy;
                AutomationJson::Read(AutomationJson::Write(*found), copy);
                _selected = Guid::Generate();
                copy.Object()["id"] = AutomationValue(_selected.ToString());
                copy.Object()["name"] = AutomationValue(copy.Object().at("name").AsString() + " Copy");
                for (auto &renderer: copy.Object().at("renderers").Array())
                {
                    renderer.Object()["id"] = AutomationValue(Guid::Generate().ToString());
                }
                emitters.push_back(std::move(copy));
            }
            else if (action == "Up" && found != emitters.begin())
            {
                std::iter_swap(found, found - 1);
            }
            else if (action == "Down" && found + 1 != emitters.end())
            {
                std::iter_swap(found, found + 1);
            }
        }
        _draft_dirty = true;
        _rebuild = true;
    }
    void VfxAssetEditor::QueuePreviewParameter(Guid parameter_id, String value_json)
    {
        const auto handle = AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid());
        const auto asset = handle.Resolve();
        if (_conflict || AssetSystem::Get().Authoring().EditState(GetAssetGuid())._revision != _revision ||
            handle.GetRevision() != _snapshot_revision)
        {
            SetError("Refresh the asset revision before changing Preview instance parameters");
            return;
        }
        if (!asset)
            return;
        const auto &parameters = asset->GetDescription()._parameters;
        const auto found = std::find_if(parameters.begin(), parameters.end(), [&](const auto &parameter) { return parameter._id == parameter_id; });
        if (found == parameters.end())
            return;
        if (!value_json.empty())
        {
            VfxParameterValue parsed;
            VfxCodecResult validation;
            if (!DecodeVfxParameterValue(value_json, *found, parsed, &validation))
            {
                SetError(validation._message);
                return;
            }
            value_json = EncodeVfxParameterValue(parsed);
        }
        if (_control_requests.size() >= 256u)
        {
            SetError("Preview control queue exceeds 256 requests");
            return;
        }
        // Append-only payload indices preserve setters on both sides of a queued Step/Restart.
        const u32 parameter_index = static_cast<u32>(_parameter_requests.size());
        _parameter_requests.push_back({parameter_id, value_json});
        _control_requests.push_back({"parameter", Guid::EmptyGuid(), 0.0, parameter_index});
        std::erase_if(_settings._parameter_overrides, [&](const auto &request) { return request._parameter_id == parameter_id; });
        if (!value_json.empty())
            _settings._parameter_overrides.push_back({parameter_id, std::move(value_json)});
        CancelCapture();
        SetError("Preview override queued for the next simulation step; asset unchanged");
    }

    void VfxAssetEditor::QueuePreviewControl(String action, Guid event_id, f64 time)
    {
        const auto handle = AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid());
        const auto asset = handle.Resolve();
        const bool stop = action == "stop" || action == "stop_clear" || action == "pause";
        if (!stop && (!asset || _conflict || handle.GetRevision() != _snapshot_revision ||
            AssetSystem::Get().Authoring().EditState(GetAssetGuid())._revision != _revision))
        {
            SetError("Refresh the asset revision before controlling Preview events");
            return;
        }
        if (action == "seek" && (!std::isfinite(time) || time < 0.0 || time > _settings._max_seek_time))
        {
            SetError("Preview seek time must be finite and in the supported range");
            return;
        }
        if (action == "trigger")
        {
            const auto &events = asset->GetDescription()._events;
            if (std::none_of(events.begin(), events.end(), [&](const auto &event)
                    { return event._id == event_id && event._trigger == EVfxEventTrigger::kGameplay; }))
            {
                SetError("Select a published gameplay event before triggering Preview");
                return;
            }
        }
        if (_control_requests.size() >= 256u)
        {
            SetError("Preview control queue exceeds 256 requests");
            return;
        }
        CancelCapture();
        _control_requests.push_back({std::move(action), event_id, time});
        SetError("Preview control queued; asset unchanged");
    }

    void VfxAssetEditor::BuildPreviewEvents()
    {
        const auto asset = AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid()).Resolve();
        if (!asset)
            return;
        bool title = false;
        for (const auto &event: asset->GetDescription()._events)
        {
            if (event._trigger != EVfxEventTrigger::kGameplay)
                continue;
            if (!title)
            {
                AddSectionTitle(_modules, "Preview gameplay events (not saved)");
                title = true;
            }
            auto *row = AddAssetPropertyRow(_modules, event._name, 120);
            auto *button = Action(row, "Trigger", [this, id = event._id] { QueuePreviewControl("trigger", id); }, 78);
            button->Name("Vfx.Trigger." + event._id.ToString());
            button->SetTooltip(event._name + "\nQueues this stable event ID for the next simulation step. Pause freezes dispatch.");
        }
    }
    void VfxAssetEditor::BuildPreviewParameters()
    {
        const auto asset = AssetSystem::Get().GetHandle<VfxAsset>(GetAssetGuid()).Resolve();
        if (!asset || asset->GetDescription()._parameters.empty())
            return;
        AddSectionTitle(_modules, "Preview instance overrides (not saved)");
        for (const auto &parameter: asset->GetDescription()._parameters)
        {
            VfxParameterValue value = parameter._default_value;
            const auto existing = std::find_if(_settings._parameter_overrides.begin(), _settings._parameter_overrides.end(),
                    [&](const auto &request) { return request._parameter_id == parameter._id; });
            if (existing != _settings._parameter_overrides.end())
                DecodeVfxParameterValue(existing->_value_json, parameter, value);
            const String name = "Vfx.Parameter." + parameter._id.ToString();
            const String tooltip = parameter._tooltip + "\n" + parameter._unit + "\nInstance-only. Applies at the next simulation step; Pause freezes it.";
            if (parameter._type == EVfxParameterType::kBool)
            {
                auto *control = AddCheckBoxRow(_modules, parameter._name, value._bool_value);
                control->Name(name);
                control->SetTooltip(tooltip);
                control->_on_click += [this, id = parameter._id](bool enabled) { QueuePreviewParameter(id, enabled ? "true" : "false"); };
            }
            else
            {
                const u32 components = parameter._type == EVfxParameterType::kFloat ? 1u : parameter._type == EVfxParameterType::kVector ? 3u : 4u;
                const auto edit_value = std::make_shared<VfxParameterValue>(value);
                const char *axes[] = {"X", "Y", "Z", "W"};
                const char *channels[] = {"R", "G", "B", "A"};
                for (u32 axis = 0u; axis < components; ++axis)
                {
                    const char *component_name = parameter._type == EVfxParameterType::kColor ? channels[axis] : axes[axis];
                    const String label = parameter._name + (components > 1u ? " " + String(component_name) : "");
                    auto *control = AddTextInputRow(_modules, label, std::format("{:.6g}", value._value[axis]),
                            [this, parameter, axis, edit_value](String text)
                            {
                                StringView numeric_text(text);
                                while (!numeric_text.empty() && std::isspace(static_cast<unsigned char>(numeric_text.front())))
                                    numeric_text.remove_prefix(1u);
                                while (!numeric_text.empty() && std::isspace(static_cast<unsigned char>(numeric_text.back())))
                                    numeric_text.remove_suffix(1u);
                                f64 raw_value = 0.0;
                                const auto parsed_number = std::from_chars(numeric_text.data(), numeric_text.data() + numeric_text.size(), raw_value);
                                if (numeric_text.empty() || parsed_number.ec != std::errc{} ||
                                    parsed_number.ptr != numeric_text.data() + numeric_text.size() || !std::isfinite(raw_value))
                                {
                                    SetError("Parameter component requires one complete finite number");
                                    return;
                                }
                                const AutomationValue parsed(raw_value);
                                // Decode the complete value from original f64 input before narrowing it to f32.
                                AutomationValue candidate;
                                AutomationJson::Read(EncodeVfxParameterValue(*edit_value), candidate);
                                if (candidate.IsArray())
                                    candidate.Array()[axis] = parsed;
                                else
                                    candidate = parsed;
                                VfxParameterValue validated;
                                VfxCodecResult validation;
                                if (!DecodeVfxParameterValue(AutomationJson::Write(candidate), parameter, validated, &validation))
                                {
                                    SetError(validation._message);
                                    return;
                                }
                                *edit_value = validated;
                                QueuePreviewParameter(parameter._id, EncodeVfxParameterValue(validated));
                            });
                    control->Name(name + "." + std::to_string(axis));
                    control->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
                    control->SetTooltip(tooltip);
                    KeepHistoryFocusOnSubmit(control, _content_root);
                }
            }
            auto *reset = Action(_modules, "Use asset default", [this, id = parameter._id] { QueuePreviewParameter(id, {}); _rebuild = true; }, 140);
            reset->Name(name + ".Reset");
        }
    }

    void VfxAssetEditor::BuildPanels()
    {
        if (auto *manager = UI::UIManager::Get(); manager && ContentWidget())
        {
            manager->ClosePopups(const_cast<Window *>(ContentWidget()->Parent()));
        }
        _emitters->ClearChildren();
        _modules->ClearChildren();
        AddSectionTitle(_emitters, "Emitters");
        for (const String action: {"Add", "Duplicate", "Delete", "Up", "Down"})
        {
            Action(_emitters, action, [this, action] { EditEmitters(action); }, 120);
        }
        AddSectionTitle(_emitters, "Templates (draft)");
        for (const auto &name: VfxAuthoring::TemplateNames())
        {
            Action(
                    _emitters, name,
                    [this, name]
                    {
                        VfxEffectDesc description;
                        if (VfxAuthoring::CreateTemplate(name, description))
                        {
                            AutomationJson::Read(EncodeVfxEffect(description), _draft);
                            _selected = description._emitters.front()._id;
                            _draft_dirty = true;
                            _rebuild = true;
                        }
                    },
                    120);
        }
        auto &emitters = _draft.Object().at("emitters").Array();
        bool selected_found = false;
        for (const auto &emitter: emitters)
        {
            selected_found |= emitter.AsObject().at("id").AsString() == _selected.ToString();
        }
        if (!selected_found && !emitters.empty())
        {
            _selected = Guid(emitters.front().AsObject().at("id").AsString());
        }
        VfxEffectDesc timeline_description;
        if (DecodeVfxEffect(AutomationJson::Write(_draft), timeline_description))
        {
            _timeline->SetDescription(timeline_description);
        }
        BuildField(_modules, "Effect seed", "seed", _draft.Object().at("seed"));
        BuildField(_modules, "parameters", "parameters", _draft.Object().at("parameters"));
        BuildPreviewParameters();
        BuildField(_modules, "events", "events", _draft.Object().at("events"));
        BuildPreviewEvents();
        for (size_t index = 0u; index < emitters.size(); ++index)
        {
            const auto &emitter = emitters[index];
            const auto id = Guid(emitter.AsObject().at("id").AsString());
            auto *select = Action(
                    _emitters, emitter.AsObject().at("name").AsString(),
                    [this, id]
                    {
                        _selected = id;
                        _rebuild = true;
                    },
                    180);
            select->SetInteractiveEnabled(id != _selected);
            if (id != _selected)
            {
                continue;
            }
            const String prefix = "emitters/" + std::to_string(index) + "/";
            for (const String key: {"name", "enabled", "backend", "space", "capacity", "start_delay", "duration", "loop"})
            {
                BuildField(_modules, key, prefix + key, emitter.AsObject().at(key));
            }
            const auto bounds = emitter.AsObject().find("bounds");
            if (bounds != emitter.AsObject().end())
            {
                BuildField(_modules, "bounds", prefix + "bounds", bounds->second);
                Action(_modules, "Remove bounds", [this, index]
                {
                    _draft.Object().at("emitters").Array()[index].Object().erase("bounds");
                    _draft_dirty = true;
                    _rebuild = true;
                }, 128);
            }
            else
            {
                Action(_modules, "Add bounds", [this, index]
                {
                    _draft.Object().at("emitters").Array()[index].Object().emplace("bounds", AutomationValue(AutomationObject{
                        {"bounds_min", AutomationValue(AutomationArray{AutomationValue(-1.0f), AutomationValue(-1.0f), AutomationValue(-1.0f)})},
                        {"bounds_max", AutomationValue(AutomationArray{AutomationValue(1.0f), AutomationValue(1.0f), AutomationValue(1.0f)})}}));
                    _draft_dirty = true;
                    _rebuild = true;
                }, 128);
            }
            if (emitter.AsObject().at("backend").AsString() == "gpu")
                AddSectionTitle(_modules, "GPU M3: local/world / all shapes / alpha, additive, premultiplied / per-view sort / billboard, stretch, flipbook, mesh / bounds required");
            for (const auto &[key, title]: Vector<std::pair<String, String>>{{"emission", "Spawn"},
                                                                             {"initialize", "Initialize / Shape"},
                                                                             {"update", "Update / Over Lifetime"},
                                                                             {"renderers", "Output"}})
            {
                auto *section = _modules->AddChild<UI::CollapsibleView>(title);
                section->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                auto *content = section->GetContent()->AddChild<UI::VerticalBox>();
                content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                BuildField(content, key, prefix + key, emitter.AsObject().at(key));
                if (key == "update")
                {
                    const auto &update = emitter.AsObject().at("update").AsObject();
                    if (!update.contains("wind_strength"))
                    {
                        Action(content, "Enable world wind", [this, index]
                        {
                            _draft.Object().at("emitters").Array()[index].Object().at("update").Object().emplace("wind_strength", AutomationValue(1.0f));
                            _draft_dirty = true;
                            _rebuild = true;
                        }, 148);
                    }
                    if (update.contains("collision_plane"))
                    {
                        Action(content, "Remove collision plane", [this, index]
                        {
                            _draft.Object().at("emitters").Array()[index].Object().at("update").Object().erase("collision_plane");
                            _draft_dirty = true;
                            _rebuild = true;
                        }, 148);
                    }
                    else
                    {
                        Action(content, "Add world collision plane", [this, index]
                        {
                            _draft.Object().at("emitters").Array()[index].Object().at("update").Object().emplace("collision_plane", AutomationValue(AutomationObject{
                                {"height", AutomationValue(0.0f)}, {"restitution", AutomationValue(0.0f)}}));
                            _draft_dirty = true;
                            _rebuild = true;
                        }, 168);
                    }
                    AddSectionTitle(content, "Wind response and collision plane require world space. Set wind strength to zero to disable.");
                }
            }
            const auto &description = emitter.AsObject();
            AddSectionTitle(_modules, std::format("Emission {:.2f}..{:.2f}s; {}", description.at("start_delay").AsFloat(),
                                                  description.at("start_delay").AsFloat() + description.at("duration").AsFloat(),
                                                  description.at("loop").AsBool() ? "loop" : "once"));
        }
    }

    void VfxAssetEditor::BuildField(UI::UIElement *parent, const String &label, const String &path, const AutomationValue &value)
    {
        if (label == "id")
        {
            return;
        }
        const bool scalar = path.ends_with("/initialize/lifetime") || path.ends_with("/initialize/speed") || path.ends_with("/initialize/rotation") ||
                            path.ends_with("/initialize/size/0") || path.ends_with("/initialize/size/1");
        if (scalar)
        {
            auto *mode = AddDropdownRow(parent, label + " mode", {"Constant", "Random range"});
            mode->SetSelectedIndex(value.IsObject() ? 1 : 0, false);
            mode->_on_selected_changed += [this, path](i32 index)
            {
                auto *current = At(_draft, path);
                if (!current)
                {
                    return;
                }
                f64 value = current->IsNumber() ? current->AsFloat() : current->AsObject().at("range").AsArray().front().AsFloat();
                if (index == 0)
                {
                    SetDraftValue(path, AutomationValue(value));
                }
                else
                {
                    SetDraftValue(path, AutomationValue(
                                                AutomationObject{{"range", AutomationValue(AutomationArray{AutomationValue(value), AutomationValue(value)})}}));
                }
                _rebuild = true;
            };
            mode->SetTooltip("Random range samples one fixed coefficient per particle at birth.");
        }
        if (value.IsObject())
        {
            if (label != "emission" && label != "initialize" && label != "update")
            {
                AddSectionTitle(parent, label);
            }
            Vector<String> keys;
            for (const auto &[key, child]: value.AsObject())
            {
                keys.push_back(key);
            }
            std::sort(keys.begin(), keys.end());
            auto *box = parent->AddChild<UI::VerticalBox>();
            box->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            for (const auto &key: keys)
            {
                BuildField(box, key, path + "/" + key, value.AsObject().at(key));
            }
            const auto renderer_segment = path.find("/renderers/");
            const auto *owner = renderer_segment == String::npos ? nullptr : At(_draft, path.substr(0, renderer_segment));
            if (owner && owner->IsObject() && owner->AsObject().at("backend").AsString() == "gpu" &&
                value.AsObject().contains("type") && value.AsObject().contains("blend") &&
                value.AsObject().at("type").AsString() != "mesh" && value.AsObject().at("type").AsString() != "trail" &&
                value.AsObject().at("blend").AsString() == "premultiplied" && !value.AsObject().contains("medium_fog"))
            {
                Action(box, "Enable shared medium fog (GPU premultiplied)", [this, path]
                {
                    if (auto *renderer = At(_draft, path))
                    {
                        renderer->Object().emplace("medium_fog", AutomationValue(true));
                        _draft_dirty = true;
                        _rebuild = true;
                    }
                }, 240);
            }
            return;
        }
        if (value.IsArray())
        {
            AddSectionTitle(parent, label);
            auto *box = parent->AddChild<UI::VerticalBox>();
            box->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            const bool curve = label == "size_over_lifetime" || label == "color_over_lifetime" || label == "width_over_length" || label == "color_over_age";
            const bool list = curve || label == "bursts" || label == "renderers" || label == "parameters" || label == "bindings" || label == "events";
            if (curve)
            {
                AutomationValue keys;
                AutomationJson::Read(AutomationJson::Write(value), keys);
                auto *plot = box->AddChild<CurvePlot>(std::move(keys));
                plot->Name("Vfx.Curve." + path);
                plot->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 72});
                plot->_changed = [this, path](AutomationValue keys) { SetDraftValue(path, std::move(keys)); };
                plot->SetTooltip(label == "width_over_length" ? "Retained arc length [0,1], Linear width multiplier. Apply publishes once." :
                                 "Age [0,1], Linear, constant endpoints. Drag keys; Apply publishes once. HDR stays linear.");
                auto *presets = box->AddChild<UI::HorizontalBox>();
                for (const String preset: {"Fade out", "Fade in/out", "Grow"})
                {
                    Action(
                            presets, preset,
                            [this, path, preset, label]
                            {
                                AutomationArray keys;
                                const Vector<f32> times = preset == "Fade in/out" ? Vector<f32>{0, 0.5f, 1} : Vector<f32>{0, 1};
                                for (size_t index = 0u; index < times.size(); ++index)
                                {
                                    const f32 v = preset == "Grow" ? times[index] : preset == "Fade out" ? 1 - times[index] : index == 1u ? 1.0f : 0.0f;
                                    AutomationObject key{{"t", AutomationValue(times[index])}};
                                    if (label == "size_over_lifetime" || label == "width_over_length")
                                    {
                                        key["value"] = AutomationValue(v);
                                    }
                                    else
                                    {
                                        key["color"] = AutomationValue(
                                                AutomationArray{AutomationValue(1), AutomationValue(1), AutomationValue(1), AutomationValue(v)});
                                    }
                                    keys.emplace_back(std::move(key));
                                }
                                SetDraftValue(path, AutomationValue(std::move(keys)));
                                _rebuild = true;
                            },
                            94);
                }
            }
            for (size_t index = 0u; index < value.AsArray().size(); ++index)
            {
                auto *item = box->AddChild<UI::VerticalBox>();
                item->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                BuildField(item, std::format("{} {}", label, index), path + "/" + std::to_string(index), value.AsArray()[index]);
                if (list)
                {
                    auto *remove = Action(item, "Remove",
                           [this, path, index]
                           {
                               auto *array = At(_draft, path);
                               if (array && index < array->Array().size())
                               {
                                   array->Array().erase(array->Array().begin() + index);
                                   _draft_dirty = true;
                                   _rebuild = true;
                               }
                           });
                    if (label == "events")
                        remove->Name("Vfx.Remove." + path + "/" + std::to_string(index));
                }
            }
            if (list)
            {
                auto *actions = box->AddChild<UI::HorizontalBox>();
                auto *add = Action(
                        actions, "Add item",
                        [this, path, label]
                        {
                            auto *array = At(_draft, path);
                            if (!array)
                            {
                                return;
                            }
                            AutomationValue item;
                            if (label == "events")
                            {
                                item = AutomationValue(AutomationObject{{"id", AutomationValue(Guid::Generate().ToString())},
                                        {"name", AutomationValue("Child event")}, {"trigger", AutomationValue("gameplay")},
                                        {"source_emitter_id", AutomationValue("")}, {"child_asset_guid", AutomationValue("")}});
                            }
                            else if (label == "parameters")
                            {
                                VfxEffectDesc description;
                                if (!DecodeVfxEffect(AutomationJson::Write(_draft), description))
                                {
                                    SetError("Apply or fix the current draft before adding a parameter");
                                    return;
                                }
                                if (std::none_of(description._emitters.begin(), description._emitters.end(),
                                        [this](const auto &emitter) { return emitter._id == _selected; }))
                                {
                                    SetError("Add an emitter before binding a public parameter");
                                    return;
                                }
                                description._parameters.clear();
                                VfxParameterDesc parameter;
                                parameter._name = "Parameter " + parameter._id.ToString().substr(0, 8);
                                parameter._bindings.push_back({_selected, EVfxParameterTarget::kEmissionRateMultiplier});
                                description._parameters.push_back(parameter);
                                AutomationValue body;
                                AutomationJson::Read(EncodeVfxEffect(description), body);
                                item = body.Object().at("parameters").Array().front();
                            }
                            else if (label == "bindings")
                            {
                                item = AutomationValue(AutomationObject{{"emitter_id", AutomationValue(_selected.ToString())},
                                                                        {"target", AutomationValue("emission_rate_multiplier")}});
                            }
                            else if (label == "renderers")
                            {
                                AutomationValue body;
                                AutomationJson::Read(EncodeVfxEffect(VfxEffectDesc{}), body);
                                item = body.Object().at("emitters").Array().front().Object().at("renderers").Array().front();
                            }
                            else if (label == "bursts")
                            {
                                item = AutomationValue(AutomationObject{{"time", AutomationValue(0.0f)}, {"count", AutomationValue(1u)}});
                            }
                            else
                            {
                                const auto &keys = array->AsArray();
                                f64 time = 0.5;
                                if (keys.empty())
                                {
                                    time = 0;
                                }
                                else if (keys.back().AsObject().at("t").AsFloat() < 1.0)
                                {
                                    time = 1;
                                }
                                else if (keys.front().AsObject().at("t").AsFloat() > 0.0)
                                {
                                    time = 0;
                                }
                                else
                                {
                                    f64 widest = 0;
                                    for (size_t index = 1u; index < keys.size(); ++index)
                                    {
                                        const f64 low = keys[index - 1].AsObject().at("t").AsFloat(), high = keys[index].AsObject().at("t").AsFloat();
                                        if (high - low > widest)
                                        {
                                            widest = high - low;
                                            time = (high + low) * 0.5;
                                        }
                                    }
                                }
                                AutomationObject key{{"t", AutomationValue(time)}};
                                if (label == "size_over_lifetime" || label == "width_over_length")
                                {
                                    key["value"] = AutomationValue(1.0f);
                                }
                                else
                                {
                                    key["color"] =
                                            AutomationValue(AutomationArray{AutomationValue(1), AutomationValue(1), AutomationValue(1), AutomationValue(1)});
                                }
                                item = AutomationValue(std::move(key));
                            }
                            array->Array().push_back(std::move(item));
                            if (label == "size_over_lifetime" || label == "color_over_lifetime" || label == "width_over_length" || label == "color_over_age")
                            {
                                std::sort(array->Array().begin(), array->Array().end(),
                                          [](const auto &a, const auto &b) { return a.AsObject().at("t").AsFloat() < b.AsObject().at("t").AsFloat(); });
                            }
                            _draft_dirty = true;
                            _rebuild = true;
                        },
                        88);
                if (label == "events")
                    add->Name("Vfx.Add." + path);
                Action(actions, "Copy",
                       [this, path]
                       {
                           if (auto *value = At(_draft, path))
                           {
                               _clipboard = AutomationJson::Write(*value);
                           }
                       });
                Action(actions, "Paste",
                       [this, path, label]
                       {
                           AutomationValue pasted;
                           if (!AutomationJson::Read(_clipboard, pasted) || !pasted.IsArray())
                           {
                               SetError("Clipboard is not a VFX array");
                               return;
                           }
                           if (label == "renderers")
                           {
                               for (auto &item: pasted.Array())
                               {
                                   if (item.IsObject())
                                   {
                                       item.Object()["id"] = AutomationValue(Guid::Generate().ToString());
                                   }
                               }
                           }
                           AutomationValue before;
                           AutomationJson::Read(AutomationJson::Write(_draft), before);
                           const bool was_dirty = _draft_dirty;
                           SetDraftValue(path, std::move(pasted));
                           const auto validation = VfxAuthoring::Validate(AutomationJson::Write(_draft));
                           if (!validation._success)
                           {
                               _draft = std::move(before);
                               _draft_dirty = was_dirty;
                               SetError(validation._code + ": " + validation._message);
                               return;
                           }
                           _rebuild = true;
                       });
            }
            return;
        }
        UI::UIElement *control = nullptr;
        if (value.IsBool())
        {
            auto *checkbox = AddCheckBoxRow(parent, label, value.AsBool());
            checkbox->_on_click += [this, path](bool checked) { SetDraftValue(path, AutomationValue(checked)); };
            control = checkbox;
        }
        else if ((label == "emitter_id" && path.starts_with("parameters/")) || label == "source_emitter_id")
        {
            Vector<String> names, ids;
            bool global_event = false;
            if (label == "source_emitter_id")
            {
                const auto *event = At(_draft, path.substr(0u, path.rfind('/')));
                const String trigger = event ? event->AsObject().at("trigger").AsString() : String{};
                global_event = trigger == "gameplay" || trigger == "effect_complete";
                if (global_event)
                {
                    names.push_back("None (effect/gameplay)");
                    ids.push_back("");
                }
            }
            if (!global_event)
                for (const auto &emitter: _draft.AsObject().at("emitters").AsArray())
                {
                    names.push_back(emitter.AsObject().at("name").AsString());
                    ids.push_back(emitter.AsObject().at("id").AsString());
                }
            auto *dropdown = AddDropdownRow(parent, label, names);
            const auto found = std::find(ids.begin(), ids.end(), value.AsString());
            dropdown->SetSelectedIndex(found == ids.end() ? -1 : static_cast<i32>(std::distance(ids.begin(), found)), false);
            dropdown->SetInteractiveEnabled(!global_event);
            dropdown->_on_selected_changed += [this, path, ids](i32 index)
            {
                if (index >= 0 && static_cast<size_t>(index) < ids.size())
                    SetDraftValue(path, AutomationValue(ids[index]));
            };
            control = dropdown;
        }
        else if (label == "material_guid" || label == "texture_guid" || label == "mesh_guid" || label == "child_asset_guid")
        {
            const auto *type = label == "child_asset_guid" ? VfxAsset::StaticType() : label == "mesh_guid" ? Render::Mesh::StaticType() :
                               label == "material_guid" ? Render::Material::StaticType() : Render::Texture2D::StaticType();
            auto *picker = AddObjectAssetDropdownRow(parent, label, type, Guid(value.AsString()));
            const std::weak_ptr<u8> lifetime = _lifetime;
            picker->_on_object_asset_selected += [this, path, lifetime](const Guid &guid, const Ref<Object> &)
            {
                if (lifetime.expired())
                {
                    return;
                }
                SetDraftValue(path, AutomationValue(guid.ToString()));
            };
            control = picker;
        }
        else
        {
            const auto *schema = FieldSchema(_schema, path);
            Vector<String> choices;
            if (schema && value.IsString())
            {
                if (auto enumeration = schema->AsObject().find("enum"); enumeration != schema->AsObject().end())
                {
                    for (const auto &entry: enumeration->second.AsArray())
                    {
                        choices.push_back(entry.AsString());
                    }
                }
            }
            if (!choices.empty())
            {
                auto *dropdown = AddDropdownRow(parent, label, choices);
                const auto found = std::find(choices.begin(), choices.end(), value.AsString());
                dropdown->SetSelectedIndex(static_cast<i32>(std::distance(choices.begin(), found)), false);
                dropdown->SetInteractiveEnabled(choices.size() > 1u);
                dropdown->_on_selected_changed += [this, path, choices](i32 index)
                {
                    if (index >= 0 && index < choices.size())
                    {
                        SetDraftValue(path, AutomationValue(choices[index]));
                        if (path.ends_with("/backend") || (path.find("/renderers/") != String::npos &&
                            (path.ends_with("/blend") || path.ends_with("/type"))))
                            _rebuild = true;
                        if (path.starts_with("events/") && path.ends_with("/trigger"))
                        {
                            auto *event = At(_draft, path.substr(0, path.size() - 8u));
                            if (event && event->IsObject())
                            {
                                const bool global = choices[index] == "gameplay" || choices[index] == "effect_complete";
                                event->Object().at("source_emitter_id") = AutomationValue(global ? String{} : _selected.ToString());
                                _rebuild = true;
                            }
                        }
                        if (path.starts_with("parameters/") && path.ends_with("/type"))
                        {
                            auto *parameter = At(_draft, path.substr(0, path.size() - 5u));
                            if (parameter && parameter->IsObject())
                            {
                                const String &type = choices[index];
                                const String json = type == "bool" ? "true" : type == "vector" ? "[0,0,0]" : type == "color" ? "[1,1,1,1]" : "1";
                                AutomationJson::Read(json, parameter->Object().at("default"));
                                parameter->Object().at("min") = AutomationValue(type == "vector" ? -1000000.0 : 0.0);
                                parameter->Object().at("max") = AutomationValue(type == "bool" ? 1.0 : type == "vector" || type == "color" ? 1000000.0 : 64.0);
                                const String target = type == "bool" ? "emission_enabled" : type == "vector" ? "birth_velocity" :
                                                      type == "color" ? "color_multiplier" : "emission_rate_multiplier";
                                for (auto &binding: parameter->Object().at("bindings").Array())
                                    binding.Object().at("target") = AutomationValue(target);
                                _rebuild = true;
                            }
                        }
                    }
                };
                control = dropdown;
            }
            else
            {
                auto *row = AddAssetPropertyRow(parent, label, 120);
                const String text = value.IsString()  ? value.AsString()
                                    : value.IsFloat() ? std::format("{:.6g}", value.AsFloat())
                                                      : AutomationJson::Write(value);
                auto *input = row->AddChild<UI::InputBlock>(text);
                KeepHistoryFocusOnSubmit(input, _content_root);
                ApplyEditorInputStyle(input);
                input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0, 24});
                input->GetStyleOverride().SetFontRole(value.IsNumber() ? UI::EUIFontRole::kMonospace : UI::EUIFontRole::kBody);
                input->SetIntegerMode(value.IsInt());
                input->_on_content_changed += [this, path, string = value.IsString()](String text)
                {
                    AutomationValue parsed;
                    if (string)
                    {
                        SetDraftValue(path, AutomationValue(text));
                    }
                    else if (path.starts_with("parameters/"))
                    {
                        StringView numeric_text(text);
                        while (!numeric_text.empty() && std::isspace(static_cast<unsigned char>(numeric_text.front())))
                            numeric_text.remove_prefix(1u);
                        while (!numeric_text.empty() && std::isspace(static_cast<unsigned char>(numeric_text.back())))
                            numeric_text.remove_suffix(1u);
                        f64 value = 0.0;
                        const auto result = std::from_chars(numeric_text.data(), numeric_text.data() + numeric_text.size(), value);
                        if (!numeric_text.empty() && result.ec == std::errc{} && result.ptr == numeric_text.data() + numeric_text.size() &&
                            std::isfinite(value))
                            SetDraftValue(path, AutomationValue(value));
                        else
                        {
                            _invalid_inputs.insert(path);
                            _draft_dirty = true;
                            SetError(path + ": expected one complete finite number");
                        }
                    }
                    else if (AutomationJson::Read(text, parsed) && parsed.IsNumber())
                    {
                        SetDraftValue(path, std::move(parsed));
                    }
                    else
                    {
                        _invalid_inputs.insert(path);
                        _draft_dirty = true;
                        SetError(path + ": expected a finite number");
                    }
                };
                control = input;
            }
        }
        control->Name("Vfx.Field." + path);
        const auto *schema = FieldSchema(_schema, path);
        control->SetTooltip(path + (schema ? "\n" + AutomationJson::Write(*schema) : "\nValidated by VfxCodec on Apply"));
    }
}// namespace Ailu::Editor
