#pragma once

#include "AlgFormat.h"
#include "Framework/Math/Color.h"

namespace Ailu::Render
{
    enum class ELoadStoreAction;

    AENUM()
    enum class ETextureDimension
    {
        kUnknown,
        kTex2D,
        kTex3D,
        kCube,
        kTex2DArray,
        kCubeArray
    };

    AENUM()
    enum class ERenderTargetFormat
    {
        kUnknown,
        kDefault,
        kDefaultHDR,
        kDepth,
        kShadowMap,
        kRGFloat,
        kRGHalf,
        kRFloat,
        kRGBAHalf,
        kRGBAFloat,
        kRUint,
        kRInt
    };

#if defined(_REVERSED_Z)
    #define kZFar  0.0f
    #define kZNear 1.0f
#else
    #define kZFar  1.0f
    #define kZNear 0.0f
#endif

    struct TextureDesc
    {
        union
        {
            struct
            {
                u32 _width, _height;
            };
            struct
            {
                f32 _scale_w, _scale_h;
            };
        };
        u16 _depth;
        EALGFormat _format;
        ETextureDimension _dimension;
        u16 _mip_num;
        u16 _array_size;
        union
        {
            struct
            {
                u32 _is_color_target : 1;
                u32 _is_depth_target : 1;
                u32 _is_random_access : 1;
                u32 _is_linear : 1;
                u32 _is_readable : 1;
                u32 _fixed_size : 1;
                u32 _reserved : 26;
            };
            u32 _flags;
        };
        ELoadStoreAction _load;
        ELoadStoreAction _store;
        Math::Vector4f _clear_color = Math::Colors::kBlack;
        f32 _clear_depth = kZFar;

        AILU_API TextureDesc();
        AILU_API TextureDesc(u16 width, u16 height, ERenderTargetFormat format,
                             ETextureDimension dimension = ETextureDimension::kTex2D);
    };

    inline bool operator==(const TextureDesc &left, const TextureDesc &right)
    {
        return left._width == right._width && left._height == right._height && left._depth == right._depth &&
               left._format == right._format && left._dimension == right._dimension && left._mip_num == right._mip_num &&
               left._array_size == right._array_size && left._flags == right._flags && left._load == right._load &&
               left._store == right._store && left._clear_color == right._clear_color && left._clear_depth == right._clear_depth;
    }

    struct RTHandle
    {
        static bool Valid(const RTHandle &handle) { return handle._id != kInvalidObjectId; }
        ObjectId _id;
        RTHandle() : _id(kInvalidObjectId) {}
        RTHandle(ObjectId id) : _id(id) {}
    };
}

#include "generated/TextureTypes.gen.h"
