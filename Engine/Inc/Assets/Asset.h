#pragma once
#ifndef __ASSET_H__
#define __ASSET_H__

#include "Assets/AssetDatabase.h"
#include "Assets/AssetArtifact.h"
#include "Objects/Object.h"
#include "Objects/Type.h"

namespace Ailu
{
    using AssetPath = String;

    // M1 payload/candidate adapter only. Registered metadata and edit revisions belong exclusively to AssetDatabase.
    class AILU_API Asset
    {
    public:
        using Revision = u64;

        Asset() = default;
        Asset(const Type *type, StringView asset_path);
        Asset(Guid guid, const Type *type, StringView asset_path);
        Asset(const Asset &) = delete;
        Asset &operator=(const Asset &) = delete;
        ~Asset() = default;

        void CopyFrom(const Asset &other);
        void AssignGuid(const Guid &guid);
        [[nodiscard]] const Guid &GetGuid() const { return _database != nullptr ? _guid : _candidate_record._guid; }
        [[nodiscard]] AssetRecord Record() const;
        AssetRecord &CandidateRecord();
        void BindDatabase(AssetDatabase *database);
        [[nodiscard]] AssetEditState EditState() const;
        [[nodiscard]] String Name() const;
        void Name(const String &name);

        Revision MarkModified();
        void MarkDirty() { MarkModified(); }
        [[nodiscard]] bool IsDirty() const { return EditState().IsDirty(); }
        [[nodiscard]] Revision GetRevision() const { return EditState()._revision; }
        [[nodiscard]] Revision GetSavedRevision() const { return EditState()._saved_revision; }
        void RestoreRevision(Revision revision);
        void MarkSaved(Revision revision);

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

        String _addi_info;
        Ref<Object> _p_obj;
        AssetArtifactKey _artifact_key;

    private:
        void StoreEditState(AssetEditState state);

        AssetDatabase *_database = nullptr;
        Guid _guid = Guid::EmptyGuid();
        AssetRecord _candidate_record;
        AssetEditState _candidate_edit;
    };
}

#endif // __ASSET_H__
