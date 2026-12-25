#ifndef INSPECTOR_COMPONENTEDITORS_SCRIPTCOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_SCRIPTCOMPONENTEDITOR_H
#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"

namespace Ailu
{
    namespace Editor
    {
        class ScriptComponentEditor final : public IComponentEditor
        {
        public:
            void Build(ComponentEditorContext &context) override;
            void Refresh(ComponentEditorContext &context) override;

        private:
            ComponentEditSession _edit_session;
        };
    }// namespace Editor
}// namespace Ailu
#endif// INSPECTOR_COMPONENTEDITORS_SCRIPTCOMPONENTEDITOR_H
