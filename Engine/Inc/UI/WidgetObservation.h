#pragma once

#include "UI/GameUI.h"
#include "UI/Widget.h"

namespace Ailu::UI
{
    struct UIObservationDiagnostic
    {
        String _code, _severity, _message, _path, _suggestion;
        Guid _element = Guid::EmptyGuid();
        Vector4f _actual = Vector4f::kZero, _expected = Vector4f::kZero;
        bool _has_rects = false;
    };

    // Owner-thread value copies only. No UI/Scene/asset pointers escape to asynchronous readers.
    struct UIElementObservation
    {
        Guid _guid = Guid::EmptyGuid(), _parent = Guid::EmptyGuid(), _probe_hit = Guid::EmptyGuid();
        u32 _child_index = 0u;
        String _name, _type, _path, _role, _text;
        Vector4f _local_rect = Vector4f::kZero, _logical_bounds = Vector4f::kZero;
        Vector4f _pixel_rect = Vector4f::kZero, _window_rect = Vector4f::kZero, _pixel_clip = Vector4f::kZero;
        Array<Vector2f, 4u> _logical_quad = {};
        Matrix4x4f _world_transform = Matrix4x4f::Identity();
        Vector2f _probe_window_point = Vector2f::kZero, _text_size = Vector2f::kZero;
        f32 _value = 0.0f, _value_min = 0.0f, _value_max = 1.0f;
        String _value_units;
        bool _has_value = false, _has_text = false, _has_text_metrics = false, _text_truncated = false;
        bool _has_checked = false, _checked = false;
        bool _visible = false, _enabled = false, _focusable = false, _focused = false, _hit_test_visible = false;
        bool _geometry_available = false, _clip_known = false, _intentional_clip = false;
        // A point probe proves reachability only at this point. It is not a complete occlusion proof.
        bool _probe_known = false, _probe_reachable = false;
    };

    struct WidgetLayoutObservation
    {
        WidgetLayoutStamp _layout;
        Vector2f _layout_size = Vector2f::kZero, _pixel_size = Vector2f::kZero;
        Vector2f _scale = Vector2f::kOne, _offset = Vector2f::kZero;
        Vector4f _host_rect = Vector4f::kZero;
        f32 _content_scale = 1.0f;
        bool _available = false, _truncated = false, _has_window_mapping = false, _input_enabled = false;
        String _reason;
        Vector<UIElementObservation> _elements;
        Vector<UIObservationDiagnostic> _diagnostics;
    };

    struct GameUIWidgetObservation
    {
        GameUIHandle _handle;
        Guid _asset_guid = Guid::EmptyGuid();
        String _name;
        u64 _origin_asset_revision = 0u, _origin_snapshot_revision = 0u;
        bool _has_origin_revision = false, _visible = false, _blocking = false;
        EGameUIOwnership _ownership = EGameUIOwnership::kScene;
        EGameUILayer _layer = EGameUILayer::kHud;
        Vector2f _design_size = Vector2f::kZero;
        GameUIScalerConfig _scaler;
        WidgetLayoutObservation _tree;
    };

    struct GameUIObservationRequest
    {
        // Borrowed only for this synchronous owner-thread call. A run adapter must supply its actual active runtime Scene.
        const SceneManagement::Scene *_scene = nullptr;
        Vector<GameUIHandle> _widget_handles;
        bool _has_widget_whitelist = false;
        bool _persistent_only = false; // Explicit outside-run owner selection; never used by the run adapter.
        u32 _max_widgets = 64u, _max_elements = 128u;
    };

    struct GameUIObservation
    {
        bool _available = false, _truncated = false;
        String _reason;
        Vector<GameUIWidgetObservation> _widgets;
        Vector<UIObservationDiagnostic> _diagnostics;
    };

    struct GameUIPointerProbe
    {
        bool _known = false, _blocked = false, _interactive = false;
        GameUIElementHandle _hit;
        Vector2f _window_point = Vector2f::kZero;
    };

    struct GameUIObservationEvent
    {
        GameUIElementHandle _source;
        Guid _scene_guid = Guid::EmptyGuid();
        // Internal identity check for the synchronous subscriber, never serialized as a public Scene selector.
        u64 _scene_instance_id = 0u;
        u64 _receipt_id = 0u, _layout_revision = 0u, _frame_index = 0u;
        String _type, _route;
        bool _layout_ready = false;
    };

    struct GameUIInteractionRequest
    {
        GameUIElementHandle _target;
        u64 _expected_layout_revision = 0u;
        String _action; // pointer_click, focus, navigate, submit, cancel
        EUINavigation _direction = EUINavigation::kNone;
    };

    struct GameUIInteractionReceipt
    {
        bool _applied = false, _consumed = false, _blocking = false, _clicked = false;
        String _reason, _route;
        GameUIElementHandle _target, _hit, _focus;
        Vector2f _window_point = Vector2f::kZero;
        u64 _receipt_id = 0u, _layout_revision = 0u, _frame_index = 0u;
    };

    AILU_API WidgetLayoutObservation InspectWidgetLayout(Widget &widget, Vector2f pixel_size, u32 max_elements = 128u,
        bool has_owner_window_mapping = false);
    AILU_API Vector<UIObservationDiagnostic> InspectWidgetAssetDiagnostics(const WidgetAsset &asset);
}
