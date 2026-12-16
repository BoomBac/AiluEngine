#pragma once

#include "Render/CoreType.h"
#include "RHI/Types/Binding.h"
#include "Framework/Core/Containers/Vector.h"
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace Ailu
{
    namespace Render
    {
        struct ShaderPropertyBinding
        {
            ShaderPropertyId _property_id = kInvalidShaderPropertyId;
            EBindResDescType _resource_type = EBindResDescType::kUnknown;
            i16 _bind_slot = -1;
            u32 _buffer_offset = 0u;
            u32 _buffer_size = 0u;
            u16 _register_space = 0u;
            u8 _bind_flag = 0u;
            u16 _array_size = 1u;
            u32 _constant_buffer_size = 0u;
        };

        enum class EShaderNativeBindingKind : u8
        {
            kRootConstantBuffer,
            kDescriptorTable
        };

        struct ShaderNativeBinding
        {
            RHI::BindingDesc _binding;
            u32 _root_slot = 0u;
            EShaderNativeBindingKind _kind = EShaderNativeBindingKind::kDescriptorTable;
        };

        class AILU_API ShaderBindingLayout
        {
        public:
            const RHI::BindingLayoutDesc &ResourceLayout() const { return _resource_layout; }
            void ResourceLayout(RHI::BindingLayoutDesc layout) { _resource_layout = std::move(layout); }
            const Vector<ShaderNativeBinding> &NativeBindings() const { return _native_bindings; }
            void AddNativeBinding(const ShaderNativeBinding &binding) { _native_bindings.push_back(binding); }
            u32 Version() const { return _version; }
            void Version(u32 version) { _version = version; }

            void Add(const ShaderPropertyBinding &binding)
            {
                if (binding._property_id == kInvalidShaderPropertyId)
                    return;
                _bindings[binding._property_id] = binding;
            }

            const ShaderPropertyBinding *Find(ShaderPropertyId property_id) const
            {
                const auto it = _bindings.find(property_id);
                return it == _bindings.end() ? nullptr : &it->second;
            }
            const ShaderPropertyBinding *FindConstant(ShaderPropertyId property_id, u64 capacity) const
            {
                const auto *binding = Find(property_id);
                if (binding == nullptr || !(binding->_resource_type & EBindResDescType::kCBufferAttribute))
                    return nullptr;
                if (static_cast<u64>(binding->_buffer_offset) + binding->_buffer_size > capacity)
                    throw std::out_of_range("Shader constant exceeds the legacy CPU shadow buffer; bind an external constant buffer");
                return binding;
            }

            const std::unordered_map<ShaderPropertyId, ShaderPropertyBinding> &Bindings() const { return _bindings; }

        private:
            RHI::BindingLayoutDesc _resource_layout;
            Vector<ShaderNativeBinding> _native_bindings;
            u32 _version = 0u;
            std::unordered_map<ShaderPropertyId, ShaderPropertyBinding> _bindings;
        };

    }// namespace Render
}// namespace Ailu
