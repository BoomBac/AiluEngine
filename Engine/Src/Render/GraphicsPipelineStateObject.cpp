#include "Framework/Common/Log.h"
#include <algorithm>
#include "Render/ShaderBindingLayout.h"
#include "Render/GpuResourceRegistry.h"
#include "pch.h"
#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DPipelineDesc.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/CommandRecordingContext.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include "RHI/DX12/D3DShader.h"
#include "Render/Renderer.h"
#include "Render/RenderingStates.h"
#include "Render/Shader.h"
#include <mutex>
#include <stdexcept>

namespace Ailu::Render
{
    GraphicsPipelineStateInitializer::GraphicsPipelineStateInitializer() = default;
#pragma region GraphicsPipelineStateObject
    //------------------------------------------------------------------------------GraphicsPipelineStateObject---------------------------------------------------------------------------------
    Ref<const GraphicsPsoRequest> GraphicsPipelineStateObject::BuildRequest(
        const GraphicsPipelineStateInitializer &initializer, u16 pass_index, ShaderVariantHash variant_hash)
    {
        if (Renderer::GetAPI() == RendererAPI::ERenderAPI::kDirectX12)
            return RHI::DX12::D3DGraphicsPipelineState::BuildRequest(initializer, pass_index, variant_hash);
        throw std::runtime_error("Unsupported graphics PSO backend");
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateObject::Create(
        const GraphicsPipelineStateInitializer &initializer, u16 pass_index, ShaderVariantHash variant_hash)
    {
        return Create(BuildRequest(initializer, pass_index, variant_hash));
    }

    Ref<const GraphicsPsoRequest> GraphicsPipelineStateObject::BuildRequest(
        const GraphicsPipelineStateInitializer &initializer, const RHI::GraphicsPipelineDesc &pipeline_desc,
        u16 pass_index, ShaderVariantHash variant_hash)
    {
        if (Renderer::GetAPI() == RendererAPI::ERenderAPI::kDirectX12)
            return RHI::DX12::D3DGraphicsPipelineState::BuildRequest(initializer, pass_index, variant_hash, nullptr, &pipeline_desc);
        throw std::runtime_error("Unsupported graphics PSO backend");
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateObject::Create(const Ref<const GraphicsPsoRequest> &request)
    {
        if (request == nullptr) return nullptr;
        if (Renderer::GetAPI() != RendererAPI::ERenderAPI::kDirectX12 ||
            dynamic_cast<const RHI::DX12::D3DGraphicsPsoRequest *>(request.get()) == nullptr)
            throw std::invalid_argument("Graphics PSO request has the wrong backend");
        return PublishGpuResource(AdoptGpuResource(new RHI::DX12::D3DGraphicsPipelineState(request)));
    }

    GraphicsPipelineStateObject::GraphicsPipelineStateObject(const Ref<const GraphicsPsoRequest> &request)
        : _request(request), _state_desc(request->_state)
    {
        _name = request->_shader_name;
        _res_type = EGpuResType::kGraphicsPSO;
    }
    const String &GraphicsPipelineStateObject::SlotToName(u8 slot) const
    {
        const static String empty_str = {};
        if (_bind_res_name_lut.contains(slot)) return _bind_res_name_lut.at(slot);
        return empty_str;
    }
    const i16 GraphicsPipelineStateObject::NameToSlot(const String &name) const
    {
        if (_p_bind_res_desc_infos->contains(name)) return _p_bind_res_desc_infos->at(name)._bind_slot;
        return -1;
    }
    bool GraphicsPipelineStateObject::IsValidPipelineResource(const EBindResDescType &res_type, i16 slot) const
    {
        if (slot < 0) return false;
        EBindResDescType aka_type = res_type == EBindResDescType::kConstBufferRaw ? EBindResDescType::kConstBuffer : res_type;
        if (_bind_res_desc_type_lut.contains(slot))
        {
            auto range = _bind_res_desc_type_lut.equal_range(slot);
            for (auto it = range.first; it != range.second; ++it)
            {
                if (it->second == aka_type) return true;
            }
        }
        else
        {
            LOG_WARNING("PSO({}):ValidPipelineResource with slot {}", _name, slot);
        }
        return false;
    }
    bool GraphicsPipelineStateObject::IsValidPipelineResource(const EBindResDescType &res_type, const String &name) const
    { return IsValidPipelineResource(res_type, NameToSlot(name)); }

//------------------------------------------------------------------------------GraphicsPipelineStateObject---------------------------------------------------------------------------------
#pragma endregion

//------------------------------------------------------------------------------GraphicsPipelineStateMgr---------------------------------------------------------------------------------
#pragma region GraphicsPipelineStateMgr
    static GraphicsPipelineStateMgr *g_pPSOMgr = nullptr;
    GraphicsPipelineStateMgr *GraphicsPipelineStateMgr::TryGet() { return g_pPSOMgr; }
    GraphicsPipelineStateMgr::GraphicsPipelineStateMgr() {}
    GraphicsPipelineStateMgr::~GraphicsPipelineStateMgr()
    {
        Close();
    }
    void GraphicsPipelineStateMgr::Close()
    {
        {
            std::lock_guard notification_lock(_shader_compiled_mutex);
            _shader_notifications_closed = true;
            _shader_compiled_queue.clear();
        }
        {
            std::lock_guard lock(_pso_lock);
            if (_shutting_down)
                return;
            _shutting_down = true;
            for (auto &[key, entry] : _pso_library)
            {
                if (entry->_status == EPsoStatus::kPending)
                {
                    entry->_status = EPsoStatus::kFailed;
                    entry->_failure = "Graphics PSO manager is shutting down";
                    _failed_count.fetch_add(1u, std::memory_order_relaxed);
                }
                entry->_completion.notify_all();
            }
        }
        _recipe_cache.Close();
    }
    void GraphicsPipelineStateMgr::Init(const Path &project_library_root, bool writable)
    {
        if (!g_pPSOMgr)
        {
            g_pPSOMgr = AL_NEW_TAG(EMemoryTag::kRenderer, GraphicsPipelineStateMgr);
            if (!project_library_root.empty())
            {
                g_pPSOMgr->_recipe_cache.Initialize(project_library_root / "PSO", writable);
            }
        }
    }
    void GraphicsPipelineStateMgr::Shutdown()
    {
        AL_DELETE(g_pPSOMgr);
    }

    GraphicsPipelineStateMgr &GraphicsPipelineStateMgr::Get() { return *g_pPSOMgr; }

    namespace
    {
        bool IsRecipeAssetUri(const String &uri)
        {
            return uri.ends_with(".alasset") || uri.ends_with(".almap");
        }

        bool CaptureGraphicsRecipe(PsoRecipeCache &cache, const GraphicsPsoRequest &request)
        {
            if (!g_engine_config.CaptureRecipe)
                return false;
            const String logical_uri = request._shader_uri.empty() ?
                AssetSystem::NormalizeAssetPath(request._shader_name) : request._shader_uri;
            if (logical_uri.empty() || request._pass_name.empty() || request._canonical_bytes.empty())
                return false;
            PsoRecipeArtifact recipe;
            recipe._logical_shader_uri = logical_uri;
            const auto scheme_end = logical_uri.find("://");
            recipe._shader_domain = scheme_end == String::npos ? "engine" : logical_uri.substr(0, scheme_end);
            recipe._pass_or_kernel_name = request._pass_name;
            recipe._pass_or_kernel_index = request._pass_index;
            recipe._variant_identity = request._variant_hash;
            recipe._variant_keywords = request._variant_keywords;
            recipe._artifact_fingerprint = request._artifact_fingerprint;
            recipe._artifact_content_revision = request._shader_revision;
            recipe._state._canonical_bytes = request._canonical_bytes;
            recipe._source_pso_key = request._key;
            recipe._usage_count = 1u;
            return cache.Capture(recipe);
        }

        bool BuildRecipeGraphicsRequest(const PsoRecipeArtifact &recipe, Ref<const GraphicsPsoRequest> &request,
                                        String *failure_reason = nullptr)
        {
            const auto stale = [failure_reason](const char *reason)
            {
                if (failure_reason != nullptr)
                    *failure_reason = reason;
                return false;
            };
            GraphicsPsoKeyDesc description;
            if (!DeserializeCanonicalGraphicsPsoKeyDesc(recipe._state._canonical_bytes, description))
                return stale("canonical state");
            auto shader_ref = AssetSystem::Get().GetHandle<Shader>(recipe._logical_shader_uri).ResolveMutableSnapshot();
            if (shader_ref == nullptr && !IsRecipeAssetUri(recipe._logical_shader_uri))
                return stale("shader reference");
            if (shader_ref == nullptr)
                shader_ref = AssetSystem::Get().LoadSnapshot<Shader>(recipe._logical_shader_uri);
            auto *shader = shader_ref.get();
            if (shader == nullptr)
                return stale("shader reference");
            const auto pass_index = shader->FindPass(recipe._pass_or_kernel_name);
            if (pass_index < 0)
                return stale("pass reference");
            GraphicsPipelineStateInitializer state;
            state._input_layout = shader->PipelineInputLayout(static_cast<u16>(pass_index),
                                                               static_cast<ShaderVariantHash>(recipe._variant_identity));
            state._p_vertex_shader = shader;
            state._p_pixel_shader = shader;
            request = GraphicsPipelineStateObject::BuildRequest(state, static_cast<u16>(pass_index),
                                                                  static_cast<ShaderVariantHash>(recipe._variant_identity));
            if (request == nullptr)
                return stale("request build");
            auto pipeline_desc = request->_pipeline_desc;
            try
            {
                RHI::DX12::AdaptCanonicalGraphicsPsoState(description, pipeline_desc);
                request = GraphicsPipelineStateObject::BuildRequest(state, pipeline_desc, static_cast<u16>(pass_index),
                                                                     static_cast<ShaderVariantHash>(recipe._variant_identity));
            }
            catch (const std::invalid_argument &)
            {
                return stale("state conversion");
            }
            if (request == nullptr)
                return stale("request rebuild");
            // Editor and packaged Player can use different shader compile modes and artifact keys.
            // The current shader snapshot above owns the package-specific identity; only the
            // portable native render state must match the captured recipe.
            auto portable_state = [](GraphicsPsoKeyDesc value)
            {
                value._vertex_shader = {};
                value._pixel_shader = {};
                value._geometry_shader = {};
                value._root_signature = {};
                value._binding_layout = {};
                return SerializeCanonicalGraphicsPsoKeyDesc(value);
            };
            if (portable_state(request->_description) != portable_state(description))
                return stale("portable state mismatch");
            return true;
        }

        void ValidatePsoHit(const GraphicsPsoRequest &cached, const GraphicsPsoRequest &requested)
        {
            if (&cached != &requested && cached._canonical_bytes != requested._canonical_bytes)
                throw std::runtime_error("Graphics PSO key collision: canonical descriptions differ");
        }
    }

    RuntimePsoKey::RuntimePsoKey() = default;

    RuntimePsoKey::RuntimePsoKey(u64 snapshot_id, ETopology topology, const BlendState &blend,
        const RasterizerState &raster, const DepthStencilState &depth, const RenderTargetState &rt,
        u16 pass_index, ShaderVariantHash variant_hash)
        : _snapshot_id(snapshot_id), _pass_index(pass_index), _variant_hash(variant_hash), _topology(topology),
          _blend_state(blend), _raster_state(raster), _depth_stencil_state(depth), _rt_state(rt) {}

    std::size_t RuntimePsoKeyHash::operator()(const RuntimePsoKey &key) const
    {
        u64 hash = 0u;
        const auto mix_word = [&hash](u64 value)
        {
            value ^= value >> 30u;
            value *= 0xbf58476d1ce4e5b9ull;
            value ^= value >> 27u;
            value *= 0x94d049bb133111ebull;
            value ^= value >> 31u;
            hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
        };
        const auto &blend = key._blend_state;
        const auto &raster = key._raster_state;
        const auto &depth = key._depth_stencil_state;
        mix_word(key._snapshot_id);
        mix_word((u64(key._variant_hash) << 32u) | (u64(key._pass_index) << 16u) |
                 static_cast<u8>(key._topology));
        mix_word(u64(blend._b_enable) | (u64(blend._dst_alpha) << 1u) | (u64(blend._dst_color) << 6u) |
                 (u64(blend._src_alpha) << 11u) | (u64(blend._src_color) << 16u) |
                 (u64(blend._color_op) << 21u) | (u64(blend._alpha_op) << 24u) |
                 (u64(blend._color_mask) << 27u));
        mix_word(u64(raster._cull_mode) | (u64(raster._fill_mode) << 2u) | (u64(raster._b_cw) << 3u) |
                 (u64(raster._is_conservative) << 4u) | (u64(depth._b_depth_write) << 5u) |
                 (u64(depth._depth_test_func) << 6u) | (u64(depth._b_front_stencil) << 10u) |
                 (u64(depth._stencil_test_func) << 11u));
        mix_word(u64(depth._stencil_test_fail_op) | (u64(depth._stencil_depth_test_fail_op) << 4u) |
                 (u64(depth._stencil_test_pass_op) << 8u) | (u64(key._rt_state._color_rt_num) << 12u) |
                 (u64(key._rt_state._depth_rt) << 16u));
        for (u32 index = 0; index < key._rt_state._color_rt_num && index < 8u; ++index)
            mix_word(static_cast<u64>(key._rt_state._color_rt[index]));
        return static_cast<std::size_t>(hash);
    }

    Ref<const GraphicsPsoRequest> GraphicsPipelineStateMgr::FindRuntimeRequest(const RuntimePsoKey &key) const
    {
        std::lock_guard lock(_pso_lock);
        if (_shutting_down)
            return nullptr;
        const auto it = _runtime_library.find(key);
        return it == _runtime_library.end() ? nullptr : it->second->_request;
    }

    bool GraphicsPipelineStateMgr::TryAcquireRuntimeReady(
        const RuntimePsoKey &key, Ref<const GraphicsPsoRequest> &out_request,
        Ref<GraphicsPipelineStateObject> &out_pso, PsoKey &out_pso_key)
    {
        out_request.reset();
        out_pso.reset();
        out_pso_key = {};
        PsoEntryRef entry;
        Ref<GraphicsPipelineStateObject> pending_pso;
        {
            std::lock_guard lock(_pso_lock);
            if (_shutting_down)
                return false;
            const auto it = _runtime_library.find(key);
            if (it == _runtime_library.end())
                return false;
            entry = it->second;
            out_request = entry->_request;
            out_pso_key = entry->_key;
            if (entry->_status == EPsoStatus::kReady)
            {
                out_pso = entry->_pso;
                return out_pso != nullptr;
            }
            if (entry->_status != EPsoStatus::kPending)
                return false;
            pending_pso = entry->_pso;
        }

        if (pending_pso != nullptr && pending_pso->IsCompilationComplete())
            CompleteEntry(entry, false);

        std::lock_guard lock(_pso_lock);
        if (_shutting_down)
        {
            out_request.reset();
            out_pso.reset();
            out_pso_key = {};
            return false;
        }
        out_request = entry->_request;
        out_pso_key = entry->_key;
        if (entry->_status != EPsoStatus::kReady)
            return false;
        out_pso = entry->_pso;
        return out_pso != nullptr;
    }

    void GraphicsPipelineStateMgr::RegisterRuntimeRequest(
        const RuntimePsoKey &key, const Ref<const GraphicsPsoRequest> &request)
    {
        if (request == nullptr)
            return;
        // Canonical registration preserves collision checks and single-flight across runtime aliases.
        const auto handle = GetOrRequest(request, EPsoRequestPolicy::kMayDefer);
        std::lock_guard lock(_pso_lock);
        if (_shutting_down || !handle.IsValid())
            return;
        const auto it = _pso_library.find(handle._key);
        if (it != _pso_library.end())
            _runtime_library.insert_or_assign(key, it->second);
    }

    PsoHandle GraphicsPipelineStateMgr::MakeHandle(const PsoEntryRef &entry) const
    {
        return {entry->_key, entry->_generation};
    }

    PsoHandle GraphicsPipelineStateMgr::GetOrRequest(const Ref<const GraphicsPsoRequest> &request,
                                                     EPsoRequestPolicy policy)
    {
        if (request == nullptr)
            return {};

        PsoEntryRef entry;
        bool create = false;
        bool capture_ready = false;
        {
            std::lock_guard lock(_pso_lock);
            if (_shutting_down)
                return {};

            const auto it = _pso_library.find(request->_key);
            if (it != _pso_library.end())
            {
                entry = it->second;
                ValidatePsoHit(*entry->_request, *request);
                if (entry->_status == EPsoStatus::kReady)
                {
                    _ready_hit_count.fetch_add(1u, std::memory_order_relaxed);
                    capture_ready = true;
                }
                else if (entry->_status == EPsoStatus::kPending)
                    _pending_hit_count.fetch_add(1u, std::memory_order_relaxed);
                else if (entry->_status == EPsoStatus::kFailed)
                    _failed_hit_count.fetch_add(1u, std::memory_order_relaxed);
            }
            else
            {
                entry = MakeRef<PsoEntry>();
                entry->_key = request->_key;
                entry->_request = request;
                entry->_generation = _next_generation++;
                _pso_library.emplace(entry->_key, entry);
                _new_request_count.fetch_add(1u, std::memory_order_relaxed);
            }

            if (entry->_status == EPsoStatus::kPending && !entry->_producer_claimed &&
                policy != EPsoRequestPolicy::kMayDefer)
            {
                entry->_producer_claimed = true;
                create = true;
            }
        }

        if (create)
            CreateEntry(entry);
        else if (capture_ready)
            CaptureGraphicsRecipe(_recipe_cache, *request);
        const auto handle = MakeHandle(entry);
        if (policy == EPsoRequestPolicy::kMustComplete) EnsureReady(handle);
        return handle;
    }

    PsoHandle GraphicsPipelineStateMgr::RetryFailed(const Ref<const GraphicsPsoRequest> &request,
                                                    EPsoRequestPolicy policy)
    {
        if (request == nullptr)
            return {};

        PsoEntryRef entry;
        bool create = false;
        bool missing = false;
        {
            std::lock_guard lock(_pso_lock);
            if (_shutting_down)
                return {};
            const auto it = _pso_library.find(request->_key);
            if (it == _pso_library.end())
                missing = true;
            else
            {
                entry = it->second;
                ValidatePsoHit(*entry->_request, *request);
                if (entry->_status != EPsoStatus::kFailed)
                    return MakeHandle(entry);

                entry->_request = request;
                entry->_pso.reset();
                entry->_failure.clear();
                entry->_status = EPsoStatus::kPending;
                entry->_producer_claimed = policy != EPsoRequestPolicy::kMayDefer;
                entry->_generation = _next_generation++;
                create = entry->_producer_claimed;
            }
        }

        if (missing)
            return GetOrRequest(request, policy);
        if (create)
            CreateEntry(entry);
        const auto handle = MakeHandle(entry);
        if (policy == EPsoRequestPolicy::kMustComplete) EnsureReady(handle);
        return handle;
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateMgr::TryAcquireReady(const PsoHandle &handle)
    {
        if (!handle.IsValid()) return nullptr;
        PsoEntryRef entry;
        {
            std::lock_guard lock(_pso_lock);
            const auto it = _pso_library.find(handle._key);
            if (it == _pso_library.end() || it->second->_generation != handle._generation) return nullptr;
            entry = it->second;
        }
        CompleteEntry(entry, false);
        std::lock_guard lock(_pso_lock);
        return entry->_status == EPsoStatus::kReady ? entry->_pso : nullptr;
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateMgr::TryAcquireReady(const GraphicsPsoRequest &request)
    {
        PsoHandle handle;
        {
            std::lock_guard lock(_pso_lock);
            const auto it = _pso_library.find(request._key);
            if (it == _pso_library.end()) return nullptr;
            ValidatePsoHit(*it->second->_request, request);
            handle = MakeHandle(it->second);
        }
        return TryAcquireReady(handle);
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateMgr::EnsureReady(const PsoHandle &handle)
    {
        if (!handle.IsValid()) return nullptr;
        PsoEntryRef entry;
        bool create = false;
        {
            std::unique_lock lock(_pso_lock);
            const auto it = _pso_library.find(handle._key);
            if (it == _pso_library.end() || it->second->_generation != handle._generation) return nullptr;
            entry = it->second;
            if (entry->_status == EPsoStatus::kReady) return entry->_pso;
            if (entry->_status != EPsoStatus::kPending || _shutting_down) return nullptr;
            if (!entry->_producer_claimed) { entry->_producer_claimed = true; create = true; }
        }
        if (create) CreateEntry(entry);
        {
            std::unique_lock lock(_pso_lock);
            entry->_completion.wait(lock, [&] { return entry->_pso != nullptr || entry->_status != EPsoStatus::kPending || _shutting_down; });
        }
        CompleteEntry(entry, true);
        std::lock_guard lock(_pso_lock);
        return entry->_status == EPsoStatus::kReady ? entry->_pso : nullptr;
    }

    void GraphicsPipelineStateMgr::CompleteEntry(const PsoEntryRef &entry, bool wait)
    {
        Ref<GraphicsPipelineStateObject> pso;
        {
            std::lock_guard lock(_pso_lock);
            if (entry->_status != EPsoStatus::kPending || _shutting_down) return;
            pso = entry->_pso;
        }
        if (pso == nullptr || (!wait && !pso->IsCompilationComplete())) return;
        try { pso->WaitForCompilation(); }
        catch (const std::exception &error)
        {
            std::lock_guard lock(_pso_lock);
            // An old consumer must not publish its failure into a newer retry generation.
            if (entry->_status != EPsoStatus::kPending || entry->_pso != pso) return;
            entry->_failure = error.what();
            entry->_status = EPsoStatus::kFailed;
            _failed_count.fetch_add(1u, std::memory_order_relaxed);
            entry->_completion.notify_all();
            return;
        }
        {
            std::lock_guard lock(_pso_lock);
            if (entry->_status != EPsoStatus::kPending || entry->_pso != pso || _shutting_down) return;
            entry->_status = EPsoStatus::kReady;
            _ready_count.fetch_add(1u, std::memory_order_relaxed);
            entry->_completion.notify_all();
        }
        CaptureGraphicsRecipe(_recipe_cache, *entry->_request);
    }

    EPsoStatus GraphicsPipelineStateMgr::GetStatus(const PsoHandle &handle) const
    {
        if (!handle.IsValid())
            return EPsoStatus::kMissing;
        std::lock_guard lock(_pso_lock);
        const auto it = _pso_library.find(handle._key);
        if (it == _pso_library.end() || it->second->_generation != handle._generation)
            return EPsoStatus::kMissing;
        return it->second->_status;
    }

    String GraphicsPipelineStateMgr::GetFailure(const PsoHandle &handle) const
    {
        if (!handle.IsValid())
            return {};
        std::lock_guard lock(_pso_lock);
        const auto it = _pso_library.find(handle._key);
        if (it == _pso_library.end() || it->second->_generation != handle._generation)
            return {};
        return it->second->_failure;
    }

    PsoRuntimeStats GraphicsPipelineStateMgr::GetRuntimeStats() const
    {
        return {_native_create_count.load(std::memory_order_relaxed),
                _ready_count.load(std::memory_order_relaxed),
                _failed_count.load(std::memory_order_relaxed),
                _new_request_count.load(std::memory_order_relaxed),
                _ready_hit_count.load(std::memory_order_relaxed),
                _pending_hit_count.load(std::memory_order_relaxed),
                _failed_hit_count.load(std::memory_order_relaxed),
                _max_concurrent_native_create_count.load(std::memory_order_relaxed)};
    }

    void GraphicsPipelineStateMgr::CaptureComputeRecipe(const PsoRecipeArtifact &recipe)
    {
        if (g_engine_config.CaptureRecipe)
            _recipe_cache.Capture(recipe);
    }

    bool GraphicsPipelineStateMgr::LoadPackageRecipes(const Path &recipe_path)
    {
        return _recipe_cache.LoadValidated(recipe_path);
    }

    void GraphicsPipelineStateMgr::PrewarmRecipes(const PsoPrewarmBudget &budget)
    {
        std::lock_guard lock(_prewarm_lock);
        _prewarm_stats = {};
        _pending_prewarm.clear();
        _prewarm_recipes.clear();
        _prewarm_cursor = 0u;
        _prewarm_budget = budget;
        if (!g_engine_config.PrewarmRecipe || budget._max_records == 0u)
        {
            _prewarm_stats._complete = true;
            return;
        }
        auto recipes = _recipe_cache.Snapshot()._records;
        std::sort(recipes.begin(), recipes.end(), [](const auto &left, const auto &right)
        {
            const auto left_engine = left._shader_domain == "engine";
            const auto right_engine = right._shader_domain == "engine";
            if (left_engine != right_engine)
                return left_engine > right_engine;
            return left._usage_count > right._usage_count;
        });
        _prewarm_stats._seen_count = recipes.size();
        _prewarm_recipes = std::move(recipes);
        _prewarm_stats._complete = _prewarm_recipes.empty();
    }

    PsoPrewarmStats GraphicsPipelineStateMgr::GetPrewarmStats() const
    {
        std::lock_guard lock(_prewarm_lock);
        return _prewarm_stats;
    }

    void GraphicsPipelineStateMgr::TickRecipePrewarm()
    {
        // Called after the render-thread join, before recording the next frame; resolution stays on this thread.
        auto stats = GetPrewarmStats();
        std::erase_if(_pending_prewarm, [&](const PendingPrewarm &pending)
        {
            const auto state = pending._compute != nullptr
                ? pending._compute->GetKernelVariantCompilationState(pending._kernel, pending._variant)
                : (TryAcquireReady(pending._graphics) != nullptr ? EShaderVariantState::kReady
                    : GetStatus(pending._graphics) == EPsoStatus::kPending ? EShaderVariantState::kCompiling : EShaderVariantState::kError);
            if (state == EShaderVariantState::kCompiling) return false;
            if (state == EShaderVariantState::kReady) { ++stats._loaded_count; ++stats._ready_count; }
            else ++stats._failed_count;
            return true;
        });
        if (!g_engine_config.PrewarmRecipe)
        {
            _prewarm_recipes.clear();
            _prewarm_cursor = 0u;
            stats._complete = _pending_prewarm.empty();
            std::lock_guard lock(_prewarm_lock);
            _prewarm_stats = stats;
            return;
        }
        Vector<PsoHandle> graphics_handles;
        const auto remaining = _prewarm_recipes.size() - _prewarm_cursor;
        const auto record_count = std::min<std::size_t>(remaining, _prewarm_budget._max_records);
        for (std::size_t index = 0; index < record_count; ++index)
        {
            const auto &recipe = _prewarm_recipes[_prewarm_cursor++];
            ++stats._queued_count;
            enum class EOutcome
            {
                kReady,
                kStale,
                kFailed,
            };
            EOutcome outcome = EOutcome::kFailed;
            try
            {
                if (recipe._pipeline_type == EPsoRecipePipelineType::kGraphics)
                {
                    Ref<const GraphicsPsoRequest> request;
                    String failure_reason;
                    if (BuildRecipeGraphicsRequest(recipe, request, &failure_reason))
                    {
                        graphics_handles.emplace_back(GetOrRequest(request, EPsoRequestPolicy::kPrewarm));
                        continue;
                    }
                    else
                    {
                        if (_prewarm_cursor <= 4u)
                            LOG_WARNING("PSO recipe prewarm stale shader={} pass={} reason={}",
                                        recipe._logical_shader_uri, recipe._pass_or_kernel_name, failure_reason);
                        outcome = EOutcome::kStale;
                    }
                }
                else if (recipe._pipeline_type == EPsoRecipePipelineType::kCompute)
                {
                    auto shader_ref = AssetSystem::Get().GetHandle<ComputeShader>(recipe._logical_shader_uri).ResolveMutableSnapshot();
                    if (shader_ref == nullptr && IsRecipeAssetUri(recipe._logical_shader_uri))
                        shader_ref = AssetSystem::Get().LoadSnapshot<ComputeShader>(recipe._logical_shader_uri);
                    auto *shader = shader_ref.get();
                    if (shader == nullptr)
                        outcome = EOutcome::kStale;
                    else
                    {
                        const auto kernel = shader->FindKernel(recipe._pass_or_kernel_name);
                        const auto variant_hash = static_cast<ShaderVariantHash>(recipe._variant_identity);
                        PsoKey artifact_fingerprint;
                        bool available = shader->GetKernelVariantArtifactFingerprint(kernel, variant_hash,
                                                                                     artifact_fingerprint);
                        if (!available && shader->CompileKernelVariant(kernel, variant_hash))
                            available = shader->GetKernelVariantArtifactFingerprint(kernel, variant_hash,
                                                                                    artifact_fingerprint);
                        // The package may be cooked with a different shader compile mode than
                        // the Editor capture. Resolve the current package artifact and prewarm it;
                        // the persisted fingerprint is diagnostic, not a native-cache identity.
                        if (available)
                        {
                            const auto state = shader->GetKernelVariantCompilationState(kernel, variant_hash);
                            if (state == EShaderVariantState::kCompiling)
                            {
                                _pending_prewarm.push_back({{}, shader_ref, kernel, variant_hash});
                                continue;
                            }
                            outcome = state == EShaderVariantState::kReady ? EOutcome::kReady : EOutcome::kFailed;
                        }
                        else outcome = EOutcome::kStale;
                    }
                }
            }
            catch (const std::exception &error)
            {
                LOG_WARNING("PSO recipe prewarm skipped shader={} pass={} reason={}", recipe._logical_shader_uri,
                            recipe._pass_or_kernel_name, error.what());
                outcome = EOutcome::kFailed;
            }
            switch (outcome)
            {
                case EOutcome::kReady:
                    ++stats._loaded_count;
                    ++stats._ready_count;
                    break;
                case EOutcome::kStale:
                    ++stats._stale_count;
                    break;
                case EOutcome::kFailed:
                    ++stats._failed_count;
                    break;
            }
        }
        for (const auto &handle : graphics_handles)
        {
            if (TryAcquireReady(handle) != nullptr) { ++stats._loaded_count; ++stats._ready_count; }
            else if (GetStatus(handle) == EPsoStatus::kPending) _pending_prewarm.push_back({handle});
            else ++stats._failed_count;
        }
        if (_prewarm_cursor == _prewarm_recipes.size())
        {
            _prewarm_recipes.clear();
            _prewarm_cursor = 0u;
        }
        stats._complete = _prewarm_recipes.empty() && _pending_prewarm.empty();
        {
            std::lock_guard lock(_prewarm_lock);
            _prewarm_stats = stats;
        }
    }

    GraphicsPipelineStateObject *GraphicsPipelineStateMgr::FindReadyPSO(const GraphicsPsoRequest &request)
    {
        return TryAcquireReady(request).get();
    }
    void GraphicsPipelineStateMgr::BuildPSOCache()
    {
        LOG_MODULE_DEBUG(ELogModule::kRHI, "Begin initialize PSO cache...");
        TimeMgr::Get().Mark();
        if (g_engine_config.PrewarmRecipe)
        {
            PsoPrewarmBudget budget;
            budget._max_concurrent = std::max(1u, g_engine_config.MaxConcurrentPrewarm);
            budget._max_records = g_engine_config._max_prewarm_records_per_frame;
            g_pPSOMgr->PrewarmRecipes(budget);
            const auto stats = g_pPSOMgr->GetPrewarmStats();
            LOG_INFO("[PsoValidation] RecipePrewarm seen={} queued={} loaded={} ready={} stale={} failed={}",
                     stats._seen_count, stats._queued_count, stats._loaded_count, stats._ready_count,
                     stats._stale_count, stats._failed_count);
        }
        const auto prewarm = [](const GraphicsPipelineStateInitializer &state, u16 pass_index)
        {
            if (auto request = GraphicsPipelineStateObject::BuildRequest(state, pass_index, 0))
                g_pPSOMgr->CreatePSO(request);
        };
        const auto get_valid_shader = [](const String &path)
        {
            auto *shader = AssetSystem::Get().GetHandle<Shader>(path).ResolveMutableSnapshot().get();
            if (shader == nullptr || shader->PassCount() == 0)
            {
                LOG_ERROR("PSO cache skipped invalid shader {}", path);
                return static_cast<Shader *>(nullptr);
            }
            return shader;
        };

        Shader *shader = get_valid_shader("Shaders/hlsl/defered_standard_lit.alasset");
        if (shader == nullptr)
            return;
        auto pso_desc = GraphicsPipelineStateInitializer::GetNormalOpaquePSODesc();
        pso_desc._input_layout = shader->PipelineInputLayout();
        pso_desc._p_vertex_shader = shader;
        pso_desc._p_pixel_shader = shader;
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR16G16_FLOAT, EALGFormat::kALGFormatR8G8B8A8_UNORM,
                                                EALGFormat::kALGFormatR8G8B8A8_UNORM, EALGFormat::kALGFormatR16G16_FLOAT,
                                                EALGFormat::kALGFormatR16G16B16A16_FLOAT},
                                               EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
        pso_desc._depth_stencil_state = shader->PipelineDepthStencilState();
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/deferred_lighting.alasset");
        if (shader == nullptr)
            return;
        pso_desc = GraphicsPipelineStateInitializer::GetNormalOpaquePSODesc();
        pso_desc._input_layout = shader->PipelineInputLayout();
        pso_desc._p_vertex_shader = shader;
        pso_desc._p_pixel_shader = shader;
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
        pso_desc._depth_stencil_state = shader->PipelineDepthStencilState();
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/blit.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc = GraphicsPipelineStateInitializer::GetNormalOpaquePSODesc();
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._p_vertex_shader = shader;
            pso_desc._p_pixel_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatUNKOWN};
            pso_desc._depth_stencil_state = TStaticDepthStencilState<false, ECompareFunc::kAlways>::GetRHI();
            prewarm(pso_desc, i);
        }


        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/wireframe.alasset");
        if (shader == nullptr)
            return;
        pso_desc._p_vertex_shader = shader;
        pso_desc._p_pixel_shader = shader;
        pso_desc._depth_stencil_state = TStaticDepthStencilState<false, ECompareFunc::kLessEqual>::GetRHI();
        pso_desc._raster_state = TStaticRasterizerState<ECullMode::kBack, EFillMode::kWireframe>::GetRHI();
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/cubemap_gen.alasset");
        if (shader == nullptr)
            return;
        pso_desc._input_layout = shader->PipelineInputLayout();
        pso_desc._blend_state = shader->PipelineBlendState();
        pso_desc._raster_state = shader->PipelineRasterizerState();
        pso_desc._depth_stencil_state = shader->PipelineDepthStencilState();
        pso_desc._topology = shader->PipelineTopology();
        pso_desc._p_pixel_shader = shader;
        pso_desc._p_vertex_shader = shader;
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatUNKOWN};
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/filter_irradiance.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._blend_state = shader->PipelineBlendState(i);
            pso_desc._raster_state = shader->PipelineRasterizerState(i);
            pso_desc._depth_stencil_state = shader->PipelineDepthStencilState(i);
            pso_desc._topology = shader->PipelineTopology(i);
            pso_desc._p_pixel_shader = shader;
            pso_desc._p_vertex_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatUNKOWN};
            prewarm(pso_desc, i);
        }

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/debug.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._blend_state = shader->PipelineBlendState(i);
            pso_desc._raster_state = shader->PipelineRasterizerState(i);
            pso_desc._depth_stencil_state = shader->PipelineDepthStencilState(i);
            pso_desc._topology = shader->PipelineTopology(i);
            pso_desc._p_pixel_shader = shader;
            pso_desc._p_vertex_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
            prewarm(pso_desc, i);
        }
        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/forwardlit.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._blend_state = shader->PipelineBlendState(i);
            pso_desc._raster_state = shader->PipelineRasterizerState(i);
            pso_desc._depth_stencil_state = shader->PipelineDepthStencilState(i);
            pso_desc._topology = shader->PipelineTopology(i);
            pso_desc._p_pixel_shader = shader;
            pso_desc._p_vertex_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
            prewarm(pso_desc, i);
        }

        LOG_MODULE_DEBUG(ELogModule::kRHI, "Initialize PSO cache done after {}ms!", TimeMgr::Get().GetElapsedSinceLastMark());
    }

    bool GraphicsPipelineStateMgr::HasPendingShaderCompiles() const
    {
        std::lock_guard notification_lock(_shader_compiled_mutex);
        return !_shader_compiled_queue.empty();
    }

    void GraphicsPipelineStateMgr::OnShaderCompiled(Shader *shader, u16 pass_id, ShaderVariantHash variant_hash)
    {
        if (shader == nullptr)
            throw std::invalid_argument("Shader compile notification requires a shader");
        const auto handle = shader->Handle();
        // Initial native compilation runs in D3DShader's constructor, before AdoptGpuResource owns the wrapper.
        // Shader::Create publishes the completed wrapper, then emits the ready variant notifications.
        if (!handle.IsValid())
            return;
        const ShaderCompiledInfo info{handle, shader->ID(), pass_id, variant_hash};
        {
            std::lock_guard notification_lock(_shader_compiled_mutex);
            if (_shader_notifications_closed)
                throw std::logic_error("Shader compile notifications are closed");
            for (const auto &pending : _shader_compiled_queue)
            {
                if (pending._shader_handle == info._shader_handle && pending._pass_index == pass_id && pending._variant_hash == variant_hash)
                    return;
            }
            if (_shader_compiled_queue.size() < kMaxPendingShaderCompiles)
            {
                _shader_compiled_queue.push_back(info);
                return;
            }
        }
        // Never spin on Main while Main is also the only consumer, or while it is joining initial-load jobs.
        LOG_ERROR("Shader compile notification capacity exceeded: shader_id={} handle=({}, {}) pass={} variant={} capacity={}",
                  info._shader_id, handle._index, handle._generation, pass_id, variant_hash, kMaxPendingShaderCompiles);
        throw std::overflow_error("Shader compile notification capacity exceeded");
    }

    void GraphicsPipelineStateMgr::ProcessPendingShaderCompiles()
    {
        GpuResourceRegistry::ReadScope shader_borrow(GpuResourceRegistry::Get());
        u32 processed_count = 0u;
        // Bounded work per Main boundary. A failure leaves all unconsumed notifications queued.
        for (; processed_count < kMaxPendingShaderCompiles; ++processed_count)
        {
            ShaderCompiledInfo info;
            {
                std::lock_guard notification_lock(_shader_compiled_mutex);
                if (_shader_compiled_queue.empty())
                    break;
                info = _shader_compiled_queue.front();
                _shader_compiled_queue.pop_front();
            }
            ProcessCompiledShader(info);
        }
        if (processed_count != 0u)
            LOG_INFO("Processed {} shader compile notifications", processed_count);
    }

    GraphicsPipelineStateObject *GraphicsPipelineStateMgr::AddPSO(Ref<GraphicsPipelineStateObject> pso)
    {
        if (pso != nullptr) pso->WaitForCompilation();
        if (pso == nullptr || !pso->IsReady())
            throw std::invalid_argument("Only ready graphics PSOs can enter the runtime cache");
        std::lock_guard lock(g_pPSOMgr->_pso_lock);
        const auto key = pso->Hash();
        const auto [it, inserted] = g_pPSOMgr->_pso_library.try_emplace(key, MakeRef<PsoEntry>());
        if (inserted)
        {
            it->second->_key = key;
            it->second->_request = pso->Request();
            it->second->_pso = std::move(pso);
            it->second->_status = EPsoStatus::kReady;
            it->second->_generation = g_pPSOMgr->_next_generation++;
            g_pPSOMgr->_new_request_count.fetch_add(1u, std::memory_order_relaxed);
            g_pPSOMgr->_ready_count.fetch_add(1u, std::memory_order_relaxed);
        }
        else
        {
            ValidatePsoHit(*it->second->_request, *pso->Request());
            it->second->_completion.notify_all();
        }
        // Never replace a published pointer: recordings may still refer to that immutable version.
        if (inserted)
            CaptureGraphicsRecipe(g_pPSOMgr->_recipe_cache, *it->second->_request);
        return it->second->_pso.get();
    }

    void GraphicsPipelineStateMgr::ProcessCompiledShader(const ShaderCompiledInfo &info)
    {
        auto *shader = dynamic_cast<RHI::DX12::D3DShader *>(GpuResourceRegistry::Get().Resolve(info._shader_handle));
        if (shader == nullptr || shader->ID() != info._shader_id)
        {
            LOG_DEBUG("Discarded retired/unsupported shader notification: shader_id={} handle=({}, {})",
                      info._shader_id, info._shader_handle._index, info._shader_handle._generation);
            return;
        }
        const auto snapshot = shader->CaptureGraphicsSnapshot(info._pass_index, info._variant_hash);
        if (snapshot == nullptr)
            return;
        Vector<GraphicsPipelineStateInitializer> states;
        {
            std::lock_guard lock(_pso_lock);
            for (const auto &[key, entry] : _pso_library)
            {
                const auto &request = *entry->_request;
                if (request._shader_id == info._shader_id && request._pixel_shader_id == request._shader_id &&
                    request._pass_name == snapshot->_pass_name && request._variant_hash == info._variant_hash)
                    states.push_back(request._state);
            }
        }
        GraphicsPipelineStateInitializer defaults;
        defaults._blend_state = snapshot->_blend_state;
        defaults._raster_state = snapshot->_raster_state;
        defaults._depth_stencil_state = snapshot->_depth_stencil_state;
        states.push_back(std::move(defaults));
        for (auto &state : states)
        {
            state._p_vertex_shader = state._p_pixel_shader = shader;
            state._topology = snapshot->_topology;
            if (auto request = GraphicsPipelineStateObject::BuildRequest(state, info._pass_index, info._variant_hash))
                CreatePSO(request);
        }
    }

    void GraphicsPipelineStateMgr::PublishFailure(const PsoEntryRef &entry, const String &failure)
    {
        std::lock_guard lock(_pso_lock);
        if (entry->_status != EPsoStatus::kPending) return;
        entry->_failure = failure;
        entry->_status = EPsoStatus::kFailed;
        _failed_count.fetch_add(1u, std::memory_order_relaxed);
        entry->_completion.notify_all();
    }

    void GraphicsPipelineStateMgr::CreateEntry(const PsoEntryRef &entry)
    {
        Ref<GraphicsPipelineStateObject> pso;
        const auto active_creates = _active_native_create_count.fetch_add(1u, std::memory_order_relaxed) + 1u;
        auto max_active_creates = _max_concurrent_native_create_count.load(std::memory_order_relaxed);
        while (active_creates > max_active_creates &&
               !_max_concurrent_native_create_count.compare_exchange_weak(
                   max_active_creates, active_creates, std::memory_order_relaxed))
        {
        }
        const auto release_create = [this]
        {
            _active_native_create_count.fetch_sub(1u, std::memory_order_relaxed);
        };
        try
        {
            if (g_pGfxContext == nullptr)
                throw std::runtime_error("Graphics context is unavailable");
            pso = GraphicsPipelineStateObject::Create(entry->_request);
            if (pso == nullptr)
                throw std::runtime_error("Graphics PSO request produced no object");
            _native_create_count.fetch_add(1u, std::memory_order_relaxed);
            g_pGfxContext->CreateResourceSync(pso.get());
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Graphics PSO creation failed shader={} pass={} variant={}: {}", entry->_request->_shader_name,
                      entry->_request->_pass_index, entry->_request->_variant_hash, error.what());
            release_create();
            PublishFailure(entry, error.what());
            return;
        }

        release_create();
        {
            std::lock_guard lock(_pso_lock);
            if (_shutting_down) return;
            entry->_pso = std::move(pso);
            entry->_completion.notify_all();
        }
        CompleteEntry(entry, false);
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateMgr::CreatePSO(
        const Ref<const GraphicsPsoRequest> &request)
    {
        if (request == nullptr)
            return nullptr;
        const auto handle = GetOrRequest(request, EPsoRequestPolicy::kMustComplete);
        return EnsureReady(handle);
    }

    void CommandRecordingContext::Clear()
    {
        _render_target_state = RenderTargetState{};
        _blend_state = BlendState{};
        _raster_state = RasterizerState{};
        _depth_stencil_state = DepthStencilState{};
        _current_key = {};
        _current_request.reset();
        _current_shader_id = 0;
        _hash_input_layout = 0;
        _shader_revision = 0;
        _current_pso.reset();
        for (auto &cache_slot : _local_runtime_pso_cache)
            cache_slot = {};
        MarkPSODirty();
        _current_shader = nullptr;
        _current_pass_index = 0;
        _current_variant_hash = 0;
        _resolved_bind_res.clear();
        _rendering_states_data = {};
        _stencil_ref = 0;
        _current_topology = ETopology::kTriangle;
        _current_primitive_topology = RHI::EPrimitiveTopology::kTriangleList;
    }

    GraphicsPipelineStateObject *CommandRecordingContext::FindMatchPSO()
    {
        ++_rendering_states_data.PsoLookupCount;
        if (_current_shader == nullptr)
        {
            ++_rendering_states_data.PsoCacheMissCount;
            return nullptr;
        }
        const auto snapshot = static_cast<RHI::DX12::D3DShader *>(_current_shader)->CaptureGraphicsSnapshot(
            _current_pass_index, _current_variant_hash);
        const u64 revision = snapshot != nullptr ? snapshot->_revision : 0;
        if (revision != _shader_revision)
        {
            _shader_revision = revision;
            MarkPSODirty(FrameDebugger::EPsoDirtyReason::kShaderChanged);
        }
        if (!_is_pso_dirty && _current_pso != nullptr && _current_pso->IsReady())
        {
            ++_rendering_states_data.PsoCacheHitCount;
            return _current_pso.get();
        }
        ++_rendering_states_data.GfxPsoDirtyCount;
        auto &manager = GraphicsPipelineStateMgr::Get();
        const RuntimePsoKey runtime_key{snapshot != nullptr ? snapshot->_runtime_id : 0u, _current_topology,
            _blend_state, _raster_state, _depth_stencil_state, _render_target_state,
            _current_pass_index, _current_variant_hash};
        const u64 runtime_hash = RuntimePsoKeyHash{}(runtime_key);
        auto &cache_slot = _local_runtime_pso_cache[runtime_hash % _local_runtime_pso_cache.size()];
        if (snapshot != nullptr && cache_slot._valid && cache_slot._hash == runtime_hash &&
            cache_slot._shader_revision == revision && cache_slot._key == runtime_key &&
            cache_slot._pso != nullptr && cache_slot._pso->IsReady())
        {
            _current_request = cache_slot._request;
            _current_key = cache_slot._pso_key;
            if (_current_pso.get() != cache_slot._pso.get())
                _current_pso = cache_slot._pso;
            _is_pso_dirty = false;
            ++_rendering_states_data.PsoCacheHitCount;
            return _current_pso.get();
        }

        Ref<const GraphicsPsoRequest> runtime_request;
        Ref<GraphicsPipelineStateObject> runtime_pso;
        PsoKey runtime_pso_key{};
        const bool runtime_ready = snapshot != nullptr &&
            manager.TryAcquireRuntimeReady(runtime_key, runtime_request, runtime_pso, runtime_pso_key);
        _current_request = std::move(runtime_request);
        if (_current_request == nullptr && snapshot != nullptr)
        {
            GraphicsPipelineStateInitializer state;
            state._p_vertex_shader = state._p_pixel_shader = _current_shader;
            state._blend_state = _blend_state;
            state._raster_state = _raster_state;
            state._depth_stencil_state = _depth_stencil_state;
            state._topology = _current_topology;
            state._rt_state = _render_target_state;
            _current_request = RHI::DX12::D3DGraphicsPipelineState::BuildRequest(
                state, _current_pass_index, _current_variant_hash, snapshot);
            manager.RegisterRuntimeRequest(runtime_key, _current_request);
        }
        _current_pso.reset();
        if (runtime_ready)
        {
            _current_key = runtime_pso_key;
            _current_pso = std::move(runtime_pso);
        }
        if (_current_pso != nullptr)
        {
            cache_slot._hash = runtime_hash;
            cache_slot._shader_revision = revision;
            cache_slot._key = runtime_key;
            cache_slot._request = _current_request;
            cache_slot._pso = _current_pso;
            cache_slot._pso_key = _current_key;
            cache_slot._valid = true;
            ++_rendering_states_data.PsoCacheHitCount;
        }
        else
        {
            ++_rendering_states_data.PsoCacheMissCount;
            ++s_pso_miss_count;
            if (!_pso_creation_attempted && _current_request != nullptr)
            {
                _current_pso = GraphicsPipelineStateMgr::Get().CreatePSO(_current_request);
                _pso_creation_attempted = true;
                if (_current_pso != nullptr && _current_pso->IsReady())
                {
                    _current_key = _current_request->_key;
                    cache_slot._hash = runtime_hash;
                    cache_slot._shader_revision = revision;
                    cache_slot._key = runtime_key;
                    cache_slot._request = _current_request;
                    cache_slot._pso = _current_pso;
                    cache_slot._pso_key = _current_key;
                    cache_slot._valid = true;
                }
            }
        }
        _is_pso_dirty = _current_pso == nullptr;
        return _current_pso.get();
    }

    void CommandRecordingContext::ConfigureShader(Shader *shader, u16 pass_index, ShaderVariantHash variant_hash)
    {
        const ObjectId shader_id = shader != nullptr ? shader->ID() : 0u;
        if (shader_id == _current_shader_id && shader == _current_shader && pass_index == _current_pass_index &&
            variant_hash == _current_variant_hash) return;
        auto reason = FrameDebugger::EPsoDirtyReason::kNone;
        if (shader_id != _current_shader_id || shader != _current_shader)
            reason = reason | FrameDebugger::EPsoDirtyReason::kShaderChanged;
        if (pass_index != _current_pass_index) reason = reason | FrameDebugger::EPsoDirtyReason::kShaderPassChanged;
        if (variant_hash != _current_variant_hash) reason = reason | FrameDebugger::EPsoDirtyReason::kShaderVariantChanged;
        _current_shader_id = shader_id;
        _current_shader = shader;
        _current_pass_index = pass_index;
        _current_variant_hash = variant_hash;
        MarkPSODirty(reason);
    }

    void CommandRecordingContext::ConfigureVertexInputLayout(const u8 &hash)
    {
        if (hash == _hash_input_layout) return;
        _hash_input_layout = hash;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kVertexLayoutChanged);
    }

    void CommandRecordingContext::ConfigureTopology(ETopology topology)
    {
        switch (topology)
        {
        case ETopology::kPoint: return ConfigureTopology(RHI::EPrimitiveTopology::kPointList);
        case ETopology::kLine: return ConfigureTopology(RHI::EPrimitiveTopology::kLineList);
        case ETopology::kTriangle: return ConfigureTopology(RHI::EPrimitiveTopology::kTriangleList);
        case ETopology::kTriangleStrip: return ConfigureTopology(RHI::EPrimitiveTopology::kTriangleStrip);
        default: throw std::invalid_argument("Patch or invalid topology requires an unsupported tessellation adapter");
        }
    }

    void CommandRecordingContext::ConfigureTopology(RHI::EPrimitiveTopology topology)
    {
        ETopology legacy_topology;
        switch (topology)
        {
        case RHI::EPrimitiveTopology::kPointList: legacy_topology = ETopology::kPoint; break;
        case RHI::EPrimitiveTopology::kLineList: case RHI::EPrimitiveTopology::kLineStrip: legacy_topology = ETopology::kLine; break;
        case RHI::EPrimitiveTopology::kTriangleList: legacy_topology = ETopology::kTriangle; break;
        case RHI::EPrimitiveTopology::kTriangleStrip: legacy_topology = ETopology::kTriangleStrip; break;
        default: throw std::invalid_argument("Patch or invalid topology requires an unsupported tessellation adapter");
        }
        _current_primitive_topology = topology;
        if (legacy_topology == _current_topology) return;
        _current_topology = legacy_topology;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kTopologyChanged);
    }

    void CommandRecordingContext::ConfigureBlendState(const u8 &hash)
    {
        if (hash == _blend_state.Hash()) return;
        _blend_state = BlendState::_s_hash_obj.Get(hash);
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kBlendStateChanged);
    }

    void CommandRecordingContext::ConfigureRasterizerState(const u8 &hash)
    {
        if (hash == _raster_state.Hash()) return;
        _raster_state = RasterizerState::_s_hash_obj.Get(hash);
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kRasterizerStateChanged);
    }

    void CommandRecordingContext::ConfigureDepthStencilState(const u8 &hash)
    {
        if (hash == _depth_stencil_state.Hash()) return;
        _depth_stencil_state = DepthStencilState::_s_hash_obj.Get(hash);
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kDepthStencilStateChanged);
    }

    void CommandRecordingContext::SetRenderTargetState(EALGFormat color_format, EALGFormat depth_format, u8 color_rt_id)
    {
        if (color_rt_id >= 8) throw std::out_of_range("Graphics render target slot");
        const u8 count = color_format == EALGFormat::kALGFormatUNKOWN ? 0 : static_cast<u8>(color_rt_id + 1);
        if (_render_target_state._color_rt[color_rt_id] == color_format &&
            _render_target_state._color_rt_num == count && _render_target_state._depth_rt == depth_format) return;
        _render_target_state._color_rt[color_rt_id] = color_format;
        _render_target_state._color_rt_num = count;
        _render_target_state._depth_rt = depth_format;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kRenderTargetStateChanged);
    }

    void CommandRecordingContext::SetRenderTargetState(EALGFormat color_format, u8 color_rt_id)
    {
        SetRenderTargetState(color_format, _render_target_state._depth_rt, color_rt_id);
    }

    void CommandRecordingContext::ResetRenderTargetState()
    {
        if (_render_target_state._color_rt_num == 0 &&
            _render_target_state._depth_rt == EALGFormat::kALGFormatUNKOWN) return;
        _render_target_state._color_rt_num = 0;
        for (auto &format : _render_target_state._color_rt) format = EALGFormat::kALGFormatUNKOWN;
        _render_target_state._depth_rt = EALGFormat::kALGFormatUNKOWN;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kRenderTargetStateChanged);
    }
#pragma endregion

    //------------------------------------------------------------------------------GraphicsPipelineStateMgr---------------------------------------------------------------------------------
}// namespace Ailu::Render
