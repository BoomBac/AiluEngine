#pragma once
#include "CoreMinimal.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Common/NonCopyable.h"
#include <functional>
#include <vector>
#include <algorithm>
#include <mutex>
#include <memory>

namespace Ailu
{
    template<typename... Args>
    class Delegate : public NonCopyable
    {
    public:
        using HandlerType = std::function<void(Args...)>;
        using Handle = u32;
        static constexpr Handle kInvalidHandle = 0u;

    private:
        struct State
        {
            Vector<std::pair<Handle, HandlerType>> _handlers;
            Handle _next_id = 1u;
            mutable std::mutex _mutex;
        };

    public:
        Delegate() : _state(std::make_shared<State>()) {}

        Delegate(Delegate&& other) noexcept : _state(std::move(other._state)) {}

        Delegate& operator=(Delegate&& other) noexcept
        {
            if (this == &other)
                return *this;

            _state = std::move(other._state);
            return *this;
        }

        class EventView
        {
        public:
            EventView() = default;
            Handle Subscribe(HandlerType&& handler)
            {
                const std::shared_ptr<State> state = _state.lock();
                return state != nullptr ? Delegate::Subscribe(state, std::move(handler)) : kInvalidHandle;
            }
            void Unsubscribe(Handle id)
            {
                const std::shared_ptr<State> state = _state.lock();
                if (state != nullptr)
                    Delegate::Unsubscribe(state, id);
            }
            Handle operator+=(HandlerType&& handler) { return Subscribe(std::move(handler)); }
            void operator-=(Handle id) { Unsubscribe(id); }

        private:
            friend class Delegate;
            explicit EventView(const std::shared_ptr<State> &state) : _state(state) {}
            std::weak_ptr<State> _state;
        };

        EventView GetEventView() { return EventView(_state); }
        [[nodiscard]] bool HasSubscribers() const
        {
            const std::shared_ptr<State> state = _state;
            if (state == nullptr)
                return false;
            std::lock_guard<std::mutex> lock(state->_mutex);
            return !state->_handlers.empty();
        }
        [[nodiscard]] size_t SubscriberCount() const
        {
            const std::shared_ptr<State> state = _state;
            if (state == nullptr)
                return 0u;
            std::lock_guard<std::mutex> lock(state->_mutex);
            return state->_handlers.size();
        }

        void Invoke(Args... args)
        {
            const std::shared_ptr<State> state = _state;
            if (state == nullptr)
                return;
            Vector<std::pair<Handle, HandlerType>> handlers_copy;
            {
                std::lock_guard<std::mutex> lock(state->_mutex);
                handlers_copy = state->_handlers;
            }

            for (auto& [id, handler] : handlers_copy)
                handler(args...);
        }

    private:
        static Handle Subscribe(const std::shared_ptr<State> &state, HandlerType&& handler)
        {
            std::lock_guard<std::mutex> lock(state->_mutex);
            state->_handlers.emplace_back(state->_next_id, std::move(handler));
            return state->_next_id++;
        }

        static void Unsubscribe(const std::shared_ptr<State> &state, Handle id)
        {
            std::lock_guard<std::mutex> lock(state->_mutex);
            state->_handlers.erase(std::remove_if(state->_handlers.begin(), state->_handlers.end(),
                                        [id](const auto& pair) { return pair.first == id; }),
                            state->_handlers.end());
        }

    private:
        std::shared_ptr<State> _state;
    };

    template<typename Key, typename... Args>
    class EventRouter : public NonCopyable
    {
    public:
        using HandlerType = std::function<void(Args...)>;
        using Handle = u32;
        static constexpr Handle kInvalidHandle = 0u;

        struct HandlerEntry
        {
            Handle _handle = kInvalidHandle;
            HandlerType _handler;
        };

        class EventView
        {
        public:
            EventView() = default;

            Handle Subscribe(const Key &key, HandlerType &&handler)
            {
                return _router != nullptr ? _router->Subscribe(key, std::move(handler)) : kInvalidHandle;
            }

            void Unsubscribe(Handle handle)
            {
                if (_router != nullptr)
                    _router->Unsubscribe(handle);
            }

        private:
            friend class EventRouter;
            explicit EventView(EventRouter *router) : _router(router) {}
            EventRouter *_router = nullptr;
        };

        EventView GetEventView() { return EventView(this); }
        [[nodiscard]] bool HasSubscribers() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            return !_handlers.empty();
        }

        void Invoke(const Key &key, Args... args)
        {
            Vector<HandlerEntry> handlers_copy;
            {
                std::lock_guard<std::mutex> lock(_mutex);
                const auto bucket_iter = _handlers.find(key);
                if (bucket_iter == _handlers.end())
                    return;
                handlers_copy = bucket_iter->second;
            }

            for (auto &entry : handlers_copy)
                entry._handler(args...);
        }

    private:
        Handle Subscribe(const Key &key, HandlerType &&handler)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            const Handle handle = _next_id++;
            _handlers[key].emplace_back(HandlerEntry{handle, std::move(handler)});
            _handle_to_key.emplace(handle, key);
            return handle;
        }

        void Unsubscribe(Handle handle)
        {
            if (handle == kInvalidHandle)
                return;

            std::lock_guard<std::mutex> lock(_mutex);
            const auto key_iter = _handle_to_key.find(handle);
            if (key_iter == _handle_to_key.end())
                return;

            const auto bucket_iter = _handlers.find(key_iter->second);
            if (bucket_iter != _handlers.end())
            {
                auto &handlers = bucket_iter->second;
                handlers.erase(std::remove_if(handlers.begin(), handlers.end(),
                                              [handle](const HandlerEntry &entry) { return entry._handle == handle; }),
                               handlers.end());
                if (handlers.empty())
                    _handlers.erase(bucket_iter);
            }
            _handle_to_key.erase(key_iter);
        }

        HashMap<Key, Vector<HandlerEntry>> _handlers;
        HashMap<Handle, Key> _handle_to_key;
        Handle _next_id = 1u;
        std::mutex _mutex;
    };

#define DECLARE_DELEGATE(Name, ...)          \
protected:                                     \
    Delegate<__VA_ARGS__> _##Name##_delegate; \
                                             \
public:                                      \
    Delegate<__VA_ARGS__>::EventView _##Name = _##Name##_delegate.GetEventView()

#define DECLARE_DELEGATE_VIEW(Name, ...)      \
public:                                       \
    Delegate<__VA_ARGS__>::EventView _##Name

#define DECLARE_EVENT_ROUTER(Name, Key, ...)       \
protected:                                          \
    EventRouter<Key, __VA_ARGS__> _##Name##_router; \
                                                  \
public:                                             \
    EventRouter<Key, __VA_ARGS__>::EventView _##Name = _##Name##_router.GetEventView()
}
