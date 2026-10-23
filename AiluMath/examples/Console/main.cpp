#include "Framework/Math/ALMath.hpp"

#include <cmath>
#include <iostream>

int main()
{
    using namespace Ailu::Math;
    const auto translation = MatrixTranslation(2.0f, 3.0f, 4.0f);
    const auto result = TransformCoord(translation, Vector3f(1.0f, 2.0f, 3.0f));
    std::cout << result.ToString() << '\n';
    return std::abs(result.x - 3.0f) < 0.0001f && std::abs(result.y - 5.0f) < 0.0001f
                   && std::abs(result.z - 7.0f) < 0.0001f
               ? 0
               : 1;
}
