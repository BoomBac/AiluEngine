#pragma warning(disable : 4251)
#pragma once
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Core/String.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetResidency.h"
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include "generated/Object.gen.h"

namespace Ailu
{
    // Reserve a process-unique runtime identity without creating an Object or a registry entry.
    [[nodiscard]] AILU_API ObjectId AllocateObjectId();

    class Type;
    class PropertyInfo;
    ACLASS()
    class AILU_API Object : public std::enable_shared_from_this<Object>
    {
        GENERATED_BODY();
        friend class AssetSystem;
        friend class PropertyInfo;

    public:
        Object();
        explicit Object(const String &name);
        Object(const Object &other);
        Object(Object &&other);
        Object &operator=(const Object &other);
        Object &operator=(Object &&other);
        virtual ~Object();
        [[nodiscard]] Ref<Object> SharedFromThis() { return weak_from_this().lock(); }
        virtual void Name(const String &value) { _name = value; }
        [[nodiscard]] const String &Name() const { return _name; }
        [[nodiscard]] ObjectId ID() const noexcept { return _id; }
        bool operator==(const Object &other) const noexcept { return _id == other._id; }
        bool operator<(const Object &other) const noexcept { return _id < other._id; }

    private:
        const ObjectId _id;
        // Exact-version Required dependencies; every Ref to this Object shares this lifetime.
        Ref<AssetVersionResidency> _asset_residency;
        // Runtime version provenance for dependency-cycle validation; clones keep a new Object identity and leave this empty.
        Guid _asset_version_owner = Guid::EmptyGuid();

    protected:
        void CopyAssetResidency(const Object &other) noexcept { _asset_residency = other._asset_residency; }
        void MoveAssetResidency(Object &other) noexcept { _asset_residency = std::move(other._asset_residency); }
        virtual void OnPropertyChanged(const PropertyInfo &prop);
        APROPERTY()
        String _name;
    };

    // Non-owning process index. Find/Alive observe only the lookup instant; callers retain ownership and publication synchronization.
    class AILU_API ObjectRegister
    {
    public:
        static ObjectRegister &Get();
        void Register(Object *object);
        void Unregister(Object *object) noexcept;
        bool Alive(const Object *object) const;
        Object *Find(ObjectId id) const;

    private:
        ObjectRegister() = default;
        mutable std::mutex _mutex;
        // Standard storage must remain independent of the engine allocator and its shutdown.
        std::unordered_set<const Object *> _objects;
        std::unordered_map<ObjectId, Object *> _id_to_object;
    };
}// namespace Ailu
