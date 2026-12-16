#ifndef __MISC_PASSES_H__
#define __MISC_PASSES_H__
#pragma once
#include "RenderFeature.h"
#include "Render/RenderingData.h"
#include "Render/ShaderInterop.h"
#include "Render/VolumeTexturePreviewTypes.h"
#include <functional>

namespace Ailu
{
    namespace RHI
    {
        struct TextureDesc;
    }
}

#include "generated/MiscPasses.gen.h"

namespace Ailu
{
    namespace Render
    {
        class CommandBuffer;
        ACLASS()
        class AILU_API VolumeTexturePreviewPass : public RenderPass
        {
            GENERATED_BODY()
        public:
            using OnTargetReadyFunc = std::function<void(RenderTexture* rt)>;
            VolumeTexturePreviewPass();
            ~VolumeTexturePreviewPass();
            void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data) final;
            // Shared pure drawing path: no global/output-graph registration and no borrowed Graph/source pointer in the callback.
            bool PreparePreview(const RHI::TextureDesc &source_desc);
            std::function<void(Texture *, CommandBuffer *)> CreateDrawCallback(u16 source_view_index, u32 sample_mip);
        private:
            void EnsureTarget();
            void OnPropertyChanged(const PropertyInfo& prop) final;
        public:
            Vector3Int _slice = Vector3Int::kZero;
            // Slice position in normalized texture space [0,1]
            APROPERTY()
            f32 _slice_x = 0.5f;
            APROPERTY()
            f32 _slice_y = 0.5f;
            APROPERTY()
            f32 _slice_z = 0.5f;
            Ref<Texture> _source_texture;
            Vector2Int _view_size = Vector2Int{400, 400};
            APROPERTY()
            Vector3f _camera_pos = Vector3f(-5.0f,3.38f,7.48f);
            Ref<RenderTexture> _color_buffer = nullptr;
            Ref<RenderTexture> _depth_buffer = nullptr;
            Ref<Material> _slice_mat;
            CBufferPerCameraData _per_camera_cbuf{};
            APROPERTY()
            bool _is_slice_mode = true;
            // FogAccum stores already integrated radiance and transmittance. It is meaningful as raw slices, not a second density integration.
            EVolumeTextureAlphaInterpretation _alpha_interpretation = EVolumeTextureAlphaInterpretation::kDensity;
            bool _debug_display = false;
            f32 _density_scale = 1.0f;
            Vector4f _debug_view_params{};
            const String &Status() const { return _status; }
            OnTargetReadyFunc _on_target_ready = nullptr;
        private:
            String _status;
            AABB _box, _plane_box;
            bool _can_draw = false;
            const Color kBackgroundColor = Colors::kDarkGray;
        };
    } // namespace Render
    
} // namespace Ailu

#endif// __MISC_PASSES_H__
