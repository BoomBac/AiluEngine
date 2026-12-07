#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Platform/Api.h"
#include <array>
#include <atomic>
#include <exception>
#include <limits>
#include <memory>
#include <utility>
#include <vector>
#include "Framework/Math/Guid.h"

namespace Ailu
{
    class Object;
    struct AssetResidencyBudget
    {
        f64 _grace_seconds = 10.0;
        u64 _cpu_payload_budget_bytes = 0u;
        u64 _gpu_payload_budget_bytes = 0u;
    };
    struct AssetResidencyDiagnostics
    {
        bool _rhi_telemetry_available = false;
        u64 _rhi_native_live_bytes = 0u, _rhi_native_retiring_bytes = 0u, _rhi_pending_retire_count = 0u, _rhi_retiring_resource_count = 0u;
        u64 _resident_groups = 0u, _evictable_groups = 0u, _pinned_groups = 0u, _pin_count = 0u, _evicted_groups = 0u;
        u64 _trim_scan_count = 0u;
        u64 _cpu_payload_bytes = 0u, _gpu_payload_bytes = 0u, _blocked_cpu_payload_bytes = 0u, _blocked_gpu_payload_bytes = 0u;
        u64 _retired_cpu_payload_bytes = 0u, _retired_gpu_payload_bytes = 0u, _unknown_cpu_payloads = 0u, _retirement_tracking_failures = 0u, _dirty_pin_failures = 0u;
    };
    enum class EAssetPinReason : u8 { kConsumer, kDependency, kInFlight, kEditorDirty, kEditSession, kExplicitKeep, kCount };
    inline constexpr size_t kAssetPinReasonCount = static_cast<size_t>(EAssetPinReason::kCount);

    struct AssetResidencyState
    {
        bool _active = false;
        u64 _pin_count = 0u;
        std::array<u64, kAssetPinReasonCount> _counts{};
    };

    // Uses the standard heap: escaped pins can be released after the runtime allocator and Registry are gone.
    class AssetResidencyControl final
    {
    private:
        std::atomic<bool> _active{true};
        std::atomic<u64> _pin_count{0u};
        std::array<std::atomic<u64>, kAssetPinReasonCount> _counts{};
        std::shared_ptr<std::atomic<u64>> _residency_epoch;
        friend class AssetResidencyPin;
        friend class AssetRegistry;
    };

    class AssetResidencyPin final
    {
    public:
        AssetResidencyPin() = default;
        AssetResidencyPin(const AssetResidencyPin &other) : _control(other._control), _reason(other._reason) { Retain(); }
        AssetResidencyPin(AssetResidencyPin &&other) noexcept : _control(std::move(other._control)), _reason(other._reason) {}
        AssetResidencyPin &operator=(const AssetResidencyPin &other)
        {
            if (this != &other)
            {
                AssetResidencyPin retained(other);
                Swap(retained);
            }
            return *this;
        }
        AssetResidencyPin &operator=(AssetResidencyPin &&other) noexcept
        {
            if (this != &other)
            {
                Reset();
                _control = std::move(other._control);
                _reason = other._reason;
            }
            return *this;
        }
        ~AssetResidencyPin() { Reset(); }
        void Reset() noexcept
        {
            if (!_control)
                return;
            const auto index = static_cast<size_t>(_reason);
            const u64 previous_reason_count = _control->_counts[index].fetch_sub(1u, std::memory_order_acq_rel);
            const u64 previous_count = _control->_pin_count.fetch_sub(1u, std::memory_order_acq_rel);
            if (previous_reason_count == 0u || previous_count == 0u)
                std::terminate();
            if (previous_count == 1u && _control->_residency_epoch)
                _control->_residency_epoch->fetch_add(1u, std::memory_order_release);
            _control.reset();
        }
        void Swap(AssetResidencyPin &other) noexcept
        {
            _control.swap(other._control);
            std::swap(_reason, other._reason);
        }
        [[nodiscard]] bool IsActive() const noexcept { return _control && _control->_active.load(std::memory_order_acquire); }
        [[nodiscard]] explicit operator bool() const noexcept { return IsActive(); }
        [[nodiscard]] AssetResidencyState State() const noexcept
        {
            AssetResidencyState state;
            if (_control)
            {
                state._active = _control->_active.load(std::memory_order_acquire);
                state._pin_count = _control->_pin_count.load(std::memory_order_acquire);
                for (size_t index = 0u; index < kAssetPinReasonCount; ++index)
                    state._counts[index] = _control->_counts[index].load(std::memory_order_acquire);
            }
            return state;
        }
    private:
        AssetResidencyPin(std::shared_ptr<AssetResidencyControl> control, EAssetPinReason reason) : _control(std::move(control)), _reason(reason)
        {
            Retain();
        }
        void Retain() noexcept
        {
            if (!_control)
                return;
            const auto index = static_cast<size_t>(_reason);
            if (index >= kAssetPinReasonCount)
                std::terminate();
            const u64 previous_count = _control->_pin_count.fetch_add(1u, std::memory_order_acq_rel);
            if (previous_count == std::numeric_limits<u64>::max() ||
                _control->_counts[index].fetch_add(1u, std::memory_order_acq_rel) == std::numeric_limits<u64>::max())
                std::terminate();
            if (previous_count == 0u && _control->_residency_epoch)
                _control->_residency_epoch->fetch_add(1u, std::memory_order_release);
        }
        std::shared_ptr<AssetResidencyControl> _control;
        EAssetPinReason _reason = EAssetPinReason::kConsumer;
        friend class AssetRegistry;
    };
    struct AssetVersionResidency final
    {
        std::vector<AssetResidencyPin> _pins;
        std::vector<std::shared_ptr<Object>> _snapshots;
        std::vector<Guid> _snapshot_owners;
        std::vector<Guid> _owners;
    };

}
