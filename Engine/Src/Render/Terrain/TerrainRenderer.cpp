#include "Render/RenderingData.h"
#include "Render/Terrain/TerrainRenderer.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include "Render/GpuCommandWorker.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/ShadowSystem.h"
#include "Framework/Common/AssetSystem.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainLod.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <tuple>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kGeometryStage = 0u;
        constexpr u32 kShadowStage = 1u;
        constexpr u32 kMotionStage = 2u;
        constexpr u32 kWireframeStage = 3u;
        constexpr u32 kPatchVertexCount = kTerrainPatchCells * kTerrainPatchCells * 6u;
        constexpr u32 kMaxViewPatches = 262144u;
        constexpr size_t kMaxPreviewBlocks = 4096u;
        using InstanceKey = std::pair<ObjectId, u64>;
        using TerrainPreviewKey = std::pair<ObjectId, Guid>;

        bool PreviewPatchLess(const TerrainPreviewPatch &lhs, const TerrainPreviewPatch &rhs)
        {
            return std::tie(lhs._rect._minimum.y, lhs._rect._minimum.x) <
                std::tie(rhs._rect._minimum.y, rhs._rect._minimum.x);
        }

        bool MergePreviewPatches(Vector<TerrainPreviewPatch> &destination, const Vector<TerrainPreviewPatch> &source)
        {
            for (const auto &patch : source)
            {
                auto found = std::lower_bound(destination.begin(), destination.end(), patch, PreviewPatchLess);
                if (found != destination.end() && found->_rect._minimum == patch._rect._minimum)
                    *found = patch;
                else
                {
                    if (destination.size() >= kMaxPreviewBlocks)
                        return false;
                    destination.insert(found, patch);
                }
            }
            return true;
        }

        struct TerrainGpuPatch
        {
            u32 _cell_x = 0u, _cell_z = 0u, _lod = 0u, _edge_mask = 0u;
        };
        static_assert(sizeof(TerrainGpuPatch) == 16u);

        TerrainLodView LodView(const Camera &camera, const TerrainRenderInstance &instance, u32 height)
        {
            TerrainLodView view;
            view._camera_position = camera.Position();
            view._translation = instance._translation;
            const auto &projection = camera.GetProj();
            view._perspective = std::abs(projection[3][3]) < 0.5f;
            const f32 projection_scale = std::max(std::abs(projection[1][1]), 1e-6f);
            view._fov_y_radians = 2.0f * std::atan(1.0f / projection_scale);
            view._orthographic_height = 2.0f / projection_scale;
            view._viewport_height = static_cast<f32>(height);
            view._near_distance = std::max(camera.Near(), 0.001f);
            view._lod_error = instance._lod_error;
            view._cull = true;
            view._frustum = camera.GetViewFrustum();
            view._capacity = kMaxViewPatches;
            return view;
        }

        Ref<Texture2D> UploadTexture(const TerrainData &data, bool height)
        {
            const auto resolution = height ? data._height_resolution : data._weight_resolution;
            TextureDesc desc;
            desc._width = static_cast<u16>(resolution.x);
            desc._height = static_cast<u16>(resolution.y);
            desc._format = height ? EALGFormat::kALGFormatR32_FLOAT : EALGFormat::kALGFormatR8G8B8A8_UNORM;
            desc._mip_num = 1u;
            auto texture = Texture2D::Create(desc);
            texture->Name(height ? "Terrain/CanonicalHeightR32" : "Terrain/CanonicalWeightsRGBA8");
            Vector<u8> bytes;
            if (height)
            {
                bytes.resize(data._heights.size() * sizeof(f32));
                std::memcpy(bytes.data(), data._heights.data(), bytes.size());
            }
            else
            {
                bytes.assign(data._weights.begin(), data._weights.end());
            }
            texture->SetPixelData(bytes.data(), 0u);
            texture->Apply();
            return texture;
        }

        bool TextureReady(Texture *texture)
        {
            return texture && texture->UploadRevision() != 0u && texture->IsReady() && texture->NativeResource()._res != nullptr;
        }

        bool PreviousTerrainFramesAreSealed()
        {
            auto &context = GraphicsContext::Get();
            if (!context.HasProducingFrame())
                return false;
            const u64 current_frame = context.GetProducingFrameId();
            const auto protocol = context.CaptureSubmissionProtocolSnapshot();
            if (protocol._producer_frame_id != current_frame)
                return false;
            for (const auto &frame : protocol._frames)
            {
                if (frame._frame_id != kInvalidRenderingFrameId && frame._frame_id < current_frame && (!frame._begun || !frame._sealed))
                    return false;
            }
            return true;
        }

        bool SameTerrainLayoutAndLayers(const TerrainData &lhs, const TerrainData &rhs)
        {
            if (lhs._size != rhs._size || lhs._height_resolution != rhs._height_resolution ||
                lhs._weight_resolution != rhs._weight_resolution || lhs._layers.size() != rhs._layers.size())
                return false;
            for (size_t index = 0u; index < lhs._layers.size(); ++index)
            {
                const auto &a = lhs._layers[index];
                const auto &b = rhs._layers[index];
                if (a._guid != b._guid || a._name != b._name || a._albedo != b._albedo || a._normal != b._normal ||
                    a._mask != b._mask || a._tile_size != b._tile_size || a._roughness != b._roughness ||
                    a._normal_strength != b._normal_strength)
                    return false;
            }
            return true;
        }

        Vector<TerrainEditRect> MergeTerrainBlocks(const Vector<TerrainEditRect> &blocks)
        {
            Vector<TerrainEditRect> merged;
            for (const auto &block : blocks)
            {
                if (block.Empty())
                    continue;
                TerrainEditRect candidate = block;
                bool combined = true;
                while (combined)
                {
                    combined = false;
                    for (size_t index = 0u; index < merged.size(); ++index)
                    {
                        const auto &current = merged[index];
                        const bool same_rows = current._minimum.y == candidate._minimum.y && current._maximum.y == candidate._maximum.y;
                        const bool same_columns = current._minimum.x == candidate._minimum.x && current._maximum.x == candidate._maximum.x;
                        if ((same_rows && (current._maximum.x == candidate._minimum.x || candidate._maximum.x == current._minimum.x)) ||
                            (same_columns && (current._maximum.y == candidate._minimum.y || candidate._maximum.y == current._minimum.y)))
                        {
                            candidate._minimum.x = std::min(candidate._minimum.x, current._minimum.x);
                            candidate._minimum.y = std::min(candidate._minimum.y, current._minimum.y);
                            candidate._maximum.x = std::max(candidate._maximum.x, current._maximum.x);
                            candidate._maximum.y = std::max(candidate._maximum.y, current._maximum.y);
                            merged.erase(merged.begin() + static_cast<ptrdiff_t>(index));
                            combined = true;
                            break;
                        }
                    }
                }
                merged.push_back(candidate);
            }
            return merged;
        }

        u32 UpdateTextureRegions(const Ref<Texture2D> &texture, const TerrainData &data, bool height,
                                 const Vector<TerrainEditRect> &blocks)
        {
            const auto regions = MergeTerrainBlocks(blocks);
            const u32 bytes_per_pixel = height ? sizeof(f32) : 4u;
            for (const auto &region : regions)
            {
                const u32 width = region._maximum.x - region._minimum.x;
                const u32 height_rows = region._maximum.y - region._minimum.y;
                const u32 row_pitch = width * bytes_per_pixel;
                Vector<u8> bytes(static_cast<size_t>(row_pitch) * height_rows);
                for (u32 row = 0u; row < height_rows; ++row)
                {
                    const size_t source_index = static_cast<size_t>(region._minimum.y + row) *
                        (height ? data._height_resolution.x : data._weight_resolution.x) + region._minimum.x;
                    const u8 *source = height ? reinterpret_cast<const u8 *>(data._heights.data() + source_index)
                                              : data._weights.data() + source_index * bytes_per_pixel;
                    memcpy(bytes.data() + static_cast<size_t>(row) * row_pitch, source, row_pitch);
                }
                texture->UpdateRegion(0u, static_cast<u16>(region._minimum.x), static_cast<u16>(region._minimum.y),
                                      static_cast<u16>(width), static_cast<u16>(height_rows), bytes, row_pitch);
            }
            return static_cast<u32>(regions.size());
        }
    }

    class TerrainStagePass final : public RenderPass
    {
    public:
        TerrainStagePass(TerrainRenderer &owner, u32 stage, const char *name, u16 event) : RenderPass(name), _owner(owner), _stage(stage)
        {
            _event = static_cast<ERenderPassEvent>(event);
        }
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override { _owner.RecordStage(_stage, graph, data); }
    private:
        TerrainRenderer &_owner;
        u32 _stage;
    };

    struct TerrainRenderer::Impl
    {
        struct AssetState
        {
            Ref<const TerrainAsset> _asset;
            Guid _guid;
            u64 _revision = 0u;
            u64 _cpu_hash = 0u;
            u64 _content_hash = 0u;
            u64 _last_used_frame = 0u;
            u32 _incremental_updates = 0u;
            u32 _height_region_uploads = 0u;
            u32 _weight_region_uploads = 0u;
            u32 _texture_generations = 0u;
            u32 _preview_promotions = 0u;
            u64 _preview_generation = 0u;
            u64 _preview_sequence = 0u;
            u64 _preview_queued_sequence = 0u;
            u64 _preview_recorded_sequence = 0u;
            u64 _preview_completed_sequence = 0u;
            bool _is_preview = false;
            Ref<Texture2D> _height;
            Ref<Texture2D> _weights;
            TerrainLodData _lod;
            std::array<AssetRef<Texture2D>, 12> _layer_textures;
            String _error;
            bool Ready() const
            {
                if (!_error.empty() || !TextureReady(_height.get()) || !TextureReady(_weights.get()))
                    return false;
                for (const auto &reference : _layer_textures)
                {
                    if (reference.IsAssigned() && !TextureReady(reference.ResolveMutableSnapshot().get()))
                        return false;
                }
                return true;
            }
        };
        struct PreviewState
        {
            Ref<AssetState> _asset;
            TerrainData _height_data;
            u64 _generation = 0u;
            u64 _sequence = 0u;
            bool _owns_height = false;
            bool _owns_weights = false;
        };
        struct PreviewMailbox
        {
            u64 _generation = 0u;
            u64 _last_enqueued_sequence = 0u;
            Vector<TerrainRenderUpdate> _updates;
            std::optional<TerrainRenderUpdate> _terminal;
        };
        struct DrawBatch
        {
            Ref<AssetState> _asset;
            Ref<GPUBuffer> _patches;
            Ref<Material> _material;
            TerrainRenderInstance _instance;
            u32 _patch_count = 0u;
            u64 _signature = 0u;
        };
        struct ShadowPacket
        {
            EShadowViewType _type;
            u16 _target_slice = 0u;
            u16 _shadow_map_index = 0u;
            Vector<DrawBatch> _batches;
        };
        struct ViewPacket
        {
            u64 _frame = 0u;
            ObjectId _scene = kInvalidObjectId;
            Vector<DrawBatch> _batches;
            Vector<ShadowPacket> _shadows;
        };

        AssetRef<Shader> _shader;
        std::array<Scope<TerrainStagePass>, 4> _passes;
        std::map<ObjectId, Ref<AssetState>> _assets;
        std::map<Guid, Ref<AssetState>> _completed;
        std::map<std::pair<ObjectId, Guid>, PreviewState> _previews;
        std::map<std::pair<ObjectId, Guid>, PreviewMailbox> _preview_mailboxes;
        std::map<std::pair<ObjectId, Guid>, u64> _closed_preview_generations;
        struct BatchCacheKey
        {
            const FrameResource *_frame_resource = nullptr;
            u64 _view_id = 0u;
            u32 _sub_view_index = 0u;
            ObjectId _entity_id = kInvalidObjectId;
            auto operator<=>(const BatchCacheKey &) const = default;
        };
        struct BatchCacheEntry
        {
            Ref<GPUBuffer> _patches;
            Ref<Material> _material;
            u32 _capacity = 0u;
            u64 _last_used_frame = 0u;
        };
        std::map<u64, Ref<ViewPacket>> _views;
        std::map<BatchCacheKey, BatchCacheEntry> _batch_caches;
        struct ViewHistory
        {
            u64 _signature = 0u;
            u64 _frame = 0u;
        };
        std::map<std::pair<u64, InstanceKey>, ViewHistory> _history;
        mutable std::mutex _status_mutex;
        std::map<InstanceKey, TerrainRenderStatus> _statuses;
        u64 _current_frame = 0u;
        i32 _fixed_lod = -1;

        void UpdateStatus(const TerrainRenderInstance &instance, u64 frame, ETerrainDerivedState state, const String &error)
        {
            std::lock_guard lock(_status_mutex);
            auto &status = _statuses[{instance._scene_identity, instance._entity_identity}];
            status._scene_identity = instance._scene_identity;
            status._entity_identity = instance._entity_identity;
            status._asset_guid = instance._asset_guid;
            status._asset_revision = instance._asset_revision;
            status._instance_epoch = instance._instance_epoch;
            status._translation = instance._translation;
            status._lod_error = instance._lod_error;
            status._layer_mask = instance._layer_mask;
            status._cast_shadow = instance._cast_shadow;
            status._frame_index = frame;
            status._state = state;
            status._error = error;
            status._visible_patches = status._triangles = status._shadow_patches = 0u;
            status._incremental_updates = status._height_region_uploads = status._weight_region_uploads = status._texture_generations = 0u;
            status._preview_generation = status._preview_sequence = 0u;
            status._preview_queued_sequence = status._preview_consumed_sequence = 0u;
            status._preview_recorded_sequence = status._preview_completed_sequence = 0u;
            status._preview_active = false;
            status._preview_promotions = 0u;
        }

        bool QueuePreview(TerrainRenderUpdate update)
        {
            if (update._signal != ETerrainPreviewSignal::kUpdate || update._asset_guid.IsEmpty() ||
                update._scene_identity == kInvalidObjectId || update._session_generation == 0u ||
                update._sequence <= update._from_sequence)
                return false;
            const TerrainPreviewKey key{update._scene_identity, update._asset_guid};
            if (update._session_generation <= _closed_preview_generations[key])
                return false;
            auto &mailbox = _preview_mailboxes[key];
            if (mailbox._generation != update._session_generation)
            {
                if (update._session_generation <= mailbox._generation)
                    return false;
                _previews.erase(key);
                mailbox = {};
                mailbox._generation = update._session_generation;
            }
            if (mailbox._terminal || update._from_sequence != mailbox._last_enqueued_sequence)
                return false;
            if (mailbox._updates.empty())
                mailbox._updates.push_back(std::move(update));
            else
            {
                auto &pending = mailbox._updates.back();
                if (pending._sequence != update._from_sequence ||
                    !MergePreviewPatches(pending._height_patches, update._height_patches) ||
                    !MergePreviewPatches(pending._weight_patches, update._weight_patches))
                    return false;
                pending._sequence = update._sequence;
            }
            mailbox._last_enqueued_sequence = mailbox._updates.back()._sequence;
            {
                std::lock_guard lock(_status_mutex);
                for (auto &[identity, status] : _statuses)
                {
                    if (identity.first == key.first && status._asset_guid == key.second)
                        status._preview_queued_sequence = mailbox._last_enqueued_sequence;
                }
            }
            return true;
        }

        bool QueuePreviewTerminal(TerrainRenderUpdate terminal)
        {
            if ((terminal._signal != ETerrainPreviewSignal::kCancel && terminal._signal != ETerrainPreviewSignal::kPromote) ||
                terminal._asset_guid.IsEmpty() || terminal._scene_identity == kInvalidObjectId || terminal._session_generation == 0u ||
                terminal._sequence != terminal._from_sequence)
                return false;
            const TerrainPreviewKey key{terminal._scene_identity, terminal._asset_guid};
            if (terminal._session_generation <= _closed_preview_generations[key])
                return false;
            auto &mailbox = _preview_mailboxes[key];
            if (mailbox._generation == 0u)
                mailbox._generation = terminal._session_generation;
            if (mailbox._generation != terminal._session_generation || mailbox._terminal ||
                mailbox._last_enqueued_sequence != terminal._sequence)
                return false;
            mailbox._terminal = std::move(terminal);
            return true;
        }

        Ref<AssetState> FindPublishedState(const Guid &guid, u64 revision)
        {
            const auto completed = _completed.find(guid);
            if (completed != _completed.end() && completed->second->_revision == revision && completed->second->Ready())
                return completed->second;
            for (const auto &[id, state] : _assets)
            {
                if (state && state->_guid == guid && state->_revision == revision && state->Ready())
                    return state;
            }
            return nullptr;
        }

        static bool ValidatePreviewPatch(const TerrainPreviewPatch &patch, u32 bytes_per_pixel, Math::Vector2UInt resolution)
        {
            if (patch._rect.Empty() || patch._rect._maximum.x > resolution.x || patch._rect._maximum.y > resolution.y)
                return false;
            const u32 width = patch._rect._maximum.x - patch._rect._minimum.x;
            const u32 height = patch._rect._maximum.y - patch._rect._minimum.y;
            const u64 row_bytes = static_cast<u64>(width) * bytes_per_pixel;
            return patch._row_pitch >= row_bytes && static_cast<u64>(patch._row_pitch) * (height - 1u) + row_bytes <= patch._bytes.size();
        }

        PreviewState MakePreviewState(const TerrainRenderUpdate &update, const Ref<AssetState> &published)
        {
            const auto &data = published->_asset->GetData();
            PreviewState preview;
            preview._asset = MakeRef<AssetState>();
            preview._asset->_asset = published->_asset;
            preview._asset->_guid = published->_guid;
            preview._asset->_revision = published->_revision;
            preview._asset->_content_hash = published->_content_hash;
            preview._asset->_lod = published->_lod;
            preview._asset->_layer_textures = published->_layer_textures;
            preview._owns_height = !update._height_patches.empty();
            preview._owns_weights = !update._weight_patches.empty();
            preview._asset->_height = preview._owns_height ? UploadTexture(data, true) : published->_height;
            preview._asset->_weights = preview._owns_weights ? UploadTexture(data, false) : published->_weights;
            preview._asset->_texture_generations = 1u;
            preview._asset->_is_preview = true;
            preview._asset->_preview_generation = update._session_generation;
            preview._height_data._size = data._size;
            preview._height_data._height_resolution = data._height_resolution;
            preview._height_data._heights = data._heights;
            preview._generation = update._session_generation;
            return preview;
        }

        bool ApplyPreviewUpdate(PreviewState &preview, const TerrainRenderUpdate &update, String &error)
        {
            const auto &source = preview._asset->_asset->GetData();
            if (preview._generation != update._session_generation || preview._sequence != update._from_sequence ||
                update._sequence <= update._from_sequence)
            {
                error = "Terrain preview sequence is discontinuous";
                return false;
            }
            if (!update._height_patches.empty() && !preview._owns_height)
            {
                preview._asset->_height = UploadTexture(source, true);
                preview._owns_height = true;
            }
            if (!update._weight_patches.empty() && !preview._owns_weights)
            {
                preview._asset->_weights = UploadTexture(source, false);
                preview._owns_weights = true;
            }
            for (const auto &patch : update._height_patches)
            {
                if (!ValidatePreviewPatch(patch, sizeof(f32), source._height_resolution))
                {
                    error = "Terrain preview height patch is malformed";
                    return false;
                }
                const u32 width = patch._rect._maximum.x - patch._rect._minimum.x;
                const u32 height = patch._rect._maximum.y - patch._rect._minimum.y;
                const size_t row_bytes = static_cast<size_t>(width) * sizeof(f32);
                for (u32 row = 0u; row < height; ++row)
                {
                    const auto *bytes = patch._bytes.data() + static_cast<size_t>(row) * patch._row_pitch;
                    auto *destination = preview._height_data._heights.data() +
                        static_cast<size_t>(patch._rect._minimum.y + row) * source._height_resolution.x + patch._rect._minimum.x;
                    memcpy(destination, bytes, row_bytes);
                }
            }
            if (!update._height_patches.empty())
            {
                Vector<TerrainEditRect> dirty;
                dirty.reserve(update._height_patches.size());
                for (const auto &patch : update._height_patches)
                    dirty.push_back(patch._rect);
                if (!UpdateTerrainLodHeights(preview._height_data, dirty, preview._asset->_lod, &error))
                    return false;
            }
            try
            {
                for (const auto &patch : update._height_patches)
                {
                    const u32 width = patch._rect._maximum.x - patch._rect._minimum.x;
                    const u32 height = patch._rect._maximum.y - patch._rect._minimum.y;
                    preview._asset->_height->UpdateRegion(0u, static_cast<u16>(patch._rect._minimum.x),
                        static_cast<u16>(patch._rect._minimum.y), static_cast<u16>(width), static_cast<u16>(height),
                        patch._bytes, patch._row_pitch);
                }
                for (const auto &patch : update._weight_patches)
                {
                    if (!ValidatePreviewPatch(patch, 4u, source._weight_resolution))
                    {
                        error = "Terrain preview weight patch is malformed";
                        return false;
                    }
                    const u32 width = patch._rect._maximum.x - patch._rect._minimum.x;
                    const u32 height = patch._rect._maximum.y - patch._rect._minimum.y;
                    preview._asset->_weights->UpdateRegion(0u, static_cast<u16>(patch._rect._minimum.x),
                        static_cast<u16>(patch._rect._minimum.y), static_cast<u16>(width), static_cast<u16>(height),
                        patch._bytes, patch._row_pitch);
                }
            }
            catch (const std::exception &failure)
            {
                error = failure.what();
                return false;
            }
            preview._sequence = update._sequence;
            preview._asset->_preview_sequence = update._sequence;
            preview._asset->_preview_recorded_sequence = update._sequence;
            if (preview._asset->Ready())
                preview._asset->_preview_completed_sequence = update._sequence;
            return true;
        }

        void ConsumePreview(const TerrainRenderInstance &instance, u64 frame)
        {
            const TerrainPreviewKey key{instance._scene_identity, instance._asset_guid};
            auto mailbox_it = _preview_mailboxes.find(key);
            if (mailbox_it == _preview_mailboxes.end())
                return;
            auto &mailbox = mailbox_it->second;
            if (mailbox._generation == 0u || mailbox._generation <= _closed_preview_generations[key])
                return;
            if (mailbox._terminal && mailbox._terminal->_signal == ETerrainPreviewSignal::kCancel)
            {
                _previews.erase(key);
                _closed_preview_generations[key] = mailbox._generation;
                mailbox._updates.clear();
                mailbox._terminal.reset();
                mailbox._last_enqueued_sequence = 0u;
                return;
            }
            auto preview_it = _previews.find(key);
            if (preview_it != _previews.end() && preview_it->second._asset->_revision != instance._asset_revision &&
                (!mailbox._terminal || mailbox._terminal->_signal != ETerrainPreviewSignal::kPromote ||
                 mailbox._terminal->_published_revision != instance._asset_revision))
            {
                _previews.erase(preview_it);
                _closed_preview_generations[key] = mailbox._generation;
                mailbox._updates.clear();
                mailbox._terminal.reset();
                mailbox._last_enqueued_sequence = 0u;
                return;
            }
            if (!mailbox._updates.empty())
            {
                const auto &first = mailbox._updates.front();
                if (first._base_revision != instance._asset_revision && preview_it == _previews.end())
                {
                    if (!mailbox._terminal || mailbox._terminal->_signal != ETerrainPreviewSignal::kPromote ||
                        mailbox._terminal->_published_revision != instance._asset_revision)
                    {
                        _closed_preview_generations[key] = mailbox._generation;
                        mailbox._updates.clear();
                        mailbox._terminal.reset();
                        return;
                    }
                }
                if (preview_it == _previews.end())
                {
                    auto published = FindPublishedState(instance._asset_guid, first._base_revision);
                    if (!published || !published->Ready())
                        return;
                    if (first._from_sequence != 0u)
                    {
                        _closed_preview_generations[key] = mailbox._generation;
                        mailbox._updates.clear();
                        mailbox._terminal.reset();
                        return;
                    }
                    preview_it = _previews.emplace(key, MakePreviewState(first, published)).first;
                }
                auto &preview = preview_it->second;
                if (!preview._asset->Ready())
                    return;
                if (preview._asset->_revision != first._base_revision || preview._generation != mailbox._generation ||
                    preview._sequence != first._from_sequence)
                {
                    _previews.erase(preview_it);
                    _closed_preview_generations[key] = mailbox._generation;
                    mailbox._updates.clear();
                    mailbox._terminal.reset();
                    return;
                }
                if (preview._sequence != 0u &&
                    (preview._asset->_last_used_frame == frame || !PreviousTerrainFramesAreSealed()))
                    return;
                String error;
                for (const auto &update : mailbox._updates)
                {
                    if (!ApplyPreviewUpdate(preview, update, error))
                        break;
                }
                if (!error.empty())
                {
                    _previews.erase(key);
                    _closed_preview_generations[key] = mailbox._generation;
                    mailbox._updates.clear();
                    mailbox._terminal.reset();
                    UpdateStatus(instance, frame, ETerrainDerivedState::kFailed, "Terrain preview rejected: " + error);
                    return;
                }
                mailbox._updates.clear();
                preview._asset->_last_used_frame = frame;
            }
            if (!mailbox._terminal)
            {
                const auto active = _previews.find(key);
                if (active != _previews.end())
                {
                    std::lock_guard lock(_status_mutex);
                    auto &status = _statuses[{instance._scene_identity, instance._entity_identity}];
                    status._preview_active = true;
                    status._preview_generation = active->second._generation;
                    status._preview_sequence = active->second._sequence;
                    status._preview_consumed_sequence = active->second._sequence;
                    status._preview_recorded_sequence = active->second._asset->_preview_recorded_sequence;
                    if (active->second._asset->Ready())
                        active->second._asset->_preview_completed_sequence = active->second._sequence;
                    status._preview_completed_sequence = active->second._asset->_preview_completed_sequence;
                }
                return;
            }
            const auto terminal = *mailbox._terminal;
            if (terminal._signal == ETerrainPreviewSignal::kCancel)
            {
                _previews.erase(key);
            }
            else if (terminal._signal == ETerrainPreviewSignal::kPromote)
            {
                const auto active = _previews.find(key);
                const auto change_set = instance._asset->GetPublishedChangeSet();
                const bool valid = active != _previews.end() && active->second._generation == terminal._session_generation &&
                    active->second._sequence == terminal._sequence && active->second._asset->_revision == terminal._base_revision &&
                    terminal._published_revision == instance._asset_revision && change_set &&
                    change_set->_from_snapshot_revision == terminal._base_revision &&
                    change_set->_to_snapshot_revision == terminal._published_revision &&
                    change_set->_target_content_hash == terminal._target_content_hash;
                if (valid)
                {
                    auto promoted = active->second._asset;
                    promoted->_asset = instance._asset;
                    promoted->_revision = instance._asset_revision;
                    promoted->_content_hash = terminal._target_content_hash;
                    promoted->_cpu_hash = 0u;
                    promoted->_is_preview = false;
                    promoted->_preview_generation = promoted->_preview_sequence = 0u;
                    ++promoted->_preview_promotions;
                    promoted->_last_used_frame = frame;
                    _assets[instance._asset->ID()] = promoted;
                    _completed[instance._asset_guid] = promoted;
                    _previews.erase(active);
                }
                else
                    _previews.erase(key);
            }
            _closed_preview_generations[key] = terminal._session_generation;
            mailbox._updates.clear();
            mailbox._terminal.reset();
            mailbox._last_enqueued_sequence = 0u;
        }

        void Prepare(const TerrainRenderInstance &instance, u64 frame)
        {
            UpdateStatus(instance, frame, instance._state, instance._error);
            if (!instance._asset || instance._state == ETerrainDerivedState::kFailed || instance._state == ETerrainDerivedState::kNotRequired)
                return;
            const TerrainPreviewKey preview_key{instance._scene_identity, instance._asset_guid};
            const auto pending_preview = _preview_mailboxes.find(preview_key);
            if (pending_preview != _preview_mailboxes.end() && pending_preview->second._terminal &&
                pending_preview->second._terminal->_signal == ETerrainPreviewSignal::kPromote &&
                pending_preview->second._terminal->_published_revision == instance._asset_revision)
                ConsumePreview(instance, frame);
            if (!_shader.IsAssigned())
            {
                _shader = AssetSystem::Get().Load<Shader>(kTerrainShaderUri);
                if (!_shader.IsAssigned())
                {
                    UpdateStatus(instance, frame, ETerrainDerivedState::kFailed, "Terrain native Shader could not be loaded");
                    return;
                }
            }
            const ObjectId asset_id = instance._asset->ID();
            const auto cached_entry = _assets.find(asset_id);
            if (cached_entry != _assets.end() && cached_entry->second && cached_entry->second->_revision != instance._asset_revision)
            {
                _assets.erase(cached_entry);
            }
            auto &entry = _assets[asset_id];
            if (!entry)
            {
                const auto change_set = instance._asset->GetPublishedChangeSet();
                auto previous = _completed.find(instance._asset_guid);
                const auto previous_state = previous != _completed.end() ? previous->second : Ref<AssetState>{};
                bool incremental = change_set && previous_state && previous_state->_last_used_frame != frame &&
                    previous_state->Ready() && PreviousTerrainFramesAreSealed() &&
                    change_set->_from_snapshot_revision == previous_state->_revision &&
                    change_set->_to_snapshot_revision == instance._asset_revision &&
                    change_set->_to_snapshot_revision == change_set->_from_snapshot_revision + 1u &&
                    change_set->_source_content_hash == previous_state->_content_hash &&
                    change_set->_target_content_hash != 0u && !change_set->_layout_changed &&
                    !change_set->_terrain_metadata_changed &&
                    SameTerrainLayoutAndLayers(previous_state->_asset->GetData(), instance._asset->GetData());
                if (incremental)
                {
                    try
                    {
                        TerrainLodData updated_lod = previous_state->_lod;
                        String lod_error;
                        if (!change_set->_dirty_height_blocks.empty() &&
                            !UpdateTerrainLodHeights(instance._asset->GetData(), change_set->_dirty_height_blocks, updated_lod, &lod_error))
                            throw std::runtime_error(lod_error.empty() ? "Terrain incremental LOD update failed" : lod_error);
                        previous_state->_height_region_uploads += UpdateTextureRegions(previous_state->_height, instance._asset->GetData(),
                            true, change_set->_dirty_height_blocks);
                        previous_state->_weight_region_uploads += UpdateTextureRegions(previous_state->_weights, instance._asset->GetData(),
                            false, change_set->_dirty_weight_blocks);
                        ++previous_state->_incremental_updates;
                        previous_state->_asset = instance._asset;
                        previous_state->_revision = instance._asset_revision;
                        previous_state->_content_hash = change_set->_target_content_hash;
                        previous_state->_cpu_hash = 0u; // Payload hash is diagnostics-only; do not serialize the full asset on edits.
                        previous_state->_lod = std::move(updated_lod);
                        previous_state->_last_used_frame = frame;
                        for (auto cached = _assets.begin(); cached != _assets.end();)
                        {
                            if (cached->first != asset_id && cached->second == previous_state)
                                cached = _assets.erase(cached);
                            else
                                ++cached;
                        }
                        entry = previous_state;
                    }
                    catch (const std::exception &error)
                    {
                        previous_state->_error = error.what();
                        incremental = false;
                    }
                }
                if (!incremental)
                {
                    entry = MakeRef<AssetState>();
                    entry->_asset = instance._asset;
                    entry->_guid = instance._asset_guid;
                    entry->_revision = instance._asset_revision;
                try
                {
                    u64 resident_bytes = 0u;
                    for (const auto &[id, cached] : _assets)
                        resident_bytes += cached->_asset->GetData()._heights.size() * sizeof(f32) + cached->_asset->GetData()._weights.size();
                    if (resident_bytes > 512ull * 1024ull * 1024ull)
                        throw std::runtime_error("Terrain renderer exceeds explicit 512 MiB authoritative upload budget");
                    if (!BuildTerrainLod(entry->_asset->GetData(), entry->_lod, &entry->_error))
                        throw std::runtime_error(entry->_error);
                    Vector<u8> encoded;
                    if (!SerializeTerrainPayload(entry->_asset->GetData(), encoded, &entry->_error))
                        throw std::runtime_error(entry->_error);
                    entry->_cpu_hash = TerrainPayloadHash(encoded);
                    entry->_content_hash = TerrainContentHash(entry->_asset->GetData());
                    entry->_height = UploadTexture(entry->_asset->GetData(), true);
                    entry->_weights = UploadTexture(entry->_asset->GetData(), false);
                    entry->_texture_generations = 1u;
                    const auto &layers = entry->_asset->GetData()._layers;
                    for (size_t index = 0u; index < layers.size(); ++index)
                    {
                        const auto &layer = layers[index];
                        const std::array<Guid, 3> identities{layer._albedo, layer._normal, layer._mask};
                        for (size_t channel = 0u; channel < identities.size(); ++channel)
                        {
                            if (!identities[channel].IsEmpty())
                            {
                                entry->_layer_textures[index * 3u + channel] = AssetSystem::Get().Load<Texture2D>(identities[channel]);
                                if (!entry->_layer_textures[index * 3u + channel].IsAssigned())
                                    throw std::runtime_error("Terrain layer Texture2D could not be loaded");
                                const auto texture = entry->_layer_textures[index * 3u + channel].Resolve();
                                if (texture && channel != 0u && texture->sRGB())
                                    throw std::runtime_error("Terrain normal and mask textures must use linear data sampling");
                            }
                        }
                    }
                }
                catch (const std::exception &error)
                {
                    entry->_error = error.what();
                }
                }
            }
            entry->_last_used_frame = frame;
            if (entry->Ready() && (!_completed.contains(entry->_guid) || _completed[entry->_guid]->_revision <= entry->_revision))
                _completed[entry->_guid] = entry;
            {
                std::lock_guard lock(_status_mutex);
                auto &status = _statuses[{instance._scene_identity, instance._entity_identity}];
                status._cpu_hash = entry->_cpu_hash;
                status._incremental_updates = entry->_incremental_updates;
                status._height_region_uploads = entry->_height_region_uploads;
                status._weight_region_uploads = entry->_weight_region_uploads;
                status._texture_generations = entry->_texture_generations;
                status._preview_promotions = entry->_preview_promotions;
                status._uploaded_revision = entry->_height && entry->_height->UploadRevision() ? entry->_revision : 0u;
                status._ready_revision = entry->Ready() ? entry->_revision : 0u;
                if (entry->Ready())
                    status._state = ETerrainDerivedState::kReady;
                if (!entry->_error.empty())
                {
                    status._state = ETerrainDerivedState::kFailed;
                    status._error = entry->_error;
                }
            }
            ConsumePreview(instance, frame);
        }

        Ref<AssetState> ReadyAsset(const TerrainRenderInstance &instance)
        {
            const auto preview = _previews.find({instance._scene_identity, instance._asset_guid});
            if (preview != _previews.end() && preview->second._asset->_revision == instance._asset_revision && preview->second._asset->Ready())
                return preview->second._asset;
            const auto found = instance._asset ? _assets.find(instance._asset->ID()) : _assets.end();
            if (found == _assets.end())
                return nullptr;
            if (found->second->_revision == instance._asset_revision && found->second->Ready())
            {
                const auto latest = _completed.find(instance._asset_guid);
                if (latest == _completed.end() || latest->second->_revision <= found->second->_revision)
                    _completed[instance._asset_guid] = found->second;
                return found->second;
            }
            const auto previous = _completed.find(instance._asset_guid);
            return previous != _completed.end() && previous->second->_revision < instance._asset_revision && previous->second->Ready()
                ? previous->second : nullptr;
        }

        bool BuildBatch(const TerrainRenderInstance &instance, const Camera &camera, u64 view_id, u32 sub_view_index, u32 height,
                        const Matrix4x4f &matrix, bool point_shadow, DrawBatch &out, String &error, bool directional_shadow = false) try
        {
            if (instance._state == ETerrainDerivedState::kFailed || instance._state == ETerrainDerivedState::kNotRequired || !instance._asset)
                return true;
            if ((instance._layer_mask & camera._layer_mask) == 0u)
                return true;
            auto asset = ReadyAsset(instance);
            if (!asset)
                return true;
            asset->_last_used_frame = _current_frame;
            const auto shader = _shader.ResolveMutableSnapshot();
            if (!shader)
            {
                error = "Terrain native Shader is unavailable";
                return false;
            }
            TerrainPatchSelection selection;
            auto view = LodView(camera, instance, height);
            if (directional_shadow)
            {
                // Camera stores near/far at 0/1. Directional VS pancaking retains casters before near, so CPU selection must do the same.
                // Duplicate the valid far plane rather than inserting a degenerate plane: XY and far clipping remain unchanged.
                view._frustum._planes[0] = view._frustum._planes[1];
            }
            view._fixed_lod = _fixed_lod;
            if (!SelectTerrainPatches(asset->_lod, view, selection, &error))
                return false;
            if (selection._patches.empty())
                return true;
            Vector<TerrainGpuPatch> patches;
            patches.reserve(selection._patches.size());
            u64 signature = 14695981039346656037ull;
            for (const auto &patch : selection._patches)
            {
                patches.push_back({patch._cell_origin.x, patch._cell_origin.y, patch._lod, patch._edge_mask});
                for (const u32 value : {patch._cell_origin.x, patch._cell_origin.y, patch._lod, patch._edge_mask})
                    signature = (signature ^ value) * 1099511628211ull;
            }
            signature = (signature ^ asset->_revision) * 1099511628211ull;
            signature = (signature ^ asset->_asset->ID()) * 1099511628211ull;
            if (asset->_is_preview)
            {
                signature = (signature ^ asset->_preview_generation) * 1099511628211ull;
                signature = (signature ^ asset->_preview_sequence) * 1099511628211ull;
            }
            out._signature = signature;
            out._asset = asset;
            out._instance = instance;
            out._patch_count = static_cast<u32>(patches.size());

            auto *frame_resource = FrameResource::Active();
            BatchCacheEntry *cached_entry = nullptr;
            if (frame_resource != nullptr)
            {
                auto &entry = _batch_caches[{frame_resource, view_id, sub_view_index, instance._entity_identity}];
                if (entry._last_used_frame != _current_frame)
                {
                    entry._last_used_frame = _current_frame;
                    cached_entry = &entry;
                }
            }
            if (cached_entry != nullptr)
            {
                if (!cached_entry->_patches || cached_entry->_capacity < out._patch_count)
                {
                    const u32 capacity = std::min(std::max(out._patch_count, cached_entry->_capacity ? cached_entry->_capacity * 2u : 64u),
                        kMaxViewPatches);
                    BufferDesc desc;
                    desc._target = EGPUBufferTarget::kStructured;
                    desc._element_size = sizeof(TerrainGpuPatch);
                    desc._element_num = capacity;
                    desc._size = static_cast<u64>(desc._element_size) * desc._element_num;
                    desc._is_random_write = false;
                    desc._is_create_uav = false;
                    desc._is_create_srv = true;
                    cached_entry->_patches = GPUBuffer::CreateSync(desc, "Terrain/PerViewPatchList");
                    cached_entry->_capacity = capacity;
                }
                if (!cached_entry->_material || cached_entry->_material->GetShader() != shader.get())
                    cached_entry->_material = MakeRef<Material>(shader.get(), "Terrain/PerViewInstance");
                out._patches = cached_entry->_patches;
                out._material = cached_entry->_material;
            }
            else
            {
                BufferDesc desc;
                desc._target = EGPUBufferTarget::kStructured;
                desc._element_size = sizeof(TerrainGpuPatch);
                desc._element_num = out._patch_count;
                desc._size = static_cast<u64>(desc._element_size) * desc._element_num;
                desc._is_random_write = false;
                desc._is_create_uav = false;
                desc._is_create_srv = true;
                out._patches = GPUBuffer::CreateSync(desc, "Terrain/PerViewPatchList");
                out._material = MakeRef<Material>(shader.get(), "Terrain/PerViewInstance");
            }
            out._patches->SetData(patches);
            if (frame_resource != nullptr)
            {
                frame_resource->RetainAssetSnapshot(out._material);
                frame_resource->RetainAssetSnapshot(out._patches);
                frame_resource->RetainAssetSnapshot(asset->_height);
                frame_resource->RetainAssetSnapshot(asset->_weights);
            }
            static const std::array<String, 4> kLayerNames{"_TerrainLayer0", "_TerrainLayer1", "_TerrainLayer2", "_TerrainLayer3"};
            static const std::array<std::array<String, 3>, 4> kChannelNames{{
                {"_TerrainAlbedo0", "_TerrainNormal0", "_TerrainMask0"},
                {"_TerrainAlbedo1", "_TerrainNormal1", "_TerrainMask1"},
                {"_TerrainAlbedo2", "_TerrainNormal2", "_TerrainMask2"},
                {"_TerrainAlbedo3", "_TerrainNormal3", "_TerrainMask3"},
            }};
            static const std::array<std::array<String, 3>, 4> kFlagNames{{
                {"_TerrainHasAlbedo0", "_TerrainHasNormal0", "_TerrainHasMask0"},
                {"_TerrainHasAlbedo1", "_TerrainHasNormal1", "_TerrainHasMask1"},
                {"_TerrainHasAlbedo2", "_TerrainHasNormal2", "_TerrainHasMask2"},
                {"_TerrainHasAlbedo3", "_TerrainHasNormal3", "_TerrainHasMask3"},
            }};
            auto &material = *out._material;
            const auto &data = asset->_asset->GetData();
            material.SetBuffer("_TerrainPatches", out._patches.get());
            material.SetTexture("_TerrainHeight", asset->_height.get());
            material.SetTexture("_TerrainWeights", asset->_weights.get());
            material.SetVector("_TerrainTranslation", Vector4f(instance._translation, 0.0f));
            material.SetVector("_TerrainPreviousTranslation", Vector4f(instance._previous_translation, 0.0f));
            material.SetVector("_TerrainSize", Vector4f(data._size.x, data._size.y,
                data._size.x / (data._height_resolution.x - 1u), data._size.y / (data._height_resolution.y - 1u)));
            material.SetVector("_TerrainResolution", Vector4f(static_cast<f32>(data._height_resolution.x), static_cast<f32>(data._height_resolution.y), 0, 0));
            material.SetInt("_TerrainEntity", static_cast<i32>(instance._entity_identity & 0xffffffu));
            material.SetInt("_TerrainLayerCount", static_cast<i32>(data._layers.size()));
            material.SetInt("_TerrainPointShadow", point_shadow ? 1 : 0);
            material.SetInt("_TerrainShadowPancake", directional_shadow ? 1 : 0);
            material.SetMatrix("_TerrainViewProjection", matrix);
            material.SetMatrix("_TerrainNoJitterVP", camera.GetViewProjNoJitter());
            material.SetMatrix("_TerrainPreviousVP", camera.GetPrevViewProj());
            material.SetVector("_TerrainShadowCamera", Vector4f(camera.Position(), camera.Far()));
            material.SetFloat("_TerrainShadowNear", camera.Near());
            for (u32 index = 0u; index < 4u; ++index)
            {
                Vector4f parameters(4.0f, 0.8f, 1.0f, 0.0f);
                if (index < data._layers.size())
                {
                    const auto &layer = data._layers[index];
                    parameters = Vector4f(layer._tile_size, layer._roughness, layer._normal_strength, 0.0f);
                }
                material.SetVector(kLayerNames[index], parameters);
                for (u32 channel = 0u; channel < 3u; ++channel)
                {
                    auto texture = asset->_layer_textures[index * 3u + channel].ResolveMutableSnapshot();
                    const bool active = texture && TextureReady(texture.get());
                    if (texture && channel != 0u && texture->sRGB())
                    {
                        error = "Terrain normal and mask textures must use linear data sampling";
                        return false;
                    }
                    Texture *bound = active ? texture.get() : Texture::s_p_default_white;
                    material.SetTexture(kChannelNames[index][channel], bound);
                    material.SetInt(kFlagNames[index][channel], active ? 1 : 0);
                }
            }
            return true;
        }
        catch (const std::exception &failure)
        {
            error = failure.what();
            out = {};
            return false;
        }

        static void ReadBatch(RDG::RenderGraphBuilder &builder, const DrawBatch &batch, bool material_inputs)
        {
            builder.Read(builder.Import(batch._asset->_height.get()));
            builder.Read(builder.Import(batch._patches.get()));
            if (material_inputs)
            {
                builder.Read(builder.Import(batch._asset->_weights.get()));
                for (const auto &[id, texture] : batch._material->BoundTextures())
                {
                    if (texture)
                        builder.Read(builder.Import(texture.get()));
                }
            }
        }

        static void Draw(CommandBuffer *cmd, const Vector<DrawBatch> &batches, u16 pass)
        {
            for (const auto &batch : batches)
                cmd->DrawProcedural(batch._material.get(), pass, kPatchVertexCount, batch._patch_count);
        }
    };

    TerrainRenderer::TerrainRenderer() : RenderFeature("Terrain"), _impl(MakeScope<Impl>())
    {
        _impl->_passes[kGeometryStage] = MakeScope<TerrainStagePass>(*this, kGeometryStage, "TerrainGeometry", 180u);
        _impl->_passes[kShadowStage] = MakeScope<TerrainStagePass>(*this, kShadowStage, "TerrainShadows", 80u);
        _impl->_passes[kMotionStage] = MakeScope<TerrainStagePass>(*this, kMotionStage, "TerrainMotion", 451u);
        _impl->_passes[kWireframeStage] = MakeScope<TerrainStagePass>(*this, kWireframeStage, "TerrainWireframe", 601u);
    }

    TerrainRenderer::~TerrainRenderer() = default;

    bool TerrainRenderer::QueuePreviewUpdate(TerrainRenderUpdate update)
    {
        return _impl->QueuePreview(std::move(update));
    }

    bool TerrainRenderer::TerminatePreview(TerrainRenderUpdate terminal)
    {
        return _impl->QueuePreviewTerminal(std::move(terminal));
    }

    bool TerrainRenderer::SupportsView(const ResolvedRenderViewConfig &config) const
    {
        return config._path == ERenderPath::kDeferred && config._is_lit && !config._is_debug_voxel;
    }

    void TerrainRenderer::PrepareResources(const SceneRenderData &scene, u64 frame)
    {
        _impl->_current_frame = frame;
        if (scene._terrains)
        {
            for (const auto &instance : *scene._terrains)
                _impl->Prepare(instance, frame);
        }
        for (auto it = _impl->_assets.begin(); it != _impl->_assets.end();)
        {
            if (frame > it->second->_last_used_frame + 3u)
                it = _impl->_assets.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_completed.begin(); it != _impl->_completed.end();)
        {
            if (frame > it->second->_last_used_frame + 3u)
                it = _impl->_completed.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_views.begin(); it != _impl->_views.end();)
        {
            if (frame > it->second->_frame + 3u)
            {
                const auto view_id = it->first;
                for (auto history = _impl->_history.begin(); history != _impl->_history.end();)
                {
                    if (history->first.first == view_id)
                        history = _impl->_history.erase(history);
                    else
                        ++history;
                }
                it = _impl->_views.erase(it);
            }
            else
                ++it;
        }
        for (auto it = _impl->_batch_caches.begin(); it != _impl->_batch_caches.end();)
        {
            if (frame > it->second._last_used_frame + 120u)
                it = _impl->_batch_caches.erase(it);
            else
                ++it;
        }
        std::lock_guard lock(_impl->_status_mutex);
        for (auto it = _impl->_statuses.begin(); it != _impl->_statuses.end();)
        {
            if (frame > it->second._frame_index + 3u)
                it = _impl->_statuses.erase(it);
            else
                ++it;
        }
    }

    void TerrainRenderer::PrepareView(RenderPassContext &data)
    {
        data._view._terrain_renderer = this;
        auto packet = MakeRef<Impl::ViewPacket>();
        packet->_frame = data._frame._frame_index;
        packet->_scene = data._view._scene_identity;
        _impl->_views[data._view._view_id] = packet;
        if (!data._scene_data._terrains || !data._view._camera)
            return;
        const bool enabled = IsActive();
        const bool supported = enabled && SupportsView(data._view._config);
        u32 total = 0u;
        for (const auto &instance : *data._scene_data._terrains)
        {
            if (instance._state == ETerrainDerivedState::kNotRequired || instance._state == ETerrainDerivedState::kFailed)
                continue;
            if (!supported)
            {
                _impl->UpdateStatus(instance, packet->_frame, enabled ? ETerrainDerivedState::kUnsupported : ETerrainDerivedState::kNotRequired,
                    enabled ? "Terrain supports deferred raster camera/probe views; path tracing, voxel debug and pure wireframe are unsupported" :
                    "Terrain rendering is disabled");
                continue;
            }
            Impl::DrawBatch batch;
            String error;
            if (!_impl->BuildBatch(instance, *data._view._camera, data._view._view_id, 0u, data._view._height,
                    data._view._camera->GetViewProjJittered(), false, batch, error))
            {
                _impl->UpdateStatus(instance, packet->_frame, ETerrainDerivedState::kFailed, error);
                continue;
            }
            if (!batch._patch_count)
                continue;
            total += batch._patch_count;
            if (total > kMaxViewPatches)
            {
                packet->_batches.clear();
                for (const auto &affected : *data._scene_data._terrains)
                {
                    if (affected._state != ETerrainDerivedState::kNotRequired && affected._state != ETerrainDerivedState::kFailed)
                        _impl->UpdateStatus(affected, packet->_frame, ETerrainDerivedState::kFailed, "Terrain view exceeds explicit total patch budget");
                }
                break;
            }
            const auto key = std::pair{data._view._view_id, InstanceKey{instance._scene_identity, instance._entity_identity}};
            const auto previous = _impl->_history.find(key);
            const bool history_valid = previous != _impl->_history.end() && previous->second._signature == batch._signature &&
                                       previous->second._frame + 1u == packet->_frame;
            // A preview sequence change invalidates this Terrain's motion output; don't reset unrelated scene TAA history per dab.
            if (!history_valid && data._view._request._purpose == ERenderPurpose::kCamera && !batch._asset->_is_preview)
                const_cast<Camera *>(data._view._camera)->MarkTemporalHistoryReset();
            _impl->_history[key] = {batch._signature, packet->_frame};
            batch._material->SetInt("_TerrainMotionValid", history_valid ? 1 : 0);
            {
                std::lock_guard lock(_impl->_status_mutex);
                auto &status = _impl->_statuses[{instance._scene_identity, instance._entity_identity}];
                status._state = batch._asset->_revision == instance._asset_revision ? ETerrainDerivedState::kReady : ETerrainDerivedState::kStale;
                status._ready_revision = batch._asset->_revision;
                status._preview_active = batch._asset->_is_preview;
                status._preview_generation = batch._asset->_preview_generation;
                status._preview_sequence = batch._asset->_preview_sequence;
            status._preview_consumed_sequence = batch._asset->_preview_sequence;
            status._preview_recorded_sequence = batch._asset->_preview_recorded_sequence;
            status._preview_completed_sequence = batch._asset->_preview_completed_sequence;
                status._visible_patches = batch._patch_count;
                status._triangles = batch._patch_count * kTerrainPatchCells * kTerrainPatchCells * 2u;
                if (status._state == ETerrainDerivedState::kStale)
                {
                    const auto requested = _impl->_assets.find(instance._asset->ID());
                    const auto failure = requested != _impl->_assets.end() ? requested->second->_error : String{};
                    status._error = failure.empty() ? "Using the previous complete revision while upload is pending" :
                        "New render data failed; retaining the previous complete revision: " + failure;
                }
                else
                    status._error.clear();
            }
            packet->_batches.push_back(std::move(batch));
        }
        if (!supported || !data._view._render_shadow_maps || !data._view._shadow_set)
            return;
        u32 shadow_sub_view_index = 1u;
        for (const auto &view : data._view._shadow_set->_views)
        {
            const u32 sub_view_index = shadow_sub_view_index++;
            Impl::ShadowPacket shadow{view._type, view._target_slice, view._shadow_map_index, {}};
            u32 shadow_total = 0u;
            for (const auto &instance : *data._scene_data._terrains)
            {
                if (!instance._cast_shadow)
                    continue;
                Impl::DrawBatch batch;
                String error;
                const u32 resolution = view._type == EShadowViewType::kDirectional
                    ? (data._view._shadow_set->_directional._mode == EDirectionalShadowMode::kSingleOrthographic
                        ? QuailtySetting::s_probe_directional_shadow_map_resolution : QuailtySetting::s_cascade_shaodw_map_resolution)
                    : QuailtySetting::s_cascade_shaodw_map_resolution / 2u;
                if (!_impl->BuildBatch(instance, view._camera, data._view._view_id, sub_view_index, resolution, view._shadow_matrix,
                        view._type == EShadowViewType::kPoint, batch, error, view._type == EShadowViewType::kDirectional))
                {
                    _impl->UpdateStatus(instance, packet->_frame, ETerrainDerivedState::kFailed, "Terrain shadow selection failed: " + error);
                    continue;
                }
                if (!batch._patch_count)
                    continue;
                shadow_total += batch._patch_count;
                if (shadow_total > kMaxViewPatches)
                {
                    shadow._batches.clear();
                    for (const auto &affected : *data._scene_data._terrains)
                    {
                        if (affected._cast_shadow && affected._state != ETerrainDerivedState::kNotRequired)
                            _impl->UpdateStatus(affected, packet->_frame, ETerrainDerivedState::kFailed,
                                "Terrain shadow view exceeds explicit total patch budget");
                    }
                    break;
                }
                batch._material->SetVector("_TerrainShadowCamera", Vector4f(view._light_world_position, view._camera_far));
                batch._material->SetFloat("_TerrainShadowNear", view._camera_near);
                batch._material->SetInt("_TerrainShadowPancake", view._type == EShadowViewType::kDirectional ? 1 : 0);
                {
                    std::lock_guard lock(_impl->_status_mutex);
                    _impl->_statuses[{instance._scene_identity, instance._entity_identity}]._shadow_patches += batch._patch_count;
                }
                shadow._batches.push_back(std::move(batch));
            }
            packet->_shadows.push_back(std::move(shadow));
        }
    }

    void TerrainRenderer::AddRenderPasses(Renderer &renderer, const RenderPassContext &, const ResolvedRenderViewConfig &config)
    {
        renderer.EnqueuePass(_impl->_passes[kShadowStage].get());
        renderer.EnqueuePass(_impl->_passes[kGeometryStage].get());
        if (config._purpose == ERenderPurpose::kCamera)
            renderer.EnqueuePass(_impl->_passes[kMotionStage].get());
        if (config._is_wireframe)
            renderer.EnqueuePass(_impl->_passes[kWireframeStage].get());
    }

    void TerrainRenderer::SetFixedLodDebug(i32 lod)
    {
        _impl->_fixed_lod = std::max(lod, -1);
    }

    Vector<TerrainRenderStatus> TerrainRenderer::Statuses() const
    {
        std::lock_guard lock(_impl->_status_mutex);
        Vector<TerrainRenderStatus> result;
        for (const auto &[key, status] : _impl->_statuses)
            result.push_back(status);
        return result;
    }

    void TerrainRenderer::RecordStage(u32 stage, RDG::RenderGraph &graph, RenderPassContext &data)
    {
        const auto found = _impl->_views.find(data._view._view_id);
        if (found == _impl->_views.end())
            return;
        const auto packet = found->second;
        if (stage == kShadowStage)
        {
            for (const auto &shadow : packet->_shadows)
            {
                if (shadow._batches.empty())
                    continue;
                const auto original = shadow._type == EShadowViewType::kDirectional ? data._rg_handles._main_light_shadow_map :
                    shadow._type == EShadowViewType::kPoint ? data._rg_handles._point_light_shadow_maps : data._rg_handles._addi_shadow_maps;
                auto target = std::make_shared<RDG::RGHandle>(original);
                graph.AddPass("TerrainShadow", {}, [shadow, target](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(*target, EResourceUsage::kDSV);
                    *target = builder.Write(*target, EResourceUsage::kDSV);
                    for (const auto &batch : shadow._batches)
                        Impl::ReadBatch(builder, batch, false);
                }, [shadow, target](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
                {
                    auto *texture = graph.Resolve<RenderTexture>(*target);
                    const u16 slice = shadow._type == EShadowViewType::kPoint
                        ? texture->CalculateViewIndex(Texture::ETextureViewType::kDSV, static_cast<ECubemapFace>(shadow._target_slice + 1u),
                            0u, shadow._shadow_map_index)
                        : texture->CalculateViewIndex(Texture::ETextureViewType::kDSV, 0u, shadow._target_slice);
                    cmd->SetRenderTargetLoadAction(texture, ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(nullptr, texture, 0u, slice);
                    Impl::Draw(cmd, shadow._batches, 1u);
                });
                if (shadow._type == EShadowViewType::kDirectional)
                    data._rg_handles._main_light_shadow_map = *target;
                else if (shadow._type == EShadowViewType::kPoint)
                    data._rg_handles._point_light_shadow_maps = *target;
                else
                    data._rg_handles._addi_shadow_maps = *target;
            }
            return;
        }
        if (packet->_batches.empty())
            return;
        if (stage == kGeometryStage)
        {
            graph.AddPass("TerrainGBuffer", {}, [&](RDG::RenderGraphBuilder &builder)
            {
                for (auto &target : data._rg_handles._gbuffers)
                {
                    builder.Read(target, EResourceUsage::kWriteRTV);
                    target = builder.Write(target);
                }
                builder.Read(data._rg_handles._surface_primitive, EResourceUsage::kWriteRTV);
                data._rg_handles._surface_primitive = builder.Write(data._rg_handles._surface_primitive);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kDSV);
                data._rg_handles._depth_target = builder.Write(data._rg_handles._depth_target, EResourceUsage::kDSV);
                builder.Read(data._rg_handles._environment_sh);
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatch(builder, batch, true);
            }, [this, packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &data)
            {
                auto targets = data._rg_handles._gbuffers;
                targets.push_back(data._rg_handles._surface_primitive);
                for (const auto target : targets)
                    cmd->SetRenderTargetLoadAction(target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargets(targets, data._rg_handles._depth_target);
                Impl::Draw(cmd, packet->_batches, 0u);
                std::lock_guard lock(_impl->_status_mutex);
                for (const auto &batch : packet->_batches)
                {
                    auto &status = _impl->_statuses[{batch._instance._scene_identity, batch._instance._entity_identity}];
                    status._recorded_revision = batch._asset->_revision;
                    status._recorded_view_id = data._view._view_id;
                }
            });
        }
        else if (stage == kMotionStage)
        {
            graph.AddPass("TerrainMotion", {}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data._rg_handles._motion_vector_tex, EResourceUsage::kWriteRTV);
                data._rg_handles._motion_vector_tex = builder.Write(data._rg_handles._motion_vector_tex);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kDSV);
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatch(builder, batch, false);
            }, [packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &data)
            {
                cmd->SetRenderTargetLoadAction(data._rg_handles._motion_vector_tex, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(data._rg_handles._motion_vector_tex, data._rg_handles._depth_target);
                Impl::Draw(cmd, packet->_batches, 2u);
            });
        }
        else if (stage == kWireframeStage)
        {
            graph.AddPass("TerrainWireframe", {}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                data.FinalColorHandle() = builder.Write(data.FinalColorHandle());
                builder.Read(data.FinalDepthHandle(), EResourceUsage::kDSV);
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatch(builder, batch, false);
            }, [packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &data)
            {
                cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(data.FinalColorHandle(), data.FinalDepthHandle());
                Impl::Draw(cmd, packet->_batches, 6u);
            });
        }
    }

    void TerrainRenderer::RecordPicking(RDG::RenderGraph &graph, RenderPassContext &data, RenderTexture *color, RenderTexture *depth)
    {
        const auto found = _impl->_views.find(data._view._view_id);
        if (found == _impl->_views.end() || found->second->_batches.empty() || !color || !depth)
            return;
        const auto packet = found->second;
        auto color_handle = std::make_shared<RDG::RGHandle>(graph.Import(color));
        auto depth_handle = std::make_shared<RDG::RGHandle>(graph.Import(depth));
        graph.AddPass("TerrainPickBuffer", {}, [packet, color_handle, depth_handle](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(*color_handle, EResourceUsage::kWriteRTV);
            builder.Read(*depth_handle, EResourceUsage::kDSV);
            *color_handle = builder.Write(*color_handle);
            *depth_handle = builder.Write(*depth_handle, EResourceUsage::kDSV);
            for (const auto &batch : packet->_batches)
                Impl::ReadBatch(builder, batch, false);
        }, [packet, color_handle, depth_handle](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->SetRenderTargetLoadAction(*color_handle, ELoadStoreAction::kLoad);
            cmd->SetRenderTargetLoadAction(*depth_handle, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(*color_handle, *depth_handle);
            Impl::Draw(cmd, packet->_batches, 3u);
        });
    }

    void TerrainRenderer::RecordSelection(RDG::RenderGraph &graph, RenderPassContext &data, RDG::RGHandle &color, RDG::RGHandle depth,
                                          std::span<const u64> selected_entities)
    {
        const auto found = _impl->_views.find(data._view._view_id);
        if (found == _impl->_views.end() || !color.IsValid() || !depth.IsValid())
            return;
        Vector<Impl::DrawBatch> selected;
        for (const auto &batch : found->second->_batches)
        {
            if (std::find(selected_entities.begin(), selected_entities.end(), batch._instance._entity_identity) != selected_entities.end())
                selected.push_back(batch);
        }
        if (selected.empty())
            return;
        auto output = std::make_shared<RDG::RGHandle>(color);
        graph.AddPass("TerrainSelectBuffer", {}, [selected, output, depth](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(*output, EResourceUsage::kWriteRTV);
            *output = builder.Write(*output);
            builder.Read(depth, EResourceUsage::kDSV);
            for (const auto &batch : selected)
                Impl::ReadBatch(builder, batch, false);
        }, [selected, output, depth](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->SetRenderTargetLoadAction(*output, ELoadStoreAction::kLoad);
            cmd->SetRenderTargetLoadAction(depth, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(*output, depth);
            Impl::Draw(cmd, selected, 4u);
            Impl::Draw(cmd, selected, 5u);
        });
        color = *output;
    }
}
