#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Animation/Skeleton.h"
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Guid.h"

#include "generated/MeshDocuments.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API SkeletonJointDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        u16 _parent = Joint::kInvalidJointIndex;
        APROPERTY()
        Matrix4x4f _inverse_bind_pose = Matrix4x4f::Identity();
        APROPERTY()
        Transform _bind_local_transform;
    };

    ACLASS()
    class AILU_API SkeletonAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector<SkeletonJointDocument> _joints;
    };

    ASTRUCT()
    struct AILU_API MeshEmbeddedMaterialDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _local_id;
        APROPERTY()
        String _binding_key;
        APROPERTY()
        Vector<u16> _legacy_slots;
        APROPERTY()
        u16 _slot = 0u;
        APROPERTY()
        String _name;
        APROPERTY()
        u64 _source_id = 0u;
        APROPERTY()
        Vector<String> _texture_paths;
        APROPERTY()
        Color _diffuse = Color(1.0f);
        APROPERTY()
        Color _specular = Color(1.0f);
        APROPERTY()
        Color _emissive = Color(0.0f);
        APROPERTY()
        f32 _roughness = 1.0f;
    };

    ACLASS()
    class AILU_API MeshAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        String _inner_file_name;
        APROPERTY()
        MeshImportSetting _import_setting;
        APROPERTY()
        Guid _skeleton = Guid::EmptyGuid();
        //按 submesh 顺序记录导入时生成的材质资产，空字符串表示该槽位没有对应资产
        APROPERTY()
        Vector<String> _materials;
        //导入材质没有独立资产时，记录 owner 下稳定的 embedded identity 和源纹理输入
        APROPERTY()
        Vector<MeshEmbeddedMaterialDocument> _embedded_materials;
        APROPERTY()
        u32 _material_identity_version = 0u;
    };
}
