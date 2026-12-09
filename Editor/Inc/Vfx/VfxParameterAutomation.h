#pragma once

#include "Automation/AutomationJson.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxSimulator.h"

namespace Ailu::Editor
{
    inline AutomationValue VfxParameterValues(const Vector<VfxParameterRuntimeValue> &parameters)
    {
        AutomationArray values;
        for (const auto &parameter: parameters)
        {
            AutomationValue active, pending;
            AutomationJson::Read(EncodeVfxParameterValue(parameter._value), active);
            if (parameter._has_pending)
                AutomationJson::Read(EncodeVfxParameterValue(parameter._pending_value), pending);
            values.emplace_back(AutomationObject{{"parameter_id", AutomationValue(parameter._parameter_id.ToString())},
                                                  {"value", std::move(active)}, {"pending_value", std::move(pending)},
                                                  {"has_pending", AutomationValue(parameter._has_pending)},
                                                  {"overridden", AutomationValue(parameter._overridden)}});
        }
        return AutomationValue(std::move(values));
    }
}
