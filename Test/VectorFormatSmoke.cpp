#include "Framework/Math/Vector.hpp"

#include <format>
#include <iostream>
#include <limits>
#include <string_view>

namespace
{
    bool Check(bool condition, std::string_view name)
    {
        if (!condition)
            std::cerr << "Vector formatting failed: " << name << '\n';
        return condition;
    }

    template<typename VectorType>
    bool RejectsNegativePrecision(const VectorType &value)
    {
        try
        {
            value.ToString(-1);
        }
        catch (const std::format_error &)
        {
            return true;
        }
        return false;
    }
}

int main()
{
    using namespace Ailu::Math;
    bool success = true;
    success &= Check(Vector2D<float>(1.25f, -0.0f).ToString() == "1.25,-0.00", "float 2 default and negative zero");
    success &= Check(Vector3D<float>(1.0f, 2.5f, -3.0f).ToString(3) == "1.000,2.500,-3.000", "float 3 precision");
    success &= Check(Vector4D<float>(1.0f, 2.0f, 3.0f, 4.0f).ToString(0) == "1,2,3,4", "float 4 precision");
    success &= Check(Vector2D<double>(1.0000000001, 2.0).ToString(10) == "1.0000000001,2.0000000000", "double 2 precision");
    success &= Check(Vector3D<double>(1.25, -0.0, 3.5).ToString() == "1.25,-0.00,3.50", "double 3 default");
    success &= Check(Vector4D<double>(1.0, 2.0, 3.0, 4.0).ToString(1) == "1.0,2.0,3.0,4.0", "double 4 precision");

    const float float_nan = std::numeric_limits<float>::quiet_NaN();
    const float float_inf = std::numeric_limits<float>::infinity();
    const double double_nan = std::numeric_limits<double>::quiet_NaN();
    const double double_inf = std::numeric_limits<double>::infinity();
    success &= Check(Vector3D<float>(float_nan, float_inf, -float_inf).ToString(4) ==
                         std::format("{:.{}f},{:.{}f},{:.{}f}", float_nan, 4, float_inf, 4, -float_inf, 4),
                     "float special values");
    success &= Check(Vector4D<double>(double_nan, double_inf, -double_inf, -0.0).ToString(5) ==
                         std::format("{:.{}f},{:.{}f},{:.{}f},{:.{}f}", double_nan, 5, double_inf, 5, -double_inf, 5, -0.0, 5),
                     "double special values");
    success &= Check(Vector2D<int>(-4, 9).ToString(7) == "-4,9", "signed integer fallback");
    success &= Check(Vector3D<unsigned>(0u, 1u, std::numeric_limits<unsigned>::max()).ToString(7) ==
                         std::format("{},{},{}", 0u, 1u, std::numeric_limits<unsigned>::max()),
                     "unsigned integer fallback");
    success &= Check(RejectsNegativePrecision(Vector2D<float>(1.0f, 2.0f)), "float negative precision");
    success &= Check(RejectsNegativePrecision(Vector4D<double>(1.0, 2.0, 3.0, 4.0)), "double negative precision");
    return success ? 0 : 1;
}
