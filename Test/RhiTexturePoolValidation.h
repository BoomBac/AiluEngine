#include "Render/GpuResourceRegistry.h"
#include "Render/RenderTexturePool.h"
#pragma once

#include "RhiFramePoolValidation.h"
#include "RhiLegacyRTLeaseValidation.h"

namespace Ailu::Tests
{
    inline void RunTexturePoolValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        u32 checks = 0;
        const auto require = [&checks](bool condition, const char *message) { RequirePool(condition, message); ++checks; };
        const auto retire_local = [](RenderTexturePool &pool)
        {
            const auto leases = pool.SealStandaloneRTs();
            const u64 fence = SubmitLegacyRTPoolFenceForValidation();
            pool.RetireStandaloneRTs(leases, fence);
            return fence;
        };
        TextureDesc first_desc(11u, 7u, ERenderTargetFormat::kRGBAFloat);
        TextureDesc second_desc(13u, 9u, ERenderTargetFormat::kRGBAFloat);
        const auto first_key = MakeTextureCreateDesc(first_desc)._key;
        const auto second_key = MakeTextureCreateDesc(second_desc)._key;
        const RTHash forced_hash(17u);
        RenderTexturePool collision_pool;
        auto first = RenderTexture::Create(first_desc, "TEX-10 forced collision first");
        auto second = RenderTexture::Create(second_desc, "TEX-10 forced collision second");
        const auto first_registry = first->Handle(), second_registry = second->Handle();
        const auto first_id = collision_pool.Add(forced_hash, first_key, first);
        const auto second_id = collision_pool.Add(forced_hash, second_key, second);
        collision_pool.ReleaseRT(RTHandle(first_id));
        require(!collision_pool.GetByIDHash(forced_hash, second_key), "A forced hash collision reused the wrong physical texture");
        require(!collision_pool.GetByIDHash(forced_hash, first_key), "Released texture was reused before its explicit last-use submission");
        context.WaitForFence(retire_local(collision_pool));
        const auto first_reused = collision_pool.GetByIDHash(forced_hash, first_key);
        require(first_reused && *first_reused != first_id && collision_pool.Get(RTHandle(*first_reused)) == first.get() &&
                    first->Handle() == first_registry, "Completed matching physical texture was not reused under a fresh lease");
        require(collision_pool.Get(RTHandle(first_id)) == nullptr, "Retired first lease still resolved after reacquisition");
        require(!collision_pool.GetByIDHash(forced_hash, first_key), "Active lease was reused");
        const auto second_reused = collision_pool.GetByIDHash(forced_hash, second_key);
        require(second_reused && *second_reused != second_id && collision_pool.Get(RTHandle(*second_reused)) == second.get() &&
                    second->Handle() == second_registry, "Physical equality did not select the matching collision candidate with a fresh lease");
        std::vector<std::pair<ObjectId, RenderTexture *>> growth_entries;
        for (u32 index = 0; index < 24; ++index)
        {
            TextureDesc growth_desc(static_cast<u16>(index + 3), 2u, ERenderTargetFormat::kRGBAFloat);
            auto growth_texture = RenderTexture::Create(growth_desc, "TEX-10 pool growth");
            const auto growth_id = collision_pool.Add(forced_hash, MakeTextureCreateDesc(growth_desc)._key, growth_texture);
            growth_entries.emplace_back(growth_id, growth_texture.get());
        }
        for (const auto &[id, texture] : growth_entries)
            require(collision_pool.Get(RTHandle(id)) == texture, "Pool rehash invalidated an existing lease lookup");
        require(collision_pool.Get(RTHandle(*first_reused)) == first.get(), "Pool growth invalidated the original physical resource lookup");
        context.WaitForFence(retire_local(collision_pool));

        TextureDesc attachment_desc(19u, 5u, ERenderTargetFormat::kRGBAFloat);
        const auto old_handle = RenderTexture::GetTempRT(attachment_desc, "TEX-10 mutable attachment");
        auto *old_attachment = g_pRenderTexturePool->Get(old_handle);
        const auto old_attachment_registry = old_attachment->Handle();
        auto *old_attachment_native = old_attachment->NativeResource().As<ID3D12Resource>();
        RenderTexture::ReleaseTempRT(old_handle);
        context.EndFrame();
        context.WaitForGpu();
        attachment_desc._load = ELoadStoreAction::kNotCare;
        attachment_desc._store = ELoadStoreAction::kNotCare;
        attachment_desc._clear_color = Vector4f(.125f, .25f, .5f, 1.f);
        attachment_desc._clear_depth = .375f;
        attachment_desc._is_readable = !attachment_desc._is_readable;
        const auto new_handle = RenderTexture::GetTempRT(attachment_desc, "TEX-10 attachment updated");
        auto *attachment_texture = g_pRenderTexturePool->Get(new_handle);
        require(old_handle._id != new_handle._id && attachment_texture == old_attachment && attachment_texture->Handle() == old_attachment_registry &&
                    attachment_texture->NativeResource().As<ID3D12Resource>() == old_attachment_native,
                "Attachment metadata changed physical identity or reused the stale lease identity");
        require(g_pRenderTexturePool->Get(old_handle) == nullptr, "Old attachment lease resolved after reacquisition");
        const auto attachment = attachment_texture->GetAttachmentDesc();
        require(attachment._load == attachment_desc._load && attachment._store == attachment_desc._store,
                "Reused texture retained stale attachment load/store actions");
        require(attachment._clear_color == attachment_desc._clear_color && attachment._clear_depth == attachment_desc._clear_depth,
                "Reused texture retained stale attachment clear values");
        require(attachment_texture->Readble() == static_cast<bool>(attachment_desc._is_readable), "Reused texture retained stale CPU readability metadata");
        RenderTexture::ReleaseTempRT(new_handle);
        context.EndFrame();
        context.WaitForGpu();

        TextureDesc gate_desc(23u, 3u, ERenderTargetFormat::kRGBAFloat);
        const auto gate_key = MakeTextureCreateDesc(gate_desc)._key;
        auto gate_texture = RenderTexture::Create(gate_desc, "TEX-10 in-flight temporary");
        const auto gate_registry = gate_texture->Handle();
        auto *gate_native = gate_texture->NativeResource().As<ID3D12Resource>();
        RenderTexturePool gate_pool;
        const auto gate_id = gate_pool.Add(forced_hash, gate_key, gate_texture);
        context.FlushPendingCommands();
        context.WaitForGpu();
        require(gate_native != nullptr, "Gated physical texture has no completed native allocation");
        u64 submitted = 0, blocked_completed = 0, captured_frame = 0;
        {
            QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
            auto command = CommandBufferPool::Get("TEX-10 gated temporary use");
            command->SetRenderTarget(gate_texture.get());
            command->ClearRenderTarget(Color(.25f, .5f, .75f, 1.f));
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
            gate_pool.ReleaseRT(RTHandle(gate_id));
            require(!gate_pool.GetByIDHash(forced_hash, gate_key), "Release request bypassed explicit last-use retirement");
            submitted = retire_local(gate_pool);
            blocked_completed = context.GetFenceValueGPU();
            captured_frame = context.GetFrameCount();
            require(!gate.Expired() && blocked_completed < submitted, "GPU gate did not leave the production submission incomplete");
            require(!gate_pool.GetByIDHash(forced_hash, gate_key), "Temporary texture was reused before its exact completion fence");
            gate_pool.TryCleanUp();
            bool registered = false;
            {
                auto &registry = GpuResourceRegistry::Get();
                GpuResourceRegistry::ReadScope read_scope(registry);
                registered = registry.Resolve(gate_registry) == gate_texture.get();
            }
            require(gate_pool.Size() == 1u && registered && gate_texture->NativeResource().As<ID3D12Resource>() == gate_native,
                    "Pool cleanup removed or replaced an in-flight physical texture");
            bool duplicate_rejected = false;
            try
            {
                gate_pool.ReleaseRT(RTHandle(gate_id));
            }
            catch (const std::logic_error &)
            {
                duplicate_rejected = true;
            }
            require(duplicate_rejected && !gate_pool.GetByIDHash(forced_hash, gate_key), "Duplicate return erased the in-flight completion boundary");
            gate.Release();
            context.WaitForFence(submitted);
            require(!gate.Expired(), "Queue gate watchdog expired");
            const auto gate_reused = gate_pool.GetByIDHash(forced_hash, gate_key);
            require(gate_reused && *gate_reused != gate_id && gate_pool.Get(RTHandle(*gate_reused)) == gate_texture.get() &&
                        gate_texture->Handle() == gate_registry, "Fence-complete physical texture did not receive a fresh reusable lease");
        }
        context.WaitForFence(retire_local(gate_pool));

        TextureDesc ordinary_desc(15u, 9u, ERenderTargetFormat::kRGBAFloat);
        TextureDesc array_desc = ordinary_desc;
        array_desc._dimension = ETextureDimension::kTex2DArray;
        array_desc._array_size = 1u;
        const auto ordinary_key = MakeTextureCreateDesc(ordinary_desc)._key;
        const auto array_key = MakeTextureCreateDesc(array_desc)._key;
        require(RHI::CanonicalTextureEqual(ordinary_key._resource, array_key._resource) && !TexturePoolKeyEqual{}(ordinary_key, array_key),
                "Single-layer array topology remains in pool identity while physical allocation matches");
        require(DefaultTextureViewDesc(ordinary_key)._dimension == RHI::ETextureViewDimension::k2D &&
                    DefaultTextureViewDesc(array_key)._dimension == RHI::ETextureViewDimension::k2DArray,
                "Pool-key topology selects the matching default SRV dimension");
        RenderTexturePool topology_pool;
        auto ordinary_texture = RenderTexture::Create(ordinary_desc, "TEX-10 ordinary 2D topology");
        auto array_texture = RenderTexture::Create(array_desc, "TEX-10 single layer array topology");
        const auto ordinary_registry = ordinary_texture->Handle();
        const auto ordinary_id = topology_pool.Add(forced_hash, ordinary_key, ordinary_texture);
        const auto array_id = topology_pool.Add(forced_hash, array_key, array_texture);
        topology_pool.ReleaseRT(RTHandle(ordinary_id));
        topology_pool.ReleaseRT(RTHandle(array_id));
        context.WaitForFence(retire_local(topology_pool));
        const auto array_reused = topology_pool.GetByIDHash(forced_hash, array_key);
        require(array_reused && topology_pool.Get(RTHandle(*array_reused)) == array_texture.get(),
                "Ordinary 2D pool lease was reused as a single-layer array");
        const auto ordinary_reused = topology_pool.GetByIDHash(forced_hash, ordinary_key);
        require(ordinary_reused && *ordinary_reused != ordinary_id && topology_pool.Get(RTHandle(*ordinary_reused)) == ordinary_texture.get() &&
                    ordinary_texture->Handle() == ordinary_registry, "Matching ordinary topology did not reuse its physical resource under a fresh lease");
        context.WaitForFence(retire_local(topology_pool));
        RenderTexturePool persistent_pool;
        persistent_pool.Register(ordinary_texture.get());
        require(persistent_pool.SealStandaloneRTs().empty(), "Persistent registration was treated as a temporary lease");
        persistent_pool.TryCleanUp();
        const auto persistent_entry = persistent_pool.PersistentRTBegin();
        require(persistent_entry != persistent_pool.PersistentRTEnd() && persistent_entry->first == ordinary_texture->ID() &&
                    persistent_entry->second == ordinary_texture.get(), "Temporary cleanup removed a persistent Object-ID registration");
        persistent_pool.UnRegister(ordinary_texture->ID());

        std::ofstream(directory / "texture-pool-summary.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"forced_hash\":17,\"submitted\":" << submitted
            << ",\"blocked_completed\":" << blocked_completed << ",\"completed\":" << context.GetFenceValueGPU()
            << ",\"frame\":" << captured_frame << ",\"collision_first\":" << first_id << ",\"collision_second\":" << second_id
            << ",\"attachment_reused\":" << new_handle._id << ",\"fresh_lease_preserves_physical_identity\":true}\n";
#else
        throw std::runtime_error("TEXTURE-POOL requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
