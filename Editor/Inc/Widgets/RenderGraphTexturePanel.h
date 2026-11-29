#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Map.h"
#include "Render/RenderGraph/RenderGraphSnapshot.h"
#include "Render/FrameDebugger/CapturedTextureImage.h"
#include "Render/RenderGraph/DebugTexturePreviewTypes.h"
#include "Common/CameraControllers.h"
#include <functional>

namespace Ailu::UI
{
    class Border;
    class Image;
    class InputBlock;
    class Dropdown;
    class Button;
    class Text;
    class UITableElement;
    class ScrollView;
    class VerticalBox;
    class UIRenderer;
}
namespace Ailu::Render { class RenderTexture; class Texture2D; }
namespace Ailu::Render::FrameDebugger { class FrameCapture; }
namespace Ailu::Editor
{
    class TexturePreviewWidget;
    struct TexturePreviewPixelEvent;
    class GraphicsAnalyzerPreviewState;
    class GraphicsAnalyzerSummaryText;
    class RenderGraphTexturePanel final
    {
    public:
        using SelectionCallback = std::function<void(u32, u32, bool, Render::RDG::RGHandle)>;
        explicit RenderGraphTexturePanel(Ref<GraphicsAnalyzerPreviewState> state, bool standalone = true);
        ~RenderGraphTexturePanel();
        Ref<UI::Border> Root() const { return _root; }
        void Update(f32 dt);
        void SetActive(bool active);
        void SetFocused(bool focused);
        void SetSnapshot(Ref<const Render::RDG::RenderGraphDebugSnapshot> snapshot, bool captured);
        void SetCapturedImages(Ref<const Render::FrameDebugger::FrameCapture> capture);
        void SetPixelCaptureRequestCallback(std::function<void(u32, u32)> callback);
        bool InspectCapturedPixel(const Render::FrameDebugger::CapturedTextureIdentity &identity, u32 x, u32 y);
        void SelectAccess(u32 pass_record_index, u32 access_index, bool is_output);
        void SelectResource(Render::RDG::RGHandle handle);
        void SetSelectionCallback(SelectionCallback callback) { _selection_callback = std::move(callback); }
        void SetSubresourceCallback(std::function<void(u32, u32)> callback) { _subresource_callback = std::move(callback); }
        void SelectSubresource(u32 mip_level, u32 array_slice);
        bool AutomationSelectResource(StringView resource_name);
        void AutomationSetThumbnailMode(bool all_realtime, bool capture_all = false);
        void AutomationCancelThumbnailRequests();
        void AutomationSetFrozen(bool frozen);
        bool IsFrozen() const { return _is_frozen && OwnsPreview(); }
        const String &AutomationSelectedResource() const { return _selected_resource_name; }
    private:
        class ResourceTableDataSource;
        void BuildUI();
        void UpdateSubresourceControls();
        void ApplyPreviewRequest();
        void UpdateThumbnailRequests(bool capture_all = false);
        void UpdateThumbnailImages();
        void UpdateCapturedPreview();
        void RefreshLogicalLifetime();
        void OnPixelPick(const TexturePreviewPixelEvent &sample);
        void ResetPixelPick();
        void DrawPixelPickOutline(UI::UIRenderer &renderer) const;
        bool IsVolumeTexture() const;
        bool IsVolumeProjection() const;
        void UpdateVolumeControls();
        void SetVolumeIndex(u32 axis, const String &text);
        void InvalidateVolumePlane();

        Scope<ResourceTableDataSource> _data_source;
        class PassAccessTableDataSource;
        Scope<PassAccessTableDataSource> _access_data_source;
        UI::UITableElement *_resource_table = nullptr;
        UI::UITableElement *_access_table = nullptr;
        TexturePreviewWidget *_preview_widget = nullptr;
        UI::Button *_fit_button = nullptr;
        UI::Button *_one_to_one_button = nullptr;
        UI::Button *_freeze_button = nullptr;
        UI::Button *_thumbnail_button = nullptr;
        UI::Button *_all_realtime_button = nullptr;
        UI::Button *_capture_all_button = nullptr;
        UI::Button *_pin_button = nullptr;
        UI::InputBlock *_search_input = nullptr;
        UI::Dropdown *_source_dropdown = nullptr;
        UI::Dropdown *_mip_dropdown = nullptr;
        UI::Dropdown *_slice_dropdown = nullptr;
        UI::Dropdown *_display_mode_dropdown = nullptr;
        UI::Dropdown *_exposure_dropdown = nullptr;
        UI::Dropdown *_color_space_dropdown = nullptr;
        GraphicsAnalyzerSummaryText *_status_text = nullptr;
        UI::Text *_logical_lifetime_text = nullptr;
        GraphicsAnalyzerSummaryText *_pixel_pick_text = nullptr;
        String _pixel_pick_last_details;
        UI::ScrollView *_volume_controls = nullptr;
        UI::Dropdown *_volume_mode_dropdown = nullptr;
        UI::Dropdown *_volume_density_dropdown = nullptr;
        UI::InputBlock *_volume_index_inputs[3] = {};
        UI::Button *_volume_reset_button = nullptr;
        UI::Text *_volume_status_text = nullptr;
        Render::DebugTextureVolumeView _volume_view;
        Render::DebugTextureVolumeView _pixel_capture_volume_view;
        Vector<Render::EDebugTextureVolumeMode> _volume_modes;
        OrbitCameraController _volume_orbit;
        std::array<u32, 3> _volume_extent{1u, 1u, 1u};
        bool _volume_initialized = false;
        bool _volume_projection_active = false;
        bool _volume_orbit_dragging = false;
        Ref<const Render::FrameDebugger::CapturedTexturePixels> _volume_source_pixels;
        Render::FrameDebugger::CapturedTextureIdentity _volume_source_identity;
        Ref<const Render::FrameDebugger::CapturedTexturePixels> _volume_plane_pixels;
        UI::ScrollView *_thumbnail_scroll = nullptr;
        UI::VerticalBox *_thumbnail_content = nullptr;
        u64 _observed_execution_id = 0u;
        u64 _selected_view_id = 0u;
        String _selected_resource_name;
        String _pinned_resource_name;
        bool _has_selected_access = false;
        u32 _selected_pass_record_index = ~0u;
        String _selected_pass_name;
        u32 _selected_pass_ordinal = 0u;
        u32 _selected_access_index = 0u;
        u32 _selected_mip_level = 0u;
        u32 _selected_array_slice = 0u;
        u32 _selected_display_mode = 0u;
        u32 _selected_exposure_index = 2u;
        u32 _selected_color_space_mode = 0u;
        Vector<u32> _display_mode_values;
        bool _selected_access_is_output = false;
        bool _is_frozen = false;
        bool _thumbnails_active = false;
        bool _all_thumbnails_realtime = false;
        bool _capture_all_pending = false;
        Vector<u64> _source_view_ids;
        Vector<String> _source_labels;
        HashMap<String, UI::Image *> _thumbnail_images;
        HashMap<String, UI::Text *> _thumbnail_labels;
        Vector<Ref<Render::RenderTexture>> _thumbnail_texture_refs;
        u64 _thumbnail_execution_id = 0u;
        Ref<Render::RenderTexture> _preview_texture;
        Ref<const Render::FrameDebugger::FrameCapture> _captured_frame;
        Ref<Render::Texture2D> _captured_preview_texture;
        HashMap<const Render::FrameDebugger::CapturedTexturePixels *, Ref<Render::Texture2D>> _captured_texture_cache;
        HashMap<const Render::FrameDebugger::CapturedTexturePixels *, String> _captured_upload_failures;
        u64 _captured_gpu_payload_bytes = 0u;
        u32 _captured_cache_display_mode = ~0u;
        Render::FrameDebugger::CapturedTextureResult _pixel_pick_source;
        bool _pixel_pick_locked = false;
        u32 _pixel_pick_x = ~0u;
        u32 _pixel_pick_y = ~0u;

        Ref<UI::Border> _root;
        Ref<u8> _lifetime = MakeRef<u8>(0u);
        Ref<GraphicsAnalyzerPreviewState> _preview_state;
        Ref<const Render::RDG::RenderGraphDebugSnapshot> _external_snapshot;
        SelectionCallback _selection_callback;
        std::function<void(u32, u32)> _pixel_capture_request_callback;
        std::function<void(u32, u32)> _subresource_callback;
        Render::RDG::RGHandle _selected_resource_handle{};
        Render::RDG::RGHandle _pinned_resource_handle{};
        bool _has_selected_resource = false;
        bool _has_pinned_resource = false;
        bool _standalone = true;
        bool _active = false;
        bool _focused = false;
        bool _captured = false;
        bool _setting_selection = false;
        bool _had_ownership = false;
        u64 _owner_revision = 0u;
        bool ClaimPreview();
        bool OwnsPreview() const;
        void RefreshOwnership();
        void ReleasePreview();
        void ResetOwnedRequests();
        void CancelOwnedThumbnails();
        void ClearLocalPreview();
        void UpdateControlState();
        void AcceptSnapshot(const Render::RDG::RenderGraphDebugSnapshot &snapshot);
        void NotifySelection();
        const Render::RDG::RenderGraphTextureSnapshot *SelectedTexture() const;
    };
}
