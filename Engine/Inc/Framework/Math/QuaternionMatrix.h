#pragma once

#include "Framework/Math/Quaternion.h"
#include "Framework/Math/MatrixMath.h"

namespace Ailu
{
#pragma warning(push)
#pragma warning(disable : 4244)
    namespace Math
    {
        Matrix4x4f QuaternionToMatrix(const Quaternion &quaternion);
        Quaternion MatrixToQuaternion(const Matrix4x4f &matrix);
        void DecomposeMatrix(const Matrix4x4f &mat, Vector3f &t, Quaternion &r, Vector3f &s);
        void MatrixRotationQuaternion(Matrix4x4f &matrix, Quaternion q);
    }
#pragma warning(pop)
}
