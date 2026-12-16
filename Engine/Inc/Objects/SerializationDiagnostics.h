#pragma once
#include "Framework/Core/Types.h"
#include "Framework/Platform/Api.h"
#include <source_location>
#include <string_view>

namespace Ailu
{
    AILU_API bool IsSerializationDiagnosticEnabled(bool warning);
    AILU_API void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format);
    AILU_API void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format,
                                           std::string_view value);
    AILU_API void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format,
                                           std::string_view first, std::string_view second);
    AILU_API void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format, u64 value);
    AILU_API void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format,
                                           u64 first, u64 second);
}

#define AE_SERIALIZATION_DIAGNOSTIC(warning, msg, ...)                                                                    \
    do                                                                                                                  \
    {                                                                                                                   \
        if (Ailu::IsSerializationDiagnosticEnabled(warning))                                                            \
        {                                                                                                               \
            Ailu::ReportSerializationDiagnostic(warning, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); \
        }                                                                                                               \
    } while (false);
#define AE_SERIALIZATION_ERROR(msg, ...) AE_SERIALIZATION_DIAGNOSTIC(false, msg, ##__VA_ARGS__)
#define AE_SERIALIZATION_WARNING(msg, ...) AE_SERIALIZATION_DIAGNOSTIC(true, msg, ##__VA_ARGS__)
