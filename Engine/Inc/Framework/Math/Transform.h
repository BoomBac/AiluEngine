#pragma once
#ifndef __TRANSFORM_H__
#define __TRANSFORM_H__
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Vector.hpp"


namespace Ailu
{
    using Math::Matrix4x4f;
    using Math::Quaternion;
    using Math::Vector3f;

    //https://www.andre-gaschler.com/rotationconverter/
    struct Transform
    {
    public:
        Vector3f _position;
        Quaternion _rotation;
        Vector3f _scale;

        static Matrix4x4f ToMatrix(const Transform &t);

        static void ToMatrix(const Transform &transform, Matrix4x4f &out_matrix);

        //expensive! don't use realtime!
        static Transform FromMatrix(const Matrix4x4f &m);
        //transform b then a
        static Transform Combine(const Transform &a, const Transform &b);

        static Transform Inverse(const Transform &t);

        static Transform Mix(const Transform &a, const Transform &b, float t);

        static Vector3f TransformPoint(const Transform &a, const Vector3f &b);

        static Vector3f TransformVector(const Transform &a, const Vector3f &b);

        static Transform LocalInverse(const Transform &t);

    public:
        Transform() : _position(Vector3f::kZero), _rotation(Quaternion()), _scale(Vector3f::kOne) {}
        Transform(const Vector3f &p, const Quaternion &r, const Vector3f &s) : _position(p), _rotation(r), _scale(s) {}
    };

}// namespace Ailu


#endif// !TRANSFORM_H__
