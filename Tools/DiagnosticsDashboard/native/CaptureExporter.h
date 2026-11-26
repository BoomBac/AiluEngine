#pragma once
#include "Render/FrameDebugger/FrameCapture.h"
#include <iomanip>
#include <ostream>
#include <sstream>

namespace Ailu::Diagnostics
{
inline std::string Quote(std::string_view text)
{
    std::ostringstream output;
    output << '"';
    for (unsigned char character : text)
    {
        if (character == '"' || character == '\\') output << '\\' << character;
        else if (character < 32u) output << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(character);
        else output << character;
    }
    output << '"';
    return output.str();
}

inline void WriteCapture(std::ostream &output, const Render::FrameDebugger::FrameCapture &capture)
{
    using namespace Render::FrameDebugger;
    output << "{\"capture_schema_version\":1,\"producer\":\"S7 immutable FrameCapture consumer\",\"events\":[";
    bool first = true;
    for (const auto &event : capture.Events())
    {
        if (!first) output << ',';
        first = false;
        output << "{\"id\":" << event._event_id << ",\"parent\":";
        if (event._parent_event_id == kInvalidFrameEventId) output << "null"; else output << event._parent_event_id;
        output << ",\"name\":" << Quote(capture.Strings().Get(event._name)) << ",\"type\":" << unsigned(event._type)
               << ",\"execution_result\":" << unsigned(event._execution_result) << ",\"submission\":" << event._submission_index
               << ",\"command\":" << event._command_index << ",\"payload_index\":" << event._payload_index << '}';
    }
    output << "],\"passes\":[";
    first = true;
    for (size_t pass_index = 0; pass_index < capture.RGPasses().size(); ++pass_index)
    {
        const auto &pass = capture.RGPasses()[pass_index];
        if (!first) output << ',';
        first = false;
        output << "{\"id\":" << pass_index << ",\"name\":" << Quote(capture.Strings().Get(pass._name)) << ",\"accesses\":[";
        bool first_access = true;
        for (unsigned direction = 0; direction < 2; ++direction)
        {
            const auto begin = direction == 0 ? pass._input_range_begin : pass._output_range_begin;
            const auto count = direction == 0 ? pass._input_count : pass._output_count;
            if (size_t(begin) + count > capture.RGResourceAccesses().size()) throw std::runtime_error("Invalid capture access range");
            for (u32 index = begin; index < begin + count; ++index)
            {
                const auto &access = capture.RGResourceAccesses()[index];
                if (!first_access) output << ',';
                first_access = false;
                output << "{\"resource_id\":" << access._resource_id << ",\"name\":" << Quote(capture.Strings().Get(access._resource_name))
                       << ",\"handle_id\":" << access._handle_id << ",\"version\":" << access._handle_version
                       << ",\"direction\":\"" << (direction == 0 ? "read" : "write") << "\",\"usage\":" << access._usage
                       << ",\"mip\":" << access._mip_level << ",\"mip_count\":" << access._mip_count
                       << ",\"array_slice\":" << access._array_slice << ",\"array_slice_count\":" << access._array_slice_count
                       << ",\"all_subresources\":" << (access._all_sub_resources ? "true" : "false")
                       << ",\"load_action\":" << unsigned(access._load_action) << ",\"store_action\":" << unsigned(access._store_action) << '}';
            }
        }
        output << "]}";
    }
    output << "],\"barriers\":[";
    first = true;
    for (const auto &barrier : capture.Barriers())
    {
        if (!first) output << ',';
        first = false;
        output << "{\"resource_id\":" << barrier._resource_id << ",\"name\":" << Quote(capture.Strings().Get(barrier._resource_name))
               << ",\"before\":" << barrier._before << ",\"after\":" << barrier._after << ",\"subresource\":" << barrier._sub_resource
               << ",\"uav\":" << (barrier._is_uav ? "true" : "false") << '}';
    }
    output << "],\"pso_lookups\":[";
    first = true;
    for (const auto &lookup : capture.PsoLookups())
    {
        if (!first) output << ',';
        first = false;
        output << "{\"previous_hash_low\":" << lookup._previous_hash_low << ",\"previous_hash_high\":" << lookup._previous_hash_high
               << ",\"current_hash_low\":" << lookup._current_hash_low << ",\"current_hash_high\":" << lookup._current_hash_high
               << ",\"dirty_reasons\":" << lookup._dirty_reasons << ",\"lookup_result\":" << unsigned(lookup._pso_lookup_result)
               << ",\"bind_reason\":" << unsigned(lookup._pso_bind_reason) << '}';
    }
    output << "],\"truncated\":" << (capture.Statistics()._is_truncated ? "true" : "false")
           << ",\"resource_lifetime\":null,\"physical_allocation_bytes\":null}";
}
}
