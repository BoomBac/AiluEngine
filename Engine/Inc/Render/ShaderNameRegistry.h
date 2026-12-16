#pragma once

#include "Render/CoreType.h"
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Ailu::Render
{
    class AILU_API ShaderPropertyRegistry
    {
    public:
        static ShaderPropertyRegistry &Get();
        ShaderPropertyId Intern(const String &name);
        const String &GetName(ShaderPropertyId property_id) const;

    private:
        ShaderPropertyRegistry();

        mutable std::mutex _mutex;
        std::unordered_map<String, ShaderPropertyId> _name_to_id;
        std::vector<String> _id_to_name;
    };

    class AILU_API ComputeShaderKernelRegistry
    {
    public:
        static ComputeShaderKernelRegistry &Get();
        ComputeShaderKernelId Intern(const String &name);
        ComputeShaderKernelId Find(const String &name) const;
        const String &GetName(ComputeShaderKernelId kernel_id) const;

    private:
        ComputeShaderKernelRegistry() = default;

        mutable std::mutex _mutex;
        std::unordered_map<String, ComputeShaderKernelId> _name_to_id;
        std::vector<String> _id_to_name;
        String _empty_name;
    };
}
