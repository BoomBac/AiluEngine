#pragma once
#ifndef INSPECTOR_COMPONENTEDITORS_SPRITERENDERERCOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_SPRITERENDERERCOMPONENTEDITOR_H
#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"

namespace Ailu
{
    namespace Editor
    {
        class SpriteRendererComponentEditor final : public IComponentEditor
        {
        public:
            void Build(ComponentEditorContext &context) override;

        private:
            ComponentEditSession _edit_session;
        };
    }// namespace Editor
}// namespace Ailu
#endif
