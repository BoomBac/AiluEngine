#include "Framework/Math/Vector.hpp"

#include <format>

namespace Ailu::Math::VectorFormatDetail
{
    std::string FormatVector2(float x, float y, int precision)
    {
        return std::format("{:.{}f},{:.{}f}", x, precision, y, precision);
    }

    std::string FormatVector2(double x, double y, int precision)
    {
        return std::format("{:.{}f},{:.{}f}", x, precision, y, precision);
    }

    std::string FormatVector3(float x, float y, float z, int precision)
    {
        return std::format("{:.{}f},{:.{}f},{:.{}f}", x, precision, y, precision, z, precision);
    }

    std::string FormatVector3(double x, double y, double z, int precision)
    {
        return std::format("{:.{}f},{:.{}f},{:.{}f}", x, precision, y, precision, z, precision);
    }

    std::string FormatVector4(float x, float y, float z, float w, int precision)
    {
        return std::format("{:.{}f},{:.{}f},{:.{}f},{:.{}f}", x, precision, y, precision, z, precision, w, precision);
    }

    std::string FormatVector4(double x, double y, double z, double w, int precision)
    {
        return std::format("{:.{}f},{:.{}f},{:.{}f},{:.{}f}", x, precision, y, precision, z, precision, w, precision);
    }
}
