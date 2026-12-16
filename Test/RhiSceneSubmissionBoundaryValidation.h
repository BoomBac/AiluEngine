#include "Framework/Interface/ImportSettings.h"
#include "Render/GpuResourceRegistry.h"
#pragma once

#include "RhiFrameTicketValidation.h"
#include "Render/Texture.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Scene/Scene.h"
#include "Assets/Documents/TextureDocuments.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"

namespace Ailu::Tests
{
    struct SceneBoundaryReaderGate
    {
        std::mutex _mutex;
        std::condition_variable _condition;
        bool _entered = false, _released = false;
        std::atomic<bool> _reader_done{false}, _expired{false};
        std::atomic<u32> _destroyed{0u}, _early_destroyed{0u};

        void Open()
        {
            std::lock_guard lock(_mutex);
            _released = true;
            _condition.notify_all();
        }
        bool WaitUntilEntered()
        {
            std::unique_lock lock(_mutex);
            return _condition.wait_for(lock, std::chrono::seconds(5), [this] { return _entered; });
        }
        void Read(SceneManagement::Scene *borrowed, ObjectId expected_id)
        {
            std::unique_lock lock(_mutex);
            _entered = true;
            _condition.notify_all();
            if (!_condition.wait_for(lock, std::chrono::seconds(5), [this] { return _released; }))
            {
                _expired.store(true);
                throw std::runtime_error("Scene boundary reader gate timed out");
            }
            if (borrowed != nullptr)
                RequirePool(borrowed->ID() == expected_id && borrowed->SceneRoot() != ECS::kInvalidEntity,
                            "Scene owner changed or was destroyed while its admitted reader was pending");
            _reader_done.store(true, std::memory_order_release);
        }
    };

    struct SceneBoundaryReaderRelease
    {
        Ref<SceneBoundaryReaderGate> _gate;
        ~SceneBoundaryReaderRelease() { _gate->Open(); }
    };

    inline void RunSceneAssetSubmissionBoundaryValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &resources = AssetSystem::Get();
        auto *device = static_cast<RHI::DX12::D3DContext &>(context).GetDevice();
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        const String uri = "project://M3AssetBoundary/texture.alasset";
        const auto document_path = std::filesystem::absolute(AssetSystem::GetResSysPath(uri)).lexically_normal();
        const auto relative = document_path.lexically_relative(std::filesystem::absolute(directory).lexically_normal());
        RequirePool(!relative.empty() && !relative.is_absolute() && *relative.begin() != "..",
                    "Asset boundary fixture must remain inside this native test's isolated artifact project");
        const auto source_path = document_path.parent_path() / "known.tga";
        RequirePool(!std::filesystem::exists(document_path) && !std::filesystem::exists(source_path), "Asset boundary fixture path already exists");
        std::filesystem::create_directories(document_path.parent_path());
        constexpr std::array<u8, 4u> kFirst{17u, 34u, 51u, 255u}, kSecond{85u, 119u, 153u, 255u};
        const auto write_source = [&](const std::array<u8, 4u> &rgba)
        {
            std::array<u8, 34u> tga{};
            tga[2] = 2u;
            tga[12] = tga[14] = 2u;
            tga[16] = 32u;
            tga[17] = 0x28u;
            for (u32 pixel = 0u; pixel < 4u; ++pixel)
            {
                const u32 offset = 18u + pixel * 4u;
                tga[offset] = rgba[2];
                tga[offset + 1u] = rgba[1];
                tga[offset + 2u] = rgba[0];
                tga[offset + 3u] = rgba[3];
            }
            std::ofstream output(source_path, std::ios::binary | std::ios::trunc);
            output.write(reinterpret_cast<const char *>(tga.data()), tga.size());
            RequirePool(output.good(), "Asset boundary TGA source write failed");
        };
        const auto check_pixels = [&](const Ref<Texture2D> &texture, const std::array<u8, 4u> &expected)
        {
            auto *source = texture->NativeResource().As<ID3D12Resource>();
            const auto desc = source->GetDesc();
            RequirePool(desc.Width == 2u && desc.Height == 2u && desc.MipLevels == 1u && desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM,
                        "Asset boundary import changed the independent uncompressed linear pixel oracle");
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows = 0u;
            UINT64 row_bytes = 0u, total = 0u;
            device->GetCopyableFootprints(&desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &total);
            const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
            const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(total);
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                        nullptr, IID_PPV_ARGS(&readback))), "Asset boundary pixel readback allocation failed");
            auto commands = RHICommandBufferPool::Get("M3 asset exact native pixel oracle");
            try
            {
                texture->RequireState(commands.get(), EResourceState::kCopySource);
                auto *native = static_cast<RHI::DX12::D3DCommandBuffer *>(commands.get());
                native->RetainResource(source);
                native->RetainResource(readback.Get());
                D3D12_TEXTURE_COPY_LOCATION from{}, to{};
                from.pResource = source;
                from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                to.pResource = readback.Get();
                to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                to.PlacedFootprint = footprint;
                native->NativeCmdList()->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
                const u64 fence = context.ExecuteRHICommandBuffers({commands.get()});
                context.WaitForFence(fence);
                const D3D12_RANGE range{0u, static_cast<SIZE_T>(total)}, no_write{0u, 0u};
                u8 *mapped = nullptr;
                RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&mapped))), "Asset boundary readback Map failed");
                bool matches = true;
                for (u32 y = 0u; y < 2u; ++y)
                {
                    for (u32 x = 0u; x < 2u; ++x)
                    {
                        for (u32 channel = 0u; channel < 4u; ++channel)
                            matches &= mapped[footprint.Offset + u64(y) * footprint.Footprint.RowPitch + x * 4u + channel] == expected[channel];
                    }
                }
                readback->Unmap(0u, &no_write);
                RequirePool(matches, "Asset boundary old/new native pixels differ from independent source RGBA bytes");
                RHICommandBufferPool::Release(commands);
            }
            catch (...)
            {
                RHICommandBufferPool::Release(commands);
                throw;
            }
        };
        write_source(kFirst);
        Texture2DAssetDocument document;
        document._header._guid = Guid::Generate().ToString();
        document._header._asset_type = Texture2D::StaticType()->FullName();
        document._header._asset_name = "M3 isolated asset replacement";
        document._file = "known.tga";
        document._import_setting._content = ETextureContent::kData;
        document._import_setting._is_srgb = false;
        document._import_setting._generate_mipmap = false;
        document._import_setting._compression = ETextureCompression::kNone;
        JsonArchive archive;
        for (const auto &property : document.GetType()->GetProperties())
            property.Serialize(&document, archive);
        RequirePool(archive.Save(document_path), "Asset boundary document save failed");
        const auto registration = resources.Authoring().RegisterDocument(uri, Texture2D::StaticType());
        RequirePool(registration._success, "Asset boundary project texture registration failed");
        const auto guid = registration._guid;
        AssetLoadTicket reload;
        Vector<Ref<SceneBoundaryReaderGate>> readers;
        Ref<Texture2D> old_owner, new_owner;
        const auto enqueue_reader = [&]
        {
            auto reader = MakeRef<SceneBoundaryReaderGate>();
            readers.push_back(reader);
            auto commands = CommandBufferPool::Get("M3 asset delayed admitted reader");
            commands->RecordNativeCallback([reader](RHICommandBuffer *) { reader->Read(nullptr, 0u); });
            context.ExecuteCommandBuffer(commands);
            CommandBufferPool::Release(commands);
            RequirePool(reader->WaitUntilEntered(), "Asset boundary native reader did not enter");
            return reader;
        };
        try
        {
            old_owner = resources.LoadSnapshot<Texture2D>(guid);
            RequirePool(old_owner != nullptr && old_owner->IsReady(), "Asset boundary initial texture load was not GPU ready");
            auto handle = resources.GetHandle<Texture2D>(guid);
            RequirePool(handle.IsValid() && handle.ResolveMutableSnapshot() == old_owner,
                        "Asset boundary typed handle does not resolve the loaded exact texture owner");
            const u64 old_revision = handle.GetRevision(), old_id = old_owner->ID();
            const auto old_gpu = old_owner->Handle();
            auto *old_native = old_owner->NativeResource().As<ID3D12Resource>();
            check_pixels(old_owner, kFirst);
            write_source(kSecond);
            app.SetMultiThreadRendering(true);
            auto ticket = BeginTicketFrameForValidation();
            auto reader = enqueue_reader();
            const auto before = resources.LoadDiagnostics();
            reload = resources.RequestReload(guid, true, EAssetUpdateReason::kManualReimport);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (resources.LoadDiagnostics()._native_decode_prepares == before._native_decode_prepares)
            {
                resources.Tick(0.0f);
                RequirePool(!resources.QueryLoad(reload).IsTerminal() && std::chrono::steady_clock::now() < deadline,
                            "Asset reload failed or source preparation did not reach the blocked integration boundary");
                std::this_thread::yield();
            }
            // Collect installs the completed payload before increasing these counters; this is not a background-start signal.
            RequirePool(resources.LoadDiagnostics()._texture_worker_prepares > before._texture_worker_prepares,
                        "Asset reload reached native-decode completion without a completed texture payload");
            RequirePool(handle.ResolveMutableSnapshot() == old_owner && handle.GetRevision() == old_revision && !reader->_reader_done.load(),
                        "Unsealed asset replacement changed its published owner before the render boundary");
            context.EndFrame();
            context.SealSubmissionFrame();
            std::atomic<bool> entering{false}, returned{false}, held{false};
            std::jthread release_reload([&]
            {
                while (!entering.load(std::memory_order_acquire))
                    std::this_thread::yield();
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
                while (std::chrono::steady_clock::now() < until)
                    std::this_thread::yield();
                held.store(!returned.load() && handle.GetRevision() == old_revision && handle.ResolveMutableSnapshot() == old_owner);
                reader->Open();
            });
            entering.store(true, std::memory_order_release);
            resources.Tick(0.0f);
            returned.store(true, std::memory_order_release);
            release_reload.join();
            RequirePool(held.load() && reader->_reader_done.load() && !reader->_expired.load() &&
                            FrameResourceManager::Get().CaptureSlotState(ticket)._cpu_complete,
                        "Asset replacement did not join the sealed admitted reader before integration");
            auto status = resources.WaitLoad(reload);
            RequirePool(status._state == EAssetRequestState::kReady, "Asset source reimport failed after its safe boundary");
            new_owner = std::dynamic_pointer_cast<Texture2D>(status._object);
            status._object.reset();
            resources.ReleaseLoad(reload);
            reload = {};
            const u64 new_revision = handle.GetRevision(), new_id = new_owner ? new_owner->ID() : 0u;
            RequirePool(new_owner && new_owner != old_owner && new_id != old_id && new_revision > old_revision &&
                            new_owner->NativeResource().As<ID3D12Resource>() != old_native && old_owner->Handle() == old_gpu,
                        "Asset replacement did not publish a distinct concrete/native owner at a newer snapshot revision");
            check_pixels(old_owner, kFirst);
            check_pixels(new_owner, kSecond);
            ticket = BeginTicketFrameForValidation();
            reader = enqueue_reader();
            resources.Unregister(guid);
            RequirePool(handle.IsValid() && handle.ResolveMutableSnapshot() == new_owner, "Unsealed unregister revoked the queued asset identity");
            context.EndFrame();
            context.SealSubmissionFrame();
            entering.store(false, std::memory_order_relaxed);
            returned.store(false, std::memory_order_relaxed);
            held.store(false, std::memory_order_relaxed);
            std::jthread release_unregister([&]
            {
                while (!entering.load(std::memory_order_acquire))
                    std::this_thread::yield();
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
                while (std::chrono::steady_clock::now() < until)
                    std::this_thread::yield();
                held.store(!returned.load() && handle.IsValid() && handle.ResolveMutableSnapshot() == new_owner);
                reader->Open();
            });
            entering.store(true, std::memory_order_release);
            resources.Tick(0.0f);
            returned.store(true, std::memory_order_release);
            release_unregister.join();
            RequirePool(held.load() && reader->_reader_done.load() && !reader->_expired.load() &&
                            !handle.IsValid() && !resources.Database().Find(guid),
                        "Queued unregister did not join its reader and revoke the isolated project identity");
            const auto new_gpu = new_owner->Handle();
            Weak<Texture2D> old_weak = old_owner, new_weak = new_owner;
            old_owner.reset();
            new_owner.reset();
            StopRenderWorkerForValidation(app, context);
            context.EndFrame();
            context.WaitForGpu();
            context.CollectDeferredGpuResources();
            auto &registry = GpuResourceRegistry::Get();
            GpuResourceRegistry::ReadScope read_scope(registry);
            RequirePool(old_weak.expired() && new_weak.expired() && registry.Resolve(old_gpu) == nullptr && registry.Resolve(new_gpu) == nullptr,
                        "Asset boundary concrete owners or GPU generations survived drained unregister retirement");
            std::ofstream(directory / "asset-submission-boundary.json")
                << "{\"passed\":true,\"public_api\":\"LoadSnapshot/RequestReload(force)/Unregister\",\"old_revision\":" << old_revision
                << ",\"new_revision\":" << new_revision << ",\"old_owner_id\":" << old_id << ",\"new_owner_id\":" << new_id
                << ",\"native_pixel_values_checked\":48,\"unsealed_preserved_current\":true,\"sealed_reader_joined\":true,"
                   "\"old_pixels_preserved\":true,\"new_source_pixels_published\":true,\"unregister_retired\":true}\n";
        }
        catch (...)
        {
            for (const auto &reader : readers)
                reader->Open();
            StopRenderWorkerForValidation(app, context);
            if (reload)
                resources.ReleaseLoad(reload);
            resources.Unregister(guid, true);
            context.WaitForGpu();
            throw;
        }
    }
    inline void RunSceneSubmissionBoundaryValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        using namespace SceneManagement;
        auto &context = GraphicsContext::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        auto &manager = SceneMgr::Get();
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        RequirePool(!manager.IsTemporaryScene() && !manager.IsPlaying() && !manager.IsSimulating(),
                    "Scene boundary fixture requires an ordinary editing baseline");
        auto *previous_scene = manager.ActiveScene();
        auto *previous_pipeline = RenderPipeline::Instance();
        auto *previous_active = FrameResource::Active();
        auto *previous_main = Camera::sMain;
        auto *previous_current = Camera::sCurrent;
        auto *previous_camera_scene = Camera::sScene;
        Scope<RenderPipeline> owned_pipeline;
        if (previous_pipeline == nullptr)
        {
            owned_pipeline = MakeScope<RenderPipeline>();
            RenderPipeline::Register(owned_pipeline.get());
        }
        bool restored = false;
        const auto restore = [&]
        {
            if (restored)
                return;
            StopRenderWorkerForValidation(app, context);
            // Replay any queued fixture operation only after abort/drain, then restore the original editing scene.
            manager.FixedUpdate(0.0f);
            manager.ExitPlayMode();
            manager.ExitSimulateMode();
            manager.CloseTemporaryScene();
            manager.ReleaseRetiredRuntimeScene();
            context.WaitForGpu();
            Camera::sMain = previous_main;
            Camera::sCurrent = previous_current;
            Camera::sScene = previous_camera_scene;
            FrameResource::SetActive(previous_active);
            if (owned_pipeline)
            {
                RenderPipeline::Register(previous_pipeline);
                owned_pipeline.reset();
            }
            restored = true;
        };
        u32 checks = 0u;
        const auto check = [&checks](bool condition, const char *message)
        {
            RequirePool(condition, message);
            ++checks;
        };
        try
        {
            manager.ReleaseRetiredRuntimeScene();
            auto initial = MakeRef<Scene>("M3 unsealed Scene mutation", false);
            auto replacement = MakeRef<Scene>("M3 deferred Scene replacement", false);
            manager.OpenTemporaryScene(initial);
            app.SetMultiThreadRendering(true);
            auto ticket = BeginTicketFrameForValidation();
            const u64 edit_revision = initial->EditRevision(), structure_revision = initial->StructureRevision();
            check(!initial->BeginEntityMutation() && initial->EditRevision() == edit_revision &&
                      initial->StructureRevision() == structure_revision, "Unsealed Scene mutation changed transaction/revision state");
            manager.EnterPlayMode();
            manager.OpenTemporaryScene(replacement);
            check(manager.ActiveScene() == initial.get() && !manager.IsPlaying() && !manager.IsSimulating(),
                  "Unsealed play/Scene switch changed owner state before its deferred boundary");
            FinishTicketFrameForValidation(ticket);
            manager.FixedUpdate(0.0f);
            check(manager.ActiveScene() == replacement.get() && !manager.IsPlaying(), "Deferred play/Scene switch did not replay after CPU completion");
            check(replacement->BeginEntityMutation(), "Joined Scene remained permanently blocked from a new mutation transaction");
            replacement->EndEntityMutation(false);

            ticket = BeginTicketFrameForValidation();
            manager.EnterSimulateMode();
            check(!manager.IsSimulating() && manager.ActiveScene() == replacement.get(), "Unsealed simulation start changed the active Scene");
            FinishTicketFrameForValidation(ticket);
            manager.FixedUpdate(0.0f);
            check(manager.IsSimulating(), "Deferred simulation start was lost");
            ticket = BeginTicketFrameForValidation();
            manager.ExitSimulateMode();
            check(manager.IsSimulating() && manager.ActiveScene() == replacement.get(), "Unsealed simulation stop changed live state");
            FinishTicketFrameForValidation(ticket);
            manager.FixedUpdate(0.0f);
            check(!manager.IsSimulating(), "Deferred simulation stop was lost");

            manager.EnterPlayMode();
            auto *runtime_scene = manager.ActiveScene();
            check(manager.IsPlaying() && runtime_scene != replacement.get(), "Scene play fixture did not create an independent runtime instance");
            ticket = BeginTicketFrameForValidation();
            manager.ExitPlayMode();
            manager.CloseTemporaryScene();
            check(manager.IsPlaying() && manager.ActiveScene() == runtime_scene && manager.IsTemporaryScene(),
                  "Unsealed play stop/temporary close mutated runtime owners");
            FinishTicketFrameForValidation(ticket);
            manager.FixedUpdate(0.0f);
            check(!manager.IsPlaying() && !manager.IsTemporaryScene() && manager.ActiveScene() == previous_scene,
                  "Deferred play stop/temporary close did not restore the original Scene");
            manager.ReleaseRetiredRuntimeScene();
            initial.reset();
            replacement.reset();

            // Empty retired-list cleanup must return even when a sealed backend reader cannot finish yet.
            auto empty_gate = MakeRef<SceneBoundaryReaderGate>();
            SceneBoundaryReaderRelease release_empty{empty_gate};
            ticket = BeginTicketFrameForValidation();
            auto commands = CommandBufferPool::Get("M3 empty Scene retirement does not drain");
            commands->RecordNativeCallback([empty_gate](RHICommandBuffer *) { empty_gate->Read(nullptr, 0u); });
            context.ExecuteCommandBuffer(commands);
            CommandBufferPool::Release(commands);
            check(empty_gate->WaitUntilEntered(), "Empty-retirement reader did not start before sealing");
            context.EndFrame();
            context.SealSubmissionFrame();
            manager.ReleaseRetiredRuntimeScene();
            check(!empty_gate->_reader_done.load() && !empty_gate->_expired.load(), "Empty retired-list cleanup drained an unrelated pending frame");
            empty_gate->Open();
            context.WaitForSubmissionFrame();
            check(empty_gate->_reader_done.load(), "Empty-retirement reader did not finish after release");
            context.WaitForGpu();

            // Deliberately borrow a Scene already retained by the retired list; only the list owns its destruction.
            auto retired_gate = MakeRef<SceneBoundaryReaderGate>();
            SceneBoundaryReaderRelease release_retired{retired_gate};
            Ref<Scene> retired(new Scene("M3 retired Scene raw reader", false), [retired_gate](Scene *scene)
            {
                if (!retired_gate->_reader_done.load(std::memory_order_acquire))
                    ++retired_gate->_early_destroyed;
                delete scene;
                ++retired_gate->_destroyed;
            });
            auto *borrowed = retired.get();
            const auto borrowed_id = borrowed->ID();
            manager.OpenTemporaryScene(retired);
            manager.CloseTemporaryScene();
            retired.reset();
            check(retired_gate->_destroyed.load() == 0u, "Retired Scene was not retained before its reader was admitted");
            QueueGate gpu_gate(native.GetDevice(), native.GetValidationQueue());
            ticket = BeginTicketFrameForValidation();
            commands = CommandBufferPool::Get("M3 retired Scene delayed admitted reader");
            commands->RecordNativeCallback([retired_gate, borrowed, borrowed_id](RHICommandBuffer *) { retired_gate->Read(borrowed, borrowed_id); });
            context.ExecuteCommandBuffer(commands);
            CommandBufferPool::Release(commands);
            check(retired_gate->WaitUntilEntered(), "Retired Scene reader did not start before sealing");
            manager.ReleaseRetiredRuntimeScene();
            check(retired_gate->_destroyed.load() == 0u && !retired_gate->_reader_done.load(),
                  "Unsealed retired-list release destroyed a borrowed Scene");
            context.EndFrame();
            context.SealSubmissionFrame();
            std::atomic<bool> entering_boundary{false}, returned_boundary{false}, held_during_boundary{false};
            std::jthread release_reader([&]
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                while (!entering_boundary.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::yield();
                const auto hold_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
                while (std::chrono::steady_clock::now() < hold_until)
                    std::this_thread::yield();
                held_during_boundary.store(entering_boundary.load() && !returned_boundary.load() && retired_gate->_destroyed.load() == 0u);
                retired_gate->Open();
            });
            entering_boundary.store(true, std::memory_order_release);
            manager.ReleaseRetiredRuntimeScene();
            returned_boundary.store(true, std::memory_order_release);
            release_reader.join();
            const auto completed = FrameResourceManager::Get().CaptureSlotState(ticket);
            check(held_during_boundary.load() && retired_gate->_reader_done.load() && retired_gate->_destroyed.load() == 1u &&
                      retired_gate->_early_destroyed.load() == 0u && !retired_gate->_expired.load(),
                  "Retired Scene destruction did not follow the exact admitted reader CPU completion");
            check(completed._cpu_complete && completed._submitted_fence != 0u && !gpu_gate.Expired() &&
                      context.GetFenceValueGPU() < completed._submitted_fence, "Scene CPU boundary unexpectedly waited for GPU idle");
            gpu_gate.Release();
            context.WaitForFence(completed._submitted_fence);
            restore();
            check(manager.ActiveScene() == previous_scene, "Scene boundary fixture failed to restore its original owner");
            RunSceneAssetSubmissionBoundaryValidation(app, directory);
            std::ofstream(directory / "scene-submission-boundary.json")
                << "{\"passed\":true,\"checks\":" << checks << ",\"deferred_mode_frames\":4,\"empty_retirement_no_drain\":true,"
                   "\"retired_scene_destroyed_after_reader\":true,\"cpu_boundary_returned_before_gpu\":true,\"terminal_fence\":"
                << completed._submitted_fence << "}\n";
        }
        catch (...)
        {
            restore();
            throw;
        }
    }
}
