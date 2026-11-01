#pragma once

#include <type_traits>

namespace Ailu::RHI
{
    template<typename T>
    inline constexpr bool kEnableEnumFlags = false;

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr T operator|(T lhs, T rhs)
    { return static_cast<T>(static_cast<std::underlying_type_t<T>>(lhs) | static_cast<std::underlying_type_t<T>>(rhs)); }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr T operator&(T lhs, T rhs)
    { return static_cast<T>(static_cast<std::underlying_type_t<T>>(lhs) & static_cast<std::underlying_type_t<T>>(rhs)); }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr T operator^(T lhs, T rhs)
    { return static_cast<T>(static_cast<std::underlying_type_t<T>>(lhs) ^ static_cast<std::underlying_type_t<T>>(rhs)); }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr T operator~(T value)
    { return static_cast<T>(~static_cast<std::underlying_type_t<T>>(value)); }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr T &operator|=(T &lhs, T rhs)
    { return lhs = lhs | rhs; }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr T &operator&=(T &lhs, T rhs)
    { return lhs = lhs & rhs; }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr T &operator^=(T &lhs, T rhs)
    { return lhs = lhs ^ rhs; }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr bool HasAnyFlags(T value, T flags)
    { return (value & flags) != static_cast<T>(0); }

    template<typename T>
        requires kEnableEnumFlags<T>
    constexpr bool HasAllFlags(T value, T flags)
    { return (value & flags) == flags; }
}// namespace Ailu::RHI
