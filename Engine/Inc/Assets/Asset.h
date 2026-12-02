#pragma once
#ifndef __ASSET_H__
#define __ASSET_H__
#include "Framework/Math/Guid.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Objects/Object.h"
#include "Objects/Type.h"
#include "AssetCommon.h"
#include "AssetArtifact.h"
//#include "generated/Asset.gen.h"

namespace Ailu
{
    using AssetPath = String;

    class AILU_API Asset : public Object
    {
    public:
        using Revision = u64;

        Asset() = default;
        Asset(const Type *type, StringView asset_path);
        Asset(Guid guid, const Type *type, StringView asset_path);
        Asset(const Asset &other) = delete;
        Asset &operator=(const Asset &other) = delete;
        void CopyFrom(const Asset &other);
        //Asset(Asset&& other);
        //Asset& operator=(Asset&& other);
        virtual ~Asset();
        bool operator<(const Asset &other) const { return _p_obj->ID() < other._p_obj->ID(); }

        void AssignGuid(const Guid &guid);
        const Guid &GetGuid() const { return _guid; };

        // Editor runtime 状态：用于跟踪内容是否已被修改（不序列化）。
        Revision MarkModified()
        {
            _revision = ++_next_revision;
            return _revision;
        }
        void MarkDirty() { MarkModified(); }
        bool IsDirty() const { return _revision != _saved_revision; }
        Revision GetRevision() const { return _revision; }
        Revision GetSavedRevision() const { return _saved_revision; }
        void RestoreRevision(Revision revision)
        {
            _revision = revision;
            _next_revision = std::max(_next_revision, revision);
        }
        void MarkSaved(Revision revision) { _saved_revision = revision; }
        template<typename T>
        T *As() const
        {
            return dynamic_cast<T *>(_p_obj.get());
        }
        template<typename T>
        Ref<T> AsRef()
        {
            return std::dynamic_pointer_cast<T>(_p_obj);
        }

    public:
        EAssetDomain _domain = EAssetDomain::kProject;
        AssetPath _asset_path;
        //使用额外的信息来定位资源对象，对于对于fbx文件，使用资源路径和文件内对象的名称来确定一个mesh，对于shader，目前使用vs/ps的入口。
        String _addi_info;
        // Legacy mixed source URI/native path. This is not necessarily a logical AssetPath.
        String _external_asset_path;
        const Type *_asset_type = nullptr;
        Ref<Object> _p_obj;
        // Produced by the handler together with this runtime snapshot.  ResourceMgr transfers
        // it to the AssetSlot only when the candidate is successfully published.
        AssetArtifactKey _artifact_key;
        struct RuntimeDependency
        {
            Guid _guid = Guid::EmptyGuid();
            EAssetDependencyType _type = EAssetDependencyType::kRuntime;
            Asset *_asset = nullptr;
        };

        Vector<RuntimeDependency> _dependencies;
    private:
        Guid _guid;
        Revision _revision = 0;
        Revision _saved_revision = 0;
        Revision _next_revision = 0;
    };
}// namespace Ailu

#endif// !ASSET_H__
