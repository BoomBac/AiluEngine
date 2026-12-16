#pragma once
#include "Framework/Core/Containers/AllocatorContainers.h"
#ifndef __SKELETON__
#define __SKELETON__
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Transform.h"
#include "Pose.h"

namespace Ailu
{
    struct Joint
    {
        static constexpr u16 kInvalidJointIndex = 0xffff;
        String _name;
        u16 _parent = kInvalidJointIndex;
        u16 _self = kInvalidJointIndex;
        HeapVector<u16, EMemoryTag::kResource> _children;
        Matrix4x4f _inv_bind_pos = Matrix4x4f::Identity();
    };

    class AILU_API Skeleton
    {
    public:
        static i32 GetJointIndexByName(const Skeleton &sk, const String &name);
        Skeleton(const String &name);
        Skeleton();
        ~Skeleton();
        const u32 JointNum() const;
        CpuPayloadUsage GetCpuPayloadUsage() const;
        void AddJoint(const Joint &joint);
        void SetBindPoseLocalTransform(u32 index, const Transform &transform);
        void GetBindMatrixPalette(Vector<Matrix4x4f> &out) const;
        Joint &GetJoint(u32 index);
        Joint &GetJoint(const String &name);
        void Clear();
        void Rebuild();
        const bool operator==(const Skeleton &other) const;
        Joint &operator[](u32 index);
        const Joint &operator[](u32 index) const;
        //大部分情况下，bind和rest姿势是一致的
        [[nodiscard]] const Pose &GetBindPose() const;
        [[nodiscard]] const Pose &GetRestPose() const;
        // 迭代器
        auto begin() {return _joints.begin();};
        auto end() {return _joints.end();};
        auto begin() const {return _joints.cbegin();};
        auto end() const {return _joints.cend();};
    private:
        String _name;
        HeapVector<Joint, EMemoryTag::kResource> _joints;
        Pose _bind_pose;
    };
}// namespace Ailu


#endif// !SKELETON__
