#pragma once

#include "RenderGraphFwd.h"
#include "RHI/Types/Texture.h"
#include "RHI/Types/Buffer.h"
#include "Render/VolumeTexturePreviewTypes.h"

#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu::Render
{
    enum class EResourceUsage : u32;
    enum class ELoadStoreAction;
}

namespace Ailu::Render::RDG
{
    struct ResourceAccess;

    // Diagnostic access values deliberately avoid pulling GPU resources, shader registries or reflection into offline consumers.
    struct RenderGraphAccessSnapshot
    {
        RenderGraphAccessSnapshot() = default;
        RenderGraphAccessSnapshot(const ResourceAccess &access);
        EResourceUsage _usage = static_cast<EResourceUsage>(0u);
        ELoadStoreAction _load = static_cast<ELoadStoreAction>(0u);
        ELoadStoreAction _store = static_cast<ELoadStoreAction>(1u);
        u32 _mip_level = 0u;
        u32 _mip_count = 1u;
        u32 _array_slice = 0u;
        u32 _array_slice_count = 1u;
        bool _all_sub_resources = true;
    };
    struct RenderGraphTextureSnapshot
    {
        RGHandle _handle{};
        String _name;
        bool _is_imported = false;
        bool _is_transient = false;
        bool _is_allocated = false;
        bool _has_physical_desc = false;
        RHI::TextureDesc _physical_desc{};
        EVolumeTextureAlphaInterpretation _volume_alpha_interpretation = EVolumeTextureAlphaInterpretation::kUnspecified;
    };

    struct RenderGraphResourceVersionSnapshot
    {
        RGHandle _handle{};
        i32 _first_use = -1;
        i32 _last_use = -1;
    };

    // One row per graph resource ID; logical handle versions share storage. These are compiled graph-use intervals,
    // not allocation/residency lifetimes. Estimated bytes exclude native heap alignment, padding and pool capacity.
    struct RenderGraphResourceSnapshot
    {
        RGHandle _handle{};
        String _name;
        bool _is_texture = false;
        bool _is_imported = false;
        bool _is_transient = false;
        bool _is_exported = false;
        bool _has_estimated_size = false;
        u64 _estimated_size_bytes = 0u;
        RHI::TextureDesc _texture_desc{};
        RHI::BufferDesc _buffer_desc{};
        i32 _first_use = -1;
        i32 _last_use = -1;
        Vector<RenderGraphResourceVersionSnapshot> _versions;
    };

    struct RenderGraphPassAccessSnapshot
    {
        RGHandle _handle{};
        String _resource_name;
        RenderGraphAccessSnapshot _access;
        u32 _access_index = 0u;
        bool _is_output = false;
        bool _is_imported = false;
        bool _has_producer = false;
        bool _is_allocated = false;
        bool _is_texture = false;
        u64 _runtime_instance_id = 0u;
    };

    struct RenderGraphPassSnapshot
    {
        String _name;
        EPassType _type = EPassType::kGraphics;
        u32 _sorted_index = 0u;
        u32 _record_index = 0u;
        u32 _name_ordinal = 0u;
        bool _is_debugger_internal = false;
        Vector<RenderGraphPassAccessSnapshot> _accesses;
    };

    struct RenderGraphDependencySnapshot
    {
        u32 _producer_record_index = ~0u;
        u32 _consumer_record_index = ~0u;
        RGHandle _handle{};
        RenderGraphAccessSnapshot _access;
        bool _is_ordering_only = false;
    };

    struct RenderGraphDebugSnapshot
    {
        u64 _frame_index = 0u;
        u64 _camera_runtime_id = 0u;
        u64 _source_camera_id = 0u;
        u64 _request_sequence = 0u;
        u64 _scene_identity = 0u;
        u32 _array_slice = 0u;
        u64 _view_id = 0u;
        String _camera_name;
        String _execution_status = "Executed";
        f32 _camera_near = 0.0f;
        f32 _camera_far = 0.0f;
        bool _camera_is_perspective = false;
        bool _depth_linearization_available = false;
        u64 _execution_id = 0u;
        Vector<RenderGraphTextureSnapshot> _textures;
        Vector<RenderGraphResourceSnapshot> _resources;
        Vector<RenderGraphPassSnapshot> _passes;
        Vector<RenderGraphDependencySnapshot> _dependencies;
    };

}
