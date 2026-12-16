#include "Assets/WidgetAsset.h"
#include "Assets/AssetDatabase.h"
#include "Objects/JsonArchive.h"
#include "UI/Container.h"
#include "UI/Basic.h"
#include "Objects/Type.h"
#include "UI/WidgetEditing.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/CpuPayloadContext.h"
#include "Render/Texture.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <cmath>
#include <limits>
#include <set>

namespace Ailu
{
    namespace
    {
        void AddWidgetTreePayload(CpuPayloadUsage &usage, const UI::UIElement *element, CpuPayloadContext &context)
        {
            if (!context.Claim(element)) return;
            // Reflection's generated GetType has no const overload; this query only reads its static type metadata.
            const Type *type = const_cast<UI::UIElement *>(element)->GetType();
            const u64 object_bytes = type != nullptr ? type->Size() : sizeof(UI::UIElement);
            usage.AddBytes(object_bytes, object_bytes);
            usage.AddString(element->Name());
            usage.AddString(element->GetTooltip());
            usage.AddVector(element->GetChildren());
            if (const auto *text = dynamic_cast<const UI::Text *>(element)) usage.AddString(text->GetText());
            for (const auto &child : element->GetChildren()) AddWidgetTreePayload(usage, child.get(), context);
        }

        CpuPayloadUsage WidgetTreePayload(const UI::UIElement *root, CpuPayloadContext &context)
        {
            auto usage = CpuPayloadUsage::Known("Owned UI node objects, child arrays and name/tooltip/Text strings; "
                                                 "excludes slots, layout/event/control caches and asset references");
            AddWidgetTreePayload(usage, root, context);
            return usage;
        }
    }

    CpuPayloadUsage WidgetAsset::GetCpuPayloadUsage() const
    {
        CpuPayloadContext context;
        return GetCpuPayloadUsage(context);
    }

    CpuPayloadUsage WidgetAsset::GetCpuPayloadUsage(CpuPayloadContext &context) const
    {
        return WidgetTreePayload(_root.get(), context);
    }

    CpuPayloadUsage WidgetAssetDocument::GetCpuPayloadUsage() const
    {
        CpuPayloadContext context;
        return GetCpuPayloadUsage(context);
    }

    CpuPayloadUsage WidgetAssetDocument::GetCpuPayloadUsage(CpuPayloadContext &context) const
    {
        auto usage = WidgetTreePayload(_root.get(), context);
        usage.AddString(_header._guid);
        usage.AddString(_header._asset_type);
        usage.AddString(_header._asset_name);
        usage.AddVector(_header._dependencies);
        return usage;
    }

    Ref<UI::UIElement> CloneUIElementTree(const Ref<UI::UIElement> &source)
    {
        if (source == nullptr)
            return nullptr;

        const String root_name = "_ui_element_root";
        Ref<UI::UIElement> source_copy = source;
        JsonArchive save_archive;
        SerializerWrapper<Ref<UI::UIElement>>::Serialize(&source_copy, save_archive, &root_name);

        JsonArchive load_archive;
        if (!load_archive.LoadFromString(save_archive.SaveToString()))
            return nullptr;

        Ref<UI::UIElement> clone;
        SerializerWrapper<Ref<UI::UIElement>>::Deserialize(&clone, load_archive, &root_name);
        return clone;
    }

    WidgetAsset::WidgetAsset() : Object("WidgetAsset")
    {
        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");
        SetRoot(std::move(root));
    }

    WidgetAsset::WidgetAsset(const String &name) : Object(name)
    {
        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");
        SetRoot(std::move(root));
    }

    void WidgetAsset::SetRoot(Ref<UI::UIElement> root)
    {
        _root = std::move(root);
        if (_root != nullptr && _root->Name().empty())
            _root->Name("RootCanvas");
    }

    Ref<UI::Widget> WidgetAsset::CreateInstance() const
    {
        auto widget = MakeRef<UI::Widget>();
        widget->SetSize(_design_size);
        widget->AddToWidget(CloneUIElementTree(_root));
        return widget;
    }
}

namespace Ailu
{
    namespace
    {
        using WidgetJson = rapidjson::Value;
        using WidgetAllocator = rapidjson::Document::AllocatorType;
        constexpr size_t kWidgetAuthoringBytes = 16u * 1024u * 1024u;
        constexpr u32 kWidgetPatchOperations = 256u;
        const char *const kWidgetAuthoringTypes[] = {"Ailu::UI::Canvas", "Ailu::UI::LinearBox", "Ailu::UI::HorizontalBox", "Ailu::UI::VerticalBox",
                                                   "Ailu::UI::Border", "Ailu::UI::Text", "Ailu::UI::Image", "Ailu::UI::ProgressBar", "Ailu::UI::Button",
                                                   "Ailu::UI::Slider", "Ailu::UI::CheckBox"};

        String WriteWidgetJson(const WidgetJson &value)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            if (!value.Accept(writer))
            {
                return {};
            }
            return {buffer.GetString(), buffer.GetSize()};
        }

        String WidgetString(const WidgetJson &value, const char *name)
        {
            if (!value.IsObject() || !value.HasMember(name) || !value[name].IsString())
            {
                return {};
            }
            return {value[name].GetString(), value[name].GetStringLength()};
        }

        bool WidgetAuthoringFailure(Vector<WidgetValidationDiagnostic> &diagnostics, const WString &asset_path, const String &path,
                                    const char *code, const String &message)
        {
            diagnostics.push_back({code, asset_path, path, {}, {}, message});
            return false;
        }

        const Type *WidgetAuthoringType(const String &name)
        {
            for (const char *allowed : kWidgetAuthoringTypes)
            {
                if (name == allowed)
                {
                    return Type::Find(name);
                }
            }
            return nullptr;
        }

        bool CheckWidgetControlWhitelist(const WidgetJson &node, u32 depth, u32 &count, bool &limit_reached)
        {
            if (depth > 128u || ++count > 16384u)
            {
                limit_reached = true;
                return false;
            }
            if (!node.IsObject() || WidgetAuthoringType(WidgetString(node, "_type_name")) == nullptr)
            {
                return false;
            }
            if (node.HasMember("_slot_obj"))
            {
                const String slot = WidgetString(node["_slot_obj"], "_type_name");
                if (slot != "Ailu::UI::UISlot" && slot != "Ailu::UI::CanvasSlot" && slot != "Ailu::UI::LinearSlot")
                {
                    return false;
                }
            }
            if (node.HasMember("_children"))
            {
                if (!node["_children"].IsArray())
                {
                    return false;
                }
                for (const auto &child : node["_children"].GetArray())
                {
                    if (!CheckWidgetControlWhitelist(child, depth + 1u, count, limit_reached))
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        rapidjson::Document WidgetDefaultNode(const Type *type)
        {
            Ref<UI::UIElement> element(type->CreateInstance<UI::UIElement>());
            const String field = "node";
            JsonArchive archive;
            SerializerWrapper<Ref<UI::UIElement>>::Serialize(&element, archive, &field);
            const String json = archive.SaveToString();
            rapidjson::Document result;
            result.Parse(json.data(), json.size());
            return result;
        }

        rapidjson::Document WidgetDefaultSlot(const Type *type)
        {
            Ref<UI::UISlot> slot(type->CreateInstance<UI::UISlot>());
            const String field = "slot";
            JsonArchive archive;
            SerializerWrapper<Ref<UI::UISlot>>::Serialize(&slot, archive, &field);
            const String json = archive.SaveToString();
            rapidjson::Document result;
            result.Parse(json.data(), json.size());
            return result;
        }

        const PropertyInfo *FindWidgetProperty(const Type *type, const String &name)
        {
            for (const Type *current = type; current != nullptr; current = current->BaseType())
            {
                if (const auto *property = current->FindPropertyByName(name))
                {
                    return property;
                }
            }
            return nullptr;
        }

        WidgetJson DescribeWidgetFields(const WidgetJson &defaults, const Type *type, WidgetAllocator &allocator)
        {
            WidgetJson fields(rapidjson::kObjectType);
            for (auto member = defaults.MemberBegin(); member != defaults.MemberEnd(); ++member)
            {
                const String name(member->name.GetString(), member->name.GetStringLength());
                if (name == "_children" || name == "_slot_obj" || name == "_guid" || name == "_type_name" || name == "_has_value")
                {
                    continue;
                }
                const PropertyInfo *property = FindWidgetProperty(type, name);
                const Type *property_type = property == nullptr ? nullptr : property->GetType();
                const String type_name = property != nullptr ? property->TypeName() : member->value.IsString() ? "String" : "serialized value";
                WidgetJson field(rapidjson::kObjectType);
                field.AddMember("type", WidgetJson(type_name.c_str(), allocator), allocator);
                field.AddMember("default", WidgetJson(member->value, allocator), allocator);
                if (property_type != nullptr && property_type->IsEnum())
                {
                    WidgetJson names(rapidjson::kArrayType);
                    for (const auto *enum_name : static_cast<const Enum *>(property_type)->GetEnumNames())
                    {
                        names.PushBack(WidgetJson(enum_name->c_str(), allocator), allocator);
                    }
                    field.AddMember("enum", std::move(names), allocator);
                }
                if (name == "_opacity" || (name == "_value" && type != UI::Slider::StaticType()))
                {
                    field.AddMember("minimum", 0.0, allocator);
                    field.AddMember("maximum", 1.0, allocator);
                }
                else if (type == UI::Slider::StaticType() && name == "_value")
                {
                    field.AddMember("minimum_from", "_range[0]", allocator);
                    field.AddMember("maximum_from", "_range[1]", allocator);
                }
                else if (type == UI::Slider::StaticType() && name == "_range")
                {
                    field.AddMember("constraint", "finite minimum < maximum with a finite positive f32 span; _value must be within the range", allocator);
                }
                else if (name == "_size" || name == "_fill_rate" || name == "_wrap_width" || name == "_corner_radius")
                {
                    field.AddMember("minimum", 0.0, allocator);
                }
                else if (name == "_font_size")
                {
                    field.AddMember("exclusive_minimum", 0.0, allocator);
                }
                if (member->value.IsObject())
                {
                    field.AddMember("fields", DescribeWidgetFields(member->value, property_type, allocator), allocator);
                }
                fields.AddMember(WidgetJson(member->name, allocator), std::move(field), allocator);
            }
            return fields;
        }

        struct WidgetAuthoringValidator
        {
            const WString &_asset_path;
            Vector<WidgetValidationDiagnostic> &_diagnostics;

            bool Fail(const String &path, const char *code, const String &message)
            {
                return WidgetAuthoringFailure(_diagnostics, _asset_path, path, code, message);
            }

            bool CheckValue(const WidgetJson &value, const WidgetJson &prototype, const Type *type, const String &path, const String &field = {},
                            bool normalized_value = true)
            {
                if (type != nullptr && type->IsEnum())
                {
                    const auto *enum_type = static_cast<const Enum *>(type);
                    if (!value.IsString() || enum_type->GetIndexByName(String(value.GetString(), value.GetStringLength())) < 0)
                    {
                        return Fail(path, "WIDGET_ENUM_INVALID", "Expected an actual reflected enum name");
                    }
                }
                if (prototype.IsObject())
                {
                    if (!value.IsObject())
                    {
                        return Fail(path, "WIDGET_PROPERTY_TYPE", "Expected an object");
                    }
                    std::set<String> keys;
                    for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member)
                    {
                        const String key(member->name.GetString(), member->name.GetStringLength());
                        if (!keys.insert(key).second || !prototype.HasMember(member->name))
                        {
                            return Fail(path + "." + key, "WIDGET_PROPERTY_UNKNOWN", "Unknown or duplicate serialized field");
                        }
                        const PropertyInfo *property = FindWidgetProperty(type, key);
                        // Guid is a primitive string; ValidateWidgetDocumentJson validates element GUIDs before this field walk.
                        const bool primitive_guid = property != nullptr && (property->TypeName() == "Guid" || property->TypeName() == "Ailu::Guid");
                        const Type *property_type = property == nullptr || primitive_guid ? nullptr : property->GetType();
                        if (!CheckValue(member->value, prototype[member->name], property_type, path + "." + key, key, normalized_value))
                        {
                            return false;
                        }
                    }
                    return true;
                }
                if (prototype.IsArray())
                {
                    if (!value.IsArray() || value.Size() != prototype.Size())
                    {
                        return Fail(path, "WIDGET_PROPERTY_TYPE", "Expected the serialized vector's exact number of components");
                    }
                    for (rapidjson::SizeType index = 0u; index < value.Size(); ++index)
                    {
                        if (!CheckValue(value[index], prototype[index], nullptr, path + "[" + std::to_string(index) + "]", field, normalized_value))
                        {
                            return false;
                        }
                    }
                    return true;
                }
                if (prototype.IsNumber())
                {
                    if (!value.IsNumber() || !std::isfinite(value.GetDouble()) || std::abs(value.GetDouble()) > std::numeric_limits<f32>::max() ||
                        (prototype.IsUint64() && (!value.IsUint64() || value.GetUint64() > std::numeric_limits<u32>::max())) ||
                        (prototype.IsInt64() && !prototype.IsUint64() && !value.IsInt()))
                    {
                        return Fail(path, "WIDGET_NUMBER_INVALID", "Expected a finite, representable number of the serialized field type");
                    }
                    const double number = value.GetDouble();
                    if (((field == "_opacity" || (field == "_value" && normalized_value)) && (number < 0.0 || number > 1.0)) ||
                        ((field == "_size" || field == "_fill_rate" || field == "_wrap_width" || field == "_corner_radius") && number < 0.0) ||
                        (field == "_font_size" && number <= 0.0))
                    {
                        return Fail(path, "WIDGET_NUMBER_RANGE", "Value is outside this UI field's supported authoring range");
                    }
                    return true;
                }
                if ((prototype.IsBool() && !value.IsBool()) || (prototype.IsString() && !value.IsString()) ||
                    (prototype.IsNull() && !value.IsNull()))
                {
                    return Fail(path, "WIDGET_PROPERTY_TYPE", "Value must match the existing serialized field type");
                }
                if (value.IsString())
                {
                    const String text(value.GetString(), value.GetStringLength());
                    if (text.find('\0') != String::npos)
                    {
                        return Fail(path, "WIDGET_STRING_INVALID", "Embedded NUL is not allowed");
                    }
                    if (field == "_texture_guid" && !text.empty() && text != Guid::EmptyGuid().ToString())
                    {
                        const Guid guid(text);
                        const auto *resources = AssetSystem::TryGet();
                        const auto asset = resources != nullptr && guid.IsValid() ? resources->Database().Find(guid) : std::nullopt;
                        if (text.size() != 36u || guid.ToString() != text || !asset || asset->_type != Render::Texture2D::StaticType())
                        {
                            return Fail(path, "WIDGET_RESOURCE_INVALID", "Expected a registered Texture2D GUID or an explicit empty texture");
                        }
                    }
                }
                return true;
            }

            bool CheckNode(const WidgetJson &node, const Type *parent_slot, const String &path)
            {
                const Type *type = WidgetAuthoringType(WidgetString(node, "_type_name"));
                if (type == nullptr)
                {
                    return Fail(path, "WIDGET_AUTHORING_TYPE", "Control is outside the Game UI authoring whitelist");
                }
                auto defaults = WidgetDefaultNode(type);
                const auto &prototype = defaults["node"];
                WidgetJson fields(rapidjson::kObjectType);
                WidgetAllocator allocator;
                std::set<String> keys;
                for (auto member = node.MemberBegin(); member != node.MemberEnd(); ++member)
                {
                    const String key(member->name.GetString(), member->name.GetStringLength());
                    if (!keys.insert(key).second)
                    {
                        return Fail(path + "." + key, "WIDGET_PROPERTY_UNKNOWN", "Duplicate serialized field");
                    }
                    if (member->name == "_children" || member->name == "_slot_obj")
                    {
                        continue;
                    }
                    fields.AddMember(WidgetJson(member->name, allocator), WidgetJson(member->value, allocator), allocator);
                }
                if (!CheckValue(fields, prototype, type, path, {}, type != UI::Slider::StaticType()))
                {
                    return false;
                }
                if (type == UI::Slider::StaticType())
                {
                    const auto &range = node.HasMember("_range") ? node["_range"] : prototype["_range"];
                    const auto &value = node.HasMember("_value") ? node["_value"] : prototype["_value"];
                    const f32 minimum = static_cast<f32>(range[0].GetDouble()), maximum = static_cast<f32>(range[1].GetDouble());
                    if (!(minimum < maximum) || !std::isfinite(maximum - minimum))
                    {
                        return Fail(path + "._range", "WIDGET_SLIDER_RANGE", "Slider requires finite minimum < maximum and a finite positive f32 span");
                    }
                    if (value.GetDouble() < range[0].GetDouble() || value.GetDouble() > range[1].GetDouble())
                    {
                        return Fail(path + "._value", "WIDGET_NUMBER_RANGE", "Slider value must be within its authored _range");
                    }
                }
                if (node.HasMember("_slot_obj"))
                {
                    const auto &slot = node["_slot_obj"];
                    const Type *slot_type = Type::Find(WidgetString(slot, "_type_name"));
                    const Type *expected = parent_slot == nullptr ? UI::UISlot::StaticType() : parent_slot;
                    if (slot_type != expected)
                    {
                        return Fail(path + "._slot_obj", "WIDGET_SLOT_TYPE_MISMATCH", "Use the exact parent-owned slot type from ui.describe");
                    }
                    auto slot_default = WidgetDefaultSlot(expected);
                    if (!CheckValue(slot, slot_default["slot"], expected, path + "._slot_obj"))
                    {
                        return false;
                    }
                }
                Ref<UI::UIElement> control(type->CreateInstance<UI::UIElement>());
                if (node.HasMember("_children"))
                {
                    for (rapidjson::SizeType index = 0u; index < node["_children"].Size(); ++index)
                    {
                        if (!CheckNode(node["_children"][index], control->ChildSlotType(), path + "._children[" + std::to_string(index) + "]"))
                        {
                            return false;
                        }
                    }
                }
                return true;
            }
        };

        WidgetJson *FindWidgetNode(WidgetJson &node, const String &guid)
        {
            if (WidgetString(node, "_guid") == guid)
            {
                return &node;
            }
            if (node.HasMember("_children"))
            {
                for (auto &child : node["_children"].GetArray())
                {
                    if (auto *found = FindWidgetNode(child, guid))
                    {
                        return found;
                    }
                }
            }
            return nullptr;
        }

        WidgetJson *FindWidgetParent(WidgetJson &node, const String &guid, rapidjson::SizeType &index)
        {
            if (!node.HasMember("_children"))
            {
                return nullptr;
            }
            auto &children = node["_children"];
            for (rapidjson::SizeType child_index = 0u; child_index < children.Size(); ++child_index)
            {
                if (WidgetString(children[child_index], "_guid") == guid)
                {
                    index = child_index;
                    return &node;
                }
                if (auto *parent = FindWidgetParent(children[child_index], guid, index))
                {
                    return parent;
                }
            }
            return nullptr;
        }

        void CollectWidgetIdentities(const WidgetJson &node, std::set<Guid> &guids)
        {
            const Guid guid(WidgetString(node, "_guid"));
            if (guid.IsValid())
            {
                guids.insert(guid);
            }
            if (node.HasMember("_children"))
            {
                for (const auto &child : node["_children"].GetArray())
                {
                    CollectWidgetIdentities(child, guids);
                }
            }
        }

        bool ApplyWidgetOperation(WidgetJson &root, const WidgetJson &operation, WidgetAllocator &allocator,
                                  const std::set<Guid> &source_guids, String &error)
        {
            const String op = WidgetString(operation, "op");
            const Guid element_guid(WidgetString(operation, "guid"));
            const String guid = element_guid.IsValid() ? element_guid.ToString() : String{};
            const bool add = op == "add";
            std::set<String> fields = {"op", "guid"};
            if (op == "rename" || op == "set_property")
            {
                fields.insert("value");
                if (op == "set_property")
                {
                    fields.insert("property");
                }
            }
            else if (op == "set_slot")
            {
                fields.insert("slot");
            }
            else if (op == "remove")
            {
                fields.insert("subtree");
            }
            else if (op == "reorder" || op == "reparent" || add)
            {
                fields.insert("index");
                if (op != "reorder")
                {
                    fields.insert("parent_guid");
                    fields.insert(add ? "node" : "slot");
                }
            }
            else
            {
                error = "Unknown patch operation";
                return false;
            }
            std::set<String> seen;
            for (auto member = operation.MemberBegin(); member != operation.MemberEnd(); ++member)
            {
                const String key(member->name.GetString(), member->name.GetStringLength());
                if (!fields.contains(key) || !seen.insert(key).second)
                {
                    error = "Unknown or duplicate operation field: " + key;
                    return false;
                }
            }
            WidgetJson *node = add ? nullptr : FindWidgetNode(root, guid);
            if (!add && (guid.empty() || node == nullptr))
            {
                error = "guid must identify an element of this Widget";
                return false;
            }
            if (op == "rename" || op == "set_property")
            {
                const String property = op == "rename" ? "_name" : WidgetString(operation, "property");
                if (!operation.HasMember("value") || property.empty() || property == "_type_name" || property == "_has_value" || property == "_guid" ||
                    property == "_children" || property == "_slot_obj" || !node->HasMember(property.c_str()))
                {
                    error = "Use a declared editable property; identity, hierarchy and slot require dedicated operations";
                    return false;
                }
                if (op == "rename" && (!operation["value"].IsString() || operation["value"].GetStringLength() == 0u))
                {
                    error = "rename requires a nonempty string value";
                    return false;
                }
                (*node)[property.c_str()].CopyFrom(operation["value"], allocator);
                return true;
            }
            if (op == "set_slot")
            {
                if (!operation.HasMember("slot") || !operation["slot"].IsObject())
                {
                    error = "set_slot requires the complete parent-owned slot object";
                    return false;
                }
                (*node)["_slot_obj"].CopyFrom(operation["slot"], allocator);
                return true;
            }
            rapidjson::SizeType old_index = 0u;
            auto *old_parent = add ? nullptr : FindWidgetParent(root, guid, old_index);
            if (!add && old_parent == nullptr)
            {
                error = "The Widget root cannot be removed or moved";
                return false;
            }
            if (op == "remove")
            {
                if (operation.HasMember("subtree") && !operation["subtree"].IsBool())
                {
                    error = "subtree must be boolean";
                    return false;
                }
                if (node->HasMember("_children") && !(*node)["_children"].Empty() &&
                    (!operation.HasMember("subtree") || !operation["subtree"].IsBool() || !operation["subtree"].GetBool()))
                {
                    error = "Removing a nonempty subtree requires subtree=true";
                    return false;
                }
                (*old_parent)["_children"].Erase((*old_parent)["_children"].Begin() + old_index);
                return true;
            }
            const Guid parent_identity(op == "reorder" ? WidgetString(*old_parent, "_guid") : WidgetString(operation, "parent_guid"));
            if (!parent_identity.IsValid())
            {
                error = "parent_guid must be a valid nonempty element GUID";
                return false;
            }
            const String parent_guid = parent_identity.ToString();
            auto *parent = FindWidgetNode(root, parent_guid);
            if (parent == nullptr || (!add && FindWidgetNode(*node, parent_guid) != nullptr) ||
                !operation.HasMember("index") || !operation["index"].IsUint())
            {
                error = "Expected an existing parent GUID, no cycle, and a nonnegative insertion index";
                return false;
            }
            if (!parent->HasMember("_children"))
            {
                parent->AddMember("_children", WidgetJson(rapidjson::kArrayType), allocator);
            }
            const u32 index = operation["index"].GetUint();
            const u32 count = (*parent)["_children"].Size() - (parent == old_parent ? 1u : 0u);
            if (index > count || (add && (!operation.HasMember("node") || !operation["node"].IsObject())) ||
                (op == "reparent" && (!operation.HasMember("slot") || !operation["slot"].IsObject())))
            {
                error = "Insertion index is out of range, node is missing, or reparent lacks an explicit destination slot";
                return false;
            }
            if (add)
            {
                u32 count = 0u;
                bool limit_reached = false;
                if (!CheckWidgetControlWhitelist(operation["node"], 0u, count, limit_reached))
                {
                    error = "Added subtree must contain bounded, whitelisted controls";
                    return false;
                }
                std::set<Guid> added_guids;
                CollectWidgetIdentities(operation["node"], added_guids);
                for (const Guid &added_guid : added_guids)
                {
                    if (source_guids.contains(added_guid))
                    {
                        error = "New elements must not reuse source identities, including identities removed earlier in this patch";
                        return false;
                    }
                }
            }
            WidgetJson moved;
            moved.CopyFrom(add ? operation["node"] : *node, allocator);
            if (op == "reparent")
            {
                moved["_slot_obj"].CopyFrom(operation["slot"], allocator);
            }
            if (!add)
            {
                (*old_parent)["_children"].Erase((*old_parent)["_children"].Begin() + old_index);
            }
            // Array erasure can move the destination container: resolve it again by persistent identity.
            parent = FindWidgetNode(root, parent_guid);
            auto &children = (*parent)["_children"];
            children.PushBack(std::move(moved), allocator);
            for (rapidjson::SizeType position = children.Size() - 1u; position > index; --position)
            {
                children[position].Swap(children[position - 1u]);
            }
            return true;
        }
    }

    String SerializeWidgetAuthoringBody(const WidgetAsset &asset)
    {
        WidgetAssetDocument document;
        document._design_size = asset.DesignSize();
        document._root = asset.RootRef();
        JsonArchive archive;
        for (const auto &property : document.GetType()->GetProperties())
        {
            if (property.Name() != "_header")
            {
                property.Serialize(&document, archive);
            }
        }
        return archive.SaveToString();
    }

    String DescribeWidgetAuthoringSchema()
    {
        rapidjson::Document result(rapidjson::kObjectType);
        auto &allocator = result.GetAllocator();
        result.AddMember("source", "authored", allocator);
        result.AddMember("max_document_bytes", static_cast<u64>(kWidgetAuthoringBytes), allocator);
        result.AddMember("max_depth", 128u, allocator);
        result.AddMember("max_elements", 16384u, allocator);
        result.AddMember("max_operations", kWidgetPatchOperations, allocator);
        result.AddMember("max_design_axis", 16383u, allocator);
        WidgetJson controls(rapidjson::kArrayType);
        for (const char *name : kWidgetAuthoringTypes)
        {
            const Type *type = WidgetAuthoringType(name);
            if (type == nullptr)
            {
                continue;
            }
            auto defaults = WidgetDefaultNode(type);
            Ref<UI::UIElement> element(type->CreateInstance<UI::UIElement>());
            const Type *slot_type = element->ChildSlotType();
            WidgetJson control(rapidjson::kObjectType);
            control.AddMember("type", WidgetJson(name, allocator), allocator);
            control.AddMember("defaults", WidgetJson(defaults["node"], allocator), allocator);
            control.AddMember("properties", DescribeWidgetFields(defaults["node"], type, allocator), allocator);
            const bool leaf = type == UI::Text::StaticType() || type == UI::Image::StaticType() || type == UI::ProgressBar::StaticType() ||
                type == UI::Slider::StaticType() || type == UI::CheckBox::StaticType();
            control.AddMember("max_children", leaf ? 0 : type == UI::Border::StaticType() ? 1 : 16384, allocator);
            auto slot = WidgetDefaultSlot(slot_type);
            control.AddMember("child_slot", WidgetJson(slot["slot"], allocator), allocator);
            control.AddMember("child_slot_properties", DescribeWidgetFields(slot["slot"], slot_type, allocator), allocator);
            controls.PushBack(std::move(control), allocator);
        }
        result.AddMember("controls", std::move(controls), allocator);
        return WriteWidgetJson(result);
    }

    bool ValidateWidgetAuthoringJson(const String &json, const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        if (json.empty() || json.size() > kWidgetAuthoringBytes)
        {
            return WidgetAuthoringFailure(diagnostics, asset_path, "$", "WIDGET_DOCUMENT_INVALID", "Expected a bounded authoring body");
        }
        rapidjson::Document document;
        document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        u32 count = 0u;
        bool limit_reached = false;
        if (document.HasParseError() || !document.IsObject() || !document.HasMember("_root") ||
            !CheckWidgetControlWhitelist(document["_root"], 0u, count, limit_reached))
        {
            return WidgetAuthoringFailure(diagnostics, asset_path, "_root", limit_reached ? "WIDGET_TREE_LIMIT" : "WIDGET_AUTHORING_TYPE",
                                          "Expected a bounded tree of whitelisted Game UI controls");
        }
        // Only whitelisted factories may be probed by structural validation.
        if (!ValidateWidgetDocumentJson(json, asset_path, diagnostics))
        {
            return false;
        }
        std::set<String> keys;
        for (auto member = document.MemberBegin(); member != document.MemberEnd(); ++member)
        {
            const String key(member->name.GetString(), member->name.GetStringLength());
            if ((key != "_root" && key != "_design_size") || !keys.insert(key).second)
            {
                return WidgetAuthoringFailure(diagnostics, asset_path, key, "WIDGET_PROPERTY_UNKNOWN", "Authoring accepts only _root and _design_size");
            }
        }
        for (const auto &axis : document["_design_size"].GetArray())
        {
            if (axis.GetDouble() > 16383.0)
            {
                return WidgetAuthoringFailure(diagnostics, asset_path, "_design_size", "WIDGET_NUMBER_RANGE", "Widget design axis must not exceed 16383");
            }
        }
        WidgetAuthoringValidator validator{asset_path, diagnostics};
        return validator.CheckNode(document["_root"], nullptr, "_root");
    }

    Ref<WidgetAsset> PrepareWidgetAssetPatch(const WidgetAsset &source, const String &operations_json, Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        rapidjson::Document operations;
        if (operations_json.size() > kWidgetAuthoringBytes)
        {
            WidgetAuthoringFailure(diagnostics, {}, "operations", "WIDGET_PATCH_LIMIT", "Patch exceeds the document byte limit");
            return nullptr;
        }
        operations.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(operations_json.data(), operations_json.size());
        if (operations.HasParseError() || !operations.IsArray() || operations.Empty() || operations.Size() > kWidgetPatchOperations)
        {
            WidgetAuthoringFailure(diagnostics, {}, "operations", "WIDGET_PATCH_INVALID", "Expected 1..256 patch operations");
            return nullptr;
        }
        const String body = SerializeWidgetAuthoringBody(source);
        if (!ValidateWidgetAuthoringJson(body, {}, diagnostics))
        {
            return nullptr;
        }
        rapidjson::Document document;
        document.Parse(body.data(), body.size());
        std::set<Guid> source_guids;
        CollectWidgetIdentities(document["_root"], source_guids);
        for (rapidjson::SizeType index = 0u; index < operations.Size(); ++index)
        {
            String error;
            if (!operations[index].IsObject() || !ApplyWidgetOperation(document["_root"], operations[index], document.GetAllocator(), source_guids, error))
            {
                WidgetAuthoringFailure(diagnostics, {}, "operations[" + std::to_string(index) + "]", "WIDGET_PATCH_INVALID", error);
                return nullptr;
            }
            // Reject invalid intermediate trees before the next GUID lookup; never traverse unvalidated input.
            if (!ValidateWidgetAuthoringJson(WriteWidgetJson(document), {}, diagnostics))
            {
                return nullptr;
            }
        }
        JsonArchive archive;
        const String patched = WriteWidgetJson(document);
        if (!archive.LoadFromString(patched))
        {
            return nullptr;
        }
        WidgetAssetDocument decoded;
        for (const auto &property : decoded.GetType()->GetProperties())
        {
            if (property.Name() != "_header")
            {
                property.Deserialize(&decoded, archive);
            }
        }
        auto candidate = MakeRef<WidgetAsset>(source.Name());
        candidate->SetDesignSize(decoded._design_size);
        candidate->SetRoot(std::move(decoded._root));
        if (!ValidateWidgetAuthoringJson(SerializeWidgetAuthoringBody(*candidate), {}, diagnostics))
        {
            return nullptr;
        }
        return candidate;
    }

    namespace
    {
        bool CheckWidgetReuseTree(const UI::UIElement *element, u32 depth, std::set<const UI::UIElement *> &seen)
        {
            if (element == nullptr || depth > 128u || seen.size() >= 16384u || !seen.insert(element).second)
            {
                return false;
            }
            for (const auto &child : element->GetChildren())
            {
                if (!CheckWidgetReuseTree(child.get(), depth + 1u, seen))
                {
                    return false;
                }
            }
            return true;
        }

        bool ReadWidgetReuseDocument(const WidgetAsset &asset, rapidjson::Document &document, Vector<WidgetValidationDiagnostic> &diagnostics)
        {
            std::set<const UI::UIElement *> seen;
            if (!CheckWidgetReuseTree(asset.Root(), 0u, seen))
            {
                return WidgetAuthoringFailure(diagnostics, {}, "_root", "WIDGET_REUSE_INVALID",
                    "Copy source must be a finite, unaliased Widget tree within the native depth and node limits");
            }
            const String body = SerializeWidgetAuthoringBody(asset);
            if (!ValidateWidgetAuthoringJson(body, {}, diagnostics))
            {
                return false;
            }
            document.Parse(body.data(), body.size());
            return !document.HasParseError();
        }

        String WidgetStyleKind(const WidgetJson &node)
        {
            const String type = WidgetString(node, "_type_name");
            if (type == "Ailu::UI::Button")
            {
                return "button";
            }
            if (type == "Ailu::UI::Canvas" || type == "Ailu::UI::LinearBox" || type == "Ailu::UI::HorizontalBox" ||
                type == "Ailu::UI::VerticalBox" || type == "Ailu::UI::Border" || type == "Ailu::UI::Text" || type == "Ailu::UI::Image")
            {
                return "visual";
            }
            return {};
        }

        void RemapWidgetCopy(WidgetJson &node, WidgetAllocator &allocator, std::set<Guid> &used_guids, WidgetJson &mapping)
        {
            const String old_guid = WidgetString(node, "_guid");
            Guid new_guid;
            do
            {
                new_guid = Guid::Generate();
            } while (!used_guids.insert(new_guid).second);
            node["_guid"].SetString(new_guid.ToString().c_str(), allocator);
            WidgetJson item(rapidjson::kObjectType);
            item.AddMember("source_guid", WidgetJson(old_guid.c_str(), allocator), allocator);
            item.AddMember("copied_guid", WidgetJson(new_guid.ToString().c_str(), allocator), allocator);
            mapping.PushBack(std::move(item), allocator);
            if (node.HasMember("_children"))
            {
                for (auto &child : node["_children"].GetArray())
                {
                    RemapWidgetCopy(child, allocator, used_guids, mapping);
                }
            }
        }
    }

    String InspectWidgetStyle(const WidgetAsset &asset, const Guid &element_guid, Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        rapidjson::Document document;
        if (!element_guid.IsValid() || !ReadWidgetReuseDocument(asset, document, diagnostics))
        {
            WidgetAuthoringFailure(diagnostics, {}, "element_guid", "WIDGET_REUSE_INVALID", "A valid authored element identity is required");
            return {};
        }
        const auto *node = FindWidgetNode(document["_root"], element_guid.ToString());
        const String kind = node != nullptr ? WidgetStyleKind(*node) : String{};
        if (kind.empty() || !node->HasMember("_style_override") || !(*node)["_style_override"].IsObject())
        {
            WidgetAuthoringFailure(diagnostics, {}, "element_guid", "WIDGET_STYLE_UNSUPPORTED", "Select an existing persisted Button or visual style control");
            return {};
        }
        rapidjson::Document result(rapidjson::kObjectType);
        auto &allocator = result.GetAllocator();
        result.AddMember("element_guid", WidgetJson(element_guid.ToString().c_str(), allocator), allocator);
        result.AddMember("control_type", WidgetJson(WidgetString(*node, "_type_name").c_str(), allocator), allocator);
        result.AddMember("style_kind", WidgetJson(kind.c_str(), allocator), allocator);
        result.AddMember("style_override", WidgetJson((*node)["_style_override"], allocator), allocator);
        result.AddMember("mode", "copy_baked", allocator);
        result.AddMember("precedence", "local_override > copied_preset > current_theme_default", allocator);
        return WriteWidgetJson(result);
    }

    bool PrepareWidgetTemplateCopy(const WidgetAsset &source, const Guid &source_element, const WidgetAsset &destination,
                                   const Guid &parent, u32 index, const String &slot_json, String &operations_json, String &guid_map_json,
                                   Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        operations_json.clear();
        guid_map_json.clear();
        rapidjson::Document source_document, destination_document, slot;
        if (!source_element.IsValid() || !parent.IsValid() || !ReadWidgetReuseDocument(source, source_document, diagnostics) ||
            !ReadWidgetReuseDocument(destination, destination_document, diagnostics))
        {
            return WidgetAuthoringFailure(diagnostics, {}, "template", "WIDGET_REUSE_INVALID", "Valid source/parent identities and Widget trees are required");
        }
        if (slot_json.size() > kWidgetAuthoringBytes)
        {
            return WidgetAuthoringFailure(diagnostics, {}, "slot", "WIDGET_REUSE_INVALID", "Destination slot exceeds the document byte limit");
        }
        slot.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(slot_json.data(), slot_json.size());
        if (slot.HasParseError() || !slot.IsObject())
        {
            return WidgetAuthoringFailure(diagnostics, {}, "slot", "WIDGET_REUSE_INVALID", "A complete destination-owned slot object is required");
        }
        const auto *node = FindWidgetNode(source_document["_root"], source_element.ToString());
        if (node == nullptr || FindWidgetNode(destination_document["_root"], parent.ToString()) == nullptr)
        {
            return WidgetAuthoringFailure(diagnostics, {}, "template", "WIDGET_REUSE_INVALID", "Source element or destination parent does not exist");
        }
        rapidjson::Document operations(rapidjson::kArrayType);
        auto &allocator = operations.GetAllocator();
        WidgetJson copied(*node, allocator);
        std::set<Guid> used_guids;
        CollectWidgetIdentities(source_document["_root"], used_guids);
        CollectWidgetIdentities(destination_document["_root"], used_guids);
        WidgetJson mapping(rapidjson::kArrayType);
        RemapWidgetCopy(copied, allocator, used_guids, mapping);
        if (copied.HasMember("_slot_obj"))
        {
            copied["_slot_obj"].CopyFrom(slot, allocator);
        }
        else
        {
            copied.AddMember("_slot_obj", WidgetJson(slot, allocator), allocator);
        }
        WidgetJson operation(rapidjson::kObjectType);
        operation.AddMember("op", "add", allocator);
        operation.AddMember("parent_guid", WidgetJson(parent.ToString().c_str(), allocator), allocator);
        operation.AddMember("index", index, allocator);
        operation.AddMember("node", std::move(copied), allocator);
        operations.PushBack(std::move(operation), allocator);
        const String prepared = WriteWidgetJson(operations);
        if (PrepareWidgetAssetPatch(destination, prepared, diagnostics) == nullptr)
        {
            return false; // Includes the complete destination tree depth/count/byte and parent slot checks.
        }
        operations_json = prepared;
        guid_map_json = WriteWidgetJson(mapping);
        return true;
    }

    bool PrepareWidgetStyleCopy(const WidgetAsset &source, const Guid &source_element, const WidgetAsset &destination,
                                const Guid &destination_element, String &operations_json, Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        operations_json.clear();
        const String source_style = InspectWidgetStyle(source, source_element, diagnostics);
        const String target_style = InspectWidgetStyle(destination, destination_element, diagnostics);
        if (source_style.empty() || target_style.empty())
        {
            return false;
        }
        rapidjson::Document preset, target;
        preset.Parse(source_style.data(), source_style.size());
        target.Parse(target_style.data(), target_style.size());
        if (WidgetString(preset, "style_kind") != WidgetString(target, "style_kind"))
        {
            return WidgetAuthoringFailure(diagnostics, {}, "element_guid", "WIDGET_STYLE_TYPE_MISMATCH", "Button and generic visual presets cannot be mixed");
        }
        auto &local = target["style_override"];
        const auto &copied = preset["style_override"];
        if (!local.HasMember("_override_mask") || !copied.HasMember("_override_mask") ||
            !local["_override_mask"].IsUint() || !copied["_override_mask"].IsUint())
        {
            return WidgetAuthoringFailure(diagnostics, {}, "style_override", "WIDGET_STYLE_INVALID", "Serialized override masks must be unsigned");
        }
        const u32 local_mask = local["_override_mask"].GetUint(), preset_mask = copied["_override_mask"].GetUint();
        if (((local_mask | preset_mask) & ~1023u) != 0u)
        {
            return WidgetAuthoringFailure(diagnostics, {}, "style_override", "WIDGET_STYLE_INVALID", "Unknown persisted override mask bits");
        }
        const bool is_button = WidgetString(preset, "style_kind") == "button";
        const char *const button_fields[] = {"_normal", "_hovered", "_pressed", "_focused", "_disabled", "_padding", "_min_size", "_font_size",
                                             "_font_role", "_transition"};
        const char *const visual_fields[] = {"_background", "_foreground", "_content_color", "_border_width", "_corner_radius", "_border_color",
                                             "_opacity", "_padding", "_font_size", "_font_role"};
        const u32 inherited_mask = preset_mask & ~local_mask;
        for (u32 bit = 0u; bit < 10u; ++bit)
        {
            if ((inherited_mask & (1u << bit)) == 0u)
            {
                continue;
            }
            const char *field = is_button ? button_fields[bit] : visual_fields[bit];
            if (!copied.HasMember(field) || !local.HasMember(field))
            {
                return WidgetAuthoringFailure(diagnostics, {}, "style_override", "WIDGET_STYLE_INVALID", "Persisted style field is unavailable");
            }
            local[field].CopyFrom(copied[field], target.GetAllocator());
        }
        local["_override_mask"].SetUint(local_mask | preset_mask);
        rapidjson::Document operations(rapidjson::kArrayType);
        auto &allocator = operations.GetAllocator();
        if (inherited_mask != 0u)
        {
            WidgetJson operation(rapidjson::kObjectType);
            operation.AddMember("op", "set_property", allocator);
            operation.AddMember("guid", WidgetJson(destination_element.ToString().c_str(), allocator), allocator);
            operation.AddMember("property", "_style_override", allocator);
            operation.AddMember("value", WidgetJson(local, allocator), allocator);
            operations.PushBack(std::move(operation), allocator);
            if (PrepareWidgetAssetPatch(destination, WriteWidgetJson(operations), diagnostics) == nullptr)
            {
                return false;
            }
        }
        operations_json = WriteWidgetJson(operations);
        return true;
    }

}
