#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditSession.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Interface/ImportSettings.h"

#include <span>
#include <set>
#include <map>
#include <variant>

namespace Ailu
{
    class AssetSystem;
    class SceneAssetDocument;
    struct AssetMount;
    namespace AssetBatchInternal
    {
        class CryptoProvider;
        class FileHashProofCache;
    }

    struct AILU_API AssetOperationResult
    {
        bool _success = false;
        bool _reused = false;
        Guid _guid = Guid::EmptyGuid();
        String _code;
        String _message;
        explicit operator bool() const { return _success; }
    };

    struct AssetCreateRequest
    {
        String _uri;
        Ref<Object> _object;
        bool _overwrite = false;
        String _source_reference;
        const ImportSetting *_import_setting = nullptr;
        Path _external_source_path;
        std::optional<u64> _expected_snapshot_revision;
        // Optional SHA-256 of the external source, verified when it is copied on save.
        String _expected_source_hash;
        // Only transient CreateDeferred may omit a source digest. Save requires subsequent verified-source republication.
        bool _allow_unverified_external_source = false;
    };

    struct AssetBatchSaveOptions
    {
        u32 _max_items = 32u;
        u64 _max_prepared_bytes = 64u * 1024u * 1024u;
        bool _allow_oversize_single = false;
    };

    struct AssetBatchSaveResult
    {
        Vector<AssetOperationResult> _items;
        u32 _committed_count = 0u;
        bool _incomplete = false;
        String _code;
        String _message;
        explicit operator bool() const { return !_incomplete && !_items.empty() && _committed_count == _items.size(); }
    };

    // Engine authoring operations. The system owns this object; no independent singleton or payload cache.
    class AILU_API AssetEditor final
    {
    public:
        explicit AssetEditor(AssetSystem &system);
        AssetOperationResult Create(const String &uri, Ref<Object> object, bool overwrite = true, StringView source_reference = {});
        // Publish an in-memory owner without serializing or writing its document. Save explicitly before persisting references.
        AssetOperationResult CreateDeferred(const AssetCreateRequest &request, std::span<const AssetDependency> dependencies = {});
        [[nodiscard]] bool IsDeferred(const Guid &guid) const { return _deferred_assets.contains(guid); }
        // Remove an unpublished owner after all consumer and dependency pins have been released.
        bool DiscardDeferred(const Guid &guid, u64 expected_revision);
        AssetOperationResult CreateAndSave(const String &uri, Ref<Object> object, bool overwrite = false, StringView source_reference = {},
                                           const ImportSetting *setting = nullptr);
        AssetOperationResult CreateAndSave(const AssetCreateRequest &request);
        // At most 32 ordinary single transactions: immediate per-item notifications and a durable success prefix, without a group journal.
        // A failed item may retain a complete unreferenced immutable source; there is no group rollback or group crash-recovery guarantee.
        AssetBatchSaveResult CreateAndSaveSequential(std::span<const AssetCreateRequest> requests);
        AssetBatchSaveResult CreateAndSaveBatch(std::span<const AssetCreateRequest> requests, AssetBatchSaveOptions options = {});
        bool RecoverPendingBatch(EAssetDomain domain, String &error);
        // Owner-thread observation only. Optional current documents are supported for audited Material/Texture handlers, without IO writes.
        bool CanReuseSavedAsset(const Guid &guid, const String &uri, const Type *type, u64 expected_revision, String *current_document = nullptr);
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

        [[nodiscard]] bool CanEdit(const Guid &guid) const;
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
        struct PersistedFileFingerprint
        {
            u64 _size = 0u;
            u64 _write_time = 0u;
            u64 _file_id = 0u;
            u32 _volume = 0u;
            bool _valid = false;
            bool operator==(const PersistedFileFingerprint &) const = default;
        };
        struct PersistedIndexEntry
        {
            String _uri;
            const Type *_type = nullptr;
            PersistedFileFingerprint _document;
        };
        struct PersistedIndexState
        {
            Path _path;
            PersistedFileFingerprint _file;
            HashMap<Guid, PersistedIndexEntry, GuidHasher> _entries;
            bool _valid = false;
        };
        struct SaveFiles;
        struct SingleSaveContext;
        struct PreparedSource
        {
            Path _external_path;
            Path _owned_path;
            String _hash;
            u64 _size = 0u;
        };
        struct PreparedSave
        {
            AssetRecord _record;
            AssetLoadResult _candidate;
            AssetSaveResult _saved;
            AssetEditState _saved_state;
            Path _path;
            PreparedSource _source;
            Vector<Path> _native_paths;
            u64 _expected_snapshot_revision = 0u;
            bool _needs_index_write = true;
        };
        using ImportSettingValue = std::variant<ImportSetting, TextureImportSetting, MeshImportSetting, ShaderImportSetting>;
        static PersistedFileFingerprint FingerprintFile(const Path &path) noexcept;
        void InvalidatePersistedIndex(EAssetDomain domain) noexcept;
        void BeginPersistedIndexLoad(const AssetMount &mount) noexcept;
        void RememberLoadedIndexEntry(const AssetRecord &record, const PersistedFileFingerprint &before, bool document_identity_verified) noexcept;
        void FinishPersistedIndexLoad(EAssetDomain domain) noexcept;
        bool HasPersistedIndexEntry(const AssetRecord &record, const Path &document_path) noexcept;
        void RememberPersistedDocument(const AssetRecord &record, PersistedIndexState &index) noexcept;
        void InstallPersistedIndex(EAssetDomain domain, PersistedIndexState &&index) noexcept;
        bool WriteDatabase(EAssetDomain domain, const AssetRecord *pending, std::span<const Guid> excluded, PersistedIndexState &next_index);
        bool SerializeDatabase(EAssetDomain domain, std::span<const AssetRecord *const> pending, std::span<const Guid> excluded,
                               String &text, PersistedIndexState &next_index);
        bool WriteDatabaseText(EAssetDomain domain, StringView text, PersistedIndexState &next_index);
        bool MovePath(StringView source_uri, StringView target_uri, bool directory);
        bool DeletePath(StringView uri, bool directory);
        bool PrepareChildren(const AssetRecord &record, AssetLoadResult &candidate, bool create_missing);
        AssetOperationResult CreateImpl(const String &uri, Ref<Object> object, bool overwrite, StringView source_reference, bool save,
                                        const ImportSetting *setting = nullptr);
        AssetOperationResult CreateAndSaveSingle(const AssetCreateRequest &request, SingleSaveContext &context);
        AssetOperationResult PrepareCreate(const String &uri, Ref<Object> object, bool overwrite, StringView source_reference,
                                           const ImportSetting *setting, AssetRecord &record, AssetLoadResult &candidate,
                                           bool prepare_children = true);
        void PrepareImmutableSource(const AssetCreateRequest &request, AssetRecord &record, PreparedSource &source,
                                    const AssetBatchInternal::CryptoProvider &crypto, AssetBatchInternal::FileHashProofCache &hashes);
        void CopyImmutableSource(const PreparedSource &source, const AssetBatchInternal::CryptoProvider &crypto,
                                 AssetBatchInternal::FileHashProofCache &hashes, bool batch_diagnostics);
        void AcknowledgeImmutableSource(const PreparedSource &source) noexcept;
        bool SaveCandidate(AssetRecord record, AssetLoadResult candidate, u64 expected_snapshot_revision, bool mark_modified,
                           Vector<AssetPublishedEvent> *deferred_events = nullptr, AssetEditPublication *publication = nullptr);
        bool PrepareSave(AssetRecord record, AssetLoadResult candidate, u64 expected_snapshot_revision, bool mark_modified, PreparedSave &prepared);
        bool PersistPreparedSave(PreparedSave &prepared, SaveFiles &files);
        bool PublishPreparedSave(PreparedSave &prepared, Vector<AssetPublishedEvent> &events, AssetEditPublication *publication = nullptr);
        void AcknowledgePreparedSave(const PreparedSave &prepared) noexcept;
        bool DescribeCandidate(const AssetRecord &record, AssetLoadResult &candidate, String &error) const;
        Ref<Object> CloneEditable(const Ref<Object> &object) const;
        Ref<void> ImportImpl(const Path &source, const Path &target, const ImportSetting &setting);

        AssetSystem &_system;
        HashMap<Guid, ImportSettingValue, GuidHasher> _import_settings;
        struct DeferredSource
        {
            Path _external_path;
            String _expected_hash;
        };
        std::map<Guid, DeferredSource> _deferred_sources;
        std::set<Guid> _deferred_assets;
        std::set<Guid> _new_deferred_assets;
        Map<EAssetDomain, PersistedIndexState> _persisted_indices;
        String _incomplete_batch_id;
        u32 _incomplete_batch_prefix = 0u;
    };
}
