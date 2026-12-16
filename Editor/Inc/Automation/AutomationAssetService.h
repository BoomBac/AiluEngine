#pragma once
#ifndef __AUTOMATION_ASSET_SERVICE_H__
#define __AUTOMATION_ASSET_SERVICE_H__

#include "Automation/AutomationRegistry.h"
#include <optional>

namespace Ailu
{
    struct AssetRecord;
    namespace Editor
    {
        // Registers asset metadata, residency and request lifecycle tools.
        class AutomationAssetService final : public NonCopyable
        {
        public:
            static void Register(EditorAutomationRegistry &registry);
            static void Tick();
            static void Shutdown();
            static std::optional<String> CatalogSourceHash(const AssetRecord &asset);
            static bool CatalogGeometrySourceMatches(const AssetRecord &asset, u64 *source_geometry = nullptr, u64 *published_geometry = nullptr);
            static bool CatalogSnapshotSourceMatches(const AssetRecord &asset);

        private:
            static AutomationResult HandleQuery(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleInspect(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleCatalogMetadata(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleMove(EditorAutomationContext &context, const AutomationObject &arguments);
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_ASSET_SERVICE_H__
