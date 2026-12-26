#include "Automation/AutomationReadModel.h"

#include "Assets/ScriptAsset.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Common/AssetSystem.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Render/2D/Sprite.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/Components/MeshComponents.h"
#include <cmath>
#include "Terrain/TerrainAsset.h"

#include <format>
#include <cctype>

namespace Ailu
{
    namespace Editor
    {
        String NormalizeTypeName(StringView full_name)
        {
            String result(full_name);
            size_t pos = 0;
            while ((pos = result.find("::", pos)) != String::npos)
            {
                result.replace(pos, 2, ".");
                ++pos;
            }
            return result;
        }

        String DenormalizeTypeName(StringView normalized_name)
        {
            String result(normalized_name);
            size_t pos = 0;
            while ((pos = result.find('.', pos)) != String::npos)
            {
                result.replace(pos, 1, "::");
                pos += 2;
            }
            return result;
        }

        const Type *FindAutomationType(StringView stable_type)
        {
            const String name = DenormalizeTypeName(stable_type);
            for (const auto *type : Type::GetAllTypes())
            {
                if (type->FullName() == name)
                    return type;
            }
            return nullptr;
        }

        String ComponentStableTypeName(ECS::ComponentTypeId type_id)
        {
            StringView name = ECS::GetComponentStableName(type_id);
            return name.empty() ? std::format("Ailu.ECS.Component_{}", type_id) : String(name);
        }

        AutomationValue ToAutomationValue(bool value) { return AutomationValue(value); }
        AutomationValue ToAutomationValue(i32 value) { return AutomationValue(value); }
        AutomationValue ToAutomationValue(u32 value) { return AutomationValue(value); }
        AutomationValue ToAutomationValue(i64 value) { return AutomationValue(value); }
        AutomationValue ToAutomationValue(u64 value) { return AutomationValue(value); }
        AutomationValue ToAutomationValue(f32 value) { return AutomationValue(value); }
        AutomationValue ToAutomationValue(f64 value) { return AutomationValue(value); }
        AutomationValue ToAutomationValue(const String &value) { return AutomationValue(value); }

        AutomationValue ToAutomationValue(const Vector2f &value)
        {
            AutomationArray array;
            array.emplace_back(AutomationValue(static_cast<f64>(value.x)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.y)));
            return AutomationValue(std::move(array));
        }

        AutomationValue ToAutomationValue(const Vector3f &value)
        {
            AutomationArray array;
            array.emplace_back(AutomationValue(static_cast<f64>(value.x)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.y)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.z)));
            return AutomationValue(std::move(array));
        }

        AutomationValue ToAutomationValue(const Vector4f &value)
        {
            AutomationArray array;
            array.emplace_back(AutomationValue(static_cast<f64>(value.x)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.y)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.z)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.w)));
            return AutomationValue(std::move(array));
        }

        AutomationValue ToAutomationValue(const Quaternion &value)
        {
            AutomationArray array;
            array.emplace_back(AutomationValue(static_cast<f64>(value.x)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.y)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.z)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.w)));
            return AutomationValue(std::move(array));
        }

        AutomationValue ToAutomationValue(const Color &value)
        {
            AutomationObject object;
            object.emplace("type", AutomationValue("color"));
            object.emplace("space", AutomationValue("srgb"));
            AutomationArray array;
            array.emplace_back(AutomationValue(static_cast<f64>(value.r)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.g)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.b)));
            array.emplace_back(AutomationValue(static_cast<f64>(value.a)));
            object.emplace("value", AutomationValue(std::move(array)));
            return AutomationValue(std::move(object));
        }

        AutomationValue ToAutomationValue(const Guid &value)
        {
            return AutomationValue(value.ToString());
        }

        // ---- AutomationValue -> C++ conversions ----
        bool ToBool(const AutomationValue &value, bool default_value)
        {
            return value.IsBool() ? value.AsBool() : default_value;
        }

        i64 ToInt(const AutomationValue &value, i64 default_value)
        {
            return value.IsNumber() ? value.AsInt() : default_value;
        }

        f32 ToFloat(const AutomationValue &value, f32 default_value)
        {
            return value.IsNumber() ? static_cast<f32>(value.AsFloat()) : default_value;
        }

        f64 ToDouble(const AutomationValue &value, f64 default_value)
        {
            return value.IsNumber() ? value.AsFloat() : default_value;
        }

        String ToString(const AutomationValue &value, const String &default_value)
        {
            return value.IsString() ? value.AsString() : default_value;
        }

        Vector2f ToVector2f(const AutomationValue &value, const Vector2f &default_value)
        {
            if (!value.IsArray())
                return default_value;
            const AutomationArray &array = value.AsArray();
            const auto at = [&array](size_t index, f32 fallback) -> f32
            {
                return index < array.size() && array[index].IsNumber() ? static_cast<f32>(array[index].AsFloat()) : fallback;
            };
            return Vector2f(at(0, default_value.x), at(1, default_value.y));
        }

        Vector3f ToVector3f(const AutomationValue &value, const Vector3f &default_value)
        {
            if (!value.IsArray())
                return default_value;
            const AutomationArray &array = value.AsArray();
            const auto at = [&array](size_t index, f32 fallback) -> f32
            {
                return index < array.size() && array[index].IsNumber() ? static_cast<f32>(array[index].AsFloat()) : fallback;
            };
            return Vector3f(at(0, default_value.x), at(1, default_value.y), at(2, default_value.z));
        }

        Vector4f ToVector4f(const AutomationValue &value, const Vector4f &default_value)
        {
            if (!value.IsArray())
                return default_value;
            const AutomationArray &array = value.AsArray();
            const auto at = [&array](size_t index, f32 fallback) -> f32
            {
                return index < array.size() && array[index].IsNumber() ? static_cast<f32>(array[index].AsFloat()) : fallback;
            };
            return Vector4f(at(0, default_value.x), at(1, default_value.y), at(2, default_value.z), at(3, default_value.w));
        }

        Quaternion ToQuaternion(const AutomationValue &value, const Quaternion &default_value)
        {
            if (!value.IsArray())
                return default_value;
            const AutomationArray &array = value.AsArray();
            const auto at = [&array](size_t index, f32 fallback) -> f32
            {
                return index < array.size() && array[index].IsNumber() ? static_cast<f32>(array[index].AsFloat()) : fallback;
            };
            return Quaternion(at(0, default_value.x), at(1, default_value.y), at(2, default_value.z), at(3, default_value.w));
        }

        Color ToColor(const AutomationValue &value, const Color &default_value)
        {
            if (value.IsObject())
            {
                const AutomationObject &object = value.AsObject();
                const auto value_it = object.find("value");
                if (value_it != object.end() && value_it->second.IsArray())
                {
                    const AutomationArray &array = value_it->second.AsArray();
                    const auto at = [&array](size_t index, f32 fallback) -> f32
                    {
                        return index < array.size() && array[index].IsNumber() ? static_cast<f32>(array[index].AsFloat()) : fallback;
                    };
                    return Color(at(0, default_value.r), at(1, default_value.g), at(2, default_value.b), at(3, default_value.a));
                }
                return default_value;
            }
            if (value.IsArray())
            {
                const AutomationArray &array = value.AsArray();
                const auto at = [&array](size_t index, f32 fallback) -> f32
                {
                    return index < array.size() && array[index].IsNumber() ? static_cast<f32>(array[index].AsFloat()) : fallback;
                };
                return Color(at(0, default_value.r), at(1, default_value.g), at(2, default_value.b), at(3, default_value.a));
            }
            return default_value;
        }

        // -----------------------------------------------------------------------
        // Component descriptors
        // -----------------------------------------------------------------------
        ComponentDescriptorRegistry &ComponentDescriptorRegistry::Get()
        {
            static ComponentDescriptorRegistry s_instance;
            return s_instance;
        }

        void ComponentDescriptorRegistry::Register(ComponentDescriptor &&desc)
        {
            if (desc._stable_type.empty() || Find(desc._stable_type) != nullptr)
                return;
            _indices.emplace(desc._stable_type, _descriptors.size());
            _descriptors.emplace_back(std::move(desc));
        }

        const ComponentDescriptor *ComponentDescriptorRegistry::Find(StringView stable_type) const
        {
            const auto it = _indices.find(String(stable_type));
            if (it == _indices.end())
                return nullptr;
            return &_descriptors[it->second];
        }

        namespace
        {
            template<typename TComp>
            void AddField(ComponentDescriptor &desc, StringView path, StringView display_name,
                          EAutomationValueType type, StringView category,
                          const std::function<AutomationValue(const TComp &)> &reader,
                          const std::function<bool(TComp &, const AutomationValue &)> &writer = nullptr,
                          Vector<String> enum_values = {});

            void AddCameraPhysicalFloatField(ComponentDescriptor &desc, StringView path, StringView display_name,
                                             f32 Render::PhysicalCameraSettings::*member)
            {
                AddField<ECS::CCamera>(desc, path, display_name, EAutomationValueType::kFloat, "Physical Camera",
                    [member](const ECS::CCamera &component)
                    {
                        return AutomationValue(component._camera.PhysicalSettings().*member);
                    },
                    [member](ECS::CCamera &component, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()))
                            return false;
                        Render::PhysicalCameraSettings settings = component._camera.PhysicalSettings();
                        settings.*member = static_cast<f32>(value.AsFloat());
                        component._camera.PhysicalSettings(settings);
                        return true;
                    });
            }

            void AddAutoExposureFloatField(ComponentDescriptor &desc, StringView path, StringView display_name,
                                           f32 Render::AutoExposureSettings::*member, f32 minimum, f32 maximum)
            {
                AddField<ECS::PostprocessVolumeComponent>(desc, path, display_name, EAutomationValueType::kFloat,
                    "Auto Exposure",
                    [member](const ECS::PostprocessVolumeComponent &component)
                    {
                        return AutomationValue(component._settings._auto_exposure.*member);
                    },
                    [member, minimum, maximum](ECS::PostprocessVolumeComponent &component,
                                               const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()))
                            return false;
                        component._settings._auto_exposure.*member = std::clamp(
                            static_cast<f32>(value.AsFloat()), minimum, maximum);
                        return true;
                    });
            }

            void AddDepthOfFieldFloatField(ComponentDescriptor &desc, StringView path, StringView display_name,
                                           f32 Render::DepthOfFieldSettings::*member, f32 minimum, f32 maximum)
            {
                AddField<ECS::PostprocessVolumeComponent>(desc, path, display_name, EAutomationValueType::kFloat,
                    "Depth of Field",
                    [member](const ECS::PostprocessVolumeComponent &component)
                    {
                        return AutomationValue(component._settings._depth_of_field.*member);
                    },
                    [member, minimum, maximum](ECS::PostprocessVolumeComponent &component,
                                               const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()))
                            return false;
                        component._settings._depth_of_field.*member = std::clamp(
                            static_cast<f32>(value.AsFloat()), minimum, maximum);
                        return true;
                    });
            }

            void AddColorGradingFloatField(ComponentDescriptor &desc, StringView path, StringView display_name,
                                           f32 Render::ColorGradingSettings::*member, f32 minimum, f32 maximum)
            {
                AddField<ECS::PostprocessVolumeComponent>(desc, path, display_name, EAutomationValueType::kFloat, "Color Grading",
                    [member](const ECS::PostprocessVolumeComponent &component)
                    {
                        return AutomationValue(component._settings._color_grading.*member);
                    }, [member, minimum, maximum](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()) ||
                            static_cast<f32>(value.AsFloat()) < minimum || static_cast<f32>(value.AsFloat()) > maximum)
                            return false;
                        component._settings._color_grading.*member = static_cast<f32>(value.AsFloat());
                        return true;
                    });
            }

            void AddColorGradingVectorField(ComponentDescriptor &desc, StringView path, StringView display_name,
                                            Vector3f Render::ColorGradingSettings::*member, f32 minimum, f32 maximum)
            {
                AddField<ECS::PostprocessVolumeComponent>(desc, path, display_name, EAutomationValueType::kVector, "Color Grading",
                    [member](const ECS::PostprocessVolumeComponent &component)
                    {
                        return ToAutomationValue(component._settings._color_grading.*member);
                    }, [member, minimum, maximum](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsArray() || value.AsArray().size() != 3)
                            return false;
                        for (const auto &channel : value.AsArray())
                        {
                            if (!channel.IsNumber() || !std::isfinite(channel.AsFloat()) ||
                                static_cast<f32>(channel.AsFloat()) < minimum || static_cast<f32>(channel.AsFloat()) > maximum)
                                return false;
                        }
                        component._settings._color_grading.*member = ToVector3f(value);
                        return true;
                    });
            }

            template<typename TComp>
            void AddField(ComponentDescriptor &desc, StringView path, StringView display_name,
                          EAutomationValueType type, StringView category,
                          const std::function<AutomationValue(const TComp &)> &reader,
                          const std::function<bool(TComp &, const AutomationValue &)> &writer,
                          Vector<String> enum_values)
            {
                ComponentFieldDesc field;
                field._path = path;
                field._display_name = display_name;
                field._value_type = type;
                field._category = category;
                field._enum_values = std::move(enum_values);
                field._editable = writer != nullptr;
                desc._fields.push_back(std::move(field));
                const String key(path);
                desc._readers.emplace(key, [reader](const void *instance) -> AutomationValue
                {
                    return reader(*static_cast<const TComp *>(instance));
                });
                if (writer != nullptr)
                {
                    desc._writers.emplace(key, [writer](void *instance, const AutomationValue &value) -> bool
                    {
                        return writer(*static_cast<TComp *>(instance), value);
                    });
                }
            }

            template<typename E>
            String EnumName(E value, std::initializer_list<std::pair<E, const char *>> names)
            {
                for (const auto &[candidate, name] : names)
                    if (candidate == value)
                        return String(name);
                return std::to_string(static_cast<i64>(value));
            }

            template<typename E>
            bool ParseEnumName(StringView name, std::initializer_list<std::pair<E, const char *>> names, E &out)
            {
                for (const auto &[candidate, candidate_name] : names)
                {
                    if (name == candidate_name)
                    {
                        out = candidate;
                        return true;
                    }
                }
                return false;
            }

            String Body2DTypeName(ECS::EBody2DType value)
            {
                return EnumName(value, {{ECS::EBody2DType::kStatic, "kStatic"},
                                        {ECS::EBody2DType::kKinematic, "kKinematic"},
                                        {ECS::EBody2DType::kDynamic, "kDynamic"}});
            }

            bool ParseBody2DType(StringView name, ECS::EBody2DType &out)
            {
                return ParseEnumName(name, {{ECS::EBody2DType::kStatic, "kStatic"},
                                            {ECS::EBody2DType::kKinematic, "kKinematic"},
                                            {ECS::EBody2DType::kDynamic, "kDynamic"}},
                                     out);
            }

            String SpriteBlendModeName(Render::ESpriteBlendMode value)
            {
                return EnumName(value, {{Render::ESpriteBlendMode::kAlpha, "kAlpha"},
                                        {Render::ESpriteBlendMode::kAdditive, "kAdditive"},
                                        {Render::ESpriteBlendMode::kMultiply, "kMultiply"},
                                        {Render::ESpriteBlendMode::kOpaque, "kOpaque"}});
            }

            bool ParseSpriteBlendMode(StringView name, Render::ESpriteBlendMode &out)
            {
                return ParseEnumName(name, {{Render::ESpriteBlendMode::kAlpha, "kAlpha"},
                                            {Render::ESpriteBlendMode::kAdditive, "kAdditive"},
                                            {Render::ESpriteBlendMode::kMultiply, "kMultiply"},
                                            {Render::ESpriteBlendMode::kOpaque, "kOpaque"}},
                                     out);
            }

            String CollisionPresetName(ECS::ECollisionPreset2D value)
            {
                return EnumName(value, {{ECS::ECollisionPreset2D::kDefault, "kDefault"},
                                        {ECS::ECollisionPreset2D::kPlayer, "kPlayer"},
                                        {ECS::ECollisionPreset2D::kEnemy, "kEnemy"},
                                        {ECS::ECollisionPreset2D::kWorldStatic, "kWorldStatic"},
                                        {ECS::ECollisionPreset2D::kWorldDynamic, "kWorldDynamic"},
                                        {ECS::ECollisionPreset2D::kProjectile, "kProjectile"},
                                        {ECS::ECollisionPreset2D::kTrigger, "kTrigger"},
                                        {ECS::ECollisionPreset2D::kPickup, "kPickup"},
                                        {ECS::ECollisionPreset2D::kCustom, "kCustom"}});
            }

            bool ParseCollisionPreset(StringView name, ECS::ECollisionPreset2D &out)
            {
                return ParseEnumName(name, {{ECS::ECollisionPreset2D::kDefault, "kDefault"},
                                            {ECS::ECollisionPreset2D::kPlayer, "kPlayer"},
                                            {ECS::ECollisionPreset2D::kEnemy, "kEnemy"},
                                            {ECS::ECollisionPreset2D::kWorldStatic, "kWorldStatic"},
                                            {ECS::ECollisionPreset2D::kWorldDynamic, "kWorldDynamic"},
                                            {ECS::ECollisionPreset2D::kProjectile, "kProjectile"},
                                            {ECS::ECollisionPreset2D::kTrigger, "kTrigger"},
                                            {ECS::ECollisionPreset2D::kPickup, "kPickup"},
                                            {ECS::ECollisionPreset2D::kCustom, "kCustom"}},
                                     out);
            }

            String ColliderShapeTypeName(ECS::ECollider2DShape value)
            {
                return EnumName(value, {{ECS::ECollider2DShape::kBox, "kBox"},
                                        {ECS::ECollider2DShape::kCircle, "kCircle"},
                                        {ECS::ECollider2DShape::kCapsule, "kCapsule"},
                                        {ECS::ECollider2DShape::kPolygon, "kPolygon"},
                                        {ECS::ECollider2DShape::kChain, "kChain"}});
            }

            bool ParseColliderShapeType(StringView name, ECS::ECollider2DShape &out)
            {
                return ParseEnumName(name, {{ECS::ECollider2DShape::kBox, "kBox"},
                                            {ECS::ECollider2DShape::kCircle, "kCircle"},
                                            {ECS::ECollider2DShape::kCapsule, "kCapsule"},
                                            {ECS::ECollider2DShape::kPolygon, "kPolygon"},
                                            {ECS::ECollider2DShape::kChain, "kChain"}},
                                     out);
            }

            AutomationValue ColliderShapeToValue(const ECS::ColliderShape2D &shape)
            {
                return AutomationValue(AutomationObject{
                    {"_type", AutomationValue(ColliderShapeTypeName(shape._type))},
                    {"_center", ToAutomationValue(shape._center)},
                    {"_rotation", AutomationValue(shape._rotation)},
                    {"_size", ToAutomationValue(shape._size)},
                    {"_radius", AutomationValue(shape._radius)},
                    {"_height", AutomationValue(shape._height)},
                    {"_is_trigger", AutomationValue(shape._is_trigger)},
                    {"_density", AutomationValue(shape._density)},
                    {"_friction", AutomationValue(shape._friction)},
                    {"_restitution", AutomationValue(shape._restitution)},
                    {"_layer", AutomationValue(static_cast<i32>(shape._layer))}});
            }

            bool ColliderShapeFromValue(const AutomationValue &value, ECS::ColliderShape2D &out)
            {
                if (!value.IsObject())
                    return false;
                const AutomationObject &object = value.AsObject();
                const auto type_it = object.find("_type");
                if (type_it == object.end() || !ParseColliderShapeType(type_it->second.AsString(), out._type))
                    return false;
                const auto read_vector2 = [&object](const char *key, Vector2f &destination)
                {
                    const auto it = object.find(key);
                    if (it == object.end())
                        return true;
                    if (!it->second.IsArray() || it->second.AsArray().size() != 2u)
                        return false;
                    destination = ToVector2f(it->second);
                    return true;
                };
                const auto read_float = [&object](const char *key, f32 &destination)
                {
                    const auto it = object.find(key);
                    if (it == object.end())
                        return true;
                    if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()))
                        return false;
                    destination = static_cast<f32>(it->second.AsFloat());
                    return true;
                };
                const auto read_bool = [&object](const char *key, bool &destination)
                {
                    const auto it = object.find(key);
                    if (it == object.end())
                        return true;
                    if (!it->second.IsBool())
                        return false;
                    destination = it->second.AsBool();
                    return true;
                };
                if (!read_vector2("_center", out._center) || !read_float("_rotation", out._rotation) ||
                    !read_vector2("_size", out._size) || !read_float("_radius", out._radius) ||
                    !read_float("_height", out._height) || !read_bool("_is_trigger", out._is_trigger) ||
                    !read_float("_density", out._density) || !read_float("_friction", out._friction) ||
                    !read_float("_restitution", out._restitution))
                    return false;
                if (const auto layer_it = object.find("_layer"); layer_it != object.end())
                {
                    if (!layer_it->second.IsInt() || layer_it->second.AsInt() < 0 || layer_it->second.AsInt() > 255)
                        return false;
                    out._layer = static_cast<u8>(layer_it->second.AsInt());
                }
                return true;
            }
        }// namespace

        void RegisterDefaultComponentDescriptors()
        {
            auto &registry = ComponentDescriptorRegistry::Get();
            if (registry.Find("Ailu.ECS.TransformComponent") != nullptr)
                return;

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.TransformComponent";
                desc._display_name = "Transform";
                AddField<ECS::TransformComponent>(desc, "_local_transform._position", "Position", EAutomationValueType::kVector, "Transform",
                                                  [](const ECS::TransformComponent &c) { return ToAutomationValue(c._local_transform._position); },
                                                  [](ECS::TransformComponent &c, const AutomationValue &v) { c.SetLocalPosition(ToVector3f(v)); return true; });
                AddField<ECS::TransformComponent>(desc, "_local_transform._rotation", "Rotation", EAutomationValueType::kQuaternion, "Transform",
                                                  [](const ECS::TransformComponent &c) { return ToAutomationValue(c._local_transform._rotation); },
                                                  [](ECS::TransformComponent &c, const AutomationValue &v) { c.SetLocalRotation(ToQuaternion(v)); return true; });
                AddField<ECS::TransformComponent>(desc, "_local_transform._scale", "Scale", EAutomationValueType::kVector, "Transform",
                                                  [](const ECS::TransformComponent &c) { return ToAutomationValue(c._local_transform._scale); },
                                                  [](ECS::TransformComponent &c, const AutomationValue &v) { c.SetLocalScale(ToVector3f(v)); return true; });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.TagComponent";
                desc._display_name = "Tag";
                AddField<ECS::TagComponent>(desc, "_name", "Name", EAutomationValueType::kString, "Core",
                                            [](const ECS::TagComponent &c) { return ToAutomationValue(c._name); },
                                            [](ECS::TagComponent &c, const AutomationValue &v) { c._name = ToString(v); return true; });
                AddField<ECS::TagComponent>(desc, "_tag", "Tag", EAutomationValueType::kString, "Core",
                                            [](const ECS::TagComponent &c) { return ToAutomationValue(c._tag); },
                                            [](ECS::TagComponent &c, const AutomationValue &v)
                                            {
                                                if (!v.IsString())
                                                    return false;
                                                c._tag = v.AsString();
                                                return true;
                                            });
                registry.Register(std::move(desc));
            }


            {
                ComponentDescriptor desc;
                desc._stable_type = ECS::StaticMeshComponent::StaticTypeName();
                desc._display_name = "Static Mesh";
                ComponentFieldDesc mesh_field;
                mesh_field._path = "_mesh_guid";
                mesh_field._display_name = "Mesh";
                mesh_field._value_type = EAutomationValueType::kGuid;
                mesh_field._category = "Rendering";
                desc._fields.push_back(std::move(mesh_field));
                desc._readers.emplace("_mesh_guid", [](const void *instance)
                {
                    return AutomationValue(static_cast<const ECS::StaticMeshComponent *>(instance)->_mesh_guid.ToString());
                });
                desc._writers.emplace("_mesh_guid", [](void *instance, const AutomationValue &value)
                {
                    if (!instance || !value.IsString())
                        return false;
                    const auto &previous = *static_cast<const ECS::StaticMeshComponent *>(instance);
                    const bool needs_default_materials = previous._p_mats.empty() && previous._material_guids.empty();
                    Guid guid = Guid::EmptyGuid();
                    Ref<Render::Mesh> mesh;
                    Vector<Ref<Render::Material>> materials;
                    Vector<Guid> material_guids;
                    if (!value.AsString().empty())
                    {
                        guid = Guid(value.AsString());
                        if (!guid.IsValid() || guid.IsEmpty() || guid.ToString().size() != 36u)
                            return false;
                        auto &resources = AssetSystem::Get();
                        const auto asset = resources.Database().Find(guid);
                        if (!asset || asset->_type != Render::Mesh::StaticType())
                            return false;
                        const auto handle = resources.GetHandle<Render::Mesh>(guid);
                        const auto demand = resources.PinAsset(guid);
                        mesh = handle.ResolveMutableSnapshot();
                        if (!mesh || resources.GetAssetRegistry().GetState(handle) != EAssetLoadState::kReady)
                            mesh = resources.LoadSnapshot<Render::Mesh>(guid);
                        const auto current = resources.Database().Find(guid);
                        // Loading can create the registry slot, so reacquire the handle after the load.
                        const auto current_handle = resources.GetHandle<Render::Mesh>(guid);
                        if (!mesh || !current || current->_type != Render::Mesh::StaticType() ||
                            current_handle.Resolve().get() != mesh.get() || resources.GetAssetRegistry().GetState(current_handle) != EAssetLoadState::kReady ||
                            mesh->SubmeshCount() == 0 || mesh->GetVertexCount() == 0 ||
                            mesh->BoundBox().size() != static_cast<size_t>(mesh->SubmeshCount()) + 1u)
                            return false;
                        for (const auto &bounds : mesh->BoundBox())
                            for (u16 axis = 0; axis < 3; ++axis)
                                if (!std::isfinite(bounds._min[axis]) || !std::isfinite(bounds._max[axis]) ||
                                    bounds._min[axis] > bounds._max[axis])
                                    return false;
                        for (u16 slot = 0; needs_default_materials && slot < mesh->SubmeshCount(); ++slot)
                        {
                            Ref<Render::Material> material;
                            for (const auto &imported : mesh->GetCacheMaterials())
                            {
                                if (imported._slot != slot)
                                    continue;
                                if (!imported._asset_guid.IsEmpty())
                                    material = resources.GetHandle<Render::Material>(imported._asset_guid).ResolveMutableSnapshot();
                                if (material)
                                    break;
                                const String local_id = Render::GetImportedMaterialLocalId(imported);
                                for (const auto &child_guid : resources.Database().Children(guid))
                                {
                                    const auto child = resources.Database().Find(child_guid);
                                    if (child && child->_sub_asset && child->_type == Render::Material::StaticType() &&
                                        child->_sub_asset->_local_id == local_id)
                                    {
                                        material = resources.GetHandle<Render::Material>(child_guid).ResolveMutableSnapshot();
                                        break;
                                    }
                                }
                                break;
                            }
                            if (!material)
                                material = Render::Material::s_checker.lock();
                            if (!material)
                                material = resources.LoadSnapshot<Render::Material>("engine://Materials/M_Default.alasset");
                            if (!material)
                                return false;
                            material_guids.push_back(resources.GetAssetGuid(material.get()));
                            materials.push_back(std::move(material));
                        }
                    }
                    Vector<AABB> bounds;
                    if (mesh)
                        bounds.resize(mesh->SubmeshCount() + 1u);
                    auto &component = *static_cast<ECS::StaticMeshComponent *>(instance);
                    component._mesh_guid = std::move(guid);
                    component._p_mesh = std::move(mesh);
                    if (needs_default_materials && component._p_mesh)
                    {
                        component._material_guids = std::move(material_guids);
                        component._p_mats = std::move(materials);
                    }
                    component._transformed_aabbs = std::move(bounds);
                    component._cached_bounds_mesh = nullptr;
                    return true;
                });
                ComponentFieldDesc materials_field;
                materials_field._path = "_material_guids";
                materials_field._display_name = "Materials";
                materials_field._value_type = EAutomationValueType::kArray;
                materials_field._category = "Rendering";
                desc._fields.push_back(std::move(materials_field));
                desc._readers.emplace("_material_guids", [](const void *instance)
                {
                    AutomationArray values;
                    for (const auto &guid : static_cast<const ECS::StaticMeshComponent *>(instance)->_material_guids)
                        values.emplace_back(AutomationValue(guid.ToString()));
                    return AutomationValue(std::move(values));
                });
                desc._writers.emplace("_material_guids", [](void *instance, const AutomationValue &value)
                {
                    if (!instance || !value.IsArray() || value.AsArray().size() > 64u)
                        return false;
                    auto &resources = AssetSystem::Get();
                    Vector<Guid> guids;
                    Vector<Ref<Render::Material>> materials;
                    for (const auto &item : value.AsArray())
                    {
                        if (!item.IsString())
                            return false;
                        Guid guid = Guid::EmptyGuid();
                        Ref<Render::Material> material;
                        if (!item.AsString().empty())
                        {
                            guid = Guid(item.AsString());
                            if (!guid.IsValid() || guid.IsEmpty() || guid.ToString().size() != 36u)
                                return false;
                            const auto asset = resources.Database().Find(guid);
                            if (!asset || asset->_type != Render::Material::StaticType())
                                return false;
                            const auto handle = resources.GetHandle<Render::Material>(guid);
                            material = handle.ResolveMutableSnapshot();
                            if (!material || resources.GetAssetRegistry().GetState(handle) != EAssetLoadState::kReady)
                                material = resources.LoadSnapshot<Render::Material>(guid);
                            const auto current = resources.Database().Find(guid);
                            const auto current_handle = resources.GetHandle<Render::Material>(guid);
                            if (!material || !current || current->_type != Render::Material::StaticType() ||
                                current_handle.Resolve().get() != material.get() ||
                                resources.GetAssetRegistry().GetState(current_handle) != EAssetLoadState::kReady)
                                return false;
                        }
                        guids.push_back(std::move(guid));
                        materials.push_back(std::move(material));
                    }
                    auto &component = *static_cast<ECS::StaticMeshComponent *>(instance);
                    component._material_guids = std::move(guids);
                    component._p_mats = std::move(materials);
                    return true;
                });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.LightComponent";
                desc._display_name = "Light";
                AddField<ECS::LightComponent>(desc, "_type", "Light Type", EAutomationValueType::kEnum, "Light",
                                              [](const ECS::LightComponent &c) { return AutomationValue(EnumValueName(c._type, "Ailu::ECS::ELightType")); },
                                              [](ECS::LightComponent &c, const AutomationValue &v)
                                              {
                                                  const String name = ToString(v);
                                                  if (name == "kPoint") c._type = ECS::ELightType::kPoint;
                                                  else if (name == "kSpot") c._type = ECS::ELightType::kSpot;
                                                  else if (name == "kArea") c._type = ECS::ELightType::kArea;
                                                  else c._type = ECS::ELightType::kDirectional;
                                                  return true;
                                              },
                                              {"kDirectional", "kPoint", "kSpot", "kArea"});
                AddField<ECS::LightComponent>(desc, "_light._light_color", "Light Color", EAutomationValueType::kColor, "Light",
                                              [](const ECS::LightComponent &c) { return ToAutomationValue(c._light._light_color); },
                                              [](ECS::LightComponent &c, const AutomationValue &v)
                                              {
                                                  c._light._light_color = ToColor(v);
                                                  c._light._light_color.a = 1.0f;
                                                  return true;
                                              });
                AddField<ECS::LightComponent>(desc, "_light._use_color_temperature", "Use Color Temperature",
                    EAutomationValueType::kBool, "Light",
                    [](const ECS::LightComponent &c) { return ToAutomationValue(c._light._use_color_temperature); },
                    [](ECS::LightComponent &c, const AutomationValue &v)
                    {
                        c._light._use_color_temperature = ToBool(v);
                        return true;
                    });
                AddField<ECS::LightComponent>(desc, "_light._color_temperature_kelvin", "Color Temperature (K)",
                    EAutomationValueType::kFloat, "Light",
                    [](const ECS::LightComponent &c) { return AutomationValue(c._light._color_temperature_kelvin); },
                    [](ECS::LightComponent &c, const AutomationValue &v)
                    {
                        if (!v.IsNumber() || !std::isfinite(v.AsFloat()))
                            return false;
                        c._light._color_temperature_kelvin = std::clamp(static_cast<f32>(v.AsFloat()), 1000.0f, 40000.0f);
                        return true;
                    });
                AddField<ECS::LightComponent>(desc, "_light._intensity", "Intensity", EAutomationValueType::kFloat,
                    "Light", [](const ECS::LightComponent &c) { return AutomationValue(c._light._intensity); },
                    [](ECS::LightComponent &c, const AutomationValue &v)
                    {
                        if (!v.IsNumber() || !std::isfinite(v.AsFloat()) || v.AsFloat() < 0.0)
                            return false;
                        c._light._intensity = static_cast<f32>(v.AsFloat());
                        return true;
                    });
                AddField<ECS::LightComponent>(desc, "_light._intensity_unit", "Intensity Unit", EAutomationValueType::kEnum,
                    "Light", [](const ECS::LightComponent &c)
                    {
                        return AutomationValue(EnumValueName(c._light._intensity_unit,
                            "Ailu::ECS::ELightIntensityUnit"));
                    },
                    [](ECS::LightComponent &c, const AutomationValue &v)
                    {
                        const String name = ToString(v);
                        if (name == "kCandela") c._light._intensity_unit = ECS::ELightIntensityUnit::kCandela;
                        else if (name == "kLumen") c._light._intensity_unit = ECS::ELightIntensityUnit::kLumen;
                        else if (name == "kLux") c._light._intensity_unit = ECS::ELightIntensityUnit::kLux;
                        else if (name == "kWatt") c._light._intensity_unit = ECS::ELightIntensityUnit::kWatt;
                        else if (name == "kWattPerSquareMeter") c._light._intensity_unit = ECS::ELightIntensityUnit::kWattPerSquareMeter;
                        else if (name == "kUnitlessLegacy") c._light._intensity_unit = ECS::ELightIntensityUnit::kUnitlessLegacy;
                        else return false;
                        return true;
                    }, {"kCandela", "kLumen", "kLux", "kWatt", "kWattPerSquareMeter", "kUnitlessLegacy"});
                AddField<ECS::LightComponent>(desc, "_light._range", "Range", EAutomationValueType::kFloat, "Light",
                    [](const ECS::LightComponent &c) { return AutomationValue(c._light._range); },
                    [](ECS::LightComponent &c, const AutomationValue &v)
                    {
                        if (!v.IsNumber() || !std::isfinite(v.AsFloat()) || v.AsFloat() < 0.0)
                            return false;
                        c._light._range = static_cast<f32>(v.AsFloat());
                        return true;
                    });
                AddField<ECS::LightComponent>(desc, "_light._angular_radius", "Angular Radius", EAutomationValueType::kFloat, "Light",
                    [](const ECS::LightComponent &c) { return AutomationValue(c._light._angular_radius); },
                    [](ECS::LightComponent &c, const AutomationValue &v)
                    {
                        if (!v.IsNumber() || !std::isfinite(v.AsFloat()) || v.AsFloat() < 0.0 || v.AsFloat() > 5.0)
                            return false;
                        c._light._angular_radius = static_cast<f32>(v.AsFloat());
                        return true;
                    });
                AddField<ECS::LightComponent>(desc, "_shadow._is_cast_shadow", "Cast Shadow", EAutomationValueType::kBool, "Light",
                                              [](const ECS::LightComponent &c) { return ToAutomationValue(c._shadow._is_cast_shadow); },
                                              [](ECS::LightComponent &c, const AutomationValue &v) { c._shadow._is_cast_shadow = ToBool(v); return true; });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.CCamera";
                desc._display_name = "Camera";
                AddField<ECS::CCamera>(desc, "_camera._anti_aliasing", "AA Mode", EAutomationValueType::kInteger,
                    "Camera", [](const ECS::CCamera &c)
                    {
                        return ToAutomationValue(static_cast<i32>(c._camera._anti_aliasing));
                    },
                    [](ECS::CCamera &c, const AutomationValue &value)
                    {
                        if (!value.IsInt() || value.AsInt() < 0 || value.AsInt() > 2) return false;
                        c._camera._anti_aliasing = static_cast<Render::EAntiAliasing>(value.AsInt());
                        c._camera.MarkTemporalHistoryReset();
                        return true;
                    });
                AddField<ECS::CCamera>(desc, "_camera._fov_h", "FOV", EAutomationValueType::kFloat, "Camera",
                                       [](const ECS::CCamera &c) { return ToAutomationValue(c._camera.VerticalFov()); },
                                       [](ECS::CCamera &c, const AutomationValue &v)
                                       {
                                           c._camera.VerticalFov(ToFloat(v));
                                           return true;
                                       });
                AddCameraPhysicalFloatField(desc, "physical_settings.sensor_width_mm", "Sensor Width (mm)",
                    &Render::PhysicalCameraSettings::_sensor_width_mm);
                AddCameraPhysicalFloatField(desc, "physical_settings.sensor_height_mm", "Sensor Height (mm)",
                    &Render::PhysicalCameraSettings::_sensor_height_mm);
                AddCameraPhysicalFloatField(desc, "physical_settings.focal_length_mm", "Focal Length (mm)",
                    &Render::PhysicalCameraSettings::_focal_length_mm);
                AddCameraPhysicalFloatField(desc, "physical_settings.aperture_f_number", "Aperture (f/)",
                    &Render::PhysicalCameraSettings::_aperture_f_number);
                AddCameraPhysicalFloatField(desc, "physical_settings.shutter_seconds", "Shutter (seconds)",
                    &Render::PhysicalCameraSettings::_shutter_seconds);
                AddCameraPhysicalFloatField(desc, "physical_settings.iso", "ISO",
                    &Render::PhysicalCameraSettings::_iso);
                AddCameraPhysicalFloatField(desc, "physical_settings.focus_distance_m", "Focus Distance (m)",
                    &Render::PhysicalCameraSettings::_focus_distance_m);
                AddCameraPhysicalFloatField(desc, "physical_settings.exposure_compensation_ev",
                    "Exposure Compensation (EV)", &Render::PhysicalCameraSettings::_exposure_compensation_ev);
                AddField<ECS::CCamera>(desc, "physical_settings.lens_projection_mode", "Lens Projection",
                    EAutomationValueType::kEnum, "Physical Camera",
                    [](const ECS::CCamera &component)
                    {
                        return AutomationValue(EnumValueName(component._camera.PhysicalSettings()._lens_projection_mode,
                            "Ailu::Render::ELensProjectionMode"));
                    },
                    [](ECS::CCamera &component, const AutomationValue &value)
                    {
                        if (!value.IsString())
                            return false;
                        Render::PhysicalCameraSettings settings = component._camera.PhysicalSettings();
                        if (value.AsString() == "kLegacyFov")
                            settings._lens_projection_mode = Render::ELensProjectionMode::kLegacyFov;
                        else if (value.AsString() == "kPhysicalFocalLength")
                            settings._lens_projection_mode = Render::ELensProjectionMode::kPhysicalFocalLength;
                        else
                            return false;
                        component._camera.PhysicalSettings(settings);
                        return true;
                    }, {"kLegacyFov", "kPhysicalFocalLength"});
                AddField<ECS::CCamera>(desc, "physical_settings.exposure_mode", "Exposure Mode",
                    EAutomationValueType::kEnum, "Physical Camera",
                    [](const ECS::CCamera &component)
                    {
                        return AutomationValue(EnumValueName(component._camera.PhysicalSettings()._exposure_mode,
                            "Ailu::Render::EExposureMode"));
                    },
                    [](ECS::CCamera &component, const AutomationValue &value)
                    {
                        if (!value.IsString())
                            return false;
                        constexpr std::array<StringView, 6> kModeNames = {"kLegacyManual", "kManualPhysical", "kAuto",
                            "kAperturePriority", "kShutterPriority", "kAutoISO"};
                        const auto it = std::find(kModeNames.begin(), kModeNames.end(), value.AsString());
                        if (it == kModeNames.end())
                            return false;
                        Render::PhysicalCameraSettings settings = component._camera.PhysicalSettings();
                        settings._exposure_mode = static_cast<Render::EExposureMode>(it - kModeNames.begin());
                        component._camera.PhysicalSettings(settings);
                        return true;
                    }, {"kLegacyManual", "kManualPhysical", "kAuto", "kAperturePriority", "kShutterPriority",
                        "kAutoISO"});
                AddField<ECS::CCamera>(desc, "_camera._type", "Projection Type",
                    EAutomationValueType::kInteger, "Camera",
                    [](const ECS::CCamera &c)
                    {
                        return ToAutomationValue(static_cast<i32>(c._camera.Type()));
                    },
                    [](ECS::CCamera &c, const AutomationValue &value)
                    {
                        if (!value.IsInt() || value.AsInt() < 0 || value.AsInt() > 1)
                            return false;
                        c._camera.Type(static_cast<Render::ECameraType>(value.AsInt()));
                        c._camera.MarkDirty();
                        c._camera.RecalculateMatrix();
                        return true;
                    });
                AddField<ECS::CCamera>(desc, "_camera._size", "Orthographic Size",
                    EAutomationValueType::kFloat, "Camera",
                    [](const ECS::CCamera &c) { return ToAutomationValue(c._camera.Size()); },
                    [](ECS::CCamera &c, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()) || value.AsFloat() <= 0.0)
                            return false;
                        c._camera.Size(static_cast<f32>(value.AsFloat()));
                        c._camera.MarkDirty();
                        c._camera.RecalculateMatrix();
                        return true;
                    });
                AddField<ECS::CCamera>(desc, "_camera._near_clip", "Near",
                    EAutomationValueType::kFloat, "Camera",
                    [](const ECS::CCamera &c) { return ToAutomationValue(c._camera.Near()); },
                    [](ECS::CCamera &c, const AutomationValue &v)
                    {
                        c._camera.Near(ToFloat(v));
                        return true;
                    });
                AddField<ECS::CCamera>(desc, "_camera._far_clip", "Far",
                    EAutomationValueType::kFloat, "Camera",
                    [](const ECS::CCamera &c) { return ToAutomationValue(c._camera.Far()); },
                    [](ECS::CCamera &c, const AutomationValue &v)
                    {
                        c._camera.Far(ToFloat(v));
                        return true;
                    });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.TerrainComponent";
                desc._display_name = "Terrain";
                AddField<ECS::TerrainComponent>(desc, "_terrain_guid", "Terrain Asset", EAutomationValueType::kGuid,
                    "Terrain", [](const ECS::TerrainComponent &component) { return ToAutomationValue(component._terrain.GetGuid()); },
                    [](ECS::TerrainComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsString())
                            return false;
                        const String text = value.AsString();
                        if (!text.empty())
                        {
                            if (text.size() != 36u)
                                return false;
                            for (size_t index = 0u; index < text.size(); ++index)
                            {
                                const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                                if (separator ? text[index] != '-' : !std::isxdigit(static_cast<unsigned char>(text[index])))
                                    return false;
                            }
                        }
                        const Guid guid(text);
                        if (guid.IsEmpty())
                        {
                            component._terrain.Reset();
                            return true;
                        }
                        if (!guid.IsValid() || !AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid))
                            return false;
                        AssetRef<TerrainAsset> reference;
                        reference.SetGuid(guid);
                        if (!reference.IsResolved())
                            return false;
                        component._terrain = std::move(reference);
                        return true;
                    });
                AddField<ECS::TerrainComponent>(desc, "_lod_error", "LOD Error", EAutomationValueType::kFloat,
                    "Terrain", [](const ECS::TerrainComponent &component) { return AutomationValue(component._lod_error); },
                    [](ECS::TerrainComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()) || value.AsFloat() <= 0.0 || value.AsFloat() > 1000.0)
                            return false;
                        component._lod_error = static_cast<f32>(value.AsFloat());
                        return true;
                    });
                AddField<ECS::TerrainComponent>(desc, "_cast_shadow", "Cast Shadow", EAutomationValueType::kBool,
                    "Terrain", [](const ECS::TerrainComponent &component) { return AutomationValue(component._cast_shadow); },
                    [](ECS::TerrainComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        component._cast_shadow = value.AsBool();
                        return true;
                    });
                AddField<ECS::TerrainComponent>(desc, "_enable_collision", "Enable Collision", EAutomationValueType::kBool,
                    "Terrain", [](const ECS::TerrainComponent &component) { return AutomationValue(component._enable_collision); },
                    [](ECS::TerrainComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        component._enable_collision = value.AsBool();
                        return true;
                    });
                AddField<ECS::TerrainComponent>(desc, "_visible", "Visible", EAutomationValueType::kBool,
                    "Terrain", [](const ECS::TerrainComponent &component) { return AutomationValue(component._visible); },
                    [](ECS::TerrainComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        component._visible = value.AsBool();
                        return true;
                    });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.SpriteRendererComponent";
                desc._display_name = "Sprite Renderer";
                AddField<ECS::SpriteRendererComponent>(desc, "_sprite_guid", "Sprite", EAutomationValueType::kGuid,
                    "Sprite", [](const ECS::SpriteRendererComponent &c) { return ToAutomationValue(c._sprite_guid); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        const Guid guid(ToString(value));
                        if (guid.IsEmpty())
                        {
                            c.SetSprite({}, nullptr);
                            return true;
                        }
                        if (!guid.IsValid())
                            return false;
                        Ref<Render::Sprite> sprite = AssetSystem::Get().LoadSnapshot<Render::Sprite>(guid);
                        if (sprite == nullptr)
                            return false;
                        c.SetSprite(guid, sprite);
                        return true;
                    });
                AddField<ECS::SpriteRendererComponent>(desc, "_material_guid", "Material", EAutomationValueType::kGuid,
                    "Sprite", [](const ECS::SpriteRendererComponent &c) { return ToAutomationValue(c._material_guid); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        const Guid guid(ToString(value));
                        if (guid.IsEmpty())
                        {
                            c.SetMaterial({}, nullptr);
                            return true;
                        }
                        if (!guid.IsValid())
                            return false;
                        Ref<Render::Material> material = AssetSystem::Get().LoadSnapshot<Render::Material>(guid);
                        if (material == nullptr)
                            return false;
                        c.SetMaterial(guid, material);
                        return true;
                    });
                AddField<ECS::SpriteRendererComponent>(desc, "_color", "Color", EAutomationValueType::kColor, "Sprite",
                    [](const ECS::SpriteRendererComponent &c) { return ToAutomationValue(c._color); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        c._color = ToColor(value);
                        return true;
                    });
                AddField<ECS::SpriteRendererComponent>(desc, "_sorting_layer", "Sorting Layer",
                    EAutomationValueType::kInteger, "Sprite",
                    [](const ECS::SpriteRendererComponent &c) { return AutomationValue(static_cast<i32>(c._sorting_layer)); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsInt() || value.AsInt() < -32768 || value.AsInt() > 32767)
                            return false;
                        c._sorting_layer = static_cast<i16>(value.AsInt());
                        return true;
                    });
                AddField<ECS::SpriteRendererComponent>(desc, "_order_in_layer", "Order In Layer",
                    EAutomationValueType::kInteger, "Sprite",
                    [](const ECS::SpriteRendererComponent &c) { return AutomationValue(c._order_in_layer); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsInt())
                            return false;
                        c._order_in_layer = static_cast<i32>(value.AsInt());
                        return true;
                    });
                AddField<ECS::SpriteRendererComponent>(desc, "_blend_mode", "Blend Mode", EAutomationValueType::kEnum,
                    "Sprite",
                    [](const ECS::SpriteRendererComponent &c) { return AutomationValue(SpriteBlendModeName(c._blend_mode)); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        Render::ESpriteBlendMode mode = Render::ESpriteBlendMode::kAlpha;
                        if (!ParseSpriteBlendMode(value.AsString(), mode))
                            return false;
                        c._blend_mode = mode;
                        return true;
                    },
                    {"kAlpha", "kAdditive", "kMultiply", "kOpaque"});
                AddField<ECS::SpriteRendererComponent>(desc, "_flip_x", "Flip X", EAutomationValueType::kBool, "Sprite",
                    [](const ECS::SpriteRendererComponent &c) { return AutomationValue(c._flip_x); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        c._flip_x = value.AsBool();
                        return true;
                    });
                AddField<ECS::SpriteRendererComponent>(desc, "_flip_y", "Flip Y", EAutomationValueType::kBool, "Sprite",
                    [](const ECS::SpriteRendererComponent &c) { return AutomationValue(c._flip_y); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        c._flip_y = value.AsBool();
                        return true;
                    });
                AddField<ECS::SpriteRendererComponent>(desc, "_visible", "Visible", EAutomationValueType::kBool, "Sprite",
                    [](const ECS::SpriteRendererComponent &c) { return AutomationValue(c._visible); },
                    [](ECS::SpriteRendererComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        c._visible = value.AsBool();
                        return true;
                    });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.ScriptComponent";
                desc._display_name = "Script";
                AddField<ECS::ScriptComponent>(desc, "_script_asset", "Script Asset", EAutomationValueType::kGuid,
                    "Scripting",
                    [](const ECS::ScriptComponent &c) { return ToAutomationValue(c._script_asset); },
                    [](ECS::ScriptComponent &c, const AutomationValue &value)
                    {
                        const Guid guid(ToString(value));
                        if (guid.IsEmpty())
                        {
                            c._script_asset = Guid::EmptyGuid();
                            return true;
                        }
                        if (!guid.IsValid() || AssetSystem::Get().LoadSnapshot<ScriptAsset>(guid) == nullptr)
                            return false;
                        c._script_asset = guid;
                        return true;
                    });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.RigidBody2DComponent";
                desc._display_name = "Rigid Body 2D";
                AddField<ECS::RigidBody2DComponent>(desc, "_type", "Body Type", EAutomationValueType::kEnum, "Rigid Body 2D",
                    [](const ECS::RigidBody2DComponent &c) { return AutomationValue(Body2DTypeName(c._type)); },
                    [](ECS::RigidBody2DComponent &c, const AutomationValue &value)
                    {
                        ECS::EBody2DType type = ECS::EBody2DType::kDynamic;
                        if (!ParseBody2DType(value.AsString(), type))
                            return false;
                        c._type = type;
                        return true;
                    },
                    {"kStatic", "kKinematic", "kDynamic"});
                AddField<ECS::RigidBody2DComponent>(desc, "_gravity_scale", "Gravity Scale", EAutomationValueType::kFloat,
                    "Rigid Body 2D",
                    [](const ECS::RigidBody2DComponent &c) { return AutomationValue(c._gravity_scale); },
                    [](ECS::RigidBody2DComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()))
                            return false;
                        c._gravity_scale = static_cast<f32>(value.AsFloat());
                        return true;
                    });
                AddField<ECS::RigidBody2DComponent>(desc, "_linear_damping", "Linear Damping",
                    EAutomationValueType::kFloat, "Rigid Body 2D",
                    [](const ECS::RigidBody2DComponent &c) { return AutomationValue(c._linear_damping); },
                    [](ECS::RigidBody2DComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()) || value.AsFloat() < 0.0)
                            return false;
                        c._linear_damping = static_cast<f32>(value.AsFloat());
                        return true;
                    });
                AddField<ECS::RigidBody2DComponent>(desc, "_angular_damping", "Angular Damping",
                    EAutomationValueType::kFloat, "Rigid Body 2D",
                    [](const ECS::RigidBody2DComponent &c) { return AutomationValue(c._angular_damping); },
                    [](ECS::RigidBody2DComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()) || value.AsFloat() < 0.0)
                            return false;
                        c._angular_damping = static_cast<f32>(value.AsFloat());
                        return true;
                    });
                AddField<ECS::RigidBody2DComponent>(desc, "_fixed_rotation", "Fixed Rotation", EAutomationValueType::kBool,
                    "Rigid Body 2D",
                    [](const ECS::RigidBody2DComponent &c) { return AutomationValue(c._fixed_rotation); },
                    [](ECS::RigidBody2DComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        c._fixed_rotation = value.AsBool();
                        return true;
                    });
                AddField<ECS::RigidBody2DComponent>(desc, "_continuous", "Continuous", EAutomationValueType::kBool,
                    "Rigid Body 2D",
                    [](const ECS::RigidBody2DComponent &c) { return AutomationValue(c._continuous); },
                    [](ECS::RigidBody2DComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        c._continuous = value.AsBool();
                        return true;
                    });
                AddField<ECS::RigidBody2DComponent>(desc, "_allow_sleep", "Allow Sleep", EAutomationValueType::kBool,
                    "Rigid Body 2D",
                    [](const ECS::RigidBody2DComponent &c) { return AutomationValue(c._allow_sleep); },
                    [](ECS::RigidBody2DComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        c._allow_sleep = value.AsBool();
                        return true;
                    });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.Collider2DComponent";
                desc._display_name = "Collider 2D";
                AddField<ECS::Collider2DComponent>(desc, "_preset", "Collision Preset", EAutomationValueType::kEnum,
                    "Collider 2D",
                    [](const ECS::Collider2DComponent &c) { return AutomationValue(CollisionPresetName(c._preset)); },
                    [](ECS::Collider2DComponent &c, const AutomationValue &value)
                    {
                        ECS::ECollisionPreset2D preset = ECS::ECollisionPreset2D::kDefault;
                        if (!ParseCollisionPreset(value.AsString(), preset))
                            return false;
                        c._preset = preset;
                        c._collision_profile = ECS::MakeCollisionProfile2D(preset);
                        return true;
                    },
                    {"kDefault", "kPlayer", "kEnemy", "kWorldStatic", "kWorldDynamic", "kProjectile", "kTrigger",
                     "kPickup", "kCustom"});
                AddField<ECS::Collider2DComponent>(desc, "_shapes", "Shapes", EAutomationValueType::kArray,
                    "Collider 2D",
                    [](const ECS::Collider2DComponent &c)
                    {
                        AutomationArray shapes;
                        for (const ECS::ColliderShape2D &shape : c._shapes)
                            shapes.emplace_back(ColliderShapeToValue(shape));
                        return AutomationValue(std::move(shapes));
                    },
                    [](ECS::Collider2DComponent &c, const AutomationValue &value)
                    {
                        if (!value.IsArray())
                            return false;
                        Vector<ECS::ColliderShape2D> shapes;
                        shapes.reserve(value.AsArray().size());
                        for (const AutomationValue &entry : value.AsArray())
                        {
                            ECS::ColliderShape2D shape;
                            if (!ColliderShapeFromValue(entry, shape))
                                return false;
                            shapes.emplace_back(shape);
                        }
                        c._shapes = std::move(shapes);
                        return true;
                    });
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.PostprocessVolumeComponent";
                desc._display_name = "Postprocess Volume";
                AddField<ECS::PostprocessVolumeComponent>(desc, "_settings._color_grading._enabled", "Color Grading Enabled",
                    EAutomationValueType::kBool, "Color Grading", [](const ECS::PostprocessVolumeComponent &component)
                    {
                        return AutomationValue(component._settings._color_grading._enabled);
                    }, [](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        component._settings._color_grading._enabled = value.AsBool();
                        return true;
                    });
                AddColorGradingFloatField(desc, "_settings._color_grading._temperature", "Temperature",
                    &Render::ColorGradingSettings::_temperature, -100.0f, 100.0f);
                AddColorGradingFloatField(desc, "_settings._color_grading._tint", "Tint",
                    &Render::ColorGradingSettings::_tint, -100.0f, 100.0f);
                AddColorGradingVectorField(desc, "_settings._color_grading._color_filter", "Color Filter",
                    &Render::ColorGradingSettings::_color_filter, 0.0f, 4.0f);
                AddColorGradingFloatField(desc, "_settings._color_grading._saturation", "Saturation",
                    &Render::ColorGradingSettings::_saturation, 0.0f, 2.0f);
                AddColorGradingFloatField(desc, "_settings._color_grading._contrast", "Contrast",
                    &Render::ColorGradingSettings::_contrast, 0.0f, 2.0f);
                AddColorGradingVectorField(desc, "_settings._color_grading._lift", "Lift",
                    &Render::ColorGradingSettings::_lift, -1.0f, 1.0f);
                AddColorGradingVectorField(desc, "_settings._color_grading._gamma", "Grading Gamma",
                    &Render::ColorGradingSettings::_gamma, 0.2f, 3.0f);
                AddColorGradingVectorField(desc, "_settings._color_grading._gain", "Gain",
                    &Render::ColorGradingSettings::_gain, 0.0f, 4.0f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._scene_luminance_to_cd_m2",
                    "Scene Luminance to cd/m2", &Render::AutoExposureSettings::_scene_luminance_to_cd_m2,
                    1.0e-6f, 1.0e6f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._low_percentile", "Low Percentile (%)",
                    &Render::AutoExposureSettings::_low_percentile, 0.0f, 99.8f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._high_percentile", "High Percentile (%)",
                    &Render::AutoExposureSettings::_high_percentile, 0.1f, 100.0f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._adaptation_speed",
                    "Legacy Adaptation Speed", &Render::AutoExposureSettings::_adaptation_speed, 0.0f, 100.0f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._adaptation_speed_brighten",
                    "Speed Brighten (EV/s)", &Render::AutoExposureSettings::_adaptation_speed_brighten, -1.0f, 100.0f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._adaptation_speed_darken",
                    "Speed Darken (EV/s)", &Render::AutoExposureSettings::_adaptation_speed_darken, -1.0f, 100.0f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._minimum_ev", "Minimum EV",
                    &Render::AutoExposureSettings::_minimum_ev, -24.0f, 23.9f);
                AddAutoExposureFloatField(desc, "_settings._auto_exposure._maximum_ev", "Maximum EV",
                    &Render::AutoExposureSettings::_maximum_ev, -23.9f, 24.0f);
                AddField<ECS::PostprocessVolumeComponent>(desc, "_settings._auto_exposure._metering_mode",
                    "Metering", EAutomationValueType::kEnum, "Auto Exposure",
                    [](const ECS::PostprocessVolumeComponent &component)
                    {
                        return AutomationValue(EnumValueName(component._settings._auto_exposure._metering_mode,
                            "Ailu::Render::EExposureMeteringMode"));
                    },
                    [](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsString())
                            return false;
                        if (value.AsString() == "kAverage")
                            component._settings._auto_exposure._metering_mode = Render::EExposureMeteringMode::kAverage;
                        else if (value.AsString() == "kCenterWeighted")
                            component._settings._auto_exposure._metering_mode =
                                Render::EExposureMeteringMode::kCenterWeighted;
                        else
                            return false;
                        return true;
                    }, {"kAverage", "kCenterWeighted"});
                AddField<ECS::PostprocessVolumeComponent>(desc, "_settings._depth_of_field._enabled",
                    "Depth of Field Enabled", EAutomationValueType::kBool, "Depth of Field",
                    [](const ECS::PostprocessVolumeComponent &component)
                    {
                        return AutomationValue(component._settings._depth_of_field._enabled);
                    }, [](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        component._settings._depth_of_field._enabled = value.AsBool();
                        return true;
                    });
                AddDepthOfFieldFloatField(desc, "_settings._depth_of_field._maximum_coc_diameter_px",
                    "Maximum CoC Diameter (px)", &Render::DepthOfFieldSettings::_maximum_coc_diameter_px, 0.0f, 64.0f);
                AddField<ECS::PostprocessVolumeComponent>(desc, "_settings._depth_of_field._aperture_blade_count",
                    "Aperture Blade Count", EAutomationValueType::kInteger, "Depth of Field",
                    [](const ECS::PostprocessVolumeComponent &component)
                    {
                        return AutomationValue(component._settings._depth_of_field._aperture_blade_count);
                    }, [](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                    {
                        if (!value.IsNumber() || !std::isfinite(value.AsFloat()))
                            return false;
                        component._settings._depth_of_field._aperture_blade_count = std::clamp(
                            static_cast<i32>(std::round(value.AsFloat())), 3, 9);
                        return true;
                    });
                const auto add_glare_bool = [&](StringView path, StringView display_name, bool Render::ScreenGlareSettings::*member)
                {
                    AddField<ECS::PostprocessVolumeComponent>(desc, path, display_name, EAutomationValueType::kBool, "Screen HDR Glare",
                        [member](const ECS::PostprocessVolumeComponent &component)
                        {
                            return AutomationValue(component._settings._screen_glare.*member);
                        }, [member](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                        {
                            if (!value.IsBool())
                                return false;
                            component._settings._screen_glare.*member = value.AsBool();
                            return true;
                        });
                };
                const auto add_glare_number = [&]<typename T>(StringView path, StringView display_name,
                    T Render::ScreenGlareSettings::*member, f32 minimum, f32 maximum)
                {
                    AddField<ECS::PostprocessVolumeComponent>(desc, path, display_name,
                        std::is_integral_v<T> ? EAutomationValueType::kInteger : EAutomationValueType::kFloat, "Screen HDR Glare",
                        [member](const ECS::PostprocessVolumeComponent &component)
                        {
                            return AutomationValue(component._settings._screen_glare.*member);
                        }, [member, minimum, maximum](ECS::PostprocessVolumeComponent &component, const AutomationValue &value)
                        {
                            if (!value.IsNumber() || !std::isfinite(value.AsFloat()))
                                return false;
                            const f32 bounded = std::clamp(static_cast<f32>(value.AsFloat()), minimum, maximum);
                            if constexpr (std::is_integral_v<T>)
                                component._settings._screen_glare.*member = static_cast<T>(std::round(bounded));
                            else
                                component._settings._screen_glare.*member = static_cast<T>(bounded);
                            return true;
                        });
                };
                add_glare_bool("_settings._screen_glare._enabled", "Enabled", &Render::ScreenGlareSettings::_enabled);
                add_glare_number("_settings._screen_glare._intensity", "Intensity", &Render::ScreenGlareSettings::_intensity, 0.0f, 4.0f);
                add_glare_number("_settings._screen_glare._threshold_scene", "Threshold Scene", &Render::ScreenGlareSettings::_threshold_scene, 0.0f, 100.0f);
                add_glare_number("_settings._screen_glare._knee_scene", "Knee Scene", &Render::ScreenGlareSettings::_knee_scene, 1e-06f, 100.0f);
                add_glare_number("_settings._screen_glare._regular", "Regular", &Render::ScreenGlareSettings::_regular, 0.0f, 2.0f);
                add_glare_number("_settings._screen_glare._reversed", "Reversed", &Render::ScreenGlareSettings::_reversed, 0.0f, 2.0f);
                add_glare_number("_settings._screen_glare._warped", "Warped", &Render::ScreenGlareSettings::_warped, 0.0f, 2.0f);
                add_glare_number("_settings._screen_glare._ghost_count", "Ghost Count", &Render::ScreenGlareSettings::_ghost_count, 1.0f, 6.0f);
                add_glare_number("_settings._screen_glare._ghost_start", "Ghost Start", &Render::ScreenGlareSettings::_ghost_start, 0.1f, 3.0f);
                add_glare_number("_settings._screen_glare._ghost_exponent", "Ghost Exponent", &Render::ScreenGlareSettings::_ghost_exponent, 0.1f, 2.0f);
                add_glare_number("_settings._screen_glare._ghost_dimmer", "Ghost Dimmer", &Render::ScreenGlareSettings::_ghost_dimmer, 0.0f, 1.0f);
                add_glare_number("_settings._screen_glare._vignette", "Vignette", &Render::ScreenGlareSettings::_vignette, 0.0f, 1.0f);
                add_glare_number("_settings._screen_glare._warp_x", "Warp X", &Render::ScreenGlareSettings::_warp_x, 0.1f, 4.0f);
                add_glare_number("_settings._screen_glare._warp_y", "Warp Y", &Render::ScreenGlareSettings::_warp_y, 0.1f, 4.0f);
                add_glare_number("_settings._screen_glare._chromatic", "Chromatic", &Render::ScreenGlareSettings::_chromatic, 0.0f, 0.05f);
                add_glare_number("_settings._screen_glare._star", "Star", &Render::ScreenGlareSettings::_star, 0.0f, 1.0f);
                add_glare_number("_settings._screen_glare._star_angle", "Star Angle", &Render::ScreenGlareSettings::_star_angle, -180.0f, 180.0f);
                add_glare_number("_settings._screen_glare._star_half_life_px", "Star Half Life Px", &Render::ScreenGlareSettings::_star_half_life_px, 1.0f, 128.0f);
                add_glare_number("_settings._screen_glare._star_rounds", "Star Rounds", &Render::ScreenGlareSettings::_star_rounds, 1.0f, 3.0f);
                add_glare_number("_settings._screen_glare._streak", "Streak", &Render::ScreenGlareSettings::_streak, 0.0f, 2.0f);
                add_glare_number("_settings._screen_glare._streak_angle", "Streak Angle", &Render::ScreenGlareSettings::_streak_angle, -180.0f, 180.0f);
                add_glare_number("_settings._screen_glare._streak_length_px", "Streak Length Px", &Render::ScreenGlareSettings::_streak_length_px, 1.0f, 128.0f);
                add_glare_number("_settings._screen_glare._wide_halo", "Wide Halo", &Render::ScreenGlareSettings::_wide_halo, 0.0f, 1.0f);
                add_glare_number("_settings._screen_glare._halo_radius_px", "Halo Radius Px", &Render::ScreenGlareSettings::_halo_radius_px, 1.0f, 200.0f);
                add_glare_bool("_settings._screen_glare._redistribute_star_halo", "Redistribute Star Halo", &Render::ScreenGlareSettings::_redistribute_star_halo);
                registry.Register(std::move(desc));
            }

            {
                ComponentDescriptor desc;
                desc._stable_type = "Ailu.ECS.PersistentIdComponent";
                desc._display_name = "Persistent ID";
                AddField<ECS::PersistentIdComponent>(desc, "_guid", "Guid", EAutomationValueType::kGuid, "Core",
                                                     [](const ECS::PersistentIdComponent &c) { return ToAutomationValue(c._guid); });
                registry.Register(std::move(desc));
            }
        }

        AutomationValue ReadComponentField(const void *instance, StringView stable_type, StringView path)
        {
            const ComponentDescriptor *desc = ComponentDescriptorRegistry::Get().Find(stable_type);
            if (desc == nullptr)
                return AutomationValue{};
            const auto it = desc->_readers.find(String(path));
            return it != desc->_readers.end() ? it->second(instance) : AutomationValue{};
        }

        bool WriteComponentField(void *instance, StringView stable_type, StringView path, const AutomationValue &value)
        {
            if (instance == nullptr)
                return false;
            const ComponentDescriptor *desc = ComponentDescriptorRegistry::Get().Find(stable_type);
            if (desc == nullptr)
                return false;
            const auto it = desc->_writers.find(String(path));
            if (it == desc->_writers.end())
                return false;
            return it->second(instance, value);
        }

        EAutomationValueType ValueTypeFromProperty(const PropertyInfo &prop)
        {
            const String &type_name = prop.TypeName();
            if (type_name == "bool")
                return EAutomationValueType::kBool;
            if (type_name == "f32" || type_name == "float" || type_name == "f64" || type_name == "double")
                return EAutomationValueType::kFloat;
            if (type_name == "i32" || type_name == "int" || type_name == "u32" || type_name == "i64" || type_name == "u64")
                return EAutomationValueType::kInteger;
            if (type_name == "String" || type_name == "std::string")
                return EAutomationValueType::kString;
            if (type_name == "Guid" || type_name == "Ailu::Guid")
                return EAutomationValueType::kGuid;
            if (type_name == "Color")
                return EAutomationValueType::kColor;
            if (type_name == "Quaternion")
                return EAutomationValueType::kQuaternion;
            if (type_name == "Vector2f" || type_name == "Vector3f" || type_name == "Vector4f")
                return EAutomationValueType::kVector;
            if (const Type *type = FindAutomationType(prop.TypeName()))
            {
                if (dynamic_cast<const Enum *>(type) != nullptr)
                    return EAutomationValueType::kEnum;
            }
            return EAutomationValueType::kString;
        }

        const char *ValueTypeToString(EAutomationValueType value_type)
        {
            switch (value_type)
            {
                case EAutomationValueType::kBool: return "bool";
                case EAutomationValueType::kInteger: return "integer";
                case EAutomationValueType::kFloat: return "float";
                case EAutomationValueType::kString: return "string";
                case EAutomationValueType::kGuid: return "guid";
                case EAutomationValueType::kEnum: return "enum";
                case EAutomationValueType::kVector: return "vector";
                case EAutomationValueType::kQuaternion: return "quaternion";
                case EAutomationValueType::kColor: return "color";
                case EAutomationValueType::kArray: return "array";
                case EAutomationValueType::kObject: return "object";
                case EAutomationValueType::kEntityReference: return "entity_ref";
                case EAutomationValueType::kAssetReference: return "asset_ref";
                case EAutomationValueType::kObjectReference: return "object_ref";
                case EAutomationValueType::kNull: return "null";
                case EAutomationValueType::kAny: return "any";
            }
            return "string";
        }

        AutomationValue ReadReflectedProperty(const PropertyInfo &prop, void *instance)
        {
            const String &type_name = prop.TypeName();
            if (type_name == "bool")
                return ToAutomationValue(prop.Get<bool>(instance));
            if (type_name == "i32" || type_name == "int")
                return ToAutomationValue(prop.Get<i32>(instance));
            if (type_name == "u32" || type_name == "uint" || type_name == "unsigned int")
                return ToAutomationValue(prop.Get<u32>(instance));
            if (type_name == "i64")
                return ToAutomationValue(prop.Get<i64>(instance));
            if (type_name == "u64")
                return ToAutomationValue(prop.Get<u64>(instance));
            if (type_name == "f32" || type_name == "float")
                return ToAutomationValue(prop.Get<f32>(instance));
            if (type_name == "f64" || type_name == "double")
                return ToAutomationValue(prop.Get<f64>(instance));
            if (type_name == "String" || type_name == "std::string")
                return ToAutomationValue(prop.Get<String>(instance));
            if (type_name == "Vector2f")
                return ToAutomationValue(prop.Get<Vector2f>(instance));
            if (type_name == "Vector3f")
                return ToAutomationValue(prop.Get<Vector3f>(instance));
            if (type_name == "Vector4f")
                return ToAutomationValue(prop.Get<Vector4f>(instance));
            if (type_name == "Color")
                return ToAutomationValue(prop.Get<Color>(instance));
            if (type_name == "Quaternion")
                return ToAutomationValue(prop.Get<Quaternion>(instance));
            if (type_name == "Guid" || type_name == "Ailu::Guid")
                return ToAutomationValue(prop.Get<Guid>(instance));
            if (const Type *type = FindAutomationType(prop.TypeName()))
            {
                if (const Enum *enum_type = dynamic_cast<const Enum *>(type))
                {
                    u32 index = 0u;
                    switch (enum_type->Size())
                    {
                        case 1u: index = prop.Get<u8>(instance); break;
                        case 2u: index = prop.Get<u16>(instance); break;
                        case 4u: index = prop.Get<u32>(instance); break;
                        default: return AutomationValue{};
                    }
                    return AutomationValue(enum_type->GetNameByIndex(index));
                }
            }
            return AutomationValue{};
        }

        bool WriteReflectedProperty(const PropertyInfo &prop, void *instance, const AutomationValue &value)
        {
            const String &type_name = prop.TypeName();
            if (type_name == "bool")
            {
                prop.Set<bool>(instance, ToBool(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "i32" || type_name == "int")
            {
                prop.Set<i32>(instance, static_cast<i32>(ToInt(value)), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "u32" || type_name == "uint" || type_name == "unsigned int")
            {
                prop.Set<u32>(instance, static_cast<u32>(ToInt(value)), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "i64")
            {
                prop.Set<i64>(instance, ToInt(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "u64")
            {
                prop.Set<u64>(instance, static_cast<u64>(ToInt(value)), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "f32" || type_name == "float")
            {
                prop.Set<f32>(instance, ToFloat(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "f64" || type_name == "double")
            {
                prop.Set<f64>(instance, ToDouble(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "String" || type_name == "std::string")
            {
                prop.Set<String>(instance, ToString(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "Vector2f")
            {
                prop.Set<Vector2f>(instance, ToVector2f(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "Vector3f")
            {
                prop.Set<Vector3f>(instance, ToVector3f(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "Vector4f")
            {
                prop.Set<Vector4f>(instance, ToVector4f(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "Color")
            {
                prop.Set<Color>(instance, ToColor(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (type_name == "Quaternion")
            {
                prop.Set<Quaternion>(instance, ToQuaternion(value), PropertyInfo::EPropertyChangeSource::kAutomation);
                return true;
            }
            if (const Type *type = FindAutomationType(prop.TypeName()))
            {
                if (const Enum *enum_type = dynamic_cast<const Enum *>(type))
                {
                    const String name = ToString(value);
                    const i32 index = enum_type->GetIndexByName(name);
                    const i32 enum_value = index >= 0 ? index : static_cast<i32>(ToInt(value));
                    switch (enum_type->Size())
                    {
                        case 1u:
                            prop.Set<u8>(instance, static_cast<u8>(enum_value),
                                         PropertyInfo::EPropertyChangeSource::kAutomation);
                            break;
                        case 2u:
                            prop.Set<u16>(instance, static_cast<u16>(enum_value),
                                          PropertyInfo::EPropertyChangeSource::kAutomation);
                            break;
                        case 4u:
                            prop.Set<i32>(instance, enum_value, PropertyInfo::EPropertyChangeSource::kAutomation);
                            break;
                        default: return false;
                    }
                    return true;
                }
            }
            return false;
        }
    }// namespace Editor
}// namespace Ailu
