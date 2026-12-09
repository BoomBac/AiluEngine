#pragma once
#include "Assets/AssetRegistry.h"

#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include "Render/RenderGraph/DebugTexturePreviewTypes.h"
#include "Render/RenderGraph/RenderGraphFwd.h"
#include <mutex>
#include "RHI/Types/Texture.h"

namespace Ailu::Render
{
    class Camera;
    class GraphicsContext;
    class VolumeTexturePreviewPass;
    class Shader;
    class Material;

    class RenderGraphTextureDebugger
    {
    public:
        RenderGraphTextureDebugger();
        void SetDebugTexturePreviewRequest(u64 view_id, String resource_name,
                                           u32 pass_record_index = ~0u, String pass_name = {},
                                           u32 pass_ordinal = 0u, u32 access_index = 0u, bool is_output = false,
                                           u32 mip_level = 0u, u32 array_slice = 0u, u32 display_mode = 0u,
                                           u32 exposure_index = 2u, u32 color_space_mode = 0u);
        void SetDebugTexturePreviewFrozen(bool frozen);
        void SetDebugTextureVolumeView(const DebugTextureVolumeView &view);
        String GetDebugTexturePreviewStatus() const;
        u64 GetDebugTexturePreviewSourceFrame() const;
        bool IsDebugTexturePreviewFrozen() const;
        void SetDebugTextureThumbnailRequests(u64 view_id,
                                              Vector<DebugTexturePreviewSelection> selections,
                                              bool capture_all = false, bool realtime = false);
        Vector<DebugTexturePreviewResult> GetDebugTextureThumbnailResults() const;
        String GetDebugTextureThumbnailStatus() const;
        Ref<RenderTexture> GetDebugTexturePreview() const;
        void Record(const Camera &cam, u64 current_view_id, RDG::RenderGraph &graph, GraphicsContext &context, u64 frame_id);

    private:
        void AppendDebugTexturePreviewPass(const Camera &cam, u64 current_view_id, RDG::RenderGraph &graph, GraphicsContext &context, u64 frame_id);
        void AppendDebugTextureThumbnailPasses(const Camera &cam, u64 current_view_id, RDG::RenderGraph &graph, GraphicsContext &context, u64 frame_id);
        void AppendVolumePreview(RDG::RenderGraph &graph, GraphicsContext &context, RDG::RGHandle source,
            const RHI::TextureDesc &desc, u64 request_generation, u64 frame_id);

        mutable std::mutex _debug_texture_preview_mutex;
        bool _debug_texture_preview_frozen = false;
        u64 _debug_texture_thumbnail_view_id = 0u;
        u64 _debug_texture_thumbnail_generation = 0u;
        Vector<DebugTexturePreviewSelection> _debug_texture_thumbnail_selections;
        Vector<DebugTexturePreviewResult> _debug_texture_thumbnail_results;
        HashMap<String, Ref<RenderTexture>> _debug_texture_thumbnail_targets;
        bool _debug_texture_thumbnail_capture_pending = false;
        bool _debug_texture_thumbnail_realtime = false;
        String _debug_texture_thumbnail_status;
        u64 _debug_texture_preview_request_generation = 0u;
        u64 _debug_texture_preview_view_id = 0u;
        String _debug_texture_preview_resource_name;
        u32 _debug_texture_preview_pass_record_index = ~0u;
        String _debug_texture_preview_pass_name;
        u32 _debug_texture_preview_pass_ordinal = 0u;
        u32 _debug_texture_preview_access_index = 0u;
        bool _debug_texture_preview_is_output = false;
        u32 _debug_texture_preview_mip_level = 0u;
        u32 _debug_texture_preview_array_slice = 0u;
        u32 _debug_texture_preview_display_mode = 0u;
        u32 _debug_texture_preview_exposure_index = 2u;
        u32 _debug_texture_preview_color_space_mode = 0u;
        bool _debug_texture_preview_valid = false;
        Ref<RenderTexture> _debug_texture_preview_texture;
        DebugTextureVolumeView _debug_texture_volume_view;
        Ref<VolumeTexturePreviewPass> _debug_texture_volume_drawer;
        AssetHandle<Shader> _debug_texture_volume_plane_shader_handle;
        Ref<Material> _debug_texture_volume_plane_material;
        String _debug_texture_preview_status;
        u64 _debug_texture_preview_source_frame = 0u;
    };
}
