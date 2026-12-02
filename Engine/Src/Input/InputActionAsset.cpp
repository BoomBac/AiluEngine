/*
 * @author    : BoomBac
 * @created   : 2026.7
 */

#include "Input/InputActionAsset.h"

namespace Ailu
{
    CpuPayloadUsage InputActionAsset::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Owned map/context/action/binding storage and built-in bodies; context map targets/device/callback state excluded");
        usage.AddVector(_action_maps);
        usage.AddVector(_contexts);
        for (const auto &map : _action_maps) usage.AddUsage(map.GetCpuPayloadUsage());
        for (const auto &context : _contexts)
        {
            usage.AddString(context.GetName());
            usage.AddVector(context.GetActionMaps());
        }
        return usage;
    }

    InputActionAsset::InputActionAsset()
        : Object("InputActionAsset")
    {
    }

    InputActionAsset::InputActionAsset(const String &name)
        : Object(name)
    {
    }

    InputActionMap *InputActionAsset::FindActionMap(StringView name)
    {
        for (auto &action_map : _action_maps)
        {
            if (action_map.GetName() == name)
                return &action_map;
        }
        return nullptr;
    }

    const InputActionMap *InputActionAsset::FindActionMap(StringView name) const
    {
        for (const auto &action_map : _action_maps)
        {
            if (action_map.GetName() == name)
                return &action_map;
        }
        return nullptr;
    }

    InputContext *InputActionAsset::FindContext(StringView name)
    {
        for (auto &context : _contexts)
        {
            if (context.GetName() == name)
                return &context;
        }
        return nullptr;
    }

    const InputContext *InputActionAsset::FindContext(StringView name) const
    {
        for (const auto &context : _contexts)
        {
            if (context.GetName() == name)
                return &context;
        }
        return nullptr;
    }

} // namespace Ailu
