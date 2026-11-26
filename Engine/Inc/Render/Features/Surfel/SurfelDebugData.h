#pragma once
#ifndef __SURFEL_DEBUG_DATA_H__
#define __SURFEL_DEBUG_DATA_H__

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/Buffer.h"

#include <cstdint>
#include <span>

namespace Ailu::Render
{
    inline constexpr u32 kSurfelDebugValidFlag = 1u;

    struct SurfelDebugData
    {
        Vector3f _position = Vector3f::kZero;
        f32 _radius = 0.1f;
        Vector3f _normal = Vector3f::kUp;
        u32 _cascade_level = 0u;
        Vector3f _irradiance = Vector3f::kZero;
        u32 _sample_count = 0u;
        u32 _last_update_frame = 0u;
        u32 _flags = kSurfelDebugValidFlag;
        u32 _padding0 = 0u;
        u32 _padding1 = 0u;
    };

    static_assert(sizeof(SurfelDebugData) == 64u, "SurfelDebugData must match the HLSL structured buffer layout");

    class AILU_API SurfelDebugSource
    {
    public:
        static constexpr u32 kMaxDebugSurfels = 4096u;

        void SetPoints(std::span<const SurfelDebugData> points);
        bool TrySetPoints(std::span<const SurfelDebugData> points);
        bool TryApplyLighting(u64 expected_point_revision, std::span<const SurfelDebugData> points);
        void LoadDefaultFixture(const Vector3f &anchor = Vector3f::kZero, u32 base_frame = 0u);
        void Clear();
        void SetDiskRadius(f32 radius);

        u32 PointCount() const { return static_cast<u32>(_points.size()); }
        u32 Capacity() const { return _buffer_capacity; }
        u64 PointRevision() const { return _point_revision; }
        bool IsEmpty() const { return _points.empty(); }
        GPUBuffer *Buffer() const { return _debug_points.get(); }
        GPUBuffer *CoverageBuffer() const
        {
            return _points.empty() ? _dummy_buffer.get() : _debug_points.get();
        }
        const Vector<SurfelDebugData> &Points() const { return _points; }

        bool UploadIfDirty();
        bool EnsureDummyBufferReady();

    private:
        Vector<SurfelDebugData> _points;
        Ref<GPUBuffer> _debug_points;
        Ref<GPUBuffer> _dummy_buffer;
        u32 _buffer_capacity = 0u;
        u64 _point_revision = 0u;
        bool _dirty = false;
    };
}

#endif // __SURFEL_DEBUG_DATA_H__
