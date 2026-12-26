#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Platform/Api.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Core/String.h"
#include "Framework/Math/Guid.h"
#include "Render/SamplerTypes.h"
#include "generated/ImportSettings.gen.h"

namespace Ailu
{
    enum class EResourceType : u8
    {
        kStaticMesh = 0,
        kImage
    };
    enum class EMeshLoader : u8
    {
        kFbx = 0,
        kObj,
        kGltf
    };

    ASTRUCT()
    struct AILU_API ImportSetting
    {
        GENERATED_BODY()

    public:
        static ImportSetting &Default()
        {
            static ImportSetting s_default;
            return s_default;
        }
        String _name_id;
        bool _is_copy = true;
        bool _is_reimport = false;
        ImportSetting() = default;
        ImportSetting(String name_id, bool is_copy = true)
        {
            _name_id = name_id;
            _is_copy = is_copy;
        }
        virtual ~ImportSetting() = default;
        //virtual void* operator new(size_t size) = 0;
        //virtual void* operator new[](size_t size) = 0;
        //virtual void operator delete(void* ptr) = 0;
        //virtual void operator delete[](void* ptr) = 0;)
    };

    AENUM()
    enum class ETextureContent : u8
    {
        kColor,
        kNormal,
        kData,
        kHdr,
        kLightProfile
    };

    AENUM()
    enum class ETextureCompression : u8
    {
        kAuto,
        kNone,
        kBc1,
        kBc3,
        kBc4,
        kBc5,
        kBc6H,
        kBc7
    };

    AENUM()
    enum class ETextureCompressionQuality : u8
    {
        kFast,
        kNormal,
        kHigh
    };

    AENUM()
    enum class ETextureMaxSize : u32
    {
        k32x32 = 32,
        k64x64 = 64,
        k128x128 = 128,
        k256x256 = 256,
        k512x512 = 512,
        k1024x1024 = 1024,
        k2048x2048 = 2048,
        k4096x4096 = 4096,
        k8192x8192 = 8192,
        k16384x16384 = 16384
    };

    // 默认纹理导入设置：sRGB(伽马空间)，生成 mipmap，不可读
    ASTRUCT()
    struct AILU_API TextureImportSetting : public ImportSetting
    {
        GENERATED_BODY()

    public:
        static TextureImportSetting &Default()
        {
            static TextureImportSetting s_default;
            return s_default;
        }
        // Source-aware defaults for new imports only. Stored or explicitly authored settings are not rewritten.
        static bool IsHdrSourceExtension(StringView extension)
        {
            if (extension.size() != 4u || extension[0] != '.')
                return false;
            const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; };
            const char a = lower(extension[1]), b = lower(extension[2]), c = lower(extension[3]);
            return (a == 'h' && b == 'd' && c == 'r') || (a == 'e' && b == 'x' && c == 'r');
        }
        static bool IsIesSourceExtension(StringView extension)
        {
            if (extension.size() != 4u || extension[0] != '.') return false;
            const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; };
            return lower(extension[1]) == 'i' && lower(extension[2]) == 'e' && lower(extension[3]) == 's';
        }
        void EnforceLightProfileSettings()
        {
            _content = ETextureContent::kLightProfile;
            _is_srgb = false;
            _generate_mipmap = false;
            _is_readable = true;
            _compression = ETextureCompression::kNone;
            _max_size = ETextureMaxSize::k1024x1024;
        }
        static TextureImportSetting DefaultForSourceExtension(StringView extension)
        {
            auto setting = Default();
            if (IsIesSourceExtension(extension))
                setting.EnforceLightProfileSettings();
            else if (IsHdrSourceExtension(extension))
            {
                setting._content = ETextureContent::kHdr;
                setting._is_srgb = false;
            }
            return setting;
        }
        APROPERTY(Category = "Texture"; Order = 0)
        ETextureContent _content = ETextureContent::kColor;
        APROPERTY(Category = "Texture"; Order = 1)
        bool _is_srgb = true;
        APROPERTY(Category = "Texture"; Order = 2)
        bool _generate_mipmap = true;
        APROPERTY(Category = "Texture"; Order = 3)
        bool _is_readable = false;
        APROPERTY(Category = "Texture"; Order = 4)
        ETextureMaxSize _max_size = ETextureMaxSize::k2048x2048;
        APROPERTY(Category = "Compression"; Order = 0)
        ETextureCompression _compression = ETextureCompression::kAuto;
        APROPERTY(Category = "Compression"; Order = 1)
        ETextureCompressionQuality _compression_quality = ETextureCompressionQuality::kNormal;
        APROPERTY(Category = "Sampling"; Order = 0)
        Render::SamplerDesc _sampler_desc;
    };
    ASTRUCT()
    struct AILU_API MeshImportSetting : public ImportSetting
    {
        GENERATED_BODY()

    public:
        inline static u8 kImportFlagMesh = 1;
        inline static u8 kImportFlagAnimation = 2;
        inline static u8 kImportFlagMaterial = 4;
        inline static u8 kImportFlagSkeleton = 8;
        static MeshImportSetting &Default()
        {
            static MeshImportSetting s_default;
            return s_default;
        }
        MeshImportSetting() = default;
        MeshImportSetting(String name_id, bool is_copy, bool is_import_material = true) : ImportSetting(name_id, is_copy)
        {
            _name_id = name_id;
            if (is_import_material)
                _import_flag |= kImportFlagMaterial;
        }
        //此项为true时会导入fbx中的材质信息并生成材质资产,false只会导入材质信息，并在运行时生成材质
        APROPERTY(Category = "Mesh"; Order = 0)
        bool _is_recalculate_normals = false;
        //1 is mesh,2 is animation,4 is material,8 is skeleton
        APROPERTY(Category = "Mesh"; Order = 1)
        u8 _import_flag = kImportFlagMesh;
        APROPERTY(Category = "Mesh"; Order = 2)
        bool _is_combine_mesh = false;
        APROPERTY(Hidden = true)
        String _mesh_name;//指定fbx的某个mesh进行导入，如果为空则导入所有mesh
        APROPERTY(Category = "Animation"; Order = 0)
        i32 _animation_stack_index = 0;//默认只导入第一个有动画曲线的 AnimationStack
        APROPERTY(Category = "Animation"; Order = 1)
        bool _import_all_animation_stacks = false;//导入所有包含动画曲线的 AnimationStack
        APROPERTY(Category = "Mesh"; Order = 3)
        Guid _skeleton = Guid::EmptyGuid();

        bool ShouldImportMesh() const
        {
            return (_import_flag & kImportFlagMesh) != 0u;
        }

        bool ShouldImportAnimation() const
        {
            return (_import_flag & kImportFlagAnimation) != 0u;
        }

        bool ShouldImportMaterial() const
        {
            return (_import_flag & kImportFlagMaterial) != 0u;
        }

        bool ShouldImportSkeleton() const
        {
            return (_import_flag & kImportFlagSkeleton) != 0u;
        }
    };
    struct AILU_API ShaderImportSetting : public ImportSetting
    {
    public:
        static ShaderImportSetting &Default()
        {
            static ShaderImportSetting s_default;
            return s_default;
        }
        String _vs_entry, _ps_entry;
        String _cs_kernel;
        bool _defer_compile = false;
    };
}// namespace Ailu
