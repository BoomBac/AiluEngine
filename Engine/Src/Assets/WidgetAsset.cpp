#include "Assets/WidgetAsset.h"
#include "Objects/JsonArchive.h"
#include "UI/Container.h"
#include "UI/Basic.h"
#include "Objects/Type.h"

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
