#ifndef INSPECTOR_COMPONENTEDITORS_POSTPROCESSVOLUMECOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_POSTPROCESSVOLUMECOMPONENTEDITOR_H
#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"

namespace Ailu
{
    namespace Editor
    {
        class PostprocessVolumeComponentEditor final : public IComponentEditor
        {
        public:
            void Build(ComponentEditorContext &context) override;

        private:
            ComponentEditSession _edit_session;
        };
    }// namespace Editor
}// namespace Ailu
#endif
