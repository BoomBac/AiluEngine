#pragma once
#ifndef __ANIMATOR_COMPONENT_EDITOR_H__
#define __ANIMATOR_COMPONENT_EDITOR_H__

#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"

namespace Ailu
{
    namespace Editor
    {
        class AnimatorComponentEditor final : public IComponentEditor
        {
        public:
            void Build(ComponentEditorContext &context) override;

        private:
            ComponentEditSession _edit_session;
        };
    }// namespace Editor
}// namespace Ailu

#endif // __ANIMATOR_COMPONENT_EDITOR_H__
