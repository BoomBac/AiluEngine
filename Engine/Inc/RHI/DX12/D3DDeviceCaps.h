#pragma once

#include "Framework/Platform/Api.h"
#include "RHI/Types/DeviceCaps.h"
#include <d3d12.h>

namespace Ailu::RHI::DX12
{
    // No ownership transfer. Output is reset on failure; query once at device initialization, never on the draw path.
    AILU_API HRESULT QueryD3D12DeviceCapabilities(ID3D12Device *device, DeviceCaps &capabilities);
}
