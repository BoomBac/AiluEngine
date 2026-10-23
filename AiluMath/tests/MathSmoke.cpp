#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Geometry.h"

#include <cmath>
#include <iostream>

namespace
{
    bool Near(float value, float expected)
    {
        return std::abs(value - expected) < 0.0001f;
    }
}

int main()
{
    using namespace Ailu;
    using namespace Ailu::Math;

    const Vector3f a(1.0f, 0.0f, 0.0f);
    const Vector3f b(0.0f, 1.0f, 0.0f);
    const auto cross = CrossProduct(a, b);
    if (!Near(DotProduct(a, b), 0.0f) || !Near(cross.z, 1.0f))
        return 1;
    Vector3f quotient(4.0f, 6.0f, 8.0f);
    quotient /= Vector3f(2.0f, 2.0f, 2.0f);
    if (!Near(quotient.x, 2.0f) || !Near(quotient.z, 4.0f))
        return 2;

    const auto translation = MatrixTranslation(2.0f, 3.0f, 4.0f);
    const auto translated = TransformCoord(translation, Vector3f(1.0f, 2.0f, 3.0f));
    const auto restored = TransformCoord(MatrixInverse(translation), translated);
    if (!Near(translated.x, 3.0f) || !Near(translated.y, 5.0f) || !Near(translated.z, 7.0f)
        || !Near(restored.x, 1.0f) || !Near(restored.y, 2.0f) || !Near(restored.z, 3.0f))
        return 3;

    const auto rotation = Quaternion::AngleAxis(90.0f, Vector3f(0.0f, 1.0f, 0.0f));
    const auto rotation_matrix = QuaternionToMatrix(rotation);
    const auto rotated = TransformNormal(rotation_matrix, a);
    const auto rotated_direct = rotation * a;
    if (!Near(Magnitude(rotated), 1.0f) || !Near(rotated.x, rotated_direct.x)
        || !Near(rotated.y, rotated_direct.y) || !Near(rotated.z, rotated_direct.z))
        return 4;

    Matrix4x4f projection;
    BuildPerspectiveFovLHMatrix(projection, kPi * 0.5f, 1.0f, 0.1f, 100.0f);
    if (!std::isfinite(projection[0][0]) || Near(projection[0][0], 0.0f))
        return 5;
    // Ailu uses reversed Z: near maps to one and far maps to zero.
    const auto check_depth = [](const Matrix4x4f &matrix, float near_z, float far_z)
    {
        const auto near_clip = TransformVector(matrix, Vector4f(0.0f, 0.0f, near_z, 1.0f));
        const auto far_clip = TransformVector(matrix, Vector4f(0.0f, 0.0f, far_z, 1.0f));
        const auto near_depth = near_clip.z / near_clip.w;
        const auto far_depth = far_clip.z / far_clip.w;
        if (!Near(near_depth, 1.0f) || !Near(far_depth, 0.0f))
        {
            std::cerr << "Reversed-Z projection mismatch: near=" << near_depth << ", far=" << far_depth << '\n';
            return false;
        }
        return true;
    };
    if (!check_depth(projection, 0.1f, 100.0f))
        return 7;
    BuildPerspectiveFovRHMatrix(projection, kPi * 0.5f, 1.0f, 0.1f, 100.0f);
    if (!check_depth(projection, -0.1f, -100.0f))
        return 8;
    BuildOrthographicMatrix(projection, -1.0f, 1.0f, 1.0f, -1.0f, 0.1f, 100.0f);
    if (!check_depth(projection, 0.1f, 100.0f))
        return 9;
    if (!Near(TransformCoord(MatrixReverseZ(Matrix4x4f::Identity()), Vector3f(0.0f, 0.0f, 0.25f)).z, 0.75f))
        return 10;
    const Sphere sphere{Vector3f(1.0f, 2.0f, 3.0f), 2.0f};
    const auto moved_sphere = sphere * translation;
    if (!Near(moved_sphere._center.x, 3.0f) || !Near(moved_sphere._center.z, 7.0f)
        || !Near(moved_sphere._radius, 2.0f))
        return 6;
    std::cout << "AiluMathSmoke PASS\n";
    return 0;
}
