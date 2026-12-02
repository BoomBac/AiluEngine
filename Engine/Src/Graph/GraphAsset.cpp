#include "Graph/GraphAsset.h"

namespace Ailu
{
    CpuPayloadUsage GraphAsset::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Owned graph node/pin/link/comment arrays and external strings; excludes allocator overhead and referenced assets");
        usage.AddString(_schema_type);
        usage.AddVector(_nodes);
        usage.AddVector(_links);
        usage.AddVector(_comments);
        for (const auto &node : _nodes)
        {
            usage.AddString(node._node_type);
            usage.AddString(node._display_name);
            usage.AddString(node._property_data);
            usage.AddVector(node._pins);
            for (const auto &pin : node._pins)
            {
                usage.AddString(pin._name);
                usage.AddString(pin._value_type);
                usage.AddString(pin._default_value);
            }
        }
        for (const auto &comment : _comments) usage.AddString(comment._title);
        return usage;
    }

    GraphAsset::GraphAsset() : Object("GraphAsset")
    {
    }

    GraphAsset::GraphAsset(const String &name) : Object(name)
    {
    }
} // namespace Ailu
