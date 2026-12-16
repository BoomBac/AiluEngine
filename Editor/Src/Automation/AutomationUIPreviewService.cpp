#include "Automation/AutomationUIPreviewService.h"
#include "Render/Texture.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationUIService.h"
#include "Automation/AutomationJson.h"
#include "EditorApp.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Path.h"
#include "Project/ProjectManager.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/WidgetObservation.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <map>
#include <limits>

namespace Ailu::Editor
{
    namespace
    {
        namespace fs = std::filesystem;
        using Value = AutomationValue;
        using ObjectValue = AutomationObject;
        using ArrayValue = AutomationArray;

        bool PreviewFields(const ObjectValue &arguments, std::initializer_list<const char *> fields)
        {
            return std::all_of(arguments.begin(), arguments.end(), [&](const auto &item)
                { return std::find(fields.begin(), fields.end(), item.first) != fields.end(); });
        }
        bool PreviewId(const ObjectValue &arguments, const char *key, u64 &value)
        {
            const auto found = arguments.find(key);
            if (found == arguments.end())
            {
                return false;
            }
            if (found->second.IsInt())
            {
                const auto *signed_value = std::get_if<i64>(&found->second.StorageRef());
                if (signed_value != nullptr && *signed_value < 0)
                {
                    return false;
                }
                value = found->second.AsUInt();
                return true;
            }
            if (!found->second.IsString())
            {
                return false;
            }
            const String text = found->second.AsString();
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            return !text.empty() && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
        }
        String PreviewBase64(const Vector<u8> &bytes)
        {
            constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            String encoded;
            encoded.reserve(((bytes.size() + 2u) / 3u) * 4u);
            for (size_t index = 0u; index < bytes.size(); index += 3u)
            {
                const u32 value = (static_cast<u32>(bytes[index]) << 16u) |
                    (index + 1u < bytes.size() ? static_cast<u32>(bytes[index + 1u]) << 8u : 0u) |
                    (index + 2u < bytes.size() ? bytes[index + 2u] : 0u);
                encoded += kAlphabet[(value >> 18u) & 63u];
                encoded += kAlphabet[(value >> 12u) & 63u];
                encoded += index + 1u < bytes.size() ? kAlphabet[(value >> 6u) & 63u] : '=';
                encoded += index + 2u < bytes.size() ? kAlphabet[value & 63u] : '=';
            }
            return encoded;
        }
    }

    struct AutomationUIPreviewService::State
    {
        struct Lifetime { State *_owner = nullptr; };
        struct Preview
        {
            u64 _id = 0u, _asset_revision = 0u, _snapshot_revision = 0u;
            Guid _asset_guid = Guid::EmptyGuid();
            Ref<WidgetAsset> _source;
            AssetResidencyPin _asset_pin;
            Ref<UI::Widget> _widget;
            Ref<Render::RenderTexture> _target;
            ObjectValue _profile;
        };
        struct Capture
        {
            u64 _id = 0u, _preview_id = 0u, _asset_revision = 0u, _content_frame = 0u;
            u64 _expected_layout = 0u, _request_frame = 0u, _readback_frame = 0u;
            u32 _max_elements = 128u;
            Guid _asset_guid = Guid::EmptyGuid();
            String _state = "waiting_for_layout", _error;
            Ref<Render::RenderTexture> _target;
            Render::ImageCaptureSessionId _image_session = 0u;
            fs::path _directory;
            Vector<fs::path> _files;
            Value _layout;
        };
        explicit State(EditorApp &app) : _app(app)
        {
            _lifetime = MakeRef<Lifetime>();
            _lifetime->_owner = this;
        }
        EditorApp &_app;
        Ref<Lifetime> _lifetime;
        std::map<u64, Preview> _previews;
        std::map<u64, Capture> _captures;
        String _directory_token = Guid::Generate().ToString();
        u64 _next_preview = 1u, _next_capture = 1u;
        bool _stopped = false;

        bool Current(const Preview &preview) const
        {
            auto &resources = AssetSystem::Get();
            const auto asset = resources.Database().Find(preview._asset_guid);
            const auto handle = resources.GetHandle<WidgetAsset>(preview._asset_guid);
            return asset && handle.Resolve().get() == preview._source.get() &&
                resources.Authoring().EditState(preview._asset_guid)._revision == preview._asset_revision &&
                handle.GetRevision() == preview._snapshot_revision;
        }
        Value PreviewValue(const Preview &preview, u32 max_elements) const
        {
            ObjectValue result = preview._profile;
            result["preview_id"] = Value(std::to_string(preview._id));
            result["asset_guid"] = Value(preview._asset_guid.ToString());
            result["asset_revision"] = Value(std::to_string(preview._asset_revision));
            result["snapshot_revision"] = Value(std::to_string(preview._snapshot_revision));
            result["source_current"] = Value(Current(preview));
            result["layout"] = AutomationUIService::LayoutValue(UI::InspectWidgetLayout(*preview._widget,
                {static_cast<f32>(preview._target->Width()), static_cast<f32>(preview._target->Height())}, max_elements));
            return Value(std::move(result));
        }
        Value CaptureValue(const Capture &capture) const
        {
            ArrayValue files;
            for (const auto &file : capture._files)
            {
                files.emplace_back(Value(PathUtils::ToUtf8(file)));
            }
            return Value(ObjectValue{{"capture_id", Value(std::to_string(capture._id))}, {"preview_id", Value(std::to_string(capture._preview_id))},
                {"state", Value(capture._state)}, {"error", Value(capture._error)}, {"asset_guid", Value(capture._asset_guid.ToString())},
                {"asset_revision", Value(std::to_string(capture._asset_revision))}, {"source", Value("preview")},
                {"capture_frame_index", capture._layout.IsObject() ? Value(std::to_string(capture._content_frame)) : Value(nullptr)},
                {"engine_readback_frame", capture._image_session != 0u ? Value(std::to_string(capture._readback_frame)) : Value(nullptr)},
                {"layout", capture._layout}, {"files", Value(std::move(files))},
                {"image_session_id", Value(std::to_string(capture._image_session))},
                {"image_manifest", capture._directory.empty() ? Value(nullptr) : Value(PathUtils::ToUtf8(capture._directory / "capture.json"))}});
        }
        void Cancel(Capture &capture, const String &reason)
        {
            if (capture._state == "completed" || capture._state == "cancelled" || capture._state == "failed")
            {
                return;
            }
            capture._state = "cancelled";
            capture._error = reason;
            if (capture._image_session != 0u)
            {
                Render::ImageCaptureService::Cancel(capture._image_session);
            }
            else
            {
                capture._target.reset();
            }
        }
        AutomationResult Handle(StringView method, const ObjectValue &arguments)
        {
            if (_stopped || !Application::IsMainThread())
            {
                return AutomationResult::Fail("not_ready", "Preview owner is unavailable");
            }
            if (method == "ui.preview")
            {
                if (!PreviewFields(arguments, {"asset_guid", "asset_path", "profile"}) || !arguments.contains("profile") ||
                    !arguments.at("profile").IsObject() || arguments.contains("asset_guid") == arguments.contains("asset_path"))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected one Widget asset identity and profile object");
                }
                if (_previews.size() >= 2u)
                {
                    return AutomationResult::Fail("capacity", "At most two isolated UI previews may be active");
                }
                if (Render::g_pGfxContext == nullptr || UI::UIManager::Get() == nullptr || AssetSystem::Get().IsCpuOnly())
                {
                    return AutomationResult::Fail("not_ready", "Graphics-capable UI owner is required for rendered preview");
                }
                std::optional<AssetRecord> asset;
                if (arguments.contains("asset_guid") && arguments.at("asset_guid").IsString() && Guid(arguments.at("asset_guid").AsString()).IsValid())
                {
                    asset = AssetSystem::Get().Database().Find(Guid(arguments.at("asset_guid").AsString()));
                }
                else if (arguments.contains("asset_path") && arguments.at("asset_path").IsString())
                {
                    asset = AssetSystem::Get().Database().Find(arguments.at("asset_path").AsString());
                }
                if (!asset || asset->_type != WidgetAsset::StaticType())
                {
                    return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "Widget asset is unavailable");
                }
                const auto source_ref = AssetSystem::Get().Load<WidgetAsset>(asset->_guid);
                Ref<WidgetAsset> source = source_ref.ResolveMutableSnapshot();
                if (source == nullptr)
                {
                    return AutomationResult::Fail("not_ready", "Widget source has not loaded");
                }
                Preview preview;
                auto prepared = AutomationUIService::PreparePreview(*source, arguments.at("profile").AsObject(), preview._widget, false);
                if (!prepared._success)
                {
                    return prepared;
                }
                preview._id = _next_preview++;
                preview._source = std::move(source);
                preview._asset_guid = asset->_guid;
                preview._asset_pin = AssetSystem::Get().PinAsset(asset->_guid);
                preview._asset_revision = AssetSystem::Get().Authoring().EditState(asset->_guid)._revision;
                preview._snapshot_revision = AssetSystem::Get().GetHandle<Object>(asset->_guid).GetRevision();
                preview._profile = prepared._data.AsObject();
                const auto width = static_cast<u16>(preview._profile.at("width").AsUInt());
                const auto height = static_cast<u16>(preview._profile.at("height").AsUInt());
                preview._target = Render::RenderTexture::Create(width, height, "AutomationUIPreview");
                if (preview._target == nullptr)
                {
                    return AutomationResult::Fail("not_ready", "Preview output allocation failed");
                }
                preview._widget->BindOutput(preview._target.get());
                UI::UIManager::Get()->RegisterWidget(preview._widget);
                const u64 id = preview._id;
                _previews.emplace(id, std::move(preview));
                return AutomationResult::Ok(PreviewValue(_previews.at(id), 128u));
            }
            if (method == "ui.preview_close" || method == "ui.preview_inspect" || method == "ui.preview_capture")
            {
                const bool valid_fields = method == "ui.preview_close" ? PreviewFields(arguments, {"preview_id"}) :
                    method == "ui.preview_inspect" ? PreviewFields(arguments, {"preview_id", "max_elements"}) :
                    PreviewFields(arguments, {"preview_id", "max_elements", "expected_asset_revision", "expected_layout_revision"});
                if (!valid_fields)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown preview request field");
                }
                u64 id = 0u, maximum = 128u;
                if (!PreviewId(arguments, "preview_id", id) || (arguments.contains("max_elements") && !PreviewId(arguments, "max_elements", maximum)) ||
                    maximum == 0u || maximum > 1024u)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected unsigned preview identity and max_elements in 1..1024");
                }
                if (!_previews.contains(id))
                {
                    return AutomationResult::Fail("preview_not_found", "Preview identity is no longer active");
                }
                Preview &preview = _previews.at(id);
                if (method == "ui.preview_close")
                {
                    _app.WaitForPendingRenderFrame();
                    for (auto &[capture_id, capture] : _captures)
                    {
                        if (capture._preview_id == id)
                        {
                            Cancel(capture, "preview_closed");
                        }
                    }
                    UI::UIManager::Get()->UnRegisterWidget(preview._widget.get());
                    _previews.erase(id);
                    return AutomationResult::Ok(Value(ObjectValue{{"closed", Value(true)}}));
                }
                if (method == "ui.preview_inspect")
                {
                    return AutomationResult::Ok(PreviewValue(preview, static_cast<u32>(maximum)));
                }
                u64 asset_revision = 0u, layout_revision = 0u;
                if (!PreviewId(arguments, "expected_asset_revision", asset_revision) || asset_revision != preview._asset_revision || !Current(preview))
                {
                    return AutomationResult::Fail("asset_revision_conflict", "Preview source no longer matches the expected asset snapshot");
                }
                const auto stamp = preview._widget->CompletedLayout();
                if (!PreviewId(arguments, "expected_layout_revision", layout_revision) || !stamp._ready || layout_revision != stamp._revision)
                {
                    return AutomationResult::Fail(stamp._ready ? "layout_revision_conflict" : "not_ready", "Inspect a completed current preview layout first");
                }
                for (const auto &[capture_id, capture] : _captures)
                {
                    if (capture._state == "waiting_for_layout" || capture._state == "capturing")
                    {
                        return AutomationResult::Fail(AutomationErrors::kCaptureBusy, "A UI preview capture is already active");
                    }
                }
                if (_captures.size() >= 8u)
                {
                    auto old = std::find_if(_captures.begin(), _captures.end(), [](const auto &entry) { return entry.second._target == nullptr; });
                    if (old == _captures.end())
                    {
                        return AutomationResult::Fail("capacity", "Retired readbacks are still pinned");
                    }
                    if (old->second._image_session != 0u)
                    {
                        Render::ImageCaptureService::ReleaseSession(old->second._image_session);
                    }
                    _captures.erase(old);
                }
                Capture capture;
                capture._id = _next_capture++;
                capture._preview_id = id;
                capture._asset_guid = preview._asset_guid;
                capture._asset_revision = preview._asset_revision;
                capture._expected_layout = layout_revision;
                capture._request_frame = Application::Get().GetFrameCount();
                capture._max_elements = static_cast<u32>(maximum);
                capture._target = preview._target;
                const auto result = CaptureValue(capture);
                _captures.emplace(capture._id, std::move(capture));
                return AutomationResult::Ok(result);
            }
            if (!(method == "ui.preview_capture_read" ? PreviewFields(arguments, {"capture_id", "max_bytes"}) :
                PreviewFields(arguments, {"capture_id"})))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown UI capture field");
            }
            u64 id = 0u;
            if (!PreviewId(arguments, "capture_id", id) || !_captures.contains(id))
            {
                return AutomationResult::Fail(AutomationErrors::kCaptureNotFound, "UI preview capture was not found");
            }
            Capture &capture = _captures.at(id);
            if (method == "ui.preview_capture_cancel")
            {
                Cancel(capture, "caller_cancelled");
            }
            if (method != "ui.preview_capture_read")
            {
                return AutomationResult::Ok(CaptureValue(capture));
            }
            if (capture._state != "completed" || capture._files.size() != 1u)
            {
                return AutomationResult::Fail("not_ready", "Preview PNG is not completed");
            }
            u64 maximum = 2u * 1024u * 1024u;
            if ((arguments.contains("max_bytes") && !PreviewId(arguments, "max_bytes", maximum)) || maximum == 0u || maximum > 16u * 1024u * 1024u)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "max_bytes must be1..16777216");
            }
            std::error_code filesystem_error;
            const auto file = fs::weakly_canonical(capture._files[0], filesystem_error);
            if (filesystem_error)
            {
                return AutomationResult::Fail(AutomationErrors::kCommandFailed, "Completed preview PNG is unavailable");
            }
            const auto directory = fs::weakly_canonical(capture._directory, filesystem_error);
            if (filesystem_error || file.parent_path() != directory)
            {
                return AutomationResult::Fail(AutomationErrors::kCommandFailed, "Completed preview PNG is outside its owned directory");
            }
            const auto file_size = fs::file_size(file, filesystem_error);
            if (filesystem_error)
            {
                return AutomationResult::Fail(AutomationErrors::kCommandFailed, "Cannot query completed preview PNG");
            }
            if (file_size > maximum)
            {
                return AutomationResult::Fail(AutomationErrors::kArtifactTooLarge, "Capture file exceeds read bound");
            }
            // AutomationPipeServer.cpp::kMaxMessageSize is private to the transport. Keep this domain read within its existing 16 MiB payload limit.
            constexpr u64 kMaxResponseBytes = 16u * 1024u * 1024u;
            const u64 encoded_bytes = ((file_size + 2u) / 3u) * 4u;
            auto result = CaptureValue(capture).AsObject();
            result.emplace("image_available", Value(true));
            result.emplace("mime_type", Value("image/png"));
            result.emplace("image_base64", Value(""));
            // Base64's alphabet requires no JSON escaping. Maximal request_id budgets the full Automation wrapper before reading or encoding PNG bytes.
            const u64 metadata_bytes = AutomationJson::WriteResult(std::numeric_limits<u64>::max(), AutomationResult::Ok(Value(result))).size();
            if (metadata_bytes > kMaxResponseBytes || encoded_bytes > kMaxResponseBytes - metadata_bytes)
            {
                AutomationError error = AutomationError::Make(AutomationErrors::kArtifactTooLarge, "Encoded capture and metadata exceed the response budget");
                error._details = {{"file_bytes", Value(file_size)}, {"encoded_bytes", Value(encoded_bytes)},
                    {"metadata_bytes", Value(metadata_bytes)}, {"response_limit_bytes", Value(kMaxResponseBytes)}};
                return AutomationResult::Fail(std::move(error));
            }
            std::ifstream input(file, std::ios::binary);
            const auto size = static_cast<size_t>(file_size);
            Vector<u8> bytes(size);
            input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));
            if (!input.good())
            {
                return AutomationResult::Fail(AutomationErrors::kCommandFailed, "Cannot read completed preview PNG");
            }
            result["image_base64"] = Value(PreviewBase64(bytes));
            auto completed = AutomationResult::Ok(Value(std::move(result)));
            if (AutomationJson::WriteResult(std::numeric_limits<u64>::max(), completed).size() > kMaxResponseBytes)
            {
                return AutomationResult::Fail(AutomationErrors::kArtifactTooLarge, "Encoded capture exceeds the complete response budget");
            }
            return completed;
        }
    };

    AutomationUIPreviewService::AutomationUIPreviewService(EditorApp &app) : _state(std::make_unique<State>(app)) {}
    AutomationUIPreviewService::~AutomationUIPreviewService() { Shutdown(); }

    void AutomationUIPreviewService::Register(EditorAutomationRegistry &registry)
    {
        const Weak<State::Lifetime> lifetime = _state->_lifetime;
        for (const char *method : {"ui.preview", "ui.preview_close", "ui.preview_inspect", "ui.preview_capture", "ui.preview_capture_status",
                                   "ui.preview_capture_read", "ui.preview_capture_cancel"})
        {
            AutomationMethodDesc descriptor;
            descriptor._name = method;
            descriptor._description = "App-owned isolated native Widget preview and existing ImageCapture transport; no Scene/frame advancement.";
            descriptor._permission = descriptor._name == "ui.preview_capture" ? EAutomationPermission::kExternalEffect : EAutomationPermission::kReadOnly;
            if (descriptor._name == "ui.preview")
            {
                descriptor._input_schema.AddParam("asset_guid", "Existing WidgetAsset GUID; exactly one GUID or path.", EAutomationValueType::kGuid);
                descriptor._input_schema.AddParam("asset_path", "Existing WidgetAsset logical URI; exclusive with asset_guid.", EAutomationValueType::kString);
                auto &profile = descriptor._input_schema.AddParam("profile", "Isolated profile; at most 8388608 pixels.", EAutomationValueType::kObject, true);
                profile.AddField("width", "Output pixel width.", EAutomationValueType::kInteger, true).SetRange(1.0, 4096.0);
                profile.AddField("height", "Output pixel height.", EAutomationValueType::kInteger, true).SetRange(1.0, 4096.0);
                profile.AddField("scale_mode", "Native Game UI scaler.", EAutomationValueType::kEnum)._enum_values =
                    {"expand", "scale_with_screen_size", "letterbox", "constant_pixel_size"};
                profile.AddField("reference_resolution", "Two finite positive design units [width,height].", EAutomationValueType::kVector);
                profile.AddField("match", "Width/height scale match.", EAutomationValueType::kFloat).SetRange(0.0, 1.0);
                profile.AddField("dpi", "Host DPI metadata; Game UI uses viewport raster scale.", EAutomationValueType::kFloat).SetRange(0.5, 4.0);
                auto &mocks = profile.AddField("mock_values", "At most 128 distinct authored element overrides; clone only.",
                    EAutomationValueType::kObject, false, true);
                mocks.AddField("element_guid", "Existing authored element identity.", EAutomationValueType::kGuid, true);
                mocks.AddField("text", "Text/Button label, at most 4096 UTF-8 bytes.", EAutomationValueType::kString);
                mocks.AddField("value", "Normalized ProgressBar value.", EAutomationValueType::kFloat).SetRange(0.0, 1.0);
                mocks.AddField("visible", "Native element visibility.", EAutomationValueType::kBool);
            }
            else if (descriptor._name == "ui.preview_close" || descriptor._name == "ui.preview_inspect" || descriptor._name == "ui.preview_capture")
            {
                descriptor._input_schema.AddParam("preview_id", "Owned preview id: unsigned integer or decimal string.", EAutomationValueType::kAny, true);
                if (descriptor._name != "ui.preview_close")
                {
                    descriptor._input_schema.AddParam("max_elements", "Element bound, default 128; integer or decimal string in 1..1024.",
                        EAutomationValueType::kAny);
                }
                if (descriptor._name == "ui.preview_capture")
                {
                    descriptor._input_schema.AddParam("expected_asset_revision", "Inspected source revision: unsigned integer or decimal string.",
                        EAutomationValueType::kAny, true);
                    descriptor._input_schema.AddParam("expected_layout_revision", "Completed preview layout revision: unsigned integer or decimal string.",
                        EAutomationValueType::kAny, true);
                }
            }
            else
            {
                descriptor._input_schema.AddParam("capture_id", "Owned capture id: unsigned integer or decimal string.", EAutomationValueType::kAny, true);
                if (descriptor._name == "ui.preview_capture_read")
                {
                    descriptor._input_schema.AddParam("max_bytes", "PNG read bound, default 2097152; integer or decimal string in 1..16777216.",
                        EAutomationValueType::kAny);
                }
            }
            const String name = method;
            registry.Register(method, std::move(descriptor), [lifetime, name](EditorAutomationContext &, const ObjectValue &arguments)
            {
                const auto token = lifetime.lock();
                return token != nullptr && token->_owner != nullptr ? token->_owner->Handle(name, arguments) :
                    AutomationResult::Fail("not_ready", "UI preview owner has shut down");
            });
        }
    }

    void AutomationUIPreviewService::Tick()
    {
        if (_state->_stopped || !Application::IsMainThread())
        {
            return;
        }
        for (auto &[id, capture] : _state->_captures)
        {
            if ((capture._state == "capturing" || capture._state == "waiting_for_layout") &&
                Application::Get().GetFrameCount() > capture._request_frame + 600u)
            {
                _state->Cancel(capture, "not_ready_timeout");
            }
            if (capture._image_session != 0u)
            {
                const auto status = Render::ImageCaptureService::GetStatus(capture._image_session);
                if (status._state == Render::EImageCaptureState::kCompleted && capture._state == "capturing")
                {
                    const auto manifest_path = capture._directory / "capture.json";
                    std::ifstream manifest_file(manifest_path, std::ios::binary);
                    String manifest_text((std::istreambuf_iterator<char>(manifest_file)), std::istreambuf_iterator<char>());
                    Value manifest;
                    if (!AutomationJson::Read(manifest_text, manifest) || !manifest.IsObject() ||
                        !manifest.AsObject().contains("frames") || !manifest.AsObject().at("frames").IsArray() ||
                        manifest.AsObject().at("frames").AsArray().size() != 1u)
                    {
                        continue; // The encoder may still be committing the manifest after status completion.
                    }
                    const auto &manifest_fields = manifest.AsObject();
                    const Value &frame_value = manifest_fields.at("frames").AsArray()[0];
                    u64 engine_frame = 0u, width = 0u, height = 0u;
                    if (!frame_value.IsObject() || !PreviewId(frame_value.AsObject(), "engine_frame", engine_frame) ||
                        !PreviewId(manifest_fields, "width", width) || !PreviewId(manifest_fields, "height", height))
                    {
                        capture._state = "failed";
                        capture._error = "capture_manifest_invalid";
                    }
                    else if (engine_frame != capture._readback_frame || width != capture._target->Width() || height != capture._target->Height())
                    {
                        capture._state = "failed";
                        capture._error = "capture_frame_or_surface_mismatch";
                    }
                    std::error_code filesystem_error;
                    for (const auto &file : fs::directory_iterator(capture._directory, filesystem_error))
                    {
                        if (file.path().extension() == ".png")
                        {
                            capture._files.push_back(file.path());
                        }
                    }
                    capture._state = capture._state == "failed" || filesystem_error || capture._files.size() != 1u ? "failed" : "completed";
                    if (capture._state == "failed" && capture._error.empty())
                    {
                        capture._error = "Expected one completed PNG";
                    }
                }
                else if (status._state == Render::EImageCaptureState::kCancelled && capture._state == "capturing")
                {
                    capture._state = "cancelled";
                    capture._error = "image_capture_cancelled";
                }
                else if (status._state == Render::EImageCaptureState::kFailed && capture._state == "capturing")
                {
                    capture._state = "failed";
                    capture._error = status._error;
                }
                if (capture._state != "capturing" && status._in_flight_count == 0u)
                {
                    capture._target.reset();
                }
                continue;
            }
            if (capture._state != "waiting_for_layout")
            {
                continue;
            }
            auto found = _state->_previews.find(capture._preview_id);
            if (found == _state->_previews.end() || !_state->Current(found->second))
            {
                _state->Cancel(capture, "preview_source_changed");
                continue;
            }
            State::Preview &preview = found->second;
            const auto stamp = preview._widget->CompletedLayout();
            if (!stamp._ready || !stamp._has_frame_index || !preview._widget->HasCurrentFrameLayout())
            {
                continue; // Only a natural current-frame layout can authorize this render/readback.
            }
            if (stamp._revision != capture._expected_layout)
            {
                _state->Cancel(capture, "layout_revision_conflict");
                continue;
            }
            _state->_app.WaitForPendingRenderFrame();
            const auto layout = UI::InspectWidgetLayout(*preview._widget,
                {static_cast<f32>(preview._target->Width()), static_cast<f32>(preview._target->Height())}, capture._max_elements);
            if (!layout._layout._ready || layout._truncated)
            {
                _state->Cancel(capture, layout._truncated ? "truncated" : "not_ready");
                continue;
            }
            fs::path root(ProjectManager::Get().CurrentProject().SavedDirectory());
            root /= "Automation/UIPreview";
            root /= _state->_directory_token;
            root /= std::to_string(capture._id);
            std::error_code filesystem_error;
            if (fs::exists(root, filesystem_error) || filesystem_error)
            {
                _state->Cancel(capture, "capture_directory_exists_or_unavailable");
                continue;
            }
            fs::create_directories(root, filesystem_error);
            if (filesystem_error)
            {
                _state->Cancel(capture, "capture_directory_unavailable");
                continue;
            }
            Render::ImageCaptureSequenceDesc desc;
            desc._frame_count = 1u;
            desc._output_format = Render::EImageCaptureOutputFormat::kPng;
            desc._output_directory = root.wstring();
            desc._file_prefix = "ui_preview";
            desc._tone_map_hdr = false;
            desc._write_manifest = true;
            Render::ImageCaptureTextureDesc source;
            source._debug_name = "AutomationUIPreview";
            source._has_explicit_restore_state = true;
            source._restore_state = Render::EResourceState::kAllShaderResource;
            auto commands = Render::CommandBufferPool::Get("AutomationUIPreviewCapture");
            if (commands->SubmissionFrameId() == Render::kInvalidRenderingFrameId)
            {
                Render::CommandBufferPool::Release(commands);
                _state->Cancel(capture, "render_frame_not_admitted");
                continue;
            }
            commands->SetRenderTarget(preview._target.get());
            commands->ClearRenderTarget(Color(0.0f, 0.0f, 0.0f, 0.0f));
            UI::UIRenderer::Get()->RecordWidgets(commands.get(), {preview._widget.get()});
            capture._readback_frame = commands->SubmissionFrameId();
            capture._image_session = Render::ImageCaptureService::CaptureOnce(*commands, preview._target.get(), source, desc, capture._readback_frame);
            if (capture._image_session != 0u)
            {
                Render::GraphicsContext::Get().ExecuteCommandBufferSync(commands);
            }
            Render::CommandBufferPool::Release(commands);
            if (capture._image_session == 0u)
            {
                _state->Cancel(capture, "image_capture_rejected");
                continue;
            }
            capture._content_frame = Application::Get().GetFrameCount();
            capture._layout = AutomationUIService::LayoutValue(layout);
            capture._directory = root / ("session_" + std::to_string(capture._image_session));
            capture._state = "capturing";
        }
    }

    void AutomationUIPreviewService::Shutdown()
    {
        if (_state == nullptr || _state->_stopped)
        {
            return;
        }
        _state->_stopped = true;
        _state->_lifetime->_owner = nullptr;
        _state->_lifetime.reset();
        _state->_app.WaitForPendingRenderFrame();
        bool has_readback = false;
        for (auto &[id, capture] : _state->_captures)
        {
            _state->Cancel(capture, "owner_shutdown");
            has_readback = has_readback || capture._image_session != 0u;
        }
        if (has_readback && Render::g_pGfxContext != nullptr)
        {
            Render::g_pGfxContext->WaitForGpu();
        }
        for (auto &[id, preview] : _state->_previews)
        {
            if (UI::UIManager::Get() != nullptr)
            {
                UI::UIManager::Get()->UnRegisterWidget(preview._widget.get());
            }
        }
        _state->_previews.clear();
        for (const auto &[id, capture] : _state->_captures)
        {
            if (capture._image_session != 0u)
            {
                Render::ImageCaptureService::ReleaseSession(capture._image_session);
            }
        }
        _state->_captures.clear();
    }
}
