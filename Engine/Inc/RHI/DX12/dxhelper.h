#pragma once
#ifndef __DXHELPER_H__
#define __DXHELPER_H__
//*********************************************************
//
// Copyright (c) Microsoft. All rights reserved.
// This code is licensed under the MIT License (MIT).
// THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
// IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
// PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.
//
//*********************************************************

#include <d3d12.h>
#include <stdexcept>
#include <cstdio>
#include "Framework/Core/StringEncoding.h"

inline std::string HrToString(HRESULT hr)
{
    char s_str[64] = {};
    sprintf_s(s_str, "HRESULT of 0x%08X", static_cast<UINT>(hr));
    return std::string(s_str);
}

class HrException : public std::runtime_error
{
public:
    HrException(HRESULT hr) : std::runtime_error(HrToString(hr)), _hr(hr) {}
    HRESULT Error() const { return _hr; }
private:
    const HRESULT _hr;
};


inline void ThrowIfFailed(HRESULT hr)
{
    if (FAILED(hr))
    {
        throw HrException(hr);
    }
}

inline void ThrowIfFalse(bool value)
{
    ThrowIfFailed(value ? S_OK : E_FAIL);
}

// Assign a native name only in debug builds, matching the historical naming contract.
inline void SetName(ID3D12Object *object, LPCWSTR name)
{
#if defined(_DEBUG) || defined(DBG)
    if (object != nullptr) object->SetName(name);
#endif
}

namespace Ailu::RHI::DX12
{
    inline void SetDebugResourceName(ID3D12Resource *resource, const String &name)
    {
#if defined(_DEBUG) || defined(DBG)
        WString wide_name;
        if (resource != nullptr && Utf8ToWide(name, wide_name)) resource->SetName(wide_name.c_str());
#endif
    }
}
#endif // !__DXHELPER_H__
