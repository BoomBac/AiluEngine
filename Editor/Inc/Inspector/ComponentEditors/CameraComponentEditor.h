#ifndef INSPECTOR_COMPONENTEDITORS_CAMERACOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_CAMERACOMPONENTEDITOR_H
#include "Inspector/MultiComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"

namespace Ailu
{
    namespace Editor
    {
        class CameraComponentEditor final : public IComponentEditor
        {
        public:
            void Build(ComponentEditorContext &context) override;
            void Refresh(ComponentEditorContext &context) override { _shared_fields.Refresh(context); }
            bool NeedsRebuild(const ComponentEditorContext &context) const override;
        private:
            MultiComponentEditor _shared_fields;
            ComponentEditSession _edit_session;
            int _cached_type = -1;
            int _cached_lens_mode = -1;
            int _cached_exposure_mode = -1;
        };
    }// namespace Editor
}// namespace Ailu
#endif
