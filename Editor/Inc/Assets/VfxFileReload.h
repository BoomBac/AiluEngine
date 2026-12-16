#pragma once

#include "Framework/Common/FileWatcher.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/AssetSystem.h"
#include "Vfx/VfxAsset.h"

namespace Ailu::Editor
{
    // The dispatcher and Catalog are owned by the Editor main thread. AssetSystem outlives this registration;
    // ShutdownEditorServices clears the dispatcher before AssetSystem teardown. The callback owns no ticket or Editor pointer.
    inline void RegisterVfxAssetFileReload(FileChangeDispatcher &dispatcher, AssetSystem &resources)
    {
        dispatcher.RegisterExtensionHandler(L".alasset", [&resources](const FileChangeEvent &event)
        {
            if (event._type != FileChangeType::kAdded && event._type != FileChangeType::kModified && event._type != FileChangeType::kRenamed)
                return;
            const String uri = resources.Storage().GetUri(std::filesystem::path(event._path));
            if (uri.empty())
                return;
            const auto record = resources.Database().Find(uri);
            if (!record || record->_sub_asset || record->_type != VfxAsset::StaticType())
                return;
            // Existing owner queue deduplicates/debounces and auto-releases loader requests; dirty/edit-session rejection remains in the loader.
            resources.MarkAssetForReload(record->_guid, EAssetUpdateReason::kSourceChanged);
        });
    }
}
