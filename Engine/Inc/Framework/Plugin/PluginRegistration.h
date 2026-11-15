#pragma once
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"

namespace Ailu
{
    // Engine-issued, process-unique per load attempt. Zero is invalid; never reused on reload.
    struct PluginToken
    {
        u64 _value = 0;
        bool operator==(const PluginToken&) const = default;
    };

    struct PluginRegistrationHandle
    {
        PluginToken _owner;
        u64 _value = 0;
        bool operator==(const PluginRegistrationHandle&) const = default;
    };

    enum class EPluginRegistrationType : u8
    {
        kHostRecord,
        kAutomationMethod,
    };

    // Records stay Engine-owned. kAutomationMethod stores only the host-issued
    // service handle, never plugin callbacks or plugin-owned cleanup targets.
    struct PluginRegistrationRecord
    {
        PluginToken _owner;
        PluginRegistrationHandle _handle;
        EPluginRegistrationType _type = EPluginRegistrationType::kHostRecord;
        String _name;
        u64 _service_handle = 0;
    };
}
