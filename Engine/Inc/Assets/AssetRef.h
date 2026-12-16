#pragma once

#include "Assets/AssetHandle.h"
#include "Assets/AssetResidency.h"
#include <functional>

namespace Ailu
{
    struct AssetReferenceBinding
    {
        Guid _guid = Guid::EmptyGuid();
        AssetHandleBase _handle;
        AssetResidencyPin _pin;
    };

    class AILU_API AssetReferenceRuntime final
    {
    public:
        using HandleResolver = std::function<AssetHandleBase(const Guid &)>;
        using BindingResolver = std::function<AssetReferenceBinding(const Guid &, EAssetPinReason)>;
        static void SetHandleResolver(HandleResolver resolver);
        [[nodiscard]] static AssetHandleBase ResolveHandle(const Guid &guid);
        static void SetBindingResolver(BindingResolver resolver);
        [[nodiscard]] static AssetReferenceBinding ResolveBinding(const Guid &guid, EAssetPinReason reason = EAssetPinReason::kConsumer);
    };

    // A registered identity and an explicit owner-group residency demand. Resolve only retains the exact current version; it never starts IO.
    template<typename T>
    class AssetRef final
    {
    public:
        AssetRef() = default;
        AssetRef(const AssetRef &) = default;
        AssetRef(AssetRef &&other) noexcept : _guid(std::move(other._guid)), _handle(std::move(other._handle)), _pin(std::move(other._pin))
        {
            other._handle = {};
            other._guid = Guid::EmptyGuid();
        }
        AssetRef &operator=(const AssetRef &other)
        {
            if (this != &other)
            {
                AssetRef retained(other);
                Swap(retained);
            }
            return *this;
        }
        AssetRef &operator=(AssetRef &&other) noexcept
        {
            if (this != &other)
            {
                AssetRef retained(std::move(other));
                Swap(retained);
            }
            return *this;
        }
        ~AssetRef() = default;
        [[nodiscard]] static AssetRef FromBinding(AssetReferenceBinding binding)
        {
            AssetRef reference;
            if (!binding._guid.IsEmpty() && binding._pin && binding._handle.IsValid())
            {
                reference._guid = std::move(binding._guid);
                reference._handle = AssetHandle<T>(binding._handle);
                reference._pin = std::move(binding._pin);
            }
            return reference;
        }
        [[nodiscard]] const Guid &GetGuid() const noexcept { return _guid; }
        [[nodiscard]] Ref<const T> Resolve() const { return _pin.IsActive() ? _handle.Resolve() : nullptr; }
        // Explicit mutable snapshot acquisition grants no additional payload mutation or threading permission.
        [[nodiscard]] Ref<T> ResolveMutableSnapshot() const { return _pin.IsActive() ? _handle.ResolveMutableSnapshot() : nullptr; }
        [[nodiscard]] Ref<T> Get() const { return ResolveMutableSnapshot(); }
        [[nodiscard]] bool IsAssigned() const noexcept { return !_guid.IsEmpty(); }
        [[nodiscard]] bool IsResolved() const { return Resolve() != nullptr; }
        [[nodiscard]] bool IsMissing() const { return IsAssigned() && Resolve() == nullptr; }
        void SetGuid(const Guid &guid, EAssetPinReason reason = EAssetPinReason::kConsumer)
        {
            *this = FromBinding(AssetReferenceRuntime::ResolveBinding(guid, reason));
        }
        void Set(const Guid &guid, Ref<T> asset)
        {
            // The argument is an already prepared snapshot, never an unregistered fallback or a second current cache.
            (void)asset;
            SetGuid(guid);
        }
        void Reset()
        {
            _pin.Reset();
            _handle = {};
            _guid = Guid::EmptyGuid();
        }
        void Clear() { Reset(); }
        void Swap(AssetRef &other) noexcept
        {
            std::swap(_guid, other._guid);
            std::swap(_handle, other._handle);
            _pin.Swap(other._pin);
        }
        AssetRef &operator=(std::nullptr_t)
        {
            Reset();
            return *this;
        }
        [[nodiscard]] AssetHandle<T> Handle() const noexcept { return _handle; }
        [[nodiscard]] operator Ref<T>() const { return Get(); }
        [[nodiscard]] explicit operator bool() const { return Resolve() != nullptr; }
        [[nodiscard]] bool operator==(std::nullptr_t) const { return Resolve() == nullptr; }
        [[nodiscard]] bool operator!=(std::nullptr_t) const { return Resolve() != nullptr; }
    private:
        Guid _guid = Guid::EmptyGuid();
        AssetHandle<T> _handle;
        AssetResidencyPin _pin;
    };
}
