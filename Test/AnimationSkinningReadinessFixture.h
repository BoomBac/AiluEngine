#include "Render/RenderingData.h"
#pragma once

#include "Animation/SkinningSystem.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Render/Camera.h"
#include "Render/GraphicsContext.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/Shader.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace Ailu::Tests
{
    // Real GPU/readback fixture; it does not certify raster visibility in an ordinary Scene.
    class AnimationSkinningReadinessFixture
    {
    public:
        AnimationSkinningReadinessFixture(Render::SkeletonMesh &mesh, Render::Camera &camera, const std::filesystem::path &output)
            : _mesh(mesh), _camera(camera), _observations(output / "skinning-readiness.csv")
        {
            _observations << "case,check,result\n";
            _pose = _owner.CreatePoseHandle();
            _pending_pose = _owner.CreatePoseHandle();
        }

        ~AnimationSkinningReadinessFixture()
        {
            try { Restore(); }
            catch (const std::exception &error) { std::cerr << "Skinning fixture restore failed: " << error.what() << '\n'; }
        }

        bool Step()
        {
            try
            {
                Require(++_frames <= 240u, "bounded-real-application-frame-progress");
                if (!_initialized)
                    Initialize();
                g_engine_config._enable_compute_skinning = true;
                if (_case == 0u)
                {
                    Require(!_owner.BeginFrame(), "native-deferred-shader-selects-existing-cpu-fallback");
                    const auto palette = Palette(.25f, 1.f);
                    _owner.Submit(&_mesh, palette, 4u, kEntity);
                    _owner.WaitFor();
                    CheckOutput(_mesh, .25f, 1.f, .25f, 1.f);
                }
                else if (_case == 3u)
                {
                    g_engine_config._enable_compute_skinning = false;
                    Require(!_owner.BeginFrame(), "explicit-cpu-mode-enters-existing-cpu-path");
                    const auto palette = Palette(.25f, 1.f);
                    _owner.Submit(&_mesh, palette, 4u, kEntity);
                    _owner.WaitFor();
                    const auto previous = ExpectedPrevious(_mesh, .25f, 1.f);
                    CheckOutput(_mesh, .25f, 1.f, previous.first, previous.second);
                }
                else if (_case == 8u)
                {
                    if (!BeginGpu())
                        return true;
                    const auto pending_palette = Palette(1.125f, 1.f);
                    _owner.UploadPose(_pending_pose, std::span<const Matrix4x4f>(pending_palette.data(), pending_palette.size()));
                    auto &context = static_cast<RHI::DX12::D3DContext &>(Render::GraphicsContext::Get());
                    struct QueueGate
                    {
                        Microsoft::WRL::ComPtr<ID3D12Fence> _fence;
                        ~QueueGate()
                        {
                            if (_fence)
                                _fence->Signal(1u);
                        }
                    } gate;
                    Require(SUCCEEDED(context.GetDevice()->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate._fence))),
                            "real-queue-readiness-gate-created");
                    Require(SUCCEEDED(context.GetValidationQueue()->Wait(gate._fence.Get(), 1u)), "real-direct-queue-gated");
                    _pending_mesh = CreatePendingMesh();
                    context.FlushPendingCommands();
                    Require(!_pending_mesh->GetVertexBuffer()->IsReady(), "real-source-upload-is-not-ready-behind-gate");
                    Require(!_owner.Acquire(_pending_mesh.get(), _pending_pose, kEntity).IsValid(), "not-ready-source-rejects-before-output-selection");
                    Require(ECS::SkinningSystem::ResolveVertexBuffer(_pending_mesh.get(), kEntity) == nullptr,
                            "rejected-source-does-not-publish-a-selected-output");
                }
                else
                {
                    if (!BeginGpu())
                        return true;
                    auto *mesh = (_case == 9u || _case == 10u) ? _pending_mesh.get() : &_mesh;
                    const auto pose = mesh == &_mesh ? _pose : _pending_pose;
                    const float translation = _case >= 16u ? 1.75f : _case >= 14u ? 1.5f : _case <= 2u ? .5f : _case == 4u ? .75f :
                                              _case == 5u || _case == 11u ? .875f : _case == 6u || _case == 7u ? 1.f :
                                              _case <= 10u ? 1.125f : 1.25f;
                    const float sign = _case == 5u || _case == 11u || _case == 14u || _case == 15u ? -1.f : 1.f;
                    const auto palette = Palette(translation, sign);
                    _owner.UploadPose(pose, std::span<const Matrix4x4f>(palette.data(), palette.size()));
                    const auto handle = _owner.Acquire(mesh, pose, kEntity);
                    if (!handle.IsValid())
                        return true; // Normal async VB creation is allowed bounded Application-frame progress, not a fake readiness flag.
                    auto *selected = _owner.GetVertexBuffer(handle);
                    Require(selected != nullptr && selected != mesh->GetVertexBuffer().get(), "gpu-acquire-selects-private-deformed-output");
                    const auto selected_version = ECS::SkinningSystem::ResolveSkinVersion(mesh, kEntity);
                    auto *previous = Stream(*selected, Render::EVertexSemantic::kTexcoord1);
                    Require(_owner.Acquire(mesh, pose, kEntity) == handle &&
                            Stream(*selected, Render::EVertexSemantic::kTexcoord1) == previous &&
                            ECS::SkinningSystem::ResolveSkinVersion(mesh, kEntity) == selected_version,
                            "same-frame-second-acquire-preserves-output-history-and-selection-generation");
                    if (_case == 6u)
                    {
                        _unrecorded_version = selected_version;
                        _main_history._valid = false;
                        // Deliberately discard this graph/frame. Next Step uses exactly the same handle and input pose.
                    }
                    else
                    {
                        if (_case == 7u)
                            Require(selected_version != _unrecorded_version, "unrecorded-generation-is-not-recycled-on-identical-pose-retry");
                        if (_case == 14u)
                            PublishNotReadyShader(); // Reject after selection, before RecordRenderGraph.
                        const bool compute_pass = _case != 2u && _case != 10u && _case != 13u && _case != 14u;
                        ExecuteGraph(_camera, compute_pass, selected, _case == 16u); // Case16 rejects in the already-recorded pass callback.
                        const auto expected_previous = ExpectedPrevious(*mesh, translation, sign);
                        const float previous_translation = expected_previous.first;
                        const float previous_sign = expected_previous.second;
                        CheckOutput(*mesh, translation, sign, previous_translation, previous_sign);
                        if (_case == 11u || _case == 12u)
                        {
                            Require(_owner.Acquire(mesh, pose, kEntity) == handle &&
                                    Stream(*selected, Render::EVertexSemantic::kTexcoord1) == previous,
                                    "second-view-after-recording-does-not-rotate-or-collapse-history");
                            Render::Camera second_camera(16.f / 9.f, .1f, 100.f);
                            ExecuteGraph(second_camera, false, selected);
                            Require(ECS::SkinningSystem::ResolveSkinVersion(mesh, kEntity) == selected_version,
                                    "second-view-keeps-the-same-output-generation");
                            CheckOutput(*mesh, translation, sign, previous_translation, previous_sign);
                        }
                        if (_case == 14u || _case == 16u)
                        {
                            Require(ECS::SkinningSystem::ResolveVertexBuffer(mesh, kEntity) == selected,
                                    "rejected-recording-preserves-and-initializes-the-current-frame-selected-vb");
                            PublishShader(_deferred_shader);
                        }
                        if (_case == 13u)
                        {
                            ECS::SkinningSystem preview;
                            preview.BeginCpuFrame();
                            preview.Submit(&_mesh, Palette(-.5f, 1.f), 4u, kEntity);
                            preview.WaitFor();
                            auto *preview_buffer = preview.GetVertexBuffer(&_mesh, kEntity);
                            Require(preview_buffer != nullptr && preview_buffer != selected, "preview-has-a-separate-private-output");
                            CheckPositions(Stream(*preview_buffer, Render::EVertexSemantic::kPosition), -.5f, 1.f, "private-preview-position");
                            Require(ECS::SkinningSystem::ResolveVertexBuffer(&_mesh, kEntity) == selected &&
                                    ECS::SkinningSystem::ResolveSkinVersion(&_mesh, kEntity) == selected_version,
                                    "private-cpu-preview-does-not-replace-active-runtime-owner");
                            CheckOutput(_mesh, translation, sign, previous_translation, previous_sign);
                        }
                        auto &history = mesh == &_mesh ? _main_history : _pending_history;
                        history = {_frames, translation, sign, true};
                    }
                }
                if (_case == 0u || _case == 3u)
                    _main_history = {_frames, .25f, 1.f, true};
                CheckSource();
                ++_case;
                _complete = _case == 18u;
                return !_complete;
            }
            catch (const std::exception &error)
            {
                _failed = true;
                _complete = true;
                std::cerr << "skinning_readiness: " << error.what() << '\n';
                return false;
            }
        }

        bool Finish()
        {
            try { Restore(); }
            catch (const std::exception &error) { _failed = true; std::cerr << "restore: " << error.what() << '\n'; }
            const bool passed = _complete && !_failed && _case == 18u;
            std::cout << "skinning_readiness cases=" << _case << "/18 checks=" << _checks << " result=" << (passed ? "PASS" : "FAIL") << '\n';
            return passed;
        }

    private:
        static constexpr u32 kEntity = 50000u;
        static constexpr std::array<std::array<float, 3>, 4> kVertices{{{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}}};

        struct ExpectedHistory
        {
            u32 _application_frame = 0u;
            float _translation = 0.f;
            float _sign = 1.f;
            bool _valid = false;
        };

        std::pair<float, float> ExpectedPrevious(const Render::SkeletonMesh &mesh, float translation, float sign) const
        {
            const auto &history = &mesh == &_mesh ? _main_history : _pending_history;
            // Expected history follows only the fixture's submitted stimuli and Application-frame continuity, not engine cache fields.
            return history._valid && history._application_frame + 1u == _frames ?
                std::pair{history._translation, history._sign} : std::pair{translation, sign};
        }

        void Require(bool valid, const char *name)
        {
            ++_checks;
            _observations << _case << ',' << name << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            if (!valid)
                throw std::runtime_error(name);
        }

        static Vector<Matrix4x4f> Palette(float translation, float sign)
        {
            Vector<Matrix4x4f> result(1u, Matrix4x4f::Identity());
            result[0u][0u][0u] = sign;
            result[0u][2u][2u] = sign; // Independent exact180deg Y rotation when sign=-1, no quaternion/sampler oracle reuse.
            result[0u][3u][0u] = translation;
            return result;
        }

        static u8 StreamIndex(const Render::VertexBuffer &buffer, Render::EVertexSemantic semantic)
        {
            for (const auto &element : buffer.GetLayout().GetBufferDesc())
            {
                if (element._semantic == semantic)
                    return element.Stream;
            }
            throw std::runtime_error("required-output-semantic-missing");
        }

        static Render::GPUBuffer *Stream(const Render::VertexBuffer &buffer, Render::EVertexSemantic semantic)
        {
            return buffer.GetGpuStream(StreamIndex(buffer, semantic));
        }

        void CheckOwnerLifetime()
        {
            struct ComputeRestore
            {
                bool _value;
                ~ComputeRestore() { g_engine_config._enable_compute_skinning = _value; }
            } restore{g_engine_config._enable_compute_skinning};
            g_engine_config._enable_compute_skinning = false;
            auto first = MakeScope<ECS::SkinningSystem>();
            Require(!first->BeginFrame(), "owner-lifetime-uses-real-cpu-fallback-generation");
            first->Submit(&_mesh, Palette(.125f, 1.f), 4u, kEntity);
            first->WaitFor();
            auto *first_output = ECS::SkinningSystem::ResolveVertexBuffer(&_mesh, kEntity);
            const auto first_version = ECS::SkinningSystem::ResolveSkinVersion(&_mesh, kEntity);
            Require(first_output != nullptr && first_version != 0u, "live-runtime-owner-publishes-real-selected-output");
            CheckPositions(Stream(*first_output, Render::EVertexSemantic::kPosition), .125f, 1.f, "lifetime-first-owner-output");
            {
                ECS::SkinningSystem preview;
                preview.BeginCpuFrame();
                preview.Submit(&_mesh, Palette(-.5f, 1.f), 4u, kEntity);
                preview.WaitFor();
                auto *preview_output = preview.GetVertexBuffer(&_mesh, kEntity);
                Require(preview_output != nullptr && preview_output != first_output, "lifetime-private-preview-owns-independent-real-output");
                CheckPositions(Stream(*preview_output, Render::EVertexSemantic::kPosition), -.5f, 1.f, "lifetime-private-preview-output");
            }
            Require(ECS::SkinningSystem::ResolveVertexBuffer(&_mesh, kEntity) == first_output &&
                        ECS::SkinningSystem::ResolveSkinVersion(&_mesh, kEntity) == first_version,
                    "destroying-private-preview-preserves-the-live-runtime-selection");
            auto replacement = MakeScope<ECS::SkinningSystem>();
            Require(!replacement->BeginFrame(), "replacement-runtime-begins-a-real-cpu-fallback-generation");
            replacement->Submit(&_mesh, Palette(-.25f, 1.f), 4u, kEntity);
            replacement->WaitFor();
            auto *replacement_output = ECS::SkinningSystem::ResolveVertexBuffer(&_mesh, kEntity);
            const auto replacement_version = ECS::SkinningSystem::ResolveSkinVersion(&_mesh, kEntity);
            Require(replacement_output != nullptr && replacement_output != first_output && replacement_version != 0u,
                    "second-runtime-owner-selects-its-distinct-real-output-for-the-same-mesh-and-entity");
            first.reset();
            Require(ECS::SkinningSystem::ResolveVertexBuffer(&_mesh, kEntity) == replacement_output &&
                        ECS::SkinningSystem::ResolveSkinVersion(&_mesh, kEntity) == replacement_version,
                    "destroying-inactive-old-owner-cannot-clear-the-new-runtime-selection");
            CheckPositions(Stream(*replacement_output, Render::EVertexSemantic::kPosition), -.25f, 1.f, "lifetime-replacement-owner-output");
            replacement.reset();
            Require(ECS::SkinningSystem::ResolveVertexBuffer(&_mesh, kEntity) == nullptr &&
                        ECS::SkinningSystem::ResolveSkinVersion(&_mesh, kEntity) == 0u,
                    "destroyed-active-owner-leaves-no-cache-borrow-before-the-next-runtime-tick");
            {
                ECS::SkinningSystem pending;
                pending.BeginFrame();
                pending.Submit(&_mesh, Palette(.375f, 1.f), 4u, kEntity);
                // Deliberately omit WaitFor: owner teardown must join its real CPU jobs before cache arrays are destroyed.
            }
            Require(ECS::SkinningSystem::ResolveVertexBuffer(&_mesh, kEntity) == nullptr &&
                        ECS::SkinningSystem::ResolveSkinVersion(&_mesh, kEntity) == 0u,
                    "owner-teardown-joins-submitted-cpu-work-and-detaches-both-static-resolvers");
        }

        void Initialize()
        {
            Require(_observations.is_open() && _mesh.GetVertexCount() == 4u, "tiny-fixture-output-and-known-four-vertex-source");
            auto &resources = AssetSystem::Get();
            const String shader_uri = "Shaders/hlsl/Compute/compute_skinning.alasset";
            _original_shader = resources.LoadSnapshot<Render::ComputeShader>(shader_uri);
            const auto original_record = resources.Database().Find(AssetSystem::NormalizeAssetPath(shader_uri));
            Require(_original_shader != nullptr && original_record, "normal-real-native-compute-shader-asset-loaded");
            _shader_guid = original_record->_guid;
            _shader_pin = resources.PinAsset(_shader_guid);
            Require(bool(_shader_pin), "retain-original-shader-registered-demand-during-native-publication-fixture");
            _deferred_shader = Render::ComputeShader::Create(AssetSystem::GetResSysPath("Shaders/hlsl/Compute/compute_skinning.hlsl").wstring(), true);
            const auto kernel = _deferred_shader->FindKernel("Skinning");
            Require(_deferred_shader->IsKernelValid(kernel) &&
                    _deferred_shader->GetKernelVariantState(kernel, _deferred_shader->ActiveVariant(kernel)) != Render::EShaderVariantState::kReady,
                    "actual-deferred-native-shader-has-valid-kernel-but-not-ready-variant");
            PublishShader(_deferred_shader);

            Render::BufferDesc input_desc;
            input_desc._target = static_cast<Render::EGPUBufferTarget>(Render::kVertex | Render::kStructured);
            input_desc._element_size = sizeof(Vector3f);
            input_desc._element_num = 4u;
            input_desc._size = 4u * sizeof(Vector3f);
            _source_positions = Render::GPUBuffer::CreateSync(input_desc, "Skinning readiness immutable source position");
            Vector<Vector3f> source;
            for (const auto &vertex : kVertices)
                source.emplace_back(vertex[0u], vertex[1u], vertex[2u]);
            _source_positions->SetData(source);
            std::array<Vector3f, 4> initialized{};
            _source_positions->ReadBack(reinterpret_cast<u8 *>(initialized.data()), sizeof(initialized));
            _source_vertex_buffer = _mesh.GetVertexBuffer();
            _source_vertex_buffer->SetGpuStream(_source_positions.get(), sizeof(initialized),
                                               StreamIndex(*_source_vertex_buffer, Render::EVertexSemantic::kPosition));
            _source_revision = _source_vertex_buffer->ContentRevision();
            CheckOwnerLifetime();
            _initialized = true;
        }

        bool BeginGpu()
        {
            if (!_compile_requested)
            {
                Require(_deferred_shader->Compile(), "normal-deferred-shader-compilation-requested");
                _compile_requested = true;
            }
            return _owner.BeginFrame(); // Finite outer Application-frame progress allows the real PSO future to complete.
        }

        void PublishShader(const Ref<Render::ComputeShader> &shader)
        {
            auto &registry = Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get());
            const auto handle = AssetSystem::Get().GetHandle<Render::ComputeShader>(_shader_guid);
            Require(registry.Publish(handle, shader, registry.GetArtifactKey(handle)),
                    "ordinary-typed-shader-publication-without-source-file-edits");
        }

        void PublishNotReadyShader()
        {
            auto candidate = Render::ComputeShader::Create(
                AssetSystem::GetResSysPath("Shaders/hlsl/Compute/compute_skinning.hlsl").wstring(), true);
            const auto kernel = candidate->FindKernel("Skinning");
            Require(candidate->IsKernelValid(kernel) &&
                    candidate->GetKernelVariantState(kernel, candidate->ActiveVariant(kernel)) != Render::EShaderVariantState::kReady,
                    "late-rejection-uses-real-valid-kernel-with-deferred-native-variant");
            PublishShader(candidate);
        }

        void ExecuteGraph(Render::Camera &camera, bool expect_compute_pass, Render::VertexBuffer *selected, bool reject_in_callback = false)
        {
            Render::RDG::RenderGraph graph;
            Render::RenderPassContext data{};
            data._view._camera = &camera;
            data._view._view_id = camera.RuntimeId();
            _owner.RecordRenderGraph(graph, data);
            const auto handles = _owner.GetRenderGraphOutputHandles();
            Require(!handles.empty(), "each-view-graph-imports-selected-skinning-output");
            if (reject_in_callback)
                PublishNotReadyShader();
            Ref<const Render::VertexBufferBindingSnapshot> consumed;
            graph.AddPass("SkinningReadinessVertexConsumer", {}, [](Render::RDG::RenderGraphBuilder &) {},
                [selected, &consumed](Render::RDG::RenderGraph &, Render::CommandBuffer *, const Render::RenderPassContext &)
                {
                    consumed = selected->CaptureBindingSnapshot(); // Same public capture invoked by CommandBuffer's real Draw path.
                });
            graph.AddVertexBufferReads(handles);
            Require(graph.Execute(Render::GraphicsContext::Get(), data), "real-graph-commands-recorded-with-vertex-consumer-dependency");
            const auto stats = graph.GetCompileStats();
            Require(expect_compute_pass ? stats._compiled_pass_count == 2u && stats._dependency_edge_count > 0u : stats._compiled_pass_count == 1u,
                    "compute-records-once-and-second-view-retains-declared-consumer-imports");
            Require(consumed != nullptr && consumed->_streams.size() == selected->GetLayout().GetStreamCount(),
                    "consumer-captures-the-selected-current-frame-vertex-binding");
            const bool cpu_fallback = _case == 14u || _case == 16u;
            for (const auto semantic : {Render::EVertexSemantic::kPosition, Render::EVertexSemantic::kNormal, Render::EVertexSemantic::kTangent})
            {
                const auto &stream = consumed->_streams[StreamIndex(*selected, semantic)];
                Require(stream._data_version.IsValid() == cpu_fallback,
                        "consumer-sees-initialized-cpu-fallback-versions-or-clean-native-gpu-output-backings");
            }
            Render::GraphicsContext::Get().FlushPendingCommands();
            graph.EndFrame();
        }

        void CheckPositions(Render::GPUBuffer *buffer, float translation, float sign, const char *label)
        {
            Require(buffer != nullptr && buffer->IsReady(), "actual-position-buffer-ready-for-independent-readback");
            std::array<Vector3f, 4> actual{};
            buffer->ReadBack(reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
            bool equal = true;
            for (u32 index = 0u; index < actual.size(); ++index)
            {
                equal &= std::abs(actual[index].x - (sign * kVertices[index][0u] + translation)) < 1e-5f &&
                         std::abs(actual[index].y - kVertices[index][1u]) < 1e-5f && std::abs(actual[index].z) < 1e-5f;
            }
            Require(equal, label);
        }

        void CheckOutput(Render::SkeletonMesh &mesh, float translation, float sign, float previous_translation, float previous_sign)
        {
            auto *buffer = ECS::SkinningSystem::ResolveVertexBuffer(&mesh, kEntity);
            Require(buffer != nullptr && buffer != mesh.GetVertexBuffer().get(), "deformed-output-is-not-bind-pose-fallback");
            CheckPositions(Stream(*buffer, Render::EVertexSemantic::kPosition), translation, sign, "actual-current-positions-match-independent-palette");
            CheckPositions(Stream(*buffer, Render::EVertexSemantic::kTexcoord1), previous_translation, previous_sign,
                           "actual-previous-positions-preserve-history-or-explicit-discontinuity");
            std::array<Vector3f, 4> normals{};
            std::array<Vector4f, 4> tangents{};
            auto *normal_buffer = Stream(*buffer, Render::EVertexSemantic::kNormal);
            auto *tangent_buffer = Stream(*buffer, Render::EVertexSemantic::kTangent);
            Require(normal_buffer != nullptr && tangent_buffer != nullptr, "normal-and-tangent-outputs-present");
            normal_buffer->ReadBack(reinterpret_cast<u8 *>(normals.data()), sizeof(normals));
            tangent_buffer->ReadBack(reinterpret_cast<u8 *>(tangents.data()), sizeof(tangents));
            bool equal = true;
            for (u32 index = 0u; index < normals.size(); ++index)
            {
                equal &= std::abs(normals[index].x) < 1e-5f && std::abs(normals[index].y) < 1e-5f &&
                         std::abs(normals[index].z + sign) < 1e-5f && std::abs(tangents[index].x - sign) < 1e-5f &&
                         std::abs(tangents[index].y) < 1e-5f && std::abs(tangents[index].z) < 1e-5f && std::abs(tangents[index].w - 1.f) < 1e-5f;
            }
            Require(equal, "actual-normal-tangent-palette-result-and-handedness");
        }

        void CheckSource()
        {
            Require(_mesh.GetVertexBuffer() == _source_vertex_buffer && _source_vertex_buffer->ContentRevision() == _source_revision &&
                    Stream(*_source_vertex_buffer, Render::EVertexSemantic::kPosition) == _source_positions.get(),
                    "original-source-vb-identity-layout-and-stream-binding-unchanged");
            CheckPositions(_source_positions.get(), 0.f, 1.f, "original-native-source-position-bytes-unchanged");
        }

        Ref<Render::SkeletonMesh> CreatePendingMesh()
        {
            auto mesh = MakeRef<Render::SkeletonMesh>("SkinningReadinessPendingSource");
            HeapVector<Vector3f, EMemoryTag::kResource> vertices;
            for (const auto &vertex : kVertices)
                vertices.emplace_back(vertex[0u], vertex[1u], vertex[2u]);
            mesh->SetVertices(std::move(vertices));
            mesh->SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>(4u, Vector3f(0.f, 0.f, -1.f)));
            mesh->SetTangents(HeapVector<Vector4f, EMemoryTag::kResource>(4u, Vector4f(1.f, 0.f, 0.f, 1.f)));
            mesh->SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>{{0.f, 1.f}, {0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}});
            mesh->SetBoneWeights(HeapVector<Vector4f, EMemoryTag::kResource>(4u, Vector4f(1.f, 0.f, 0.f, 0.f)));
            mesh->SetBoneIndices(HeapVector<Vector4D<u32>, EMemoryTag::kResource>(4u, Vector4D<u32>(0u, 0u, 0u, 0u)));
            mesh->SetVerticesCount(4u);
            mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0u, 1u, 2u, 0u, 2u, 3u});
            mesh->SetBounds(Vector<AABB>(2u, AABB(Vector3f(-1.f, -1.f, -.01f), Vector3f(1.f, 1.f, .01f))));
            mesh->Apply();
            return mesh;
        }

        void Restore()
        {
            _owner.Clear();
            if (_original_shader != nullptr)
            {
                PublishShader(_original_shader);
                Require(AssetSystem::Get().GetHandle<Render::ComputeShader>(_shader_guid).ResolveMutableSnapshot() == _original_shader,
                        "original-compute-shader-object-restored-without-saving-any-source-asset");
                _original_shader.reset();
                _shader_pin.Reset();
            }
        }

        Render::SkeletonMesh &_mesh;
        Render::Camera &_camera;
        ECS::SkinningSystem _owner;
        ECS::PoseHandle _pose;
        ECS::PoseHandle _pending_pose;
        Ref<Render::SkeletonMesh> _pending_mesh;
        Ref<Render::VertexBuffer> _source_vertex_buffer;
        Ref<Render::GPUBuffer> _source_positions;
        Ref<Render::ComputeShader> _original_shader;
        Guid _shader_guid;
        AssetResidencyPin _shader_pin;
        Ref<Render::ComputeShader> _deferred_shader;
        std::ofstream _observations;
        ExpectedHistory _main_history;
        ExpectedHistory _pending_history;
        u64 _source_revision = 0u;
        u64 _unrecorded_version = 0u;
        u32 _frames = 0u;
        u32 _case = 0u;
        u32 _checks = 0u;
        bool _initialized = false;
        bool _compile_requested = false;
        bool _complete = false;
        bool _failed = false;
    };

    template<typename ApplicationType>
    bool RunAnimationSkinningReadiness(ApplicationType &app, Render::SkeletonMesh &mesh, Render::Camera &camera,
                                       const std::filesystem::path &output)
    {
        const bool original_compute = g_engine_config._enable_compute_skinning;
        AnimationSkinningReadinessFixture fixture(mesh, camera, output);
        app._prepare_render = [&]()
        {
            if (!fixture.Step())
                app.Stop();
        };
        bool completed = false;
        try
        {
            app.Run();
            completed = true;
        }
        catch (const std::exception &error)
        {
            std::cerr << "skinning readiness Application failure: " << error.what() << '\n';
        }
        app._prepare_render = {};
        const bool passed = fixture.Finish() && completed;
        g_engine_config._enable_compute_skinning = original_compute;
        return passed;
    }
}
