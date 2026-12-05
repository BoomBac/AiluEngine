#include "Assets/WidgetAssetValidation.h"

#include "Assets/WidgetAsset.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "UI/UISlot.h"
#include "UI/Basic.h"

#include <Ext/rapidjson/inc/document.h>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>

namespace Ailu
{
    namespace
    {
        constexpr size_t kMaximumDocumentBytes = 16u * 1024u * 1024u;
        constexpr u32 kMaximumElementDepth = 128u;
        constexpr u32 kMaximumElementCount = 16384u;

        bool Fail(Vector<WidgetValidationDiagnostic> &diagnostics, const WString &asset_path, const String &element_path, const char *code,
                  const String &actual, const String &expected, const String &message)
        {
            diagnostics.push_back({code, asset_path, element_path, actual, expected, message});
            return false;
        }

        String ReadString(const rapidjson::Value &value, const char *field)
        {
            if (!value.IsObject() || !value.HasMember(field) || !value[field].IsString())
                return {};
            String text(value[field].GetString(), value[field].GetStringLength());
            return text.find('\0') == String::npos ? text : String{};
        }

        bool IsDerivedFrom(const Type *type, const Type *base)
        {
            for (; type != nullptr; type = type->BaseType())
                if (type == base)
                    return true;
            return false;
        }

        struct WidgetTreeValidator
        {
            const WString &_asset_path;
            Vector<WidgetValidationDiagnostic> &_diagnostics;
            std::set<Guid> _guids;
            std::map<const Type *, const Type *> _child_slot_types;
            u32 _element_count = 0u;

            bool Check(const rapidjson::Value &element, const String &path, const Type *expected_slot, u32 depth)
            {
                if (depth > kMaximumElementDepth || ++_element_count > kMaximumElementCount)
                    return Fail(_diagnostics, _asset_path, path, "WIDGET_TREE_LIMIT", "oversized tree", "bounded UI tree",
                                "Widget tree exceeds the supported element count or depth");
                if (!element.IsObject() || (element.HasMember("_has_value") &&
                    (!element["_has_value"].IsBool() || !element["_has_value"].GetBool())))
                    return Fail(_diagnostics, _asset_path, path, "WIDGET_ELEMENT_INVALID", "null/non-object", "UIElement object",
                                "Widget controls must be non-null serialized UIElement objects");

                const String type_name = ReadString(element, "_type_name");
                const Type *element_type = type_name.empty() ? nullptr : Type::Find(type_name);
                if (element_type == nullptr || !IsDerivedFrom(element_type, UI::UIElement::StaticType()) || !element_type->CanCreateInstance())
                    return Fail(_diagnostics, _asset_path, path, "WIDGET_CONTROL_TYPE_INVALID", type_name, "constructible Ailu::UI::UIElement",
                                "Widget control type is unknown, abstract, or is not a UIElement");

                if (element.HasMember("_guid"))
                {
                    const String text = ReadString(element, "_guid");
                    const Guid guid(text);
                    bool valid = text.size() == 36u && guid.IsValid();
                    for (size_t index = 0u; valid && index < text.size(); ++index)
                    {
                        const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                        valid = separator ? text[index] == '-' : std::isxdigit(static_cast<unsigned char>(text[index])) != 0;
                    }
                    if (!valid)
                        return Fail(_diagnostics, _asset_path, path + "._guid", "WIDGET_ELEMENT_GUID_INVALID", guid.ToString(), "valid GUID",
                                    "A present control GUID must be valid; omit the field to retain legacy constructor identity");
                    if (!_guids.emplace(guid).second)
                        return Fail(_diagnostics, _asset_path, path + "._guid", "WIDGET_ELEMENT_GUID_CONFLICT", guid.ToString(), "unique control GUID",
                                    "Control GUID is duplicated in the same Widget tree");
                }

                const Type *slot_type = UI::UISlot::StaticType();
                if (element.HasMember("_slot_obj"))
                {
                    const auto &slot = element["_slot_obj"];
                    // Null/missing slots use UIElement::EnsureSlotObject's UISlot default.
                    if (!slot.IsObject() || !slot.HasMember("_has_value") || !slot["_has_value"].IsBool())
                        return Fail(_diagnostics, _asset_path, path + "._slot_obj", "WIDGET_SLOT_INVALID", "invalid slot reference", "UISlot reference",
                                    "Slot must use the existing serialized reference representation");
                    if (slot["_has_value"].GetBool())
                    {
                        const String slot_name = ReadString(slot, "_type_name");
                        slot_type = slot_name.empty() ? nullptr : Type::Find(slot_name);
                        if (slot_type == nullptr || !IsDerivedFrom(slot_type, UI::UISlot::StaticType()) || !slot_type->CanCreateInstance())
                            return Fail(_diagnostics, _asset_path, path + "._slot_obj", "WIDGET_SLOT_TYPE_INVALID", slot_name, "constructible Ailu::UI::UISlot",
                                        "Slot type is unknown, abstract, or is not a UISlot");
                    }
                }
                if (expected_slot != nullptr && !IsDerivedFrom(slot_type, expected_slot))
                    return Fail(_diagnostics, _asset_path, path + "._slot_obj", "WIDGET_SLOT_TYPE_MISMATCH", slot_type->FullName(),
                                expected_slot->FullName(), "Child slot type does not satisfy its parent control's layout contract");

                if (!element.HasMember("_children"))
                    return true; // Legacy controls without children retain an empty child list.
                const auto &children = element["_children"];
                if (!children.IsArray())
                    return Fail(_diagnostics, _asset_path, path + "._children", "WIDGET_CHILDREN_INVALID", "non-array", "UIElement array",
                                "Control children must be an array; for a leaf use [] or omit _children");
                if (children.Empty())
                    return true;
                if (IsDerivedFrom(element_type, UI::Text::StaticType()) || IsDerivedFrom(element_type, UI::Image::StaticType()) ||
                    IsDerivedFrom(element_type, UI::ProgressBar::StaticType()) || IsDerivedFrom(element_type, UI::Slider::StaticType()) ||
                    IsDerivedFrom(element_type, UI::CheckBox::StaticType()))
                    return Fail(_diagnostics, _asset_path, path + "._children", "WIDGET_LEAF_CHILDREN_INVALID", type_name, "empty child array",
                                "This leaf control does not render children; place sibling controls in a Canvas or LinearBox");
                if (IsDerivedFrom(element_type, UI::Border::StaticType()) && children.Size() > 1u)
                    return Fail(_diagnostics, _asset_path, path + "._children[1]", "WIDGET_CHILD_COUNT_INVALID", type_name, "at most one child",
                                "Border accepts one content child; wrap multiple controls in a Canvas or LinearBox");

                const auto found = _child_slot_types.find(element_type);
                const Type *child_slot_type = found != _child_slot_types.end() ? found->second : nullptr;
                if (found == _child_slot_types.end())
                {
                    // Probe only the parent's existing factory; never deserialize input into this temporary control.
                    const Scope<UI::UIElement> control(element_type->CreateInstance<UI::UIElement>());
                    if (control == nullptr || (child_slot_type = control->ChildSlotType()) == nullptr)
                        return Fail(_diagnostics, _asset_path, path, "WIDGET_CHILD_SLOT_INVALID", type_name, "parent child-slot factory",
                                    "Control could not provide its child-slot contract");
                    _child_slot_types.emplace(element_type, child_slot_type);
                }
                for (rapidjson::SizeType index = 0u; index < children.Size(); ++index)
                    if (!Check(children[index], path + "._children[" + std::to_string(index) + "]", child_slot_type, depth + 1u))
                        return false;
                return true;
            }
        };
    }

    bool ValidateWidgetDocumentJson(const String &json, const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        if (json.empty() || json.size() > kMaximumDocumentBytes)
            return Fail(diagnostics, asset_path, "$", "WIDGET_DOCUMENT_INVALID", "empty/oversized", "WidgetAssetDocument",
                        "Widget document is empty or exceeds the supported size");
        rapidjson::Document document;
        document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (document.HasParseError() || !document.IsObject())
            return Fail(diagnostics, asset_path, "$", "WIDGET_DOCUMENT_INVALID", "invalid JSON", "WidgetAssetDocument object",
                        "Widget document must be a valid JSON object");
        if (!document.HasMember("_design_size") || !document["_design_size"].IsArray() || document["_design_size"].Size() != 2u)
            return Fail(diagnostics, asset_path, "_design_size", "WIDGET_DESIGN_SIZE_INVALID", "missing/non-vector", "two positive finite numbers",
                        "Widget design size must be the existing two-component vector representation");
        for (const auto &axis : document["_design_size"].GetArray())
            if (!axis.IsNumber() || !std::isfinite(axis.GetDouble()) || axis.GetDouble() > std::numeric_limits<f32>::max() ||
                static_cast<f32>(axis.GetDouble()) <= 0.0f)
                return Fail(diagnostics, asset_path, "_design_size", "WIDGET_DESIGN_SIZE_INVALID", "non-positive/non-finite", "two positive finite numbers",
                            "Widget design size must remain representable and positive");
        if (!document.HasMember("_root") || !document["_root"].IsObject() || !document["_root"].HasMember("_has_value") ||
            !document["_root"]["_has_value"].IsBool() || !document["_root"]["_has_value"].GetBool())
            return Fail(diagnostics, asset_path, "_root", "WIDGET_ROOT_INVALID", "missing/null root", "non-null UIElement reference",
                        "Widget document requires a serialized root control");
        WidgetTreeValidator validator{asset_path, diagnostics, {}, {}};
        return validator.Check(document["_root"], "_root", nullptr, 0u);
    }

    bool ValidateWidgetDocumentFile(const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        std::ifstream input(std::filesystem::path(asset_path), std::ios::binary | std::ios::ate);
        const auto length = input ? input.tellg() : std::streampos(-1);
        if (length <= 0 || static_cast<u64>(length) > kMaximumDocumentBytes)
            return Fail(diagnostics, asset_path, "$", "WIDGET_DOCUMENT_READ_FAILED", "missing/unreadable/oversized", "readable WidgetAssetDocument",
                        "Widget document could not be read within the supported size");
        String json(static_cast<size_t>(length), '\0');
        input.seekg(0);
        if (!input.read(json.data(), static_cast<std::streamsize>(json.size())))
            return Fail(diagnostics, asset_path, "$", "WIDGET_DOCUMENT_READ_FAILED", "read failure", "readable WidgetAssetDocument",
                        "Widget document could not be read completely");
        return ValidateWidgetDocumentJson(json, asset_path, diagnostics);
    }

    bool ValidateWidgetAsset(const WidgetAsset &asset, const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics)
    {
        WidgetAssetDocument document;
        document._design_size = asset.DesignSize();
        document._root = asset.RootRef();
        JsonArchive archive;
        for (const auto &property : document.GetType()->GetProperties())
            property.Serialize(&document, archive);
        return ValidateWidgetDocumentJson(archive.SaveToString(), asset_path, diagnostics);
    }
}
