#pragma once
#include "Dock/DockWindow.h"
#include "generated/WeatherEditor.gen.h"
namespace Ailu::Editor
{
    ACLASS()
    class WeatherEditor : public DockWindow
    {
        GENERATED_BODY()
    public:
        WeatherEditor();
        ~WeatherEditor() override;
        void Update(f32 dt) override;
        String GetDockPersistenceId() const override { return "Ailu.WeatherEditor"; }
    private:
        struct Impl;
        Scope<Impl> _impl;
    };
}

