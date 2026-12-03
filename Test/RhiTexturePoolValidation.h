#pragma once

#include "RhiFramePoolValidation.h"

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
        TextureDesc first_desc(11u, 7u, ERenderTargetFormat::kRGBAFloat);
        TextureDesc second_desc(13u, 9u, ERenderTargetFormat::kRGBAFloat);
        const auto first_request = MakeTextureCreateDesc(first_desc);
        const auto second_request = MakeTextureCreateDesc(second_desc);
        const auto first_key = first_request._key;
        const auto second_key = second_request._key;
        const RTHash forced_hash(17u);
        RenderTexturePool collision_pool;
        auto first = RenderTexture::Create(first_desc, "TEX-10 forced collision first");
        auto second = RenderTexture::Create(second_desc, "TEX-10 forced collision second");
        const auto first_id = collision_pool.Add(forced_hash, first_key, first);
        const auto second_id = collision_pool.Add(forced_hash, second_key, second);
        collision_pool.ReleaseRT(RTHandle(first_id));
        require(!collision_pool.GetByIDHash(forced_hash, second_key), "A forced hash collision reused the wrong physical texture");
        require(!collision_pool.GetByIDHash(forced_hash, first_key), "Released texture was reused before its frame's final submission");
        context.EndFrame();
        context.WaitForGpu();
        auto reused = collision_pool.GetByIDHash(forced_hash, first_key);
        require(reused && *reused == first_id, "Completed matching physical texture was not reused");
        require(!collision_pool.GetByIDHash(forced_hash, first_key), "Active lease was reused");
        collision_pool.ReleaseRT(RTHandle(second_id));
        context.EndFrame();
        context.WaitForGpu();
        reused = collision_pool.GetByIDHash(forced_hash, second_key);
        require(reused && *reused == second_id, "Complete physical equality did not select the matching collision candidate");
        std::vector<std::pair<ObjectId, RenderTexture *>> growth_entries;
        for (u32 index = 0; index < 24; ++index)
        {
            TextureDesc growth_desc(static_cast<u16>(index + 3), 2u, ERenderTargetFormat::kRGBAFloat);
            auto growth_texture = RenderTexture::Create(growth_desc, "TEX-10 pool growth");
            const auto growth_id = collision_pool.Add(forced_hash, MakeTextureCreateDesc(growth_desc)._key, growth_texture);
            growth_entries.emplace_back(growth_id, growth_texture.get());
        }
        for (const auto &[id, texture] : growth_entries)
            require(collision_pool.Get(RTHandle(id)) == texture, "Pool rehash invalidated an existing ID lookup");
        require(collision_pool.Get(RTHandle(first_id)) == first.get(), "Pool growth invalidated the original ID lookup");

        TextureDesc attachment_desc(19u, 5u, ERenderTargetFormat::kRGBAFloat);
        const auto old_handle = RenderTexture::GetTempRT(attachment_desc, "TEX-10 mutable attachment");
        RenderTexture::ReleaseTempRT(old_handle);
        context.EndFrame();
        context.WaitForGpu();
        attachment_desc._load = ELoadStoreAction::kNotCare;
        attachment_desc._store = ELoadStoreAction::kNotCare;
        attachment_desc._clear_color = Vector4f(.125f, .25f, .5f, 1.f);
        attachment_desc._clear_depth = .375f;
        attachment_desc._is_readable = !attachment_desc._is_readable;
        const auto new_handle = RenderTexture::GetTempRT(attachment_desc, "TEX-10 attachment updated");
        require(old_handle._id == new_handle._id, "Attachment clear/load/store changed the physical pool identity");
        auto *attachment_texture = g_pRenderTexturePool->Get(new_handle);
        const auto attachment = attachment_texture->GetAttachmentDesc();
        require(attachment._load == attachment_desc._load && attachment._store == attachment_desc._store,
                "Reused texture retained stale attachment load/store actions");
        require(attachment._clear_color == attachment_desc._clear_color && attachment._clear_depth == attachment_desc._clear_depth,
                "Reused texture retained stale attachment clear values");
        require(attachment_texture->Readble() == static_cast<bool>(attachment_desc._is_readable), "Reused texture retained stale CPU readability metadata");
        RenderTexture::ReleaseTempRT(new_handle);
        context.EndFrame();
        context.WaitForGpu();

        // Allocation/upload is completed before blocking the production queue. The gate only controls GPU completion.
        TextureDesc gate_desc(23u, 3u, ERenderTargetFormat::kRGBAFloat);
        const auto gate_key = MakeTextureCreateDesc(gate_desc)._key;
        auto gate_texture = RenderTexture::Create(gate_desc, "TEX-10 in-flight temporary");
        RenderTexturePool gate_pool;
        const auto gate_id = gate_pool.Add(forced_hash, gate_key, gate_texture);
        context.EndFrame();
        context.WaitForGpu();
        u64 submitted = 0, blocked_completed = 0, captured_frame = 0;
        {
            QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
            auto command = CommandBufferPool::Get("TEX-10 gated temporary use");
            command->SetRenderTarget(gate_texture.get());
            command->ClearRenderTarget(Color(.25f, .5f, .75f, 1.f));
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
            gate_pool.ReleaseRT(RTHandle(gate_id));
            require(!gate_pool.GetByIDHash(forced_hash, gate_key), "Same-frame release bypassed the final-submission boundary");
            context.EndFrame();
            submitted = context.GetFenceValueCPU();
            blocked_completed = context.GetFenceValueGPU();
            captured_frame = context.GetFrameCount();
            require(!gate.Expired() && blocked_completed < submitted, "GPU gate did not leave the production submission incomplete");
            require(!gate_pool.GetByIDHash(forced_hash, gate_key), "Temporary texture was reused before its actual completion fence");
            gate_pool.TryCleanUp();
            require(gate_pool.Get(RTHandle(gate_id)) == gate_texture.get(), "Pool cleanup removed an in-flight temporary texture");
            // Repeated release must not overwrite the pending completion boundary.
            gate_pool.ReleaseRT(RTHandle(gate_id));
            gate_pool.RelesaeUnusedRT();
            require(!gate_pool.GetByIDHash(forced_hash, gate_key), "Repeated release erased the in-flight completion boundary");
            gate.Release();
            context.WaitForFence(submitted);
            require(!gate.Expired(), "Queue gate watchdog expired");
            reused = gate_pool.GetByIDHash(forced_hash, gate_key);
            require(reused && *reused == gate_id, "Fence-complete temporary texture was not reusable");
        }
        context.WaitForGpu();

        TextureDesc ordinary_desc(15u, 9u, ERenderTargetFormat::kRGBAFloat);
        TextureDesc array_desc = ordinary_desc;
        array_desc._dimension = ETextureDimension::kTex2DArray;
        array_desc._array_size = 1u;
        const auto ordinary_key = MakeTextureCreateDesc(ordinary_desc)._key;
        const auto array_key = MakeTextureCreateDesc(array_desc)._key;
        require(RHI::CanonicalTextureEqual(ordinary_key._resource, array_key._resource) &&
                    !TexturePoolKeyEqual{}(ordinary_key, array_key),
                "Single-layer array topology remains in pool identity while physical allocation matches");
        require(Render::DefaultTextureViewDesc(ordinary_key)._dimension == RHI::ETextureViewDimension::k2D &&
                    Render::DefaultTextureViewDesc(array_key)._dimension == RHI::ETextureViewDimension::k2DArray,
                "Pool-key topology selects the matching default SRV dimension");
        RenderTexturePool topology_pool;
        auto ordinary_texture = RenderTexture::Create(ordinary_desc, "TEX-10 ordinary 2D topology");
        auto array_texture = RenderTexture::Create(array_desc, "TEX-10 single layer array topology");
        const auto ordinary_id = topology_pool.Add(forced_hash, ordinary_key, ordinary_texture);
        const auto array_id = topology_pool.Add(forced_hash, array_key, array_texture);
        topology_pool.ReleaseRT(RTHandle(ordinary_id));
        context.EndFrame();
        context.WaitForGpu();
        require(!topology_pool.GetByIDHash(forced_hash, array_key), "Ordinary 2D pool lease was reused as a single-layer array");
        const auto ordinary_reused = topology_pool.GetByIDHash(forced_hash, ordinary_key);
        require(ordinary_reused && *ordinary_reused == ordinary_id, "Matching ordinary 2D topology did not reuse its lease");
        topology_pool.ReleaseRT(RTHandle(ordinary_id));
        topology_pool.ReleaseRT(RTHandle(array_id));
        context.EndFrame();
        context.WaitForGpu();

        std::ofstream(directory / "texture-pool-summary.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"forced_hash\":17,\"submitted\":" << submitted
            << ",\"blocked_completed\":" << blocked_completed << ",\"completed\":" << context.GetFenceValueGPU()
            << ",\"frame\":" << captured_frame << ",\"collision_first\":" << first_id << ",\"collision_second\":" << second_id
            << ",\"attachment_reused\":" << new_handle._id << "}\n";
#else
        throw std::runtime_error("TEXTURE-POOL requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
