#include "Render/ShaderNameRegistry.h"
#include "Render/CoreType.h"

namespace Ailu::Render
{
    ShaderPropertyRegistry &ShaderPropertyRegistry::Get()
    {
        static ShaderPropertyRegistry s_registry;
        return s_registry;
    }

    ShaderPropertyRegistry::ShaderPropertyRegistry()
    {
        _id_to_name.emplace_back("");
    }

    ShaderPropertyId ShaderPropertyRegistry::Intern(const String &name)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (auto it = _name_to_id.find(name); it != _name_to_id.end())
            return it->second;
        const auto id = static_cast<ShaderPropertyId>(_id_to_name.size());
        _name_to_id[name] = id;
        _id_to_name.emplace_back(name);
        return id;
    }

    const String &ShaderPropertyRegistry::GetName(ShaderPropertyId property_id) const
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (property_id < _id_to_name.size())
            return _id_to_name[property_id];
        return _id_to_name[kInvalidShaderPropertyId];
    }

    ComputeShaderKernelRegistry &ComputeShaderKernelRegistry::Get()
    {
        static ComputeShaderKernelRegistry s_registry;
        return s_registry;
    }

    ComputeShaderKernelId ComputeShaderKernelRegistry::Intern(const String &name)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (auto it = _name_to_id.find(name); it != _name_to_id.end())
            return it->second;
        AL_ASSERT_MSG(_id_to_name.size() < kInvalidComputeShaderKernelId, "Too many compute shader kernels!");
        const auto id = static_cast<ComputeShaderKernelId>(_id_to_name.size());
        _name_to_id[name] = id;
        _id_to_name.emplace_back(name);
        return id;
    }

    ComputeShaderKernelId ComputeShaderKernelRegistry::Find(const String &name) const
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (auto it = _name_to_id.find(name); it != _name_to_id.end())
            return it->second;
        return kInvalidComputeShaderKernelId;
    }

    const String &ComputeShaderKernelRegistry::GetName(ComputeShaderKernelId kernel_id) const
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (kernel_id < _id_to_name.size())
            return _id_to_name[kernel_id];
        return _empty_name;
    }

    const ShaderPropertyId &RenderPropertyIds::Resolve(LazyId &cache, const String &name)
    {
        if (cache._id == kInvalidShaderPropertyId)
            cache._id = ShaderPropertyRegistry::Get().Intern(name);
        return cache._id;
    }

    ShaderBindResourceInfo::ShaderBindResourceInfo(EBindResDescType res_type, u32 slot_or_offset, u8 bind_slot, const String &name)
        : _res_type(res_type), _bind_slot(bind_slot), _name(name), _property_id(ShaderPropertyRegistry::Get().Intern(name))
    {
        if (res_type & EBindResDescType::kCBufferAttribute)
            _cbuf_member_offset = slot_or_offset;
        else
            _res_slot = slot_or_offset;
    }

    ShaderPropertyInfo::ShaderPropertyInfo(const String &value_name, const String &prop_name, EShaderPropertyType prop_type,
                                           const Vector4f &default_value)
        : _value_name(value_name), _prop_name(prop_name), _property_id(ShaderPropertyRegistry::Get().Intern(value_name)),
          _type(prop_type), _default_value(default_value), _params(Vector4f::kZero)
    {
    }

    const std::set<String> ShaderBindResourceInfo::s_reversed_res_name{
        "SceneObjectBuffer", "_MatrixWorld", "SceneMaterialBuffer", "SceneStatetBuffer", "_MatrixV", "_MatrixP", "_MatrixVP",
        "_CameraPos", "_DirectionalLights", "_PointLights", "_SpotLights", "padding", "padding0", "padding1"};
}
