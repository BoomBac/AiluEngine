#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Interface/IParser.h"

#include <span>
#include <variant>

namespace Ailu
{
    class AssetSystem;
    class SceneAssetDocument;

    struct AILU_API AssetOperationResult
    {
        bool _success = false;
        bool _reused = false;
        Guid _guid = Guid::EmptyGuid();
        String _code;
        String _message;
        explicit operator bool() const { return _success; }
    };

    struct AssetEditPublication
    {
        u64 _revision = 0u;
        u64 _snapshot_revision = 0u;
    };

    struct AssetEditSession
    {
        Guid _guid = Guid::EmptyGuid();
        AssetResidencyPin _residency_pin;
        Ref<Object> _snapshot;
        Ref<Object> _working;
        Vector<SubAssetLoadResult> _sub_assets;
        u64 _edit_revision = 0u;
        u64 _snapshot_revision = 0u;
        u32 _slot_generation = 0u;
        bool _publishing = false;
    };

    // Engine authoring operations. The system owns this object; no independent singleton or payload cache.
    class AILU_API AssetEditor final
    {
    public:
        explicit AssetEditor(AssetSystem &system);
        AssetOperationResult Create(const String &uri, Ref<Object> object, bool overwrite = true, StringView source_reference = {});
        AssetOperationResult CreateAndSave(const String &uri, Ref<Object> object, bool overwrite = false, StringView source_reference = {},
                                           const ImportSetting *setting = nullptr);
        AssetOperationResult RegisterDocument(const String &uri, const Type *expected_type = nullptr);
        bool Save(const Guid &guid);
        bool Save(AssetEditSession &session);
        bool DiscardChanges(const AssetEditSession &session, String &error);
        bool SaveSceneDocument(const Guid &guid, Ref<SceneAssetDocument> document, u64 expected_edit_revision,
                               u64 expected_snapshot_revision, AssetEditPublication *publication = nullptr);
        bool SaveDatabase(EAssetDomain domain, const AssetRecord *pending = nullptr, std::span<const Guid> excluded = {});
        bool Delete(const Guid &guid);
        bool Delete(std::span<const Guid> guids);
        bool DeleteDirectory(StringView uri);
        bool Rename(const Guid &guid, const String &name);
        bool Move(const Guid &guid, const String &uri);
        bool MoveDirectory(StringView source_uri, StringView target_uri);
        bool ResolveWritablePath(StringView input, String &uri, Path &path, String &error) const;
        bool SaveAllUnsaved();
        void SaveAllDirty();

        Ref<AssetEditSession> BeginEdit(const Guid &guid);
        bool PublishEdit(AssetEditSession &session, String &error);
        bool PublishEditedAsset(const Guid &guid, Ref<Object> candidate, u64 expected_revision, u64 expected_snapshot_revision, String &error,
                                const Vector<AssetDependency> &dependencies = {}, AssetEditPublication *publication = nullptr);
        u64 MarkModified(const Guid &guid);
        void RestoreRevision(const Guid &guid, u64 revision);
        AssetEditState EditState(const Guid &guid) const;

        const ImportSetting *GetImportSetting(const Guid &guid) const;
        const ImportSetting *GetImportSetting(StringView uri) const;
        void SetImportSetting(const Guid &guid, const ImportSetting &setting);
        void SetImportSetting(StringView uri, const ImportSetting &setting);
        bool Reimport(const Guid &guid);
        Ref<void> Import(const Path &source, const Path &target, const ImportSetting &setting = ImportSetting::Default());
        void ImportAsync(const Path &source, const Path &target, const ImportSetting &setting,
                         std::function<void(Ref<void>)> callback = {});

    private:
        friend class AssetSystem;
        using ImportSettingValue = std::variant<ImportSetting, TextureImportSetting, MeshImportSetting, ShaderImportSetting>;
        bool MovePath(StringView source_uri, StringView target_uri, bool directory);
        bool DeletePath(StringView uri, bool directory);
        bool PrepareChildren(const AssetRecord &record, AssetLoadResult &candidate, bool create_missing);
        AssetOperationResult CreateImpl(const String &uri, Ref<Object> object, bool overwrite, StringView source_reference, bool save,
                                        const ImportSetting *setting = nullptr);
        bool SaveCandidate(AssetRecord record, AssetLoadResult candidate, u64 expected_snapshot_revision, bool mark_modified,
                           Vector<AssetPublishedEvent> *deferred_events = nullptr, AssetEditPublication *publication = nullptr);
        bool DescribeCandidate(const AssetRecord &record, AssetLoadResult &candidate, String &error) const;
        Ref<Object> CloneEditable(const Ref<Object> &object) const;
        Ref<void> ImportImpl(const Path &source, const Path &target, const ImportSetting &setting);

        AssetSystem &_system;
        HashMap<Guid, ImportSettingValue, GuidHasher> _import_settings;
    };
}
