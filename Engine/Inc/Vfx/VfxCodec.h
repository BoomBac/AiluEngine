#pragma once

#include "Vfx/VfxTypes.h"

namespace Ailu
{
    struct VfxDiagnostic
    {
        String _code;
        String _path;
        String _message;
        String _expected;
        String _actual;
    };

    struct VfxCodecResult
    {
        bool _success = false;
        String _error_code;
        String _message;
        Vector<VfxDiagnostic> _diagnostics;
    };

    AILU_API bool DecodeVfxEffect(StringView json, VfxEffectDesc &description, VfxCodecResult *result = nullptr);
    AILU_API bool ValidateVfxEffect(const VfxEffectDesc &description, VfxCodecResult *result = nullptr);
    AILU_API String EncodeVfxEffect(const VfxEffectDesc &description);
    AILU_API bool ValidateVfxParameterValue(const VfxParameterDesc &description, const VfxParameterValue &value, VfxCodecResult *result = nullptr);
    AILU_API bool DecodeVfxParameterValue(StringView json, const VfxParameterDesc &description, VfxParameterValue &value,
                                        VfxCodecResult *result = nullptr);
    AILU_API String EncodeVfxParameterValue(const VfxParameterValue &value);
    AILU_API String DescribeVfxSchema();
}// namespace Ailu
