#include <algorithm>
#include "Widgets/FrameDebuggerPanel.h"
#include "UI/Style/UITheme.h"
#include "Framework/Common/Log.h"
#include "Render/CoreType.h"
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/TreeView.h"
#include "UI/UIFramework.h"
#include "UI/UISlot.h"
#include <format>
#include <unordered_map>

using namespace Ailu::Render::FrameDebugger;
using namespace Ailu::Render;
using namespace Ailu::UI;

namespace Ailu::Editor
{
    namespace
    {
        const UITheme *CurrentTheme()
        {
            const auto *manager = UIManager::Get();
            return manager != nullptr ? manager->GetTheme() : nullptr;
        }

        UIColorTokens PanelColors()
        {
            const auto *theme = CurrentTheme();
            return theme != nullptr ? theme->_colors : UIColorTokens{};
        }

        void StyleToggleButton(Button &button, bool active)
        {
            auto &style = button.GetStyleOverride();
            style.ClearAllOverrides();
            if (active)
            {
                const auto *theme = CurrentTheme();
                const auto *named_style = theme != nullptr ? theme->FindButtonStyle("Editor.ToolbarButton") : nullptr;
                UIControlVisual visual = named_style != nullptr ? named_style->_normal : UIControlVisual{};
                const auto colors = PanelColors();
                visual._background._type = EUIBrushType::kColor;
                visual._background._tint = colors._surface_pressed;
                visual._content_color = colors._text_primary;
                visual._border_color = colors._accent;
                visual._border_width = Vector4f(0.0f, 0.0f, 0.0f, 2.0f);
                style.SetNormal(visual);
                style.SetPressed(visual);
                visual._background._tint = colors._surface_hovered;
                style.SetHovered(visual);
            }
            button.InvalidateStyle();
        }

        struct FilterDesc
        {
            const char *_name;
            u32 _bit;
        };
        const FilterDesc kFilterDescs[] = {
                {"Draw", (u32) EFrameEventFilter::kDraw},
                {"Disp", (u32) EFrameEventFilter::kDispatch},
                {"Barr", (u32) EFrameEventFilter::kBarrier},
                {"Skip", (u32) EFrameEventFilter::kSkipped},
                {"PsoDirty", (u32) EFrameEventFilter::kPsoDirty},
                {"PsoMiss", (u32) EFrameEventFilter::kPsoCacheMiss},
                {"MatMiss", (u32) EFrameEventFilter::kMaterialCacheMiss},
                {"Bind", (u32) EFrameEventFilter::kRootSlotBind},
                {"Inher", (u32) EFrameEventFilter::kInheritedBinding},
                {"Warn", (u32) EFrameEventFilter::kWarnings},
        };
        constexpr u32 kFilterCount = sizeof(kFilterDescs) / sizeof(kFilterDescs[0]);

        String ResourceTypeDisplayName(u32 type)
        {
            switch (static_cast<Ailu::Render::EBindResDescType>(type))
            {
                case Ailu::Render::EBindResDescType::kConstBuffer:
                    return "ConstantBuffer";
                case Ailu::Render::EBindResDescType::kConstBufferRaw:
                    return "RawConstantBuffer";
                case Ailu::Render::EBindResDescType::kTexture2D:
                    return "Texture2D";
                case Ailu::Render::EBindResDescType::kTexture2DArray:
                    return "Texture2DArray";
                case Ailu::Render::EBindResDescType::kCubeMap:
                    return "CubeMap";
                case Ailu::Render::EBindResDescType::kUAVTexture2D:
                    return "RWTexture2D";
                case Ailu::Render::EBindResDescType::kTexture3D:
                    return "Texture3D";
                case Ailu::Render::EBindResDescType::kRWTexture3D:
                    return "RWTexture3D";
                case Ailu::Render::EBindResDescType::kBuffer:
                    return "Buffer";
                case Ailu::Render::EBindResDescType::kRWBuffer:
                    return "RWBuffer";
                case Ailu::Render::EBindResDescType::kSampler:
                    return "Sampler";
                case Ailu::Render::EBindResDescType::kAccelerationStructure:
                    return "AccelerationStructure";
                default:
                    return "Unknown";
            }
        }

        String ResourceStateDisplayName(u32 state)
        {
            if (state == 0u) return "Common";
            String result;
            const auto append = [&result](bool active, const char *name)
            {
                if (!active) return;
                if (!result.empty()) result += " | ";
                result += name;
            };
            append((state & 0x1u) != 0u, "VertexAndConstBuffer");
            append((state & 0x2u) != 0u, "IndexBuffer");
            append((state & 0x4u) != 0u, "RenderTarget");
            append((state & 0x8u) != 0u, "UnorderedAccess");
            append((state & 0x10u) != 0u, "DepthWrite");
            append((state & 0x20u) != 0u, "DepthRead");
            append((state & 0x40u) != 0u, "NonPS");
            append((state & 0x80u) != 0u, "PS");
            append((state & 0x100u) != 0u, "StreamOut");
            append((state & 0x200u) != 0u, "IndirectArgument");
            append((state & 0x400u) != 0u, "CopyDest");
            append((state & 0x800u) != 0u, "CopySource");
            append((state & 0x1000u) != 0u, "ResolveDest");
            append((state & 0x2000u) != 0u, "ResolveSource");
            append((state & 0x400000u) != 0u, "RayTracingAS");
            append((state & 0x1000000u) != 0u, "ShadingRateSource");
            return result.empty() ? std::format("0x{:X}", state) : result;
        }
    }// namespace

    class FrameDebuggerPanel::EventTreeDataSource final : public UI::ITreeViewDataSource
    {
    public:
        void SetCapture(Ref<const FrameCapture> capture)
        {
            _capture = std::move(capture);
            _roots.clear();
            _parents.clear();
            _index_from_id.clear();
            if (_capture)
            {
                const u32 n = (u32) _capture->Events().size();
                _parents.assign(n, ~0u);
                for (u32 i = 0u; i < n; ++i) _index_from_id.emplace(_capture->Events()[i]._event_id, i);
                for (u32 i = 0u; i < n; ++i)
                {
                    const auto &event = _capture->Events()[i];
                    const auto parent = _index_from_id.find(event._parent_event_id);
                    if (event._parent_event_id != kInvalidFrameEventId && parent != _index_from_id.end() && parent->second != i) _parents[i] = parent->second;
                    else
                        _roots.push_back(i);
                }
                if (_roots.empty() && n != 0u)
                {
                    LOG_WARNING("FrameDebugger: capture contains {} events but no tree roots; displaying a flat event list.", n);
                    _roots.reserve(n);
                    for (u32 i = 0u; i < n; ++i)
                    {
                        _parents[i] = ~0u;
                        _roots.push_back(i);
                    }
                }
                LOG_INFO("FrameDebugger: built event tree with {} events and {} roots.", n, _roots.size());
            }
            RecomputeVisibility();
        }

        void SetGraphFilter(u64 view_id, u64 execution_id)
        {
            _view_id = view_id;
            _execution_id = execution_id;
            RecomputeVisibility();
        }

        u32 IndexFromEvent(u32 event_id) const
        {
            const auto found = _index_from_id.find(event_id);
            return found != _index_from_id.end() ? found->second : ~0u;
        }

        bool MatchesGraph(u32 index) const
        {
            if (_view_id == 0u && _execution_id == 0u) return true;
            for (u32 depth = 0u; _capture && index < _parents.size() && depth < _parents.size(); ++depth)
            {
                const auto &event = _capture->Events()[index];
                if (event._type == EFrameEventType::kRenderGraphPass && event._payload_index < _capture->RGPasses().size())
                {
                    const auto &pass = _capture->RGPasses()[event._payload_index];
                    return (_view_id == 0u || pass._view_id == _view_id) && (_execution_id == 0u || pass._graph_execution_id == _execution_id);
                }
                index = _parents[index];
            }
            return false;
        }

        bool IsVisible(u32 index) const { return index < _visible.size() && _visible[index] != 0u; }

        void SetFilter(u32 filter)
        {
            _filter = filter;
            RecomputeVisibility();
        }

        Vector<UI::TreeItemId> GetRootItems() const override
        {
            Vector<UI::TreeItemId> items;
            items.reserve(_roots.size());
            for (u32 idx: _roots)
                if (IsVisible(idx)) items.push_back(static_cast<UI::TreeItemId>(idx + 1u));
            return items;
        }

        Vector<UI::TreeItemId> GetChildren(UI::TreeItemId parent) const override
        {
            Vector<UI::TreeItemId> items;
            if (!_capture) return items;
            u32 parent_idx = static_cast<u32>(static_cast<u64>(parent)) - 1u;
            for (u32 i = 0u; i < _parents.size(); ++i)
                if (_parents[i] == parent_idx && IsVisible(i)) items.push_back(static_cast<UI::TreeItemId>(i + 1u));
            return items;
        }

        UI::TreeItemId GetParent(UI::TreeItemId item) const override
        {
            if (!_capture) return 0u;
            u32 idx = static_cast<u32>(static_cast<u64>(item)) - 1u;
            if (idx >= _capture->Events().size()) return 0u;
            if (!IsVisible(idx)) return 0u;
            return _parents[idx] == ~0u ? static_cast<UI::TreeItemId>(0u) : static_cast<UI::TreeItemId>(_parents[idx] + 1u);
        }

        UI::TreeItemPresentation GetPresentation(UI::TreeItemId item) const override
        {
            UI::TreeItemPresentation pres;
            if (!_capture) return pres;
            u32 idx = static_cast<u32>(static_cast<u64>(item)) - 1u;
            if (idx >= _capture->Events().size()) return pres;

            const auto &event = _capture->Events()[idx];
            String name = String(_capture->Strings().Get(event._name));
            if (name.empty())
            {
                switch (event._type)
                {
                    case EFrameEventType::kFrame:
                        name = "Frame";
                        break;
                    case EFrameEventType::kRenderGraphPass:
                        name = "RG Pass";
                        break;
                    case EFrameEventType::kCommandGroup:
                        name = "CmdGroup";
                        break;
                    case EFrameEventType::kDraw:
                        name = "Draw";
                        break;
                    case EFrameEventType::kDispatch:
                        name = "Dispatch";
                        break;
                    case EFrameEventType::kResourceBarrier:
                        name = "Barrier";
                        break;
                    default:
                        name = "Event";
                        break;
                }
            }

            pres._label = std::format("[{}] {}", event._submission_index, name);

            pres._text_color = PanelColors()._text_primary;
            if (event._execution_result == EFrameEventExecutionResult::kRecordedOnly) pres._label += " [recorded only]";
            else if (event._execution_result != EFrameEventExecutionResult::kExecuted)
                pres._label += " [skipped]";
            if (event._type == EFrameEventType::kRenderGraphPass && event._payload_index < _capture->RGPasses().size() &&
                _capture->RGPasses()[event._payload_index]._is_debugger_internal)
                pres._label += " [debugger internal]";

            return pres;
        }

        bool IsValid(UI::TreeItemId item) const override
        {
            if (!_capture) return false;
            u32 idx = static_cast<u32>(static_cast<u64>(item)) - 1u;
            return idx < _capture->Events().size();
        }

    private:
        void RecomputeVisibility()
        {
            _visible.assign(_capture ? _capture->Events().size() : 0u, 0u);
            if (!_capture) return;
            for (u32 i = 0u; i < _capture->Events().size(); ++i) _visible[i] = MatchesGraph(i) && (_filter == 0u || SelfMatches(i)) ? 1u : 0u;
            for (u32 i = 0u; i < _visible.size(); ++i)
            {
                if (_visible[i] == 0u) continue;
                u32 parent = _parents[i];
                for (u32 depth = 0u; parent < _parents.size() && depth < _parents.size(); ++depth)
                {
                    _visible[parent] = 1u;
                    parent = _parents[parent];
                }
            }
        }

        bool SelfMatches(u32 idx) const
        {
            const auto &event = _capture->Events()[idx];
            const u32 f = _filter;
            if ((f & (u32) EFrameEventFilter::kDraw) != 0u && event._type == EFrameEventType::kDraw) return true;
            if ((f & (u32) EFrameEventFilter::kDispatch) != 0u && event._type == EFrameEventType::kDispatch) return true;
            if ((f & (u32) EFrameEventFilter::kBarrier) != 0u && event._type == EFrameEventType::kResourceBarrier) return true;
            if ((f & (u32) EFrameEventFilter::kSkipped) != 0u && event._execution_result != EFrameEventExecutionResult::kExecuted) return true;
            u32 range_begin = 0u;
            u16 binding_count = 0u;
            if (event._type == EFrameEventType::kDraw && event._payload_index < _capture->Draws().size())
            {
                const auto &draw = _capture->Draws()[event._payload_index];
                if ((f & (u32) EFrameEventFilter::kPsoDirty) != 0u && draw._pso_dirty_reasons != 0u) return true;
                if ((f & (u32) EFrameEventFilter::kPsoCacheMiss) != 0u && draw._pso_lookup_result == (u8) EPsoLookupResult::kCacheMiss) return true;
                if ((f & (u32) EFrameEventFilter::kMaterialCacheMiss) != 0u && draw._material_binding_result != (u8) EMaterialBindingResolveResult::kCacheHit)
                    return true;
                range_begin = draw._binding_range_begin;
                binding_count = draw._binding_count;
            }
            else if (event._type == EFrameEventType::kDispatch && event._payload_index < _capture->Dispatches().size())
            {
                const auto &dispatch = _capture->Dispatches()[event._payload_index];
                range_begin = dispatch._binding_range_begin;
                binding_count = dispatch._binding_count;
            }
            else
                return false;
            if ((f & (u32) EFrameEventFilter::kRootSlotBind) != 0u || (f & (u32) EFrameEventFilter::kInheritedBinding) != 0u ||
                (f & (u32) EFrameEventFilter::kWarnings) != 0u)
            {
                for (u16 b = 0u; b < binding_count && range_begin + b < _capture->Bindings().size(); ++b)
                {
                    const auto &binding = _capture->Bindings()[range_begin + b];
                    if ((f & (u32) EFrameEventFilter::kRootSlotBind) != 0u && binding._cache_result == (u8) EBindingCacheResult::kBound) return true;
                    if ((f & (u32) EFrameEventFilter::kInheritedBinding) != 0u && binding._cache_result == (u8) EBindingCacheResult::kInherited) return true;
                    if ((f & (u32) EFrameEventFilter::kWarnings) != 0u && binding._invalid_reasons != 0u) return true;
                }
            }
            return false;
        }

        Ref<const FrameCapture> _capture;
        Vector<u32> _roots;
        Vector<u32> _parents;
        Vector<u8> _visible;
        std::unordered_map<u32, u32> _index_from_id;
        u32 _filter = 0u;
        u64 _view_id = 0u;
        u64 _execution_id = 0u;
    };

    class FrameDebuggerPanel::BindingCacheTableDataSource final : public UI::TableDataSource
    {
    public:
        void SetCapture(Ref<const FrameCapture> capture) { _capture = std::move(capture); }
        void SetBindings(u32 range_begin, u16 count)
        {
            _binding_indices.clear();
            if (!_capture) return;
            const auto &bindings = _capture->Bindings();
            for (u16 i = 0u; i < count && range_begin + i < bindings.size(); ++i) _binding_indices.push_back(range_begin + i);
        }

        i32 GetRowCount() const override { return static_cast<i32>(_binding_indices.size()); }

        String GetCellText(i32 row, i32 column) const override
        {
            if (row < 0 || row >= static_cast<i32>(_binding_indices.size())) return {};
            return GetCellTextByBindingIndex(_binding_indices[static_cast<u32>(row)], column);
        }

        void Sort(i32 column, bool ascending) override
        {
            std::sort(_binding_indices.begin(), _binding_indices.end(),
                      [this, column, ascending](u32 lhs, u32 rhs)
                      {
                          const String lhs_text = GetCellTextByBindingIndex(lhs, column);
                          const String rhs_text = GetCellTextByBindingIndex(rhs, column);
                          return ascending ? lhs_text < rhs_text : lhs_text > rhs_text;
                      });
        }

    private:
        String GetCellTextByBindingIndex(u32 idx, i32 column) const
        {
            if (!_capture) return {};
            const auto &bindings = _capture->Bindings();
            if (idx >= bindings.size()) return {};
            const auto &binding = bindings[idx];
            switch (column)
            {
                case 0:
                    return std::to_string(binding._slot);
                case 1:
                    return ShaderResourceTypeName(binding._shader_resource_type);
                case 2:
                {
                    const String name(_capture->Strings().Get(binding._slot_name));
                    return name.empty() ? String("<unnamed>") : name;
                }
                case 3:
                    return ShaderResourceTypeName(binding._key._resource_type);
                case 4:
                    return ObjectName(binding._key._resource_id);
                case 5:
                {
                    const char *source_name = binding._source == (u8) EBindingSource::kGlobal      ? "Global"
                                              : binding._source == (u8) EBindingSource::kMaterial  ? "Material"
                                              : binding._source == (u8) EBindingSource::kCommand   ? "Command"
                                              : binding._source == (u8) EBindingSource::kInherited ? "Inherited"
                                              : binding._source == (u8) EBindingSource::kShader    ? "Shader"
                                                                                                   : "Unknown";
                    return source_name;
                }
                default:
                    return {};
            }
        }

        static String ShaderResourceTypeName(u32 type) { return ResourceTypeDisplayName(type); }

        String ObjectName(CaptureObjectId id) const
        {
            const auto *info = _capture->Objects().Get(id);
            if (info == nullptr) return String("<none>");
            const String name(_capture->Strings().Get(info->_name));
            return name.empty() ? std::format("0x{:X}", info->_runtime_instance_id) : name;
        }

    private:
        Ref<const FrameCapture> _capture;
        Vector<u32> _binding_indices;
    };

    class FrameDebuggerPanel::BindingInvalidationTableDataSource final : public UI::TableDataSource
    {
    public:
        void SetCapture(Ref<const FrameCapture> capture) { _capture = std::move(capture); }

        void SetBindings(u32 range_begin, u16 count)
        {
            _rows.clear();
            if (!_capture) return;
            const auto &bindings = _capture->Bindings();
            for (u16 i = 0u; i < count && range_begin + i < bindings.size(); ++i)
            {
                const auto &binding = bindings[range_begin + i];
                if (binding._invalid_reasons != 0u) _rows.push_back({binding._slot, ReasonText(binding._invalid_reasons)});
            }
        }

        i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }

        String GetCellText(i32 row, i32 column) const override
        {
            if (row < 0 || row >= static_cast<i32>(_rows.size())) return {};
            const auto &entry = _rows[static_cast<u32>(row)];
            return column == 0 ? std::to_string(entry._slot) : entry._reason;
        }

        void Sort(i32 column, bool ascending) override
        {
            std::sort(_rows.begin(), _rows.end(),
                      [column, ascending](const InvalidationRow &lhs, const InvalidationRow &rhs)
                      {
                          if (column == 0) return ascending ? lhs._slot < rhs._slot : lhs._slot > rhs._slot;
                          return ascending ? lhs._reason < rhs._reason : lhs._reason > rhs._reason;
                      });
        }

    private:
        static String ReasonText(u32 reasons)
        {
            String result;
            const auto append = [&result](bool active, const char *text)
            {
                if (!active) return;
                if (!result.empty()) result += ", ";
                result += text;
            };
            append((reasons & (u32) EBindingInvalidReason::kSlotUninitialized) != 0u, "SlotUninitialized");
            append((reasons & (u32) EBindingInvalidReason::kPsoChanged) != 0u, "PSOChanged");
            append((reasons & (u32) EBindingInvalidReason::kCommandListReset) != 0u, "CommandListReset");
            append((reasons & (u32) EBindingInvalidReason::kResourceChanged) != 0u, "ResourceChanged");
            append((reasons & (u32) EBindingInvalidReason::kResourceTypeChanged) != 0u, "ResourceTypeChanged");
            append((reasons & (u32) EBindingInvalidReason::kGpuAddressChanged) != 0u, "GpuAddressChanged");
            append((reasons & (u32) EBindingInvalidReason::kNativeResourceChanged) != 0u, "NativeResourceChanged");
            append((reasons & (u32) EBindingInvalidReason::kViewIndexChanged) != 0u, "ViewIndexChanged");
            append((reasons & (u32) EBindingInvalidReason::kSubResourceChanged) != 0u, "SubResourceChanged");
            append((reasons & (u32) EBindingInvalidReason::kDescriptorHeapChanged) != 0u, "DescriptorHeapChanged");
            return result;
        }

        struct InvalidationRow
        {
            u16 _slot;
            String _reason;
        };

        Ref<const FrameCapture> _capture;
        Vector<InvalidationRow> _rows;
    };

    FrameDebuggerPanel::FrameDebuggerPanel(bool standalone) : _root(MakeRef<UI::Border>()), _standalone(standalone)
    {
        _data_source = MakeScope<EventTreeDataSource>();
        _binding_table_source = MakeScope<BindingCacheTableDataSource>();
        _invalidation_table_source = MakeScope<BindingInvalidationTableDataSource>();
        BuildUI();
        BindTreeEvents();
        ApplyTheme();
    }

    FrameDebuggerPanel::~FrameDebuggerPanel()
    {
        _lifetime.reset();
        _selection_callback = {};
        _capture_request_callback = {};
        CancelImageCapture();
        if (_event_tree) _event_tree->SetDataSource(nullptr);
        if (_binding_table) _binding_table->SetDataSource(nullptr);
        if (_invalidation_table) _invalidation_table->SetDataSource(nullptr);
        if (_root->GetParent() != nullptr) _root->GetParent()->RemoveChild(_root.get());
        _root->ClearChildren();
    }

    void FrameDebuggerPanel::BuildUI()
    {
        _root->Name("FrameAnalysis.EventPanel");
        _root->Thickness(0.0f);
        _root->SetPadding(Padding(4.0f));
        auto *vb = _root->AddChild<UI::VerticalBox>();
        vb->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);

        {
            auto *toolbar = vb->AddChild<UI::HorizontalBox>();
            toolbar->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size(Vector2f(0.0f, 30.0f));
            toolbar->SetVisibility(_standalone ? EVisibility::kVisible : EVisibility::kCollapsed);

            _capture_button = toolbar->AddChild<UI::Button>("Capture");
            _capture_button->Name("FrameAnalysis.Capture");
            _capture_button->SetStyleId("Primary");
            _capture_button->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size(Vector2f(78.0f, 26.0f));
            _capture_button->OnMouseClick() += [this, lifetime = Weak<u8>(_lifetime)](UI::UIEvent &)
            {
                if (!lifetime.expired()) OnCaptureClicked();
            };

            _status_text = toolbar->AddChild<UI::Text>("Idle");
            _status_text->Name("FrameAnalysis.Status");
            _status_text->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);

            _image_capture_status_text = vb->AddChild<UI::Text>("Image Capture: Idle");
            _image_capture_status_text->Name("FrameAnalysis.ImageCaptureStatus");
            _image_capture_status_text->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 24.0f});
        }

        {
            auto *filter_scroll = vb->AddChild<UI::ScrollView>();
            filter_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 32.0f});
            auto *filter_bar = filter_scroll->AddChild<UI::HorizontalBox>();
            filter_bar->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kAuto, ESizePolicy::kFill);
            for (const auto &desc: kFilterDescs)
            {
                auto *btn = filter_bar->AddChild<UI::Button>(desc._name);
                btn->Name(String("FrameAnalysis.Filter.") + desc._name);
                btn->SetStyleId("Editor.ToolbarButton");
                btn->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                        .Size(Vector2f(64.0f, 26.0f))
                        .Margin(Padding(0.0f, 0.0f, 4.0f, 0.0f));
                btn->OnMouseClick() += [this, lifetime = Weak<u8>(_lifetime), bit = desc._bit](UI::UIEvent &)
                {
                    if (!lifetime.expired()) SetEventFilter(_event_filter ^ bit);
                };
                _filter_buttons.push_back(btn);
            }
        }

        {
            _summary_text = vb->AddChild<UI::Text>("No capture");
            _summary_text->Name("FrameAnalysis.Summary");
            _summary_text->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size(Vector2f(0.0f, 20.0f));
        }

        {
            auto *main_split = vb->AddChild<UI::SplitView>();
            main_split->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            main_split->SetRatio(0.30f);

            auto *tree_panel = main_split->AddChild<UI::Border>();
            tree_panel->Name("FrameAnalysis.EventTreeSurface");
            tree_panel->Thickness(0.0f);
            tree_panel->SetPadding(Padding(4.0f));
            auto *tree_layout = tree_panel->AddChild<UI::VerticalBox>();
            tree_layout->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _tree_title = tree_layout->AddChild<UI::Text>("Event Tree | No capture");
            _tree_title->Name("FrameAnalysis.EventTreeTitle");
            _tree_title->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 24.0f});
            _event_tree = tree_layout->AddChild<UI::TreeView>();
            _event_tree->Name("FrameAnalysis.Events");
            _event_tree->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _event_tree->SetExpandOnRowClick(true);

            auto *right_panel = main_split->AddChild<UI::Border>();
            right_panel->Name("FrameAnalysis.InspectorSurface");
            right_panel->Thickness(0.0f);
            right_panel->SetPadding(Padding(0.0f, 2.0f, 0.0f, 0.0f));
            auto *right_layout = right_panel->AddChild<UI::VerticalBox>();
            right_layout->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _event_title = right_layout->AddChild<UI::Text>("Select an event");
            _event_title->Name("FrameAnalysis.SelectedEvent");
            _event_title->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f});
            auto *tab_clip = right_layout->AddChild<UI::ScrollView>();
            tab_clip->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 30.0f});
            auto *tabs = tab_clip->AddChild<UI::HorizontalBox>();
            const char *tab_names[] = {"Summary", "Pipeline State", "Geometry", "Resource Bindings", "Binding Cache", "Statistics"};
            const f32 tab_widths[] = {78.0f, 112.0f, 78.0f, 132.0f, 112.0f, 82.0f};
            for (u32 i = 0u; i < 6u; ++i)
            {
                auto *frame = tabs->AddChild<UI::Border>();
                frame->Name("FrameAnalysis.InspectorTabSurface");
                frame->Thickness(i == 0u ? 1.0f : 0.0f);
                frame->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                        .Size({tab_widths[i], 26.0f})
                        .Margin(Padding(0.0f, 0.0f, 3.0f, 0.0f));
                auto *tab = frame->AddChild<UI::Button>(tab_names[i]);
                tab->Name(String("FrameAnalysis.Tab.") + tab_names[i]);
                tab->SetStyleId("Editor.ToolbarButton");
                tab->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
                tab->OnMouseClick() += [this, lifetime = Weak<u8>(_lifetime), i](UI::UIEvent &)
                {
                    if (!lifetime.expired()) SetActiveTab(i);
                };
                _tab_buttons.push_back(tab);
                _tab_frames.push_back(frame);
            }
            _detail_scroll = right_layout->AddChild<UI::ScrollView>();
            _detail_scroll->Name("FrameAnalysis.EventDetails");
            _detail_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _detail_content = _detail_scroll->AddChild<UI::VerticalBox>();
            _binding_scroll = right_layout->AddChild<UI::ScrollView>();
            _binding_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 0.0f});
            _binding_content = _binding_scroll->AddChild<UI::VerticalBox>();

            _binding_table = _binding_content->AddChild<UI::UITableElement>();
            _binding_table->Name("FrameAnalysis.Bindings");
            _binding_table->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                    .Size({0.0f, 0.0f})
                    .Margin(Padding(5.0f, 10.0f, 5.0f, 10.0f));
            {
                UI::TableColumn column;
                column._name = "Slot";
                column._width = 50.0f;
                column._sortable = true;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _binding_table->AddColumn(column);
                column._name = "Shader Type";
                column._width = 120.0f;
                column._sortable = true;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _binding_table->AddColumn(column);
                column._name = "Shader Resource Name";
                column._width = 160.0f;
                column._sortable = true;
                column._stretch = true;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _binding_table->AddColumn(column);
                column._name = "Bound Type";
                column._width = 150.0f;
                column._sortable = true;
                column._stretch = false;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _binding_table->AddColumn(column);
                column._name = "Bound Resource Name";
                column._width = 240.0f;
                column._sortable = true;
                column._stretch = true;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _binding_table->AddColumn(column);
                column._name = "Source";
                column._width = 90.0f;
                column._sortable = true;
                column._stretch = false;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _binding_table->AddColumn(column);
            }
            _binding_table->SetMultiSelectEnabled(true);
            _binding_table->SetDataSource(_binding_table_source.get());

            _invalidation_table = _binding_content->AddChild<UI::UITableElement>();
            _invalidation_table->Name("FrameAnalysis.BindingInvalidation");
            _invalidation_table->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                    .Size({0.0f, 0.0f})
                    .Margin(Padding(5.0f, 10.0f, 5.0f, 10.0f));
            {
                UI::TableColumn column;
                column._name = "Slot";
                column._width = 60.0f;
                column._sortable = true;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _invalidation_table->AddColumn(column);
                column._name = "Invalidation Reason";
                column._width = 420.0f;
                column._sortable = true;
                column._alignment = UI::ETableColumnAlignment::kCenter;
                _invalidation_table->AddColumn(column);
            }
            _invalidation_table->SetMultiSelectEnabled(true);
            _invalidation_table->SetDataSource(_invalidation_table_source.get());

            _diagnostic_content = _binding_content->AddChild<UI::VerticalBox>();
            _diagnostic_content->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _binding_scroll->SetVisible(false);

            auto *no_sel = _detail_content->AddChild<UI::Text>("Select an event to view its summary");
            no_sel->GetStyleOverride().SetContentColor(PanelColors()._text_primary);
        }

        _root->InvalidateLayout();
    }

    void FrameDebuggerPanel::ApplyTheme()
    {
        _theme = CurrentTheme();
        _theme_revision = _theme != nullptr ? _theme->Revision() : 0u;
        SetActiveTab(_active_tab);
        const auto colors = PanelColors();
        std::function<void(UIElement *)> apply = [&](UIElement *element)
        {
            if (auto *border = dynamic_cast<Border *>(element); border != nullptr)
            {
                if (border == _root.get() || border->Name() == "FrameAnalysis.EventTreeSurface" || border->Name() == "FrameAnalysis.InspectorSurface" ||
                    border->Name() == "FrameAnalysis.InspectorTabSurface")
                {
                    UIBrush surface;
                    surface._type = EUIBrushType::kColor;
                    surface._tint = colors._surface;
                    border->GetStyleOverride().SetBackground(surface);
                    border->GetStyleOverride().SetBorderColor(colors._border);
                    border->InvalidateStyle();
                }
            }
            if (auto *text = dynamic_cast<Text *>(element); text != nullptr && dynamic_cast<Button *>(text->GetParent()) == nullptr)
            {
                text->GetStyleOverride().SetContentColor(text->Name() == "FrameAnalysis.DetailLabel" ? colors._text_disabled : colors._text_primary);
                const bool numeric =
                        text == _summary_text || text == _status_text || text == _image_capture_status_text || text->Name() == "FrameAnalysis.DetailValue";
                text->SetFontRole(numeric ? EUIFontRole::kMonospace : EUIFontRole::kBody);
                text->FontSize(numeric || text->Name() == "FrameAnalysis.DetailLabel" ? 11.5f : 12.0f);
                text->InvalidateStyle();
            }
            for (const auto &child: element->GetChildren()) apply(child.get());
        };
        apply(_root.get());
        for (u32 index = 0u; index < _filter_buttons.size() && index < kFilterCount; ++index)
            StyleToggleButton(*_filter_buttons[index], (_event_filter & kFilterDescs[index]._bit) != 0u);
        _event_tree->Refresh();
        _root->InvalidateLayout();
    }

    void FrameDebuggerPanel::BindTreeEvents()
    {
        _event_tree->_on_selection_changed += [this, lifetime = Weak<u8>(_lifetime)](UI::TreeItemId item)
        {
            if (lifetime.expired()) return;
            const u64 index = item != 0u ? item - 1u : ~0ull;
            const u32 event_id = _capture && index < _capture->Events().size() ? _capture->Events()[index]._event_id : kInvalidFrameEventId;
            SelectEvent(event_id);
            const auto callback = _selection_callback;
            if (callback) callback(event_id);
        };
    }

    void FrameDebuggerPanel::OnCaptureClicked()
    {
        if (!_standalone)
        {
            const auto callback = _capture_request_callback;
            if (callback) callback();
            return;
        }
        FrameCaptureOptions options;
        options._output_mode = EFrameCaptureOutputMode::kMetadataOnly;
        FrameCaptureService::RequestCapture(options);
        _status_text->SetText("Requested capture...");
    }

    void FrameDebuggerPanel::Update(f32 dt)
    {
        (void) dt;
        const auto *theme = CurrentTheme();
        if (theme != _theme || (theme != nullptr && theme->Revision() != _theme_revision)) ApplyTheme();
        if (_standalone)
        {
            const auto current_state = FrameCaptureService::State();
            if (current_state != _observed_state)
            {
                _observed_state = current_state;
                switch (current_state)
                {
                    case EFrameCaptureState::kIdle:
                        _status_text->SetText("Idle");
                        break;
                    case EFrameCaptureState::kArmed:
                        SetCapture(nullptr);
                        _status_text->SetText("Armed");
                        _summary_text->SetText("Waiting for next frame capture...");
                        break;
                    case EFrameCaptureState::kCapturing:
                        _status_text->SetText("Capturing...");
                        break;
                    case EFrameCaptureState::kFinalizing:
                        _status_text->SetText("Finalizing...");
                        break;
                    case EFrameCaptureState::kReady:
                        _status_text->SetText("Ready");
                        break;
                }
            }
            if (current_state == EFrameCaptureState::kReady) RefreshCapture();
        }
        if (_image_capture_session_id == 0u) return;
        const auto image_status = ImageCaptureService::GetStatus(_image_capture_session_id);
        const char *state_name = "Unknown";
        switch (image_status._state)
        {
            case EImageCaptureState::kPending:
                state_name = "Pending";
                break;
            case EImageCaptureState::kCapturing:
                state_name = "Capturing";
                break;
            case EImageCaptureState::kFinalizing:
                state_name = "Finalizing";
                break;
            case EImageCaptureState::kCompleted:
                state_name = "Completed";
                break;
            case EImageCaptureState::kCancelled:
                state_name = "Cancelled";
                break;
            case EImageCaptureState::kFailed:
                state_name = "Failed";
                break;
        }
        String image_text = std::format("Image Capture: {} {}/{}", state_name, image_status._completed_frame_count, image_status._requested_frame_count);
        if (!image_status._error.empty()) image_text += std::format(" | {}", image_status._error);
        _image_capture_status_text->SetText(image_text);
        if (image_status._state == EImageCaptureState::kCompleted || image_status._state == EImageCaptureState::kFailed ||
            image_status._state == EImageCaptureState::kCancelled)
        {
            RenderGraphImageCaptureBridge::RemoveSelector(_image_capture_session_id);
            _image_capture_session_id = 0u;
        }
    }

    void FrameDebuggerPanel::SetEventFilter(u32 filter)
    {
        _event_filter = filter;
        _data_source->SetFilter(filter);
        _event_tree->Refresh();
        _event_tree->ExpandAll();
        for (u32 index = 0u; index < _filter_buttons.size() && index < kFilterCount; ++index)
            StyleToggleButton(*_filter_buttons[index], (_event_filter & kFilterDescs[index]._bit) != 0u);
    }

    void FrameDebuggerPanel::RefreshCapture() { SetCapture(FrameCaptureService::LatestCapture()); }

    void FrameDebuggerPanel::SetCapture(Ref<const FrameCapture> capture)
    {
        if (_capture == capture) return;
        CancelImageCapture();
        _capture = std::move(capture);
        _selected_event_id = kInvalidFrameEventId;
        _data_source->SetCapture(_capture);
        _data_source->SetGraphFilter(_view_id, _execution_id);
        _data_source->SetFilter(_event_filter);
        _event_tree->ClearSelection(false);
        _event_tree->EnsureStyleResolved();
        _event_tree->SetDataSource(_data_source.get());
        _event_tree->ExpandAll();
        ClearBindingCacheDetails();
        if (_capture)
        {
            const auto &stats = _capture->Statistics();
            _tree_title->SetText(std::format("Frame {} | Event Tree", _capture->FrameIndex()));
            _summary_text->SetText(std::format("Capture #{} | Frame {} | Events {} | Draws {} | Dispatches {} | Barriers {} | {} KB{}", stats._capture_revision,
                                               _capture->FrameIndex(), stats._event_count, stats._draw_count, stats._dispatch_count, stats._barrier_count,
                                               stats._capture_cpu_memory / 1024u, stats._is_truncated ? " [TRUNCATED]" : ""));
        }
        else
        {
            _tree_title->SetText("Event Tree | No capture");
            _summary_text->SetText("No capture");
        }
        RefreshSelectedEventDetails(kInvalidFrameEventId);
    }

    void FrameDebuggerPanel::SetGraphFilter(u64 view_id, u64 execution_id)
    {
        if (_view_id == view_id && _execution_id == execution_id) return;
        CancelImageCapture();
        _view_id = view_id;
        _execution_id = execution_id;
        _data_source->SetGraphFilter(view_id, execution_id);
        _event_tree->Refresh();
        _event_tree->ExpandAll();
        SelectEvent(kInvalidFrameEventId);
    }

    void FrameDebuggerPanel::SelectEvent(u32 event_id)
    {
        const u32 index = _data_source->IndexFromEvent(event_id);
        if (!_capture || index >= _capture->Events().size() || !_data_source->MatchesGraph(index))
        {
            _selected_event_id = kInvalidFrameEventId;
            _event_tree->ClearSelection(false);
            RefreshSelectedEventDetails(kInvalidFrameEventId);
            return;
        }
        if (!_data_source->IsVisible(index)) SetEventFilter(0u);
        _selected_event_id = event_id;
        const auto item = static_cast<TreeItemId>(index + 1u);
        _event_tree->SetSelectedItem(item, false);
        _event_tree->ExpandParents(item);
        _event_tree->ScrollItemIntoView(item);
        RefreshSelectedEventDetails(event_id);
    }

    void FrameDebuggerPanel::RefreshEventTree() { _event_tree->Refresh(); }

    void FrameDebuggerPanel::SetActiveTab(u32 tab_index)
    {
        _active_tab = tab_index;
        const char *tab_names[] = {"Summary", "Pipeline State", "Geometry", "Resource Bindings", "Binding Cache", "Statistics"};
        for (u32 index = 0u; index < _tab_buttons.size(); ++index)
        {
            _tab_buttons[index]->SetText(tab_names[index], false);
            _tab_frames[index]->Thickness(0.0f);
            StyleToggleButton(*_tab_buttons[index], index == _active_tab);
        }

        const bool show_binding_page = _active_tab == 3u || _active_tab == 4u;
        _detail_scroll->SetVisible(!show_binding_page);
        _binding_scroll->SetVisible(show_binding_page);
        if (show_binding_page)
        {
            _detail_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 0.0f});
            _binding_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        }
        else
        {
            _detail_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _binding_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 0.0f});
        }
        RefreshSelectedEventDetails(_selected_event_id);
    }

    void FrameDebuggerPanel::RefreshSelectedEventDetails(u32 event_id)
    {
        _detail_scroll->ResetScrollOffset();
        _detail_content->ClearChildren();
        _binding_scroll->ResetScrollOffset();
        _diagnostic_content->ClearChildren();

        auto add_line = [this](const String &label, const String &value)
        {
            auto *row = _detail_content->AddChild<UI::HorizontalBox>();
            row->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                    .Size(Vector2f(0.0f, 20.0f))
                    .Margin(Padding(10.0f, 0.0f, 6.0f, 0.0f));
            auto *lbl = row->AddChild<UI::Text>(label);
            lbl->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kAuto).Size(Vector2f(120.0f, 0.0f));
            lbl->Name("FrameAnalysis.DetailLabel");
            lbl->FontSize(11.5f);
            lbl->GetStyleOverride().SetContentColor(PanelColors()._text_disabled);
            auto *val = row->AddChild<UI::Text>(value);
            val->Name("FrameAnalysis.DetailValue");
            val->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            val->FontSize(11.5f);
            val->SetFontRole(EUIFontRole::kMonospace);
            val->SetSelectable(true);
            val->GetStyleOverride().SetContentColor(PanelColors()._text_primary);
        };

        if (_capture && _active_tab == 5u)
        {
            ClearBindingCacheDetails();
            _event_title->SetText("Frame statistics | all graphs");
            const auto &stats = _capture->Statistics();
            add_line("Capture", std::to_string(stats._capture_revision));
            add_line("Frame", std::to_string(_capture->FrameIndex()));
            add_line("Graphs", std::to_string(_capture->Graphs().size()));
            add_line("Events", std::to_string(stats._event_count));
            add_line("Draws", std::to_string(stats._draw_count));
            add_line("Dispatches", std::to_string(stats._dispatch_count));
            add_line("Barriers", std::to_string(stats._barrier_count));
            add_line("PSO dirty", std::to_string(stats._pso_dirty_event_count));
            add_line("PSO misses", std::to_string(stats._pso_miss_event_count));
            add_line("Material misses", std::to_string(stats._material_cache_miss_event_count));
            add_line("Inherited bindings", std::to_string(stats._inherited_binding_count));
            add_line("Warnings", std::to_string(stats._warning_count));
            add_line("CPU metadata", std::format("{} KB", stats._capture_cpu_memory / 1024u));
            add_line("GPU capture", std::format("{} KB", stats._capture_gpu_memory / 1024u));
            add_line("Truncated", stats._is_truncated ? "Yes" : "No");
            return;
        }

        _event_title->SetText("Select an event");
        if (!_capture || event_id == kInvalidFrameEventId)
        {
            ClearBindingCacheDetails();
            auto *hint =
                    _detail_content->AddChild<UI::Text>(_capture ? "Select an event to inspect its captured state." : "Capture a frame to inspect events.");
            hint->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            hint->GetStyleOverride().SetContentColor(PanelColors()._text_primary);
            return;
        }
        const auto &events = _capture->Events();
        u32 evt_idx = ~0u;
        for (u32 i = 0u; i < events.size(); ++i)
        {
            if (events[i]._event_id == event_id)
            {
                evt_idx = i;
                break;
            }
        }
        if (evt_idx == ~0u) return;

        const auto &event = events[evt_idx];
        _event_title->SetText(std::format("Event #{} | {}", event._event_id, _capture->Strings().Get(event._name)));
        if (event._type != EFrameEventType::kDraw && event._type != EFrameEventType::kDispatch) ClearBindingCacheDetails();

        auto object_name = [this](CaptureObjectId id)
        {
            const auto *info = _capture->Objects().Get(id);
            if (info == nullptr) return String("<none>");
            String name(_capture->Strings().Get(info->_name));
            return name.empty() ? std::format("0x{:X}", info->_runtime_instance_id) : name;
        };

        auto add_flags = [&add_line](const String &label, u32 flags, std::initializer_list<std::pair<u32, const char *>> names)
        {
            String value;
            for (const auto &[bit, name]: names)
            {
                if ((flags & bit) == 0u) continue;
                if (!value.empty()) value += " | ";
                value += name;
            }
            add_line(label, value.empty() ? "None" : value);
        };

        const char *type_names[] = {"Frame",   "RGPass", "CmdGrp",  "Profiler", "SetRT", "Clear",    "Draw",    "Dispatch", "Rays",
                                    "BuildAS", "Upload", "Barrier", "UAVBarr",  "Copy",  "Readback", "Present", "Int"};

        add_line("Type", static_cast<u32>(event._type) < sizeof(type_names) / sizeof(type_names[0]) ? type_names[(u8) event._type] : "Unknown");
        add_line("EventID", std::to_string(event._event_id));
        add_line("Submission", std::to_string(event._submission_index));
        add_line("CmdIndex", std::to_string(event._command_index));
        String evt_name = String(_capture->Strings().Get(event._name));
        if (!evt_name.empty()) add_line("Name", evt_name);

        add_line("Execution", std::to_string(static_cast<u32>(event._execution_result)));
        if (_active_tab == 1u)
        {
            if (event._type == EFrameEventType::kDraw && event._payload_index < _capture->Draws().size())
            {
                const auto &draw = _capture->Draws()[event._payload_index];
                add_line("Material", object_name(draw._material_id));
                add_line("Shader", object_name(draw._shader_id));
                add_line("PSO", object_name(draw._pso_id));
                add_line("Shader pass", std::to_string(draw._pass_index));
                add_line("Variant", std::format("0x{:X}", draw._variant_hash));
                add_line("PSO dirty", std::format("0x{:X}", draw._pso_dirty_reasons));
                add_line("PSO lookup", std::to_string(draw._pso_lookup_result));
                add_line("Native PSO bind", std::to_string(draw._pso_bind_reason));
                add_line("Material result", std::to_string(draw._material_binding_result));
                add_line("Material reasons", std::format("0x{:X}", draw._material_binding_invalid_reasons));
                add_line("Full native state", "Not available in this metadata capture");
            }
            else if (event._type == EFrameEventType::kDispatch && event._payload_index < _capture->Dispatches().size())
            {
                const auto &dispatch = _capture->Dispatches()[event._payload_index];
                add_line("Compute shader", object_name(dispatch._compute_shader_id));
                add_line("Kernel", String(_capture->Strings().Get(dispatch._kernel_name)));
                add_line("Groups", std::format("{} x {} x {}", dispatch._group_num_x, dispatch._group_num_y, dispatch._group_num_z));
            }
            else
                add_line("Pipeline state", "Not recorded for this event type");
            return;
        }
        if (_active_tab == 2u)
        {
            if (event._type == EFrameEventType::kDraw && event._payload_index < _capture->Draws().size())
            {
                const auto &draw = _capture->Draws()[event._payload_index];
                add_line("Vertex buffer", object_name(draw._vertex_buffer_id));
                add_line("Index buffer", object_name(draw._index_buffer_id));
                add_line("Argument buffer", object_name(draw._argument_buffer_id));
                add_line("Vertices", std::to_string(draw._vertex_count));
                add_line("Indices", std::to_string(draw._index_count));
                add_line("Index start", std::to_string(draw._index_start));
                add_line("Instances", std::to_string(draw._instance_count));
                add_line("Start instance", std::to_string(draw._start_instance));
                add_line("Submesh", std::to_string(draw._sub_mesh));
                add_line("Indexed", draw._is_indexed ? "Yes" : "No");
                add_line("Indirect", draw._is_indirect ? "Yes" : "No");
                add_line("Procedural", draw._is_procedural ? "Yes" : "No");
                add_line("Argument offset", std::to_string(draw._argument_offset));
            }
            else
                add_line("Geometry", "Not recorded for this event type");
            return;
        }

        if (event._type == EFrameEventType::kDraw)
        {
            u32 payload_idx = event._payload_index;
            if (payload_idx < _capture->Draws().size())
            {
                const auto &draw = _capture->Draws()[payload_idx];
                RefreshBindingCacheDetails(draw._binding_range_begin, draw._binding_count);
                const auto format_flags = [](u32 flags, std::initializer_list<std::pair<u32, const char *>> names)
                {
                    String result;
                    for (const auto &[bit, name]: names)
                    {
                        if ((flags & bit) == 0u) continue;
                        if (!result.empty()) result += " | ";
                        result += name;
                    }
                    return result.empty() ? String("None") : result;
                };
                AddDiagnosticText(draw._pso_dirty_reasons == 0u ? "PSO Dirty: none"
                                                                : std::format("PSO Dirty: {} (0x{:X})",
                                                                              format_flags(draw._pso_dirty_reasons,
                                                                                           {{(u32) EPsoDirtyReason::kShaderChanged, "Shader"},
                                                                                            {(u32) EPsoDirtyReason::kShaderPassChanged, "Pass"},
                                                                                            {(u32) EPsoDirtyReason::kShaderVariantChanged, "Variant"},
                                                                                            {(u32) EPsoDirtyReason::kVertexLayoutChanged, "Vertex layout"},
                                                                                            {(u32) EPsoDirtyReason::kBlendStateChanged, "Blend"},
                                                                                            {(u32) EPsoDirtyReason::kRasterizerStateChanged, "Rasterizer"},
                                                                                            {(u32) EPsoDirtyReason::kDepthStencilStateChanged, "Depth/stencil"},
                                                                                            {(u32) EPsoDirtyReason::kRenderTargetStateChanged, "Render target"},
                                                                                            {(u32) EPsoDirtyReason::kTopologyChanged, "Topology"}}),
                                                                              draw._pso_dirty_reasons),
                                  PanelColors()._text_primary);
                AddDiagnosticText(draw._material_binding_invalid_reasons == 0u
                                          ? "Material Cache: hit"
                                          : std::format("Material Cache miss: {} (0x{:X})",
                                                        format_flags(draw._material_binding_invalid_reasons,
                                                                     {{(u32) EMaterialBindingInvalidReason::kMaterialResourceChanged, "Material resources"},
                                                                      {(u32) EMaterialBindingInvalidReason::kBindingLayoutChanged, "Binding layout"},
                                                                      {(u32) EMaterialBindingInvalidReason::kShaderVariantChanged, "Shader variant"},
                                                                      {(u32) EMaterialBindingInvalidReason::kGlobalLayoutChanged, "Global layout"},
                                                                      {(u32) EMaterialBindingInvalidReason::kGlobalBindingChanged, "Global bindings"}}),
                                                        draw._material_binding_invalid_reasons),
                                  PanelColors()._text_primary);
                add_line("", "");
                add_line("--- Draw Info ---", "");
                add_line("Indexed", draw._is_indexed ? "Yes" : "No");
                add_line("Indirect", draw._is_indirect ? "Yes" : "No");
                add_line("Procedural", draw._is_procedural ? "Yes" : "No");
                add_line("Vertices", std::to_string(draw._vertex_count));
                add_line("Indices", std::to_string(draw._index_count));
                add_line("Instances", std::to_string(draw._instance_count));
                add_line("PassIdx", std::to_string(draw._pass_index));
                add_line("Variant", std::format("0x{:X}", draw._variant_hash));
                add_line("Material", object_name(draw._material_id));
                add_line("Shader", object_name(draw._shader_id));
                add_line("PSO", object_name(draw._pso_id));
                add_line("VertexBuffer", object_name(draw._vertex_buffer_id));
                add_line("IndexBuffer", object_name(draw._index_buffer_id));
                add_line("PSO Lookup", draw._pso_lookup_result == (u8) EPsoLookupResult::kCacheHit            ? "Library hit"
                                       : draw._pso_lookup_result == (u8) EPsoLookupResult::kCacheMiss         ? "Library miss"
                                       : draw._pso_lookup_result == (u8) EPsoLookupResult::kCreationRequested ? "Creation requested"
                                                                                                              : "Not required");
                add_line("Native PSO Bind", draw._pso_bind_reason == (u8) EPsoBindReason::kCacheHit ? "Skipped" : "Bound");
                add_flags("PSO Dirty", draw._pso_dirty_reasons,
                          {{(u32) EPsoDirtyReason::kShaderChanged, "Shader"},
                           {(u32) EPsoDirtyReason::kShaderPassChanged, "Pass"},
                           {(u32) EPsoDirtyReason::kShaderVariantChanged, "Variant"},
                           {(u32) EPsoDirtyReason::kVertexLayoutChanged, "Vertex layout"},
                           {(u32) EPsoDirtyReason::kBlendStateChanged, "Blend"},
                           {(u32) EPsoDirtyReason::kRasterizerStateChanged, "Rasterizer"},
                           {(u32) EPsoDirtyReason::kDepthStencilStateChanged, "Depth/stencil"},
                           {(u32) EPsoDirtyReason::kRenderTargetStateChanged, "Render target"},
                           {(u32) EPsoDirtyReason::kTopologyChanged, "Topology"}});
                add_line("Material Cache", draw._material_binding_result == (u8) EMaterialBindingResolveResult::kCacheHit               ? "Cache hit"
                                           : draw._material_binding_result == (u8) EMaterialBindingResolveResult::kGlobalBindingRefresh ? "Global refresh"
                                                                                                                                        : "Full rebuild");
                add_flags("Material Miss", draw._material_binding_invalid_reasons,
                          {{(u32) EMaterialBindingInvalidReason::kMaterialResourceChanged, "Material resources"},
                           {(u32) EMaterialBindingInvalidReason::kBindingLayoutChanged, "Binding layout"},
                           {(u32) EMaterialBindingInvalidReason::kShaderVariantChanged, "Shader variant"},
                           {(u32) EMaterialBindingInvalidReason::kGlobalLayoutChanged, "Global layout"},
                           {(u32) EMaterialBindingInvalidReason::kGlobalBindingChanged, "Global bindings"}});

                add_line("Bindings", std::to_string(draw._binding_count));
                add_line("Barriers", std::to_string(draw._barrier_count));

                for (u16 b = 0u; b < draw._binding_count && (draw._binding_range_begin + b) < _capture->Bindings().size(); ++b)
                {
                    const auto &binding = _capture->Bindings()[draw._binding_range_begin + b];
                    const char *result = binding._cache_result == (u8) EBindingCacheResult::kBound       ? "Bind"
                                         : binding._cache_result == (u8) EBindingCacheResult::kSkipped   ? "Skip"
                                         : binding._cache_result == (u8) EBindingCacheResult::kInherited ? "Inherited"
                                                                                                         : "Unbound";
                    const char *source_name = binding._source == (u8) EBindingSource::kGlobal      ? "Global"
                                              : binding._source == (u8) EBindingSource::kMaterial  ? "Material"
                                              : binding._source == (u8) EBindingSource::kCommand   ? "Command"
                                              : binding._source == (u8) EBindingSource::kInherited ? "Inherited"
                                              : binding._source == (u8) EBindingSource::kShader    ? "Shader"
                                                                                                   : "Unknown";
                    add_line("Root Slot " + std::to_string(binding._slot),
                             std::format("{} | source={} | resource={}", result, source_name, object_name(binding._key._resource_id)));
                    add_flags("  Invalidation", binding._invalid_reasons,
                              {{(u32) EBindingInvalidReason::kSlotUninitialized, "Slot uninitialized"},
                               {(u32) EBindingInvalidReason::kPsoChanged, "PSO changed"},
                               {(u32) EBindingInvalidReason::kCommandListReset, "Command list reset"},
                               {(u32) EBindingInvalidReason::kResourceChanged, "Resource changed"},
                               {(u32) EBindingInvalidReason::kResourceTypeChanged, "Resource type changed"},
                               {(u32) EBindingInvalidReason::kGpuAddressChanged, "GPU address changed"},
                               {(u32) EBindingInvalidReason::kNativeResourceChanged, "Native resource changed"},
                               {(u32) EBindingInvalidReason::kViewIndexChanged, "View changed"},
                               {(u32) EBindingInvalidReason::kSubResourceChanged, "Subresource changed"},
                               {(u32) EBindingInvalidReason::kDescriptorHeapChanged, "Descriptor heap changed"}});
                    if (binding._inherited_from_event != kInvalidFrameEventId) add_line("  Inherited from", std::to_string(binding._inherited_from_event));
                }
            }
        }
        else if (event._type == EFrameEventType::kDispatch)
        {
            u32 payload_idx = event._payload_index;
            if (payload_idx < _capture->Dispatches().size())
            {
                const auto &disp = _capture->Dispatches()[payload_idx];
                RefreshBindingCacheDetails(disp._binding_range_begin, disp._binding_count);
                add_line("", "");
                add_line("Groups", std::format("{}x{}x{}", disp._group_num_x, disp._group_num_y, disp._group_num_z));
                add_line("Indirect", disp._is_indirect ? "Yes" : "No");
                add_line("Bindings", std::to_string(disp._binding_count));
                for (u16 b = 0u; b < disp._binding_count && (disp._binding_range_begin + b) < _capture->Bindings().size(); ++b)
                {
                    const auto &binding = _capture->Bindings()[disp._binding_range_begin + b];
                    const char *source_name = binding._source == (u8) EBindingSource::kGlobal      ? "Global"
                                              : binding._source == (u8) EBindingSource::kMaterial  ? "Material"
                                              : binding._source == (u8) EBindingSource::kCommand   ? "Command"
                                              : binding._source == (u8) EBindingSource::kInherited ? "Inherited"
                                              : binding._source == (u8) EBindingSource::kShader    ? "Shader"
                                                                                                   : "Unknown";
                    add_line("  Slot " + std::to_string(binding._slot),
                             std::format("{} | type={} | resource={}", source_name, ResourceTypeDisplayName(binding._key._resource_type),
                                         object_name(binding._key._resource_id)));
                }
            }
        }
        else if (event._type == EFrameEventType::kResourceBarrier)
        {
            u32 payload_idx = event._payload_index;
            if (payload_idx < _capture->Barriers().size())
            {
                const auto &barrier = _capture->Barriers()[payload_idx];
                add_line("", "");
                add_line("--- Barrier Info ---", "");
                add_line("Resource", object_name(barrier._resource_id));
                if (barrier._is_uav)
                {
                    add_line("Before", "N/A (UAV barrier)");
                    add_line("After", "N/A (UAV barrier)");
                }
                else
                {
                    add_line("Before", std::format("{} (0x{:X})", ResourceStateDisplayName(barrier._before), barrier._before));
                    add_line("After", std::format("{} (0x{:X})", ResourceStateDisplayName(barrier._after), barrier._after));
                }
                add_line("SubResource", std::to_string(barrier._sub_resource));
                add_line("UAV", barrier._is_uav ? "Yes" : "No");
            }
        }
        else if (event._type == EFrameEventType::kRenderGraphPass)
        {
            u32 payload_idx = event._payload_index;
            if (payload_idx < _capture->RGPasses().size())
            {
                const auto &pass = _capture->RGPasses()[payload_idx];
                add_line("", "");
                add_line("--- Pass Info ---", "");
                add_line("Name", String(_capture->Strings().Get(pass._name)));
                add_line("Pass Type", std::to_string(pass._pass_type));
                add_line("Submission", std::to_string(pass._submission_index));
                add_line("View", std::to_string(pass._view_id));
                add_line("Graph execution", std::to_string(pass._graph_execution_id));
                add_line("Pass record", std::to_string(pass._pass_record_index));
                add_line("Compiled order", std::to_string(pass._sorted_index));
                add_line("Parallel Recording", pass._allow_parallel_recording ? "Yes" : "No");
                add_line("Inputs", std::to_string(pass._input_count));
                add_line("Outputs", std::to_string(pass._output_count));
                add_line("Pre Barriers", std::to_string(pass._pre_barrier_count));
                add_line("Post Barriers", std::to_string(pass._post_barrier_count));
                for (u16 i = 0u; i < pass._input_count && (pass._input_range_begin + i) < _capture->RGResourceAccesses().size(); ++i)
                {
                    const auto &access = _capture->RGResourceAccesses()[pass._input_range_begin + i];
                    String res_name(_capture->Strings().Get(access._resource_name));
                    add_line("  In " + std::to_string(i),
                             std::format("{} usage=0x{:X} ver={}.{}", res_name, access._usage, access._handle_id, access._handle_version));
                    auto *capture_button = _detail_content->AddChild<UI::Button>(std::format("Export next 8 live frames: input {}", i));
                    capture_button->Name(std::format("FrameAnalysis.ExportInput.{}", i));
                    capture_button->SetStyleId("Editor.ToolbarButton");
                    capture_button->GetSlotAs<UI::LinearSlot>()
                            .SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed)
                            .Size(Vector2f(0.0f, 26.0f))
                            .Margin(Padding(4.0f, 0.0f, 4.0f, 0.0f));
                    RenderGraphCaptureSelector selector;
                    String reason;
                    const bool can_export = ResolveImageCaptureSelector(event._event_id, i, selector, reason);
                    capture_button->SetInteractiveEnabled(can_export);
                    if (!can_export) add_line("Export unavailable", reason);
                    capture_button->OnMouseClick() +=
                            [this, lifetime = Weak<u8>(_lifetime), capture = _capture, selected_event = event._event_id, i](UI::UIEvent &)
                    {
                        if (!lifetime.expired() && _capture == capture) StartImageCapture(selected_event, i);
                    };
                }
                for (u16 i = 0u; i < pass._output_count && (pass._output_range_begin + i) < _capture->RGResourceAccesses().size(); ++i)
                {
                    const auto &access = _capture->RGResourceAccesses()[pass._output_range_begin + i];
                    String res_name(_capture->Strings().Get(access._resource_name));
                    add_line("  Out " + std::to_string(i),
                             std::format("{} usage=0x{:X} ver={}.{}", res_name, access._usage, access._handle_id, access._handle_version));
                }
            }
        }

        auto *bottom_padding = _detail_content->AddChild<UI::Text>("");
        bottom_padding->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size(Vector2f(0.0f, 12.0f));
    }

    bool FrameDebuggerPanel::ResolveImageCaptureSelector(u32 event_id, u32 input_index, RenderGraphCaptureSelector &selector, String &reason) const
    {
        if (!_capture)
        {
            reason = "No captured pass is selected.";
            return false;
        }
        const u32 event_index = _data_source->IndexFromEvent(event_id);
        if (event_index >= _capture->Events().size() || !_data_source->MatchesGraph(event_index))
        {
            reason = "The selected pass belongs to a different graph.";
            return false;
        }
        const auto &event = _capture->Events()[event_index];
        if (event._type != EFrameEventType::kRenderGraphPass || event._payload_index >= _capture->RGPasses().size())
        {
            reason = "The selected event is not a captured graph pass.";
            return false;
        }
        const auto &pass = _capture->RGPasses()[event._payload_index];
        if (input_index >= pass._input_count || pass._input_range_begin + input_index >= _capture->RGResourceAccesses().size())
        {
            reason = "The captured input access is unavailable.";
            return false;
        }
        const auto &input = _capture->RGResourceAccesses()[pass._input_range_begin + input_index];
        selector = {};
        selector._pass_name = String(_capture->Strings().Get(pass._name));
        selector._resource_name = String(_capture->Strings().Get(input._resource_name));
        selector._input_access_index = input_index;
        const RDG::RenderGraphDebugSnapshot *selected_graph = nullptr;
        u32 view_execution_count = 0u;
        for (const auto &graph: _capture->Graphs())
        {
            if (graph->_view_id == pass._view_id) ++view_execution_count;
            if (graph->_view_id == pass._view_id && graph->_execution_id == pass._graph_execution_id) selected_graph = graph.get();
        }
        if (!_standalone && (selected_graph == nullptr || view_execution_count != 1u))
        {
            reason = selected_graph == nullptr ? "The captured graph identity is unavailable."
                                               : "Live export cannot distinguish multiple graph executions of this view.";
            return false;
        }
        if (selected_graph != nullptr)
        {
            const auto found = std::find_if(selected_graph->_passes.begin(), selected_graph->_passes.end(),
                                            [&pass](const auto &candidate) { return candidate._record_index == pass._pass_record_index; });
            if (found == selected_graph->_passes.end())
            {
                reason = "The captured pass identity is unavailable.";
                return false;
            }
            const auto access = std::find_if(found->_accesses.begin(), found->_accesses.end(),
                                             [input_index](const auto &candidate) { return !candidate._is_output && candidate._access_index == input_index; });
            if (access == found->_accesses.end() || !access->_is_texture)
            {
                reason = "Only captured texture inputs can be exported as images.";
                return false;
            }
            selector._pass_name = found->_name;
            selector._pass_name_ordinal = found->_name_ordinal;
            selector._resource_name = access->_resource_name;
            if (!_standalone)
            {
                selector._match_view = true;
                selector._view_id = selected_graph->_view_id;
                selector._pass_record_index = found->_record_index;
            }
        }
        else
        {
            for (u32 index = 0u; index < event._payload_index; ++index)
                if (_capture->Strings().Get(_capture->RGPasses()[index]._name) == _capture->Strings().Get(pass._name)) ++selector._pass_name_ordinal;
        }
        return true;
    }

    void FrameDebuggerPanel::CancelImageCapture()
    {
        if (_image_capture_session_id == 0u) return;
        const auto status = ImageCaptureService::GetStatus(_image_capture_session_id);
        if (status._state == EImageCaptureState::kPending || status._state == EImageCaptureState::kCapturing ||
            status._state == EImageCaptureState::kFinalizing)
            ImageCaptureService::Cancel(_image_capture_session_id);
        RenderGraphImageCaptureBridge::RemoveSelector(_image_capture_session_id);
        _image_capture_session_id = 0u;
    }

    void FrameDebuggerPanel::StartImageCapture(u32 event_id, u32 input_index)
    {
        RenderGraphCaptureSelector selector;
        String reason;
        if (!ResolveImageCaptureSelector(event_id, input_index, selector, reason))
        {
            _image_capture_status_text->SetText("Live export unavailable: " + reason);
            return;
        }
        CancelImageCapture();
        ImageCaptureSequenceDesc desc;
        desc._frame_count = 8u;
        desc._frame_interval = 1u;
        desc._file_prefix = "frame";
        _image_capture_session_id = ImageCaptureService::BeginSequence(desc);
        if (_image_capture_session_id == 0u)
        {
            _image_capture_status_text->SetText("Live export: failed to start");
            return;
        }
        const String resource_name = selector._resource_name;
        RenderGraphImageCaptureBridge::SetSelector(_image_capture_session_id, std::move(selector));
        _image_capture_status_text->SetText(std::format("Export next 8 live frames: session {} ({})", _image_capture_session_id, resource_name));
    }

    void FrameDebuggerPanel::ClearBindingCacheDetails()
    {
        _binding_table_source->SetCapture(_capture);
        _binding_table_source->SetBindings(0u, 0u);
        _binding_table->Refresh();
        _binding_table->GetSlotAs<UI::LinearSlot>().Size({0.0f, 0.0f});

        _invalidation_table_source->SetCapture(_capture);
        _invalidation_table_source->SetBindings(0u, 0u);
        _invalidation_table->Refresh();
        _invalidation_table->GetSlotAs<UI::LinearSlot>().Size({0.0f, 0.0f});

        _diagnostic_content->ClearChildren();
        auto *row = _diagnostic_content->AddChild<UI::Text>("Select a draw or dispatch event to view its resource bindings.");
        row->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 20.0f}).Margin(Padding(4.0f, 0.0f, 4.0f, 0.0f));
        row->_color = PanelColors()._text_primary;
    }

    void FrameDebuggerPanel::AddDiagnosticText(const String &text, Color color)
    {
        auto *row = _diagnostic_content->AddChild<UI::Text>(text);
        row->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 20.0f}).Margin(Padding(4.0f, 0.0f, 4.0f, 0.0f));
        row->_color = color;
    }

    void FrameDebuggerPanel::RefreshBindingCacheDetails(u32 binding_range_begin, u16 binding_count)
    {
        _binding_table_source->SetCapture(_capture);
        _binding_table_source->SetBindings(binding_range_begin, binding_count);
        _binding_table->EnsureStyleResolved();
        _binding_table->Refresh();
        const f32 binding_row_count = static_cast<f32>(_binding_table_source->GetRowCount());
        const f32 binding_table_height =
                binding_row_count > 0.0f ? _binding_table->GetStyle()._header_height + binding_row_count * _binding_table->GetStyle()._row_height : 0.0f;
        _binding_table->GetSlotAs<UI::LinearSlot>().Size({0.0f, binding_table_height});

        _invalidation_table_source->SetCapture(_capture);
        _invalidation_table_source->SetBindings(binding_range_begin, binding_count);
        _invalidation_table->EnsureStyleResolved();
        _invalidation_table->Refresh();
        const f32 invalidation_row_count = static_cast<f32>(_invalidation_table_source->GetRowCount());
        const f32 invalidation_table_height = invalidation_row_count > 0.0f ? _invalidation_table->GetStyle()._header_height +
                                                                                      invalidation_row_count * _invalidation_table->GetStyle()._row_height
                                                                            : 0.0f;
        _invalidation_table->GetSlotAs<UI::LinearSlot>().Size({0.0f, invalidation_table_height});

        if (binding_count == 0u) AddDiagnosticText("No bindings were recorded for this event.", PanelColors()._text_primary);
    }

}// namespace Ailu::Editor
