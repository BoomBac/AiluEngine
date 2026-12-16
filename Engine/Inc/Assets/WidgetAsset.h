#pragma once

#ifndef __WIDGET_ASSET_H__
#define __WIDGET_ASSET_H__

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Framework/Common/CpuPayload.h"
#include "UI/UIElement.h"
#include "UI/Widget.h"
#include "generated/WidgetAsset.gen.h"

namespace Ailu
{
    AILU_API Ref<UI::UIElement> CloneUIElementTree(const Ref<UI::UIElement> &source);

    ACLASS()
    class AILU_API WidgetAsset : public Object, public ICpuPayloadProvider
    {
        GENERATED_BODY()

    public:
        WidgetAsset();
        explicit WidgetAsset(const String &name);
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        CpuPayloadUsage GetCpuPayloadUsage(CpuPayloadContext &context) const final;

        const Vector2f &DesignSize() const { return _design_size; }
        void SetDesignSize(const Vector2f &design_size) { _design_size = design_size; }
        UI::UIElement *Root() const { return _root.get(); }
        const Ref<UI::UIElement> &RootRef() const { return _root; }
        void SetRoot(Ref<UI::UIElement> root);
        Ref<UI::Widget> CreateInstance() const;

    private:
        APROPERTY()
        Vector2f _design_size = {1920.0f, 1080.0f};
        APROPERTY()
        Ref<UI::UIElement> _root;
    };

    ACLASS()
    class AILU_API WidgetAssetDocument : public Object, public ICpuPayloadProvider
    {
        GENERATED_BODY()

    public:
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        CpuPayloadUsage GetCpuPayloadUsage(CpuPayloadContext &context) const final;
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector2f _design_size = {1920.0f, 1080.0f};
        APROPERTY()
        Ref<UI::UIElement> _root;
    };
}

#endif
