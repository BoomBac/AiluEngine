#include "Objects/Object.h"
#include <atomic>
#include <exception>
#include <format>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Ailu
{
    namespace
    {
        ObjectId AllocateObjectId()
        {
            static std::atomic<ObjectId> s_next_id{1u};
            auto next_id = s_next_id.load(std::memory_order_relaxed);
            for (;;)
            {
                if (next_id == std::numeric_limits<ObjectId>::max())
                    throw std::overflow_error("ObjectId exhausted");
                if (s_next_id.compare_exchange_weak(next_id, next_id + 1u, std::memory_order_relaxed, std::memory_order_relaxed))
                    return next_id;
            }
        }
    }

    Object::Object() : _id(AllocateObjectId()), _name(std::format("object_{}", _id))
    {
        ObjectRegister::Get().Register(this);
    }

    Object::Object(const String &name) : _id(AllocateObjectId()), _name(name)
    {
        ObjectRegister::Get().Register(this);
    }

    Object::Object(const Object &other) : Object(other._name) { _asset_residency = other._asset_residency; }

    Object::Object(Object &&other) : _id(AllocateObjectId()), _asset_residency(std::move(other._asset_residency)), _name(std::move(other._name))
    {
        ObjectRegister::Get().Register(this);
    }

    Object &Object::operator=(const Object &other)
    {
        if (this != &other)
        {
            _name = other._name;
            _asset_residency = other._asset_residency;
        }
        return *this;
    }

    Object &Object::operator=(Object &&other)
    {
        if (this != &other)
        {
            _name = std::move(other._name);
            _asset_residency = std::move(other._asset_residency);
        }
        return *this;
    }

    Object::~Object()
    {
        ObjectRegister::Get().Unregister(this);
    }

    void Object::OnPropertyChanged(const PropertyInfo &prop) {}

    ObjectRegister &ObjectRegister::Get()
    {
        static ObjectRegister s_registry;
        return s_registry;
    }

    void ObjectRegister::Register(Object *object)
    {
        if (object == nullptr || object->ID() == kInvalidObjectId)
            throw std::invalid_argument("Cannot register an invalid Object");
        std::lock_guard lock(_mutex);
        if (_objects.contains(object))
            throw std::logic_error("Object already registered");
        const auto [entry, inserted] = _id_to_object.try_emplace(object->ID(), object);
        if (!inserted)
            throw std::logic_error("ObjectId already registered");
        try
        {
            _objects.insert(object);
        }
        catch (...)
        {
            _id_to_object.erase(entry);
            throw;
        }
    }

    void ObjectRegister::Unregister(Object *object) noexcept
    {
        std::lock_guard lock(_mutex);
        const auto entry = _id_to_object.find(object->ID());
        if (entry == _id_to_object.end() || entry->second != object || !_objects.contains(object))
            std::terminate();
        _objects.erase(object);
        _id_to_object.erase(entry);
    }

    Object *ObjectRegister::Find(ObjectId id) const
    {
        std::lock_guard lock(_mutex);
        const auto entry = _id_to_object.find(id);
        return entry == _id_to_object.end() ? nullptr : entry->second;
    }

    bool ObjectRegister::Alive(const Object *object) const
    {
        std::lock_guard lock(_mutex);
        return _objects.contains(object);
    }
}// namespace Ailu
