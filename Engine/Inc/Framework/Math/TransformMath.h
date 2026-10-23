#pragma once

#include "Framework/Math/MatrixMath.h"

namespace Ailu
{
#pragma warning(push)
#pragma warning(disable : 4244)
    namespace Math
    {
        void TransformVector(Vector4f &vector, const Matrix4x4f &matrix);
        Vector4f TransformVector(const Matrix4x4f &matrix, const Vector4f &v);
        Vector3f MultipyVector(const Vector3f &v, const Matrix4x4f &mat);

        void TransformCoord(Vector3f &vector, const Matrix4x4f &matrix);
        Vector3f TransformCoord(const Matrix4x4f &matrix, const Vector3f &vector);

        void TransformNormal(Vector3f &vector, const Matrix4x4f &matrix);
        [[nodiscard]] Vector3f TransformNormal(const Matrix4x4f &matrix, const Vector3f &vector);

        void MatrixTranslation(Matrix4x4f &matrix, float x, float y, float z);
        Matrix4x4f MatrixTranslation(float x, float y, float z);
        Matrix4x4f MatrixTranslation(const Vector3f &translation);

        void MatrixRotationX(Matrix4x4f &matrix, float radius);
        Matrix4x4f MatrixRotationX(const float &radius);
        void MatrixRotationY(Matrix4x4f &matrix, float radius);
        Matrix4x4f MatrixRotationY(const float &radius);
        void MatrixRotationZ(Matrix4x4f &matrix, const float &radius);
        Matrix4x4f MatrixRotationZ(const float &radius);
        void MatrixRotationAxis(Matrix4x4f &matrix, const Vector3f &axis, float radius);
        void MatrixRotationYawPitchRoll(
            Matrix4x4f &matrix, const float &yaw, const float &pitch, const float &roll);
        Matrix4x4f MatrixRotationYawPitchRoll(const float &yaw, const float &pitch, const float &roll);
        Matrix4x4f MatrixRotationYawPitchRoll(const Vector3f &rotation);

        void MatrixScale(Matrix4x4f &matrix, float x, float y, float z);
        Matrix4x4f MatrixScale(float x, float y, float z);
        Matrix4x4f MatrixScale(const Vector3f &scale);
    }
#pragma warning(pop)
}
