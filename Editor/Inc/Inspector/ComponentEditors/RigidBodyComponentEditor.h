#pragma once
#include "Inspector/MultiComponentEditor.h"

namespace Ailu::Editor
{
    class RigidBodyComponentEditor final : public IComponentEditor
    {
    public:
        void Build(ComponentEditorContext &context) override;
        void Refresh(ComponentEditorContext &context) override { _editor.Refresh(context); }
        bool NeedsRebuild(const ComponentEditorContext &context) const override { return _editor.NeedsRebuild(context); }
        bool SupportsMultiEdit() const override { return true; }
    private:
        MultiComponentEditor _editor;
    };
}
