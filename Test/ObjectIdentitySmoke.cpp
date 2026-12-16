#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Objects/Object.h"
#include "Objects/Serialize.h"
#include "Objects/SerializeSpecializations.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace Ailu;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    class ThrowingObject final : public Object
    {
    public:
        explicit ThrowingObject(Object *&address) : Object("throwing")
        {
            address = this;
            throw std::runtime_error("expected construction failure");
        }
    };

    void CheckValueAndRegistrySemantics()
    {
        static_assert(std::is_same_v<decltype(std::declval<const Object &>().ID()), ObjectId>);
        Object first("same");
        Object second("same");
        Require(first.ID() != kInvalidObjectId && second.ID() != kInvalidObjectId && first.ID() != second.ID(),
                "constructed objects need distinct nonzero IDs");
        Require(!(first == second), "different instances must compare unequal");
        Require(ObjectRegister::Get().Find(first.ID()) == &first && ObjectRegister::Get().Alive(&first),
                "new object must be registered");
        const ObjectId high_bit_alias = first.ID() ^ (ObjectId{1u} << 32u);
        Require(ObjectRegister::Get().Find(high_bit_alias) == nullptr,
                "ObjectRegister lookup must distinguish high ObjectId bits");

        bool duplicate_rejected = false;
        try
        {
            ObjectRegister::Get().Register(&first);
        }
        catch (const std::logic_error &)
        {
            duplicate_rejected = true;
        }
        Require(duplicate_rejected && ObjectRegister::Get().Find(first.ID()) == &first,
                "duplicate registration must fail without replacing the live object");

        const ObjectId first_id = first.ID();
        Object copied(first);
        Require(copied.ID() != first_id && copied.Name() == first.Name(), "copy construction must copy data and allocate a new ID");
        const ObjectId copied_id = copied.ID();
        copied = first;
        Require(copied.ID() == copied_id && ObjectRegister::Get().Find(copied_id) == &copied,
                "copy assignment must retain the target ID");

        const ObjectId second_id = second.ID();
        Object moved(std::move(second));
        Require(moved.ID() != second_id && second.ID() == second_id && ObjectRegister::Get().Find(second_id) == &second,
                "move construction must create a new instance identity and preserve the source registration");
        const ObjectId moved_id = moved.ID();
        moved = std::move(copied);
        Require(moved.ID() == moved_id && ObjectRegister::Get().Find(moved_id) == &moved,
                "move assignment must retain the target ID");
        moved = std::move(moved);
        Require(moved.ID() == moved_id, "self move assignment must retain identity");

        Object *failed_address = nullptr;
        try
        {
            ThrowingObject failed(failed_address);
        }
        catch (const std::runtime_error &)
        {
        }
        Require(failed_address != nullptr && !ObjectRegister::Get().Alive(failed_address),
                "partially constructed derived object must be removed from the registry");
    }

    void CheckSharedOwnership()
    {
        auto source = std::make_shared<Object>("shared source");
        auto destination = std::make_shared<Object>("shared destination");
        std::weak_ptr<Object> weak_source = source;
        const ObjectId source_id = source->ID();
        const ObjectId destination_id = destination->ID();
        Require(source->SharedFromThis() == source, "shared_from_this must bind to the owning source instance");
        Require(destination->SharedFromThis() == destination, "shared destination must have its own shared owner");
        *destination = *source;
        Require(destination->ID() == destination_id && destination->SharedFromThis() == destination &&
                    source->SharedFromThis() == source,
                "copy assignment must preserve both existing shared owners");
        *destination = std::move(*source);
        Require(destination->ID() == destination_id && destination->SharedFromThis() == destination &&
                    source->ID() == source_id && source->SharedFromThis() == source,
                "move assignment must preserve both existing shared owners and instance IDs");
        Object copy(*source);
        Require(!copy.SharedFromThis(), "copy construction must not copy enable_shared_from_this ownership");
        source.reset();
        Require(weak_source.expired() && ObjectRegister::Get().Find(source_id) == nullptr,
                "registry must not retain ownership after the final Ref is released");
    }

    void CheckConcurrentRegistration()
    {
        constexpr u32 kWorkerCount = 4u;
        constexpr u32 kObjectsPerWorker = 256u;
        std::array<std::vector<ObjectId>, kWorkerCount> worker_ids;
        std::array<std::thread, kWorkerCount> workers;
        std::atomic_bool lookup_failed = false;
        for (u32 worker_index = 0; worker_index < kWorkerCount; ++worker_index)
        {
            workers[worker_index] = std::thread([worker_index, &worker_ids, &lookup_failed]()
            {
                auto &ids = worker_ids[worker_index];
                ids.reserve(kObjectsPerWorker);
                for (u32 object_index = 0; object_index < kObjectsPerWorker; ++object_index)
                {
                    Object object("concurrent");
                    const ObjectId object_id = object.ID();
                    if (ObjectRegister::Get().Find(object_id) != &object || !ObjectRegister::Get().Alive(&object))
                        lookup_failed.store(true, std::memory_order_relaxed);
                    ids.push_back(object_id);
                }
            });
        }
        for (auto &worker : workers)
            worker.join();

        Require(!lookup_failed.load(std::memory_order_relaxed), "concurrent object lookup failed");
        std::set<ObjectId> all_ids;
        for (const auto &ids : worker_ids)
        {
            all_ids.insert(ids.begin(), ids.end());
            for (ObjectId object_id : ids)
                Require(ObjectRegister::Get().Find(object_id) == nullptr, "destroyed concurrent object must be unregistered");
        }
        Require(all_ids.size() == kWorkerCount * kObjectsPerWorker, "concurrent construction must not reuse IDs");
    }

    void CheckResourceLookupAndSerialization()
    {
        AssetSystem resources;
        auto runtime_object = std::make_shared<Object>("runtime object");
        const Guid guid = Guid::Generate();
        AssetCommitEntry candidate;
        candidate._guid = guid;
        candidate._object = runtime_object;
        const auto registration = Ailu::AssetSystemTestAccess::Registry(resources).CommitGroup(guid, {std::move(candidate)}, {}, EAssetUpdateReason::kInitialLoad);
        Require(registration._success, "runtime resource registration failed");
        const ObjectId object_id = runtime_object->ID();
        Require(resources.GetHandle<Object>(object_id).ResolveMutableSnapshot().get() == runtime_object.get(), "ResourceMgr ObjectId lookup failed");
        const ObjectId high_bit_alias = object_id ^ (ObjectId{1u} << 32u);
        Require(resources.GetHandle<Object>(high_bit_alias).ResolveMutableSnapshot() == nullptr, "ResourceMgr lookup must distinguish high ObjectId bits");
        Ailu::AssetSystemTestAccess::Registry(resources).Unregister(guid);
        Require(!resources.GetHandle<Object>(object_id).ResolveMutableSnapshot() && runtime_object->ID() == object_id, "current unregister retains explicit consumer identity");

        const Type *object_type = Object::StaticType();
        Require(object_type != nullptr, "Object reflection type missing");
        bool has_name = false;
        for (const PropertyInfo &property : object_type->GetProperties())
        {
            Require(property.Name() != "_id" && property.Name() != "_hash", "Object identity must not be reflected");
            has_name |= property.Name() == "_name";
        }
        Require(has_name, "Object name reflection must remain available");

        SerializeObject source;
        source.Name("identity serialization");
        JsonArchive output;
        SerializerWrapper<SerializeObject>::Serialize(&source, output);
        JsonArchive input;
        const String json = output.SaveToString();
        Require(json.find("_id") == String::npos && json.find("_hash") == String::npos,
                "serialized Object data must not contain runtime identity fields");
        Require(input.LoadFromString(json), "Object document JSON roundtrip setup failed");
        SerializeObject restored;
        SerializerWrapper<SerializeObject>::Deserialize(&restored, input);
        Require(restored.Name() == source.Name() && restored.ID() != source.ID(),
                "serialization must preserve business data and assign a fresh runtime ID");
    }
}

int main()
{
    Allocator::Init();
    struct LogScope
    {
        LogScope() { LogMgr::Init(); }
        ~LogScope() { LogMgr::Shutdown(); }
    } log_scope;
    try
    {
        CheckValueAndRegistrySemantics();
        CheckSharedOwnership();
        CheckConcurrentRegistration();
        CheckResourceLookupAndSerialization();
        std::cout << "ObjectIdentitySmoke PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "ObjectIdentitySmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
