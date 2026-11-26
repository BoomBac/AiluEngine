#include "Render/Features/Surfel/SurfelDebugData.h"

#include "Framework/Common/Log.h"

#include <algorithm>

namespace Ailu::Render
{
    void SurfelDebugSource::SetPoints(std::span<const SurfelDebugData> points)
    {
        if (points.empty())
        {
            Clear();
            return;
        }
        const size_t count = std::min(points.size(), static_cast<size_t>(kMaxDebugSurfels));
        if (points.size() > kMaxDebugSurfels)
        {
            LOG_WARNING("SurfelDebugSource: clamping fixture points from {} to max {}", points.size(), kMaxDebugSurfels);
        }
        _points.assign(points.begin(), points.begin() + static_cast<std::ptrdiff_t>(count));
        _dirty = true;
    }

    void SurfelDebugSource::LoadDefaultFixture(const Vector3f &anchor, u32 base_frame)
    {
        // 3 valid disks (horizontal, vertical, tilted) + 1 invalid disk (flags = 0) for discard verification.
        Vector<SurfelDebugData> fixture(4u);

        fixture[0]._position = anchor + Vector3f(0.0f, 0.02f, 0.0f);
        fixture[0]._radius = 0.45f;
        fixture[0]._normal = Vector3f(0.0f, 1.0f, 0.0f);
        fixture[0]._cascade_level = 0u;
        fixture[0]._irradiance = Vector3f(1.2f, 0.2f, 0.15f);
        fixture[0]._sample_count = 16u;
        fixture[0]._last_update_frame = base_frame;
        fixture[0]._flags = kSurfelDebugValidFlag;

        fixture[1]._position = anchor + Vector3f(-0.9f, 0.55f, 0.2f);
        fixture[1]._radius = 0.45f;
        fixture[1]._normal = Vector3f(1.0f, 0.0f, 0.0f);
        fixture[1]._cascade_level = 1u;
        fixture[1]._irradiance = Vector3f(0.15f, 0.9f, 0.25f);
        fixture[1]._sample_count = 64u;
        fixture[1]._last_update_frame = base_frame - 12u;
        fixture[1]._flags = kSurfelDebugValidFlag;

        fixture[2]._position = anchor + Vector3f(0.6f, 0.45f, 0.6f);
        fixture[2]._radius = 0.45f;
        fixture[2]._normal = Normalize(Vector3f(-1.0f, 1.0f, -1.0f));
        fixture[2]._cascade_level = 2u;
        fixture[2]._irradiance = Vector3f(0.2f, 0.4f, 1.4f);
        fixture[2]._sample_count = 256u;
        fixture[2]._last_update_frame = base_frame - 160u;
        fixture[2]._flags = kSurfelDebugValidFlag;

        fixture[3]._position = anchor + Vector3f(0.0f, 0.5f, 0.0f);
        fixture[3]._radius = 0.5f;
        fixture[3]._normal = Vector3f(0.0f, 1.0f, 0.0f);
        fixture[3]._cascade_level = 0u;
        fixture[3]._irradiance = Vector3f(10.0f, 10.0f, 0.0f);
        fixture[3]._sample_count = 1u;
        fixture[3]._last_update_frame = base_frame;
        fixture[3]._flags = 0u;

        SetPoints(fixture);
        LOG_INFO("SurfelDebugSource: loaded default fixture (4 points: 3 valid, 1 invalid; anchor={})",
                 anchor.ToString());
    }

    void SurfelDebugSource::SetDiskRadius(f32 radius)
    {
        for (auto &point : _points)
            point._radius = radius;
        _dirty = !_points.empty();
    }

    void SurfelDebugSource::Clear()
    {
        _points.clear();
        _debug_points.reset();
        _dummy_buffer.reset();
        _buffer_capacity = 0u;
        _dirty = false;
    }

    bool SurfelDebugSource::UploadIfDirty()
    {
        if (_points.empty())
            return false;

        const u32 point_count = static_cast<u32>(_points.size());
        if (_debug_points == nullptr || _buffer_capacity < point_count)
        {
            _debug_points.reset();
            const u32 new_capacity = std::min(kMaxDebugSurfels, std::max<u32>(point_count, 64u));
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(SurfelDebugData);
            desc._element_num = new_capacity;
            desc._size = desc._element_size * desc._element_num;
            desc._is_readable = false;
            desc._is_random_write = false;
            desc._is_create_srv = true;
            desc._is_create_uav = false;
            _debug_points = GPUBuffer::Create(desc, "SurfelGI_DebugFixturePoints");
            _buffer_capacity = _debug_points != nullptr ? new_capacity : 0u;
            _dirty = true;
        }

        if (_debug_points == nullptr)
            return false;

        if (_dirty)
        {
            Vector<SurfelDebugData> upload(_buffer_capacity);
            std::copy(_points.begin(), _points.end(), upload.begin());
            _debug_points->SetPersistentData(reinterpret_cast<const u8 *>(upload.data()),
                                             static_cast<u32>(upload.size() * sizeof(SurfelDebugData)));
            _dirty = false;
        }

        return _debug_points->IsReady();
    }

    bool SurfelDebugSource::EnsureDummyBufferReady()
    {
        if (!_points.empty())
            return UploadIfDirty();

        if (_dummy_buffer == nullptr)
        {
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(SurfelDebugData);
            desc._element_num = 1u;
            desc._size = desc._element_size;
            desc._is_readable = false;
            desc._is_random_write = false;
            desc._is_create_srv = true;
            desc._is_create_uav = false;
            _dummy_buffer = GPUBuffer::Create(desc, "SurfelGI_DebugDummyPoint");
            if (_dummy_buffer != nullptr)
            {
                SurfelDebugData zero{};
                zero._flags = 0u;
                _dummy_buffer->SetPersistentData(reinterpret_cast<const u8 *>(&zero), sizeof(SurfelDebugData));
            }
        }
        return _dummy_buffer != nullptr && _dummy_buffer->IsReady();
    }
}
