#include "pch.h"
#include "Render/PipelineState.h"
#include <algorithm>
#include <stdexcept>

namespace Ailu::Render
{
    PipelineStateHash<VertexBufferLayout> VertexBufferLayout::_s_hash_obj{};

    VertexBufferLayout::VertexBufferLayout()
    {
        _hash = _s_hash_obj.GenHash(*this);
    }

    VertexBufferLayout::VertexBufferLayout(const std::initializer_list<VertexBufferLayoutDesc> &desc_list)
        : _buffer_descs(desc_list)
    {
        CalculateSizeAndStride();
        _hash = _s_hash_obj.GenHash(*this);
    }

    VertexBufferLayout::VertexBufferLayout(const Vector<VertexBufferLayoutDesc> &desc_list, bool absolute_offsets)
        : _buffer_descs(desc_list)
    {
        CalculateSizeAndStride(absolute_offsets);
        _hash = _s_hash_obj.GenHash(*this);
    }

    void VertexBufferLayout::CalculateSizeAndStride(bool absolute_offsets)
    {
        u32 offset[kMaxStreamCount] = {};
        for (auto &desc : _buffer_descs)
        {
            if (desc.Stream >= kMaxStreamCount)
                throw std::invalid_argument("Vertex input stream exceeds the legacy stream limit");
            const u32 attribute_offset = desc.Offset + (absolute_offsets ? 0u : offset[desc.Stream]);
            const u32 stride = absolute_offsets ? std::max<u32>(_stride[desc.Stream], attribute_offset + desc.Size) :
                                                 static_cast<u32>(_stride[desc.Stream]) + desc.Size;
            if (attribute_offset > UINT8_MAX || stride > UINT8_MAX || attribute_offset + desc.Size > UINT8_MAX)
                throw std::invalid_argument("Vertex input offset or stride exceeds the legacy 255-byte limit");
            desc.Offset = static_cast<u8>(attribute_offset);
            offset[desc.Stream] += desc.Size;
            _stride[desc.Stream] = static_cast<u8>(stride);
        }
        for (size_t i = 0; i < kMaxStreamCount; i++)
        {
            if (_stride[i] != 0)
                ++_stream_count;
        }
    }
}
