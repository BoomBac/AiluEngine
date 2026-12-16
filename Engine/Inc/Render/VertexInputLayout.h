#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Vector.h"
#include "Render/RenderConstants.h"
#include <cstring>
#include <initializer_list>
#include <vector>

namespace Ailu::Render
{
    enum class EShaderDateType
    {
        kNone = 0,
        kFloat,
        kFloat2,
        kFloat3,
        kFloat4,
        kMat3,
        kMat4,
        kInt,
        kInt2,
        kInt3,
        kInt4,
        kuInt,
        kuInt2,
        kuInt3,
        kuInt4,
        kBool
    };

    static u8 ShaderDateTypeSize(EShaderDateType type)
    {
        switch (type)
        {
            case EShaderDateType::kFloat: return 4;
            case EShaderDateType::kFloat2: return 8;
            case EShaderDateType::kFloat3: return 12;
            case EShaderDateType::kFloat4: return 16;
            case EShaderDateType::kMat3: return 36;
            case EShaderDateType::kMat4: return 64;
            case EShaderDateType::kInt: return 4;
            case EShaderDateType::kInt2: return 8;
            case EShaderDateType::kInt3: return 12;
            case EShaderDateType::kInt4: return 16;
            case EShaderDateType::kuInt: return 4;
            case EShaderDateType::kuInt2: return 8;
            case EShaderDateType::kuInt3: return 12;
            case EShaderDateType::kuInt4: return 16;
            case EShaderDateType::kBool: return 1;
            case EShaderDateType::kNone: break;
        }
        AL_ASSERT_MSG(false, "Unknown ShaderDateType!");
        return 0;
    }

    struct VertexBufferLayoutDesc
    {
        EVertexSemantic _semantic;
        EShaderDateType Type;
        u8 Size;
        u8 Offset;
        u8 Stream;

        VertexBufferLayoutDesc(EVertexSemantic semantic, EShaderDateType type, u8 stream)
            : _semantic(semantic), Type(type), Size(ShaderDateTypeSize(Type)), Stream(stream), Offset(0u)
        {
        }

        bool operator==(const VertexBufferLayoutDesc &other) const
        {
            return _semantic == other._semantic && Type == other.Type && Size == other.Size && Offset == other.Offset &&
                   Stream == other.Stream;
        }

        VertexBufferLayoutDesc &operator=(const VertexBufferLayoutDesc &other)
        {
            _semantic = other._semantic;
            Type = other.Type;
            Size = other.Size;
            Offset = other.Offset;
            Stream = other.Stream;
            return *this;
        }
    };

    template<class T>
    class PipelineStateHash;

    class AILU_API VertexBufferLayout
    {
    public:
        void Hash(const u8 &value) { _hash = value; }
        const u8 &Hash() const { return _hash; }

    private:
        u8 _hash = 0;

    public:
        static PipelineStateHash<VertexBufferLayout> _s_hash_obj;

        VertexBufferLayout();
        VertexBufferLayout(const std::initializer_list<VertexBufferLayoutDesc> &desc_list);
        VertexBufferLayout(const Vector<VertexBufferLayoutDesc> &desc_list, bool absolute_offsets = false);
        inline const u8 GetStreamCount() const { return _stream_count; }
        inline const std::vector<VertexBufferLayoutDesc> &GetBufferDesc() const { return _buffer_descs; }
        inline const u8 GetDescCount() const { return static_cast<u8>(_buffer_descs.size()); }
        inline const u8 GetStride(int stream) const { return _stride[stream]; }
        std::vector<VertexBufferLayoutDesc>::iterator begin() { return _buffer_descs.begin(); }
        std::vector<VertexBufferLayoutDesc>::iterator end() { return _buffer_descs.end(); }
        const std::vector<VertexBufferLayoutDesc>::const_iterator begin() const { return _buffer_descs.begin(); }
        const std::vector<VertexBufferLayoutDesc>::const_iterator end() const { return _buffer_descs.end(); }
        const VertexBufferLayoutDesc &operator[](const int &index) { return _buffer_descs[index]; }

        bool operator==(const VertexBufferLayout &other) const
        {
            bool is_same = _stream_count == other._stream_count;
            is_same = is_same && (_buffer_descs.size() == other._buffer_descs.size());
        if (!is_same)
            return false;
            for (size_t i = 0; i < _buffer_descs.size(); i++)
            {
                is_same = is_same && (_buffer_descs[i] == other._buffer_descs[i]);
                if (!is_same) return false;
            }
            return true;
        }

        VertexBufferLayout &operator=(const VertexBufferLayout &other)
        {
            _hash = other._hash;
            _stream_count = other._stream_count;
            _buffer_descs = other._buffer_descs;
            memcpy(_stride, other._stride, sizeof(u8) * kMaxStreamCount);
            return *this;
        }

    private:
        void CalculateSizeAndStride(bool absolute_offsets = false);

        static constexpr u8 kMaxStreamCount = 10;
        u8 _stream_count = 0;
        std::vector<VertexBufferLayoutDesc> _buffer_descs;
        u8 _stride[kMaxStreamCount]{};
    };

    using VertexInputLayout = VertexBufferLayout;
}
