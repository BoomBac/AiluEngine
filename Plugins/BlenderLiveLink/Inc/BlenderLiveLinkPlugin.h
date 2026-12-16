#pragma once

#include "Framework/Plugin/PluginApi.h"
#include "Framework/Platform/Platform.h"
#include "Framework/Core/CoreMinimal.h"
#include "LiveLinkCommandQueue.h"
#include <array>
#include <chrono>
#include <string>
#include <optional>

namespace Ailu
{
    class LiveLinkServer;
    class LiveLinkSession;
    class LiveLinkDiagnostics;
    class LiveLinkControl;

    class BlenderLiveLinkPlugin final : public IPlugin
    {
    public:
        bool OnLoad(const PluginContext& context) noexcept override;
        void OnUnload() noexcept override;
        void Tick(f32 delta_time) noexcept override;

    private:
        struct FullSyncMetrics
        {
            bool _active = false;
            std::chrono::steady_clock::time_point _started{};
            unsigned long long _receive_us = 0u;
            unsigned long long _queue_wait_us = 0u;
            unsigned long long _apply_us = 0u;
            std::array<unsigned long long, 33u> _counts{};
            std::array<unsigned long long, 33u> _payload_bytes{};
            std::array<unsigned long long, 33u> _apply_by_type_us{};
        };

        void ReportProgress(const char* message, EPluginProgressState state) noexcept;
        PluginAutomationCallResult InvokeControl(const char* method, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleStatus(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleAnalyze(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleSync(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleSaveAssets(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleAnalysis(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleAnalysisSummary(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleQueryMaterials(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleInspectMaterial(void* user_data, const char* arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleQueryReferences(void* user_data, const char* arguments_json) noexcept;
        IPluginProgressHost* _progress_host = nullptr;
        bool _progress_active = false;
        bool _progress_failed = false;
        u64 _progress_completed = 0;
        IPluginHost* _host = nullptr;
        Scope<LiveLinkServer> _server;
        Scope<LiveLinkSession> _session;
        Scope<LiveLinkDiagnostics> _diagnostics;
        Scope<LiveLinkControl> _control;
        IPluginAutomationHost* _automation = nullptr;
        std::array<u64, 9u> _automation_registrations{};
        std::string _control_response;
        std::string _control_error;
        FullSyncMetrics _full_sync_metrics;
        u32 _full_sync_budget_ms = 32u;
        std::optional<LiveLinkCommand> _deferred_sync_end;
    };
}
