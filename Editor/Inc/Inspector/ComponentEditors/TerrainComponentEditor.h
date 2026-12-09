#pragma once
#include "Inspector/IComponentEditor.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Math/Guid.h"

namespace Ailu::UI { class Text; }
namespace Ailu::Editor
{
    class TerrainComponentEditor final : public IComponentEditor
    {
    public:
        void Build(ComponentEditorContext &context) override;
        void Refresh(ComponentEditorContext &context) override;
        bool NeedsRebuild(const ComponentEditorContext &context) const override;
    private:
        UI::Text *_dimensions = nullptr;
        UI::Text *_status = nullptr;
        UI::Text *_instances = nullptr;
        Guid _asset_guid = Guid::EmptyGuid();
    };
}