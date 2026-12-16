#pragma once
#include "Assets/AssetCommon.h"
#include "Assets/AssetHandle.h"
#include "Assets/AssetLoadTypes.h"

namespace Ailu
{
    class AssetSystem;
    class AssetEditor;
    struct AssetEditSession;
    struct TextureImportSetting;
    // Concrete request coordinator owned by AssetSystem. No additional identity or current-version cache.
    class AILU_API AssetLoader final
    {
    public:
        using Completion = AssetLoadCompletion;
        explicit AssetLoader(AssetSystem &system);
        ~AssetLoader();
        AssetLoadTicket Request(const Guid &guid, const Type *type, AssetLoadOptions options = {}, Completion callback = {}, bool reload = false,
                                bool force_reimport = false, EAssetUpdateReason reason = EAssetUpdateReason::kInitialLoad, bool auto_release = false);
        AssetLoadTicket Reject(const Guid &guid, String error, Completion callback = {}, bool auto_release = false);
        AssetLoadStatus Query(AssetLoadTicket ticket) const;
        void Cancel(AssetLoadTicket ticket);
        void Release(AssetLoadTicket ticket);
        AssetLoadStatus Wait(AssetLoadTicket ticket);
        void Tick();
        void Invalidate(const Guid &owner_guid);
        void UnmountProject();
        void BeginShutdown();
        void Drain();
        void SetBudget(AssetLoadBudget budget);
        AssetLoadDiagnostics Diagnostics() const;
        // Known-header CPU decode only: 4 running, 128 tickets, 256 MiB estimated workspace; larger requests run alone up to 2 GiB.
        // Ready retains its workspace reservation until Cancel/Release. Lifecycle Drain cancels external preparation tickets.
        // Estimates cover known importer pixel buffers; codec-internal allocations and retained caller copies are not hard bounded here.
        ExternalTexturePrepareTicket RequestExternalTexturePrepare(const Path &path, const TextureImportSetting &setting,
                                                                    String expected_source_hash, u32 max_dimension = 0u);
        ExternalTexturePrepareStatus QueryExternalTexturePrepare(ExternalTexturePrepareTicket ticket) const;
        void CancelExternalTexturePrepare(ExternalTexturePrepareTicket ticket);
        void ReleaseExternalTexturePrepare(ExternalTexturePrepareTicket ticket);
        ExternalTexturePrepareDiagnostics ExternalTexturePreparationDiagnostics() const;

    private:
        friend class AssetEditor;
        AssetLoadTicket RequestDiscard(const AssetEditSession &session);
        AssetLoadTicket RequestImpl(const Guid &guid, const Type *type, AssetLoadOptions options, Completion callback, bool reload,
                                   bool force_reimport, EAssetUpdateReason reason, bool auto_release, const AssetEditSession *discard_session);
        struct Impl;
        Scope<Impl> _impl;
    };
}// namespace Ailu
