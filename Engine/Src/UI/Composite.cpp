#include "Framework/Common/Log.h"
#include <optional>
#include "Framework/Common/StringUtils.h"
#include "UI/Composite.h"
#include "UI/Basic.h"
#include "UI/ColorPicker.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"

#include "Render/Texture.h"

#include <cstring>
#include <type_traits>

namespace Ailu
{
    namespace UI
    {
        #pragma region VectorFieldHelpers
        static f32 GetLabelFillRate(u16 length)
        {
            // Label 占比随分量数递减
            // Vector 越长，Label 越应该让位给输入区
            switch (length)
            {
                case 1:
                    return 3.0f;// Float
                case 2:
                    return 2.8f;// Vector2
                case 3:
                    return 2.5f;// Vector3（最常用）
                case 4:
                    return 2.2f;// Vector4
                default:
                    return 2.0f;
            }
        }

        static f32 GetInputFillRate(u16 length)
        {
            // 每个输入框的宽度
            // 保证数值输入不拥挤
            switch (length)
            {
                case 1:
                    return 3.0f;
                case 2:
                    return 1.6f;
                case 3:
                    return 1.5f;
                case 4:
                    return 1.3f;
                default:
                    return 1.2f;
            }
        }

        template<typename T>
        static String FormatNumericFieldValue(T value)
        {
            if constexpr (std::is_floating_point_v<T>)
                return std::format("{:.2f}", value);
            else
                return std::to_string(value);
        }

        template<typename T>
        static std::optional<T> ParseNumericFieldValue(const String &content)
        {
            if constexpr (std::is_floating_point_v<T>)
                return StringUtils::ParseFloat(content);
            else
                return StringUtils::ParseInt32(content);
        }

        template<typename T>
        struct VectorTraits;
        template<>
        struct VectorTraits<Vector2f>
        {
            using Scalar = float;
            static constexpr int kDimension = 2;

            static float Get(const Vector2f &v, int i)
            {
                return i == 0 ? v.x : v.y;
            }

            static void Set(Vector2f &v, int i, float value)
            {
                if (i == 0) v.x = value;
                else
                    v.y = value;
            }
        };
        template<>
        struct VectorTraits<Vector3f>
        {
            using Scalar = float;
            static constexpr int kDimension = 3;

            static float Get(const Vector3f &v, int i)
            {
                return i == 0 ? v.x : (i == 1 ? v.y : v.z);
            }

            static void Set(Vector3f &v, int i, float value)
            {
                if (i == 0) v.x = value;
                else if (i == 1)
                    v.y = value;
                else
                    v.z = value;
            }
        };
        template<>
        struct VectorTraits<Vector4f>
        {
            using Scalar = float;
            static constexpr int kDimension = 4;

            static float Get(const Vector4f &v, int i)
            {
                return i == 0 ? v.x : (i == 1 ? v.y : (i == 2 ? v.z : v.w));
            }

            static void Set(Vector4f &v, int i, float value)
            {
                if (i == 0) v.x = value;
                else if (i == 1)
                    v.y = value;
                else if (i == 2)
                    v.z = value;
                else
                    v.w = value;
            }
        };

        template<>
        struct VectorTraits<Vector2Int>
        {
            using Scalar = int;
            static constexpr int kDimension = 2;

            static int Get(const Vector2Int &v, int i)
            {
                return i == 0 ? v.x : v.y;
            }

            static void Set(Vector2Int &v, int i, int value)
            {
                if (i == 0) v.x = value;
                else
                    v.y = value;
            }
        };
        template<>
        struct VectorTraits<Vector3Int>
        {
            using Scalar = int;
            static constexpr int kDimension = 3;

            static int Get(const Vector3Int &v, int i)
            {
                return i == 0 ? v.x : (i == 1 ? v.y : v.z);
            }

            static void Set(Vector3Int &v, int i, int value)
            {
                if (i == 0) v.x = value;
                else if (i == 1)
                    v.y = value;
                else
                    v.z = value;
            }
        };
        template<>
        struct VectorTraits<Vector4Int>
        {
            using Scalar = int;
            static constexpr int kDimension = 4;

            static int Get(const Vector4Int &v, int i)
            {
                return i == 0 ? v.x : (i == 1 ? v.y : (i == 2 ? v.z : v.w));
            }

            static void Set(Vector4Int &v, int i, int value)
            {
                if (i == 0) v.x = value;
                else if (i == 1)
                    v.y = value;
                else if (i == 2)
                    v.z = value;
                else
                    v.w = value;
            }
        };


        struct BoundParams
        {
            std::function<void *()> _resolve_instance;
            std::function<void(PropertyInfo *)> _on_value_changing;
            std::function<void(PropertyInfo *)> _on_value_changed;

            explicit BoundParams(const CompositeBuilder::Params *params)
            {
                if (params != nullptr)
                {
                    _resolve_instance = params->_resolve_instance;
                    _on_value_changing = params->_on_value_changing;
                    _on_value_changed = params->_on_value_changed;
                }
            }

            void *Resolve(void *fallback) const
            {
                return _resolve_instance ? _resolve_instance() : fallback;
            }

            template<typename TValue>
            void Set(PropertyInfo *property, void *fallback, const TValue &value) const
            {
                void *target = Resolve(fallback);
                if (target == nullptr)
                    return;
                if (_on_value_changing)
                    _on_value_changing(property);
                property->Set<TValue>(target, value, PropertyInfo::EPropertyChangeSource::kUI);
                if (_on_value_changed)
                    _on_value_changed(property);
            }
        };

        static const UI::Padding kDefaultLabelMargin = {2.0f, 2.0f, 2.0f, 2.0f};

        template<typename TValue, typename GetComponent, typename SetComponent>
        Ref<UIElement> BuildFourComponentField(const String &label, PropertyInfo *property, void *instance,
                                               CompositeBuilder::Params *params, GetComponent get_component,
                                               SetComponent set_component)
        {
            const BoundParams bound(params);
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(GetLabelFillRate(4)).Margin(kDefaultLabelMargin);
            for (i32 index = 0; index < 4; ++index)
            {
                const TValue value = property->Get<TValue>(instance);
                auto *input = hb->AddChild<UI::InputBlock>(std::format("{:.2f}", get_component(value, index)));
                input->GetSlotAs<UI::LinearSlot>().Margin({2.0f, 2.0f, 2.0f, 4.0f})
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(GetInputFillRate(4));
                input->_on_content_changed += [property, instance, index, bound, set_component](String content)
                {
                    void *target = bound.Resolve(instance);
                    if (target == nullptr)
                        return;
                    if (auto value = StringUtils::ParseFloat(content); value.has_value())
                    {
                        TValue data = property->Get<TValue>(target);
                        set_component(data, index, *value);
                        bound.Set(property, instance, data);
                    }
                };
            }
            auto *field = hb.get();
            hb->AddPropertyObserver(std::move(property->AddObserver(instance,
                [field, property, instance, bound, get_component](void *)
                {
                    void *target = bound.Resolve(instance);
                    if (target == nullptr)
                        return;
                    const TValue value = property->Get<TValue>(target);
                    for (i32 index = 0; index < 4; ++index)
                    {
                        if (auto *input = field->ChildAt(index + 1)->As<UI::InputBlock>(); input != nullptr)
                            input->SetContent(std::format("{:.2f}", get_component(value, index)), false);
                    }
                })));
            return hb;
        }

        Ref<UIElement> BuildPaddingField(const String &label, PropertyInfo *property, void *instance,
                                         CompositeBuilder::Params *params)
        {
            return BuildFourComponentField<UI::Padding>(label, property, instance, params,
                [](const UI::Padding &value, i32 index)
                {
                    return index == 0 ? value._l : (index == 1 ? value._t : (index == 2 ? value._r : value._b));
                },
                [](UI::Padding &value, i32 index, f32 component)
                {
                    if (index == 0) value._l = component;
                    else if (index == 1) value._t = component;
                    else if (index == 2) value._r = component;
                    else value._b = component;
                });
        }

        Ref<UIElement> BuildColorField(const String &label, PropertyInfo *property, void *instance,
                                       CompositeBuilder::Params *params)
        {
            const auto update_button = [](Button *button, const Color &color)
            {
                if (button == nullptr)
                    return;
                const Color srgb = color.ToSrgb();
                button->SetText(std::format("R {:.2f} G {:.2f} B {:.2f} A {:.2f}", color.r, color.g, color.b, color.a), false);
                UIControlVisual visual;
                visual._background._type = EUIBrushType::kColor;
                visual._background._tint = color;
                visual._border_color = Colors::kWhite;
                visual._border_width = Vector4f(1.0f);
                visual._corner_radius = Vector4f(3.0f);
                visual._content_color = srgb.r * 0.299f + srgb.g * 0.587f + srgb.b * 0.114f > 0.5f ?
                    Colors::kBlack : Colors::kWhite;
                UIButtonStyleOverride &style_override = button->GetStyleOverride();
                style_override.SetNormal(visual);
                style_override.SetHovered(visual);
                style_override.SetPressed(visual);
                style_override.SetFocused(visual);
                button->InvalidateStyle(EStyleInvalidation::kPaintOnly);
            };

            const BoundParams bound(params);
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(GetLabelFillRate(1)).Margin(kDefaultLabelMargin);
            auto *button = hb->AddChild<UI::Button>();
            button->Name(std::format("ColorButton_{}", label));
            button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                .FillRate(GetInputFillRate(1));
            update_button(button, property->Get<Color>(instance));
            Weak<UI::Button> weak_button = std::dynamic_pointer_cast<UI::Button>(button->SharedFromThis());
            button->OnMouseClick() += [property, instance, bound, weak_button, update_button](UIEvent &event)
            {
                void *target = bound.Resolve(instance);
                if (target == nullptr)
                    return;
                const Color current_color = property->Get<Color>(target);
                auto color_picker = MakeRef<ColorPicker>(current_color);
                color_picker->Name(std::format("ColorPicker_{}", property->Name()));
                color_picker->GetSlot()->Size({320.0f, 240.0f});
                color_picker->OnValueChanged() += [property, instance, bound, weak_button, update_button](Color color)
                {
                    bound.Set(property, instance, color);
                    if (auto locked_button = weak_button.lock())
                        update_button(locked_button.get(), color);
                };
                const Vector4f rect = event._current_target->GetArrangeRect();
                UIManager::Get()->ShowPopupAt(rect.x, rect.y + rect.w, color_picker);
                event._is_handled = true;
            };
            auto *field = hb.get();
            hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound, update_button](void *)
            {
                void *target = bound.Resolve(instance);
                if (target != nullptr)
                    update_button(field->ChildAt(1)->As<UI::Button>(), property->Get<Color>(target));
            })));
            return hb;
        }

        Ref<UIElement> BuildObjectAssetField(const String &label, PropertyInfo *property, void *instance,
                                             CompositeBuilder::Params *params, const Type *object_type, bool allow_none)
        {
            const BoundParams bound(params);
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(GetLabelFillRate(1)).Margin(kDefaultLabelMargin);
            auto *dropdown = hb->AddChild<UI::ObjectAssetDropdown>(object_type);
            dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                .FillRate(GetInputFillRate(1));
            dropdown->SetAllowNone(allow_none);
            dropdown->SetSelectedGuid(Guid(property->Get<String>(instance)));
            dropdown->_on_object_asset_selected += [property, instance, bound](const Guid &guid, const Ref<Object> &)
            {
                bound.Set(property, instance, guid.IsEmpty() ? String{} : guid.ToString());
            };
            auto *field = hb.get();
            hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound](void *)
            {
                void *target = bound.Resolve(instance);
                if (target == nullptr)
                    return;
                if (auto *asset_dropdown = field->ChildAt(1)->As<UI::ObjectAssetDropdown>(); asset_dropdown != nullptr)
                    asset_dropdown->SetSelectedGuid(Guid(property->Get<String>(target)));
            })));
            return hb;
        }

        Ref<UIElement> BuildGuidObjectAssetField(const String &label, PropertyInfo *property, void *instance,
                                                 CompositeBuilder::Params *params, const Type *object_type, bool allow_none)
        {
            const BoundParams bound(params);
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).FillRate(GetLabelFillRate(1)).Margin(kDefaultLabelMargin);
            auto *dropdown = hb->AddChild<UI::ObjectAssetDropdown>(object_type);
            dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto)
                .FillRate(GetInputFillRate(1));
            dropdown->SetAllowNone(allow_none);
            dropdown->SetSelectedGuid(property->Get<Guid>(instance));
            dropdown->_on_object_asset_selected += [property, instance, bound](const Guid &guid, const Ref<Object> &)
            {
                bound.Set(property, instance, guid);
            };
            auto *field = hb.get();
            hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound](void *)
            {
                void *target = bound.Resolve(instance);
                if (target == nullptr)
                    return;
                if (auto *asset_dropdown = field->ChildAt(1)->As<UI::ObjectAssetDropdown>(); asset_dropdown != nullptr)
                    asset_dropdown->SetSelectedGuid(property->Get<Guid>(target));
            })));
            return hb;
        }

        template<typename VecT>
        Ref<UIElement> BuildVectorFieldImpl(const String &label, PropertyInfo *property, void *instance, CompositeBuilder::Params *params)
        {
            using Traits = VectorTraits<VecT>;
            using Scalar = typename Traits::Scalar;
            constexpr int N = Traits::kDimension;
            const BoundParams bound(params);

            auto hb = MakeRef<UI::HorizontalBox>();
            auto label_text = hb->AddChild<UI::Text>(label);
            label_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                    .FillRate(GetLabelFillRate(N)).Margin(kDefaultLabelMargin);

            for (int i = 0; i < N; ++i)
            {
                Scalar value = Traits::Get(property->Get<VecT>(instance), i);

                auto input = hb->AddChild<UI::InputBlock>(std::format("{}", value));
                input->GetSlotAs<UI::LinearSlot>().Margin({2, 2, 2, 4}).SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                        .FillRate(GetInputFillRate(N));
                if constexpr (std::is_integral_v<Scalar>)
                    input->SetIntegerMode();

                input->_on_content_changed +=
                        [property, instance, i, bound](String content)
                {
                    void *target = bound.Resolve(instance);
                    if (target == nullptr)
                        return;
                    if constexpr (std::is_same_v<Scalar, float>)
                    {
                        if (auto v = StringUtils::ParseFloat(content))
                        {
                            auto vec = property->Get<VecT>(target);
                            Traits::Set(vec, i, *v);
                            bound.Set(property, instance, vec);
                        }
                    }
                    else
                    {
                        if (auto v = StringUtils::ParseInt32(content))
                        {
                            auto vec = property->Get<VecT>(target);
                            Traits::Set(vec, i, *v);
                            bound.Set(property, instance, vec);
                        }
                    }
                };
            }

            auto *field = hb.get();
            hb->AddPropertyObserver(
                    property->AddObserver(instance,
                                          [field, property, instance, bound](void *)
                                          {
                                              void *target = bound.Resolve(instance);
                                              if (target == nullptr)
                                                  return;
                                              auto vec = property->Get<VecT>(target);
                                              for (int i = 0; i < Traits::kDimension; ++i)
                                              {
                                                  auto value = Traits::Get(vec, i);
                                                  field->ChildAt(i + 1)
                                                          ->As<UI::InputBlock>()
                                                          ->SetContent(
                                                                  [&]()
                                                                  {
                                                                      if constexpr (std::is_floating_point_v<decltype(value)>)
                                                                          return std::format("{:.2f}", value);
                                                                      else
                                                                          return std::format("{}", value);
                                                                  }(),
                                                                  false);
                                              }
                                          }));

            return hb;
        }
        #pragma endregion

        template<typename T>
        Ref<UIElement> BuildScaleFieldImpl(const String &label, PropertyInfo *property, void *instance, CompositeBuilder::Params *params)
        {
            const BoundParams bound(params);
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin(kDefaultLabelMargin);
            auto data = property->Get<T>(instance);
            String text;
            if constexpr (std::is_floating_point_v<T>)
                text = std::format("{:.2f}", data);
            else
                text = std::to_string(data);
            auto input_block = hb->AddChild<UI::InputBlock>(text);
            input_block->GetSlotAs<UI::LinearSlot>().Margin({2.0f, 0.0f, 2.0f, 2.0f}).SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                    .FillRate(GetInputFillRate(3));
            if constexpr (std::is_integral_v<T>)
                input_block->SetIntegerMode();
            else if (auto *float_params = dynamic_cast<FloatFieldParams *>(params); float_params != nullptr)
                input_block->SetDragStep(float_params->_step);
            if constexpr (std::is_floating_point_v<T>)
            {
                input_block->_on_content_changed += [property, instance, bound](String content)
                {
                    if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                    {
                        bound.Set(property, instance, static_cast<T>(opt.value()));
                    }
                };
            }
            else
            {
                input_block->_on_content_changed += [property, instance, bound](String content)
                {
                    if (auto opt = StringUtils::ParseInt32(content); opt.has_value())
                    {
                        bound.Set(property, instance, static_cast<T>(opt.value()));
                    }
                };
            }

            auto *field = hb.get();
            hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound](void *)
            {
                void *target = bound.Resolve(instance);
                if (target == nullptr)
                    return;
                auto data = property->Get<T>(target);
                auto input_x = field->ChildAt(1)->As<UI::InputBlock>();
                String text;
                if constexpr (std::is_floating_point_v<T>)
                    text = std::format("{:.2f}", data);
                else
                    text = std::to_string(data);
                input_x->SetContent(text, false);
            })));
            return hb;
        }
        template<typename T>
        Ref<UIElement> BuildRangeFieldImpl(const String &label, PropertyInfo *property, void *instance, Vector2f range, CompositeBuilder::Params *params)
        {
            const BoundParams bound(params);
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin(kDefaultLabelMargin);
            auto data = property->Get<T>(instance);
            auto slider = hb->AddChild<UI::Slider>();
            slider->GetSlotAs<UI::LinearSlot>().Margin({10.0f, 0.0f, 2.0f, 2.0f}).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            slider->_range = range;
            slider->SetValue(static_cast<f32>(data));
            auto input_block = hb->AddChild<UI::InputBlock>(FormatNumericFieldValue(data));
            input_block->GetSlotAs<UI::LinearSlot>().Margin({2.0f, 0.0f, 2.0f, 2.0f}).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.2f);
            if constexpr (std::is_integral_v<T>)
                input_block->SetIntegerMode();
            else if (auto *float_params = dynamic_cast<FloatFieldParams *>(params); float_params != nullptr)
                input_block->SetDragStep(float_params->_step);
            slider->_on_value_change += [property, instance, bound](f32 v)
            {
                bound.Set(property, instance, static_cast<T>(v));
            };
            input_block->_on_content_changed += [property, instance, bound](String content)
            {
                if (auto value = ParseNumericFieldValue<T>(content); value.has_value())
                {
                    bound.Set(property, instance, value.value());
                }
            };
            auto *field = hb.get();
            hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound](void *)
            {
                void *target = bound.Resolve(instance);
                if (target == nullptr)
                    return;
                auto data = property->Get<T>(target);
                auto slider = field->ChildAt(1)->As<UI::Slider>();
                auto input = field->ChildAt(2)->As<UI::InputBlock>();
                slider->SetValue(static_cast<f32>(data), false);
                input->SetContent(FormatNumericFieldValue(data), false);
            })));
            return hb;
        }

        static u64 GetEnumValue(PropertyInfo *property, void *instance)
        {
            u64 value = 0u;
            const u32 size = property->GetType()->Size();
            const u32 copy_size = std::min(size, static_cast<u32>(sizeof(value)));
            memcpy(&value, &property->Get<u8>(instance), copy_size);
            return value;
        }

        static void SetEnumValue(PropertyInfo *property, void *instance, u64 value, const BoundParams &bound)
        {
            switch (property->GetType()->Size())
            {
                case sizeof(u8):
                    bound.Set(property, instance, static_cast<u8>(value));
                    break;
                case sizeof(u16):
                    bound.Set(property, instance, static_cast<u16>(value));
                    break;
                case sizeof(u32):
                    bound.Set(property, instance, static_cast<u32>(value));
                    break;
                case sizeof(u64):
                    bound.Set(property, instance, value);
                    break;
                default:
                    LOG_WARNING("Unsupported enum size: {}", property->GetType()->Size());
                    break;
            }
        }

        static Ref<UIElement> BuildEnumField(const String &label, PropertyInfo *property, void *instance, CompositeBuilder::Params *params)
        {
            const auto *enum_type = dynamic_cast<const Enum *>(property->GetType());
            if (enum_type == nullptr)
                return nullptr;

            const BoundParams bound(params);
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin(kDefaultLabelMargin);

            const u64 current_value = GetEnumValue(property, instance);
            const auto &enum_names = enum_type->GetEnumNames();
            Vector<String> items;
            items.reserve(enum_names.size());
            for (const auto *name : enum_names)
                items.emplace_back(*name);

            auto dropdown = hb->AddChild<UI::Dropdown>(items);
            dropdown->GetSlotAs<UI::LinearSlot>().Margin({10.0f, 0.0f, 2.0f, 2.0f}).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(GetInputFillRate(3));

            i32 selected_index = 0;
            const String &current_name = enum_type->GetNameByEnum(current_value);
            for (i32 index = 0; index < static_cast<i32>(enum_names.size()); ++index)
            {
                if (*enum_names[index] == current_name)
                {
                    selected_index = index;
                    break;
                }
            }
            dropdown->SetSelectedIndex(selected_index);

            dropdown->_on_selected_changed += [property, instance, bound, enum_type](i32 idx)
            {
                const auto &names = enum_type->GetEnumNames();
                if (idx < 0 || idx >= static_cast<i32>(names.size()))
                    return;
                const i32 value = enum_type->GetIndexByName(*names[idx]);
                if (value >= 0)
                    SetEnumValue(property, instance, static_cast<u32>(value), bound);
            };

            auto *field = hb.get();
            hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound](void *)
            {
                void *target = bound.Resolve(instance);
                if (target == nullptr)
                    return;
                const u64 data = GetEnumValue(property, target);
                const auto *et = dynamic_cast<const Enum *>(property->GetType());
                if (et == nullptr)
                    return;
                const String &current_name = et->GetNameByEnum(data);
                const auto &names = et->GetEnumNames();
                for (i32 index = 0; index < static_cast<i32>(names.size()); ++index)
                {
                    if (*names[index] == current_name)
                    {
                        field->ChildAt(1)->As<UI::Dropdown>()->SetSelectedIndex(index, false);
                        break;
                    }
                }
            })));

            return hb;
        }

        #pragma region CompositeBuilder
        void CompositeBuilder::InitBuilders()
        {
            if (s_is_init)
                return;
            s_is_init = true;
            s_builders[StaticClass<UI::Padding>()] = [](const String &label, PropertyInfo *property, void *instance,
                                                         Params *params) -> Ref<UIElement>
            {
                return BuildPaddingField(label, property, instance, params);
            };
            s_builders[StaticClass<Color>()] = [](const String &label, PropertyInfo *property, void *instance,
                                                   Params *params) -> Ref<UIElement>
            {
                return BuildColorField(label, property, instance, params);
            };
            s_builders[StaticClass<Vector2f>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                return BuildVectorFieldImpl<Vector2f>(label, property, instance, params);
            };
            s_builders[StaticClass<Vector3f>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                return BuildVectorFieldImpl<Vector3f>(label, property, instance, params);
            };
            s_builders[StaticClass<Vector4f>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                return BuildVectorFieldImpl<Vector4f>(label, property, instance, params);
            };
            s_builders[StaticClass<Vector2Int>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                return BuildVectorFieldImpl<Vector2Int>(label, property, instance, params);
            };
            s_builders[StaticClass<Vector3Int>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                return BuildVectorFieldImpl<Vector3Int>(label, property, instance, params);
            };
            s_builders[StaticClass<Vector4Int>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                return BuildVectorFieldImpl<Vector4Int>(label, property, instance, params);
            };
            s_builders[StaticClass<f32>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                FloatFieldParams *float_params = dynamic_cast<FloatFieldParams *>(params);
                bool has_range = float_params && (float_params->_range.y > float_params->_range.x);
                if (has_range)
                {
                    return BuildRangeFieldImpl<f32>(label, property, instance, float_params->_range, params);
                }
                else
                {
                    return BuildScaleFieldImpl<f32>(label, property, instance, params);
                }
            };
            s_builders[StaticClass<i32>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                FloatFieldParams *float_params = dynamic_cast<FloatFieldParams *>(params);
                bool has_range = float_params && (float_params->_range.y > float_params->_range.x);
                if (has_range)
                {
                    return BuildRangeFieldImpl<i32>(label, property, instance, float_params->_range, params);
                }
                else
                {
                    return BuildScaleFieldImpl<i32>(label, property, instance, params);
                }
            };
            s_builders[StaticClass<bool>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                const BoundParams bound(params);
                auto hb = MakeRef<UI::HorizontalBox>();
                hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin(kDefaultLabelMargin);
                auto data = property->Get<bool>(instance);
                auto checkbox = hb->AddChild<UI::CheckBox>();
                checkbox->GetSlotAs<UI::LinearSlot>().Margin({10.0f, 0.0f, 2.0f, 2.0f}).CrossAlignment(UI::EAlignment::kRight)
                        .SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kAuto);
                checkbox->SetChecked(data);
                checkbox->_on_click += [property, instance, bound](bool v)
                {
                    bound.Set(property, instance, v);
                };
                auto *field = hb.get();
                hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound](void *)
                {
                    void *target = bound.Resolve(instance);
                    if (target == nullptr)
                        return;
                    auto data = property->Get<bool>(target);
                    auto checkbox = field->ChildAt(1)->As<UI::CheckBox>();
                    checkbox->SetChecked(data);
                })));
                return hb;
            };
            s_builders[StaticClass<String>()] = [](const String &label, PropertyInfo *property, void *instance, Params *params) -> Ref<UIElement>
            {
                if (auto *asset_params = dynamic_cast<ObjectAssetFieldParams *>(params); asset_params != nullptr)
                    return BuildObjectAssetField(label, property, instance, params, asset_params->_object_type, asset_params->_allow_none);
                if (property->Name() == "_texture_guid")
                    return BuildObjectAssetField(label, property, instance, params, Render::Texture2D::StaticType(), true);
                const BoundParams bound(params);
                auto hb = MakeRef<UI::HorizontalBox>();
                hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin(kDefaultLabelMargin);
                auto data = property->Get<String>(instance);
                auto input_block = hb->AddChild<UI::InputBlock>(data);
                input_block->GetSlotAs<UI::LinearSlot>().Margin({2.0f, 0.0f, 2.0f, 2.0f}).SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                        .FillRate(GetInputFillRate(3));
                input_block->_on_content_changed += [property, instance, bound](String content)
                {
                    bound.Set(property, instance, content);
                };
                auto *field = hb.get();
                hb->AddPropertyObserver(std::move(property->AddObserver(instance, [field, property, instance, bound](void *)
                {
                    void *target = bound.Resolve(instance);
                    if (target == nullptr)
                        return;
                    auto data = property->Get<String>(target);
                    auto input_x = field->ChildAt(1)->As<UI::InputBlock>();
                    input_x->SetContent(data, false);
                })));
                return hb;
            };
        }

        Ref<UIElement> CompositeBuilder::BuildPropertyElement(const String &label, PropertyInfo *property, void *instance, Params *params)
        {
            InitBuilders();
            if ((property->TypeName() == "Ailu::Guid" || property->TypeName() == "Guid") &&
                dynamic_cast<ObjectAssetFieldParams *>(params) != nullptr)
            {
                const auto *asset_params = static_cast<ObjectAssetFieldParams *>(params);
                return BuildGuidObjectAssetField(label, property, instance, params, asset_params->_object_type,
                                                 asset_params->_allow_none);
            }
            const Type *prop_type = property->GetType();
            auto it = s_builders.find(prop_type);
            if (it != s_builders.end())
            {
                return it->second(label, property, instance, params);
            }
            if (prop_type != nullptr && prop_type->IsEnum())
            {
                return BuildEnumField(label, property, instance, params);
            }
            LOG_WARNING("No UI builder for property type: {}", property->TypeName());
            return nullptr;
        }

        void CompositeBuilder::RegisterBuilder(const Type *type, Builder builder)
        {
            if (s_builders.find(type) != s_builders.end())
            {
                LOG_WARNING("CompositeBuilder: Replacing existing builder for type: {}", type->FullName());
            }
            s_builders[type] = std::move(builder);
        }
        Ref<UIElement> BuildRangeField(const String &label, f32 *data, f32 min, f32 max)
        {
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            auto slider = hb->AddChild<UI::Slider>();
            slider->GetSlotAs<UI::LinearSlot>().Margin({10.0f, 0.0f, 2.0f, 2.0f}).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            slider->_range = {min, max};
            slider->SetValue(*data, false);
            auto input_block = hb->AddChild<UI::InputBlock>(FormatNumericFieldValue(*data));
            input_block->GetSlotAs<UI::LinearSlot>().Margin({2.0f, 0.0f, 2.0f, 2.0f}).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.2f);
            slider->_on_value_change += [data, input_block](f32 v)
            {
                *data = v;
                input_block->As<UI::InputBlock>()->SetContent(FormatNumericFieldValue(v), false);
            };
            input_block->As<UI::InputBlock>()->_on_content_changed += [data, slider](String content)
            {
                if (auto value = ParseNumericFieldValue<f32>(content); value.has_value())
                {
                    *data = value.value();
                    slider->As<UI::Slider>()->SetValue(value.value(), false);
                }
            };
            return hb;
        }
        Ref<UIElement> BuildToggleField(const String &label, bool *data)
        {
            auto hb = MakeRef<UI::HorizontalBox>();
            hb->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            auto checkbox = hb->AddChild<UI::CheckBox>();
            checkbox->GetSlotAs<UI::LinearSlot>().Margin({10.0f, 0.0f, 2.0f, 2.0f}).CrossAlignment(UI::EAlignment::kRight)
                    .SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kAuto);
            checkbox->_on_click += [data](bool v)
            {
                *data = v;
            };
            return hb;
        }
        #pragma endregion
    }// namespace UI

}// namespace Ailu
