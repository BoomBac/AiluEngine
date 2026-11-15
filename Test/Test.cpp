// Test.cpp

#include "Test.h"

#include <Framework/Common/Allocator.hpp>
#include <Framework/Common/Log.h>
#include <Framework/Common/TimeMgr.h>
#include <Framework/Math/Guid.h>
#include <Framework/Common/ResourceMgr.h>
#include <Framework/Parser/FbxParser.h>
#include <Render/Mesh.h>
#include <fbxsdk.h>
#include <Assets/AssetDocument.h>
#include <Assets/AssetRef.h>
#include <Assets/AssetArtifact.h>
#include <Assets/MeshArtifact.h>
#include <Assets/AssetRegistry.h>
#include <Assets/DerivedDataCache.h>
#include <Graph/GraphDocument.h>
#include <Input/InputSystem.h>
#include <Objects/JsonArchive.h>
#include <Objects/Type.h>
#include <Render/2D/SpriteBatcher.h>
#include <Render/2D/Sprite.h>
#include <Scene/EntityReference.h>
#include <Assets/WidgetAsset.h>
#include <UI/Basic.h>
#include <UI/Container.h>
#include <UI/Widget.h>


#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace Ailu;

namespace Ailu::Editor::AutomationCoreTests
{
    bool TestAutomationValuePrimitives();
    bool TestAutomationValueArrayObject();
    bool TestAutomationValueEquality();
    bool TestAutomationRegistry();
    bool TestPermissionSets();
    bool TestRegistryPermissionGate();
    bool TestSchemaValidation();
    bool TestListMethodsSchema();
    bool TestServiceTrustedPolicyAndReadiness();
    bool TestServiceFinalizePending();
    bool TestAutomationServiceSubmitTick();
}

namespace Ailu::Editor::AutomationReadModelTests
{
    bool TestTypeNameNormalization();
    bool TestValueConversions();
    bool TestComponentStableName();
    bool TestComponentDescriptorRead();
}

namespace Ailu::Editor::AutomationAdapterTests
{
    bool TestAdapterResolve();
    bool TestAdapterDescribeComponent();
    bool TestAdapterReadComponent();
}

namespace Ailu::Editor::AutomationTransportTests
{
    bool TestJsonRoundtrip();
    bool TestRequestResultJson();
    bool TestSessionFile();
    bool TestPipeRoundTrip();
    bool TestPipePermissionAndReconnect();
    bool TestPipeTimeout();
    bool TestPipeFinalizeWithoutClient();
}

namespace Ailu::Editor::AutomationCommandTests
{
    bool TestCommandManagerLifecycle();
    bool TestCommandEventNotification();
    bool TestSetPropertyCommandValidation();
    bool TestAdapterWriteComponent();
    bool TestValueConversions();
    bool TestPermissionGate();
}

namespace Ailu::Editor::AIAssistantTests
{
    bool TestAILoopReadAndPreview();
    bool TestAIReject();
    bool TestAIImmediateFinishForReadOnly();
}

namespace Ailu::AnimationTests
{
    bool TestBlendSpace2DSampling();
    bool TestControllerEntryAndClipEvaluation();
    bool TestControllerCrossFadeWeights();
    bool TestControllerTriggerConsumption();
    bool TestAnimationEventLoopWrap();
    bool TestRootMotionExtraction();
    bool TestRootMotionLoopWrap();
    bool TestRootMotionBindingModes();
    bool TestAnimatorRootMotionModeSerialization();
    bool TestSpriteAnimationTrackSampling();
    bool TestTrackEndFrameSampling();
    bool TestSparseTransformTrackSemantics();
    bool TestSparseAnimationDocumentRoundtrip();
    bool TestSkeletonAssetDocumentRoundtrip();
    bool TestAnimationKeyReduction();
    bool TestAnimationClipArtifactRoundtrip();
}

namespace
{
    int s_ui_element_roundtrip_failure = 0;
    int s_widget_asset_roundtrip_failure = 0;

    struct TestResult
    {
        u32 _passed = 0u;
        u32 _failed = 0u;
    };

    struct AllocationRecord
    {
        u8 *_ptr = nullptr;
        u64 _size = 0u;
        u8 _pattern = 0u;
    };

    struct LifecycleObject
    {
        LifecycleObject(i32 value, std::string name) : _value(value), _name(std::move(name))
        {
            ++s_constructor_count;
        }

        ~LifecycleObject()
        {
            ++s_destructor_count;
        }

        i32 _value = 0;
        std::string _name;

        inline static std::atomic<u32> s_constructor_count = 0u;
        inline static std::atomic<u32> s_destructor_count = 0u;
    };

    struct alignas(16) Aligned16
    {
        std::array<u8, 16u> _data{};
    };

    struct alignas(32) Aligned32
    {
        std::array<u8, 32u> _data{};
    };

    struct alignas(64) Aligned64
    {
        std::array<u8, 64u> _data{};
    };

    class FakeKeyboardDevice final : public InputDevice
    {
    public:
        FakeKeyboardDevice()
        {
            _device_id = 1u;
            _device_name = "Keyboard";

            InputControlDesc space_desc;
            space_desc._name = "space";
            space_desc._value_type = EInputValueType::kButton;
            space_desc._index = 0u;
            _control_descs.push_back(space_desc);
        }

        void SetSpacePressed(bool pressed) { _space_pressed = pressed; }
        void Poll() override {}
        EInputDeviceType GetDeviceType() const override { return EInputDeviceType::kKeyboard; }
        bool IsConnected() const override { return true; }

        InputValue ReadControl(u16 control_index) const override
        {
            if (control_index == 0u)
                return InputValue::MakeButton(_space_pressed);
            return InputValue{};
        }

    private:
        bool _space_pressed = false;
    };

    void PrintTestResult(const char *name, bool passed)
    {
        std::cout << "[" << (passed ? "PASS" : "FAIL") << "] " << name << '\n';
    }

    template<typename TestFunction>
    void RunTest(TestResult &result, const char *name, TestFunction &&test_function)
    {
        bool passed = false;

        try
        {
            passed = test_function();
        }
        catch (const std::exception &exception)
        {
            std::cerr << "Exception: " << exception.what() << '\n';
            passed = false;
        }
        catch (...)
        {
            std::cerr << "Unknown exception\n";
            passed = false;
        }

        PrintTestResult(name, passed);
        std::cout << std::flush;

        if (passed)
            ++result._passed;
        else
            ++result._failed;
    }

    bool IsAligned(const void *ptr, u64 alignment)
    {
        return reinterpret_cast<uintptr_t>(ptr) % alignment == 0u;
    }

    void FillPattern(void *ptr, u64 size, u8 pattern)
    {
        std::memset(ptr, pattern, static_cast<size_t>(size));
    }

    bool CheckPattern(const void *ptr, u64 size, u8 pattern)
    {
        const auto *data = static_cast<const u8 *>(ptr);

        for (u64 i = 0u; i < size; ++i)
        {
            if (data[i] != pattern)
                return false;
        }

        return true;
    }

    bool TestBasicAllocation()
    {
        constexpr u64 kSize = 128u;
        constexpr u8 kPattern = 0x5au;

        u8 *ptr = AL_ALLOC(u8, kSize);
        if (ptr == nullptr)
            return false;

        FillPattern(ptr, kSize, kPattern);

        if (!CheckPattern(ptr, kSize, kPattern))
        {
            AL_FREE(ptr);
            return false;
        }

        AL_FREE(ptr);
        return ptr == nullptr;
    }

    bool TestObjectLifecycle()
    {
        LifecycleObject::s_constructor_count.store(0u);
        LifecycleObject::s_destructor_count.store(0u);

        LifecycleObject *object = AL_NEW(LifecycleObject, 42, "allocator_test");
        if (object == nullptr)
            return false;

        if (object->_value != 42 || object->_name != "allocator_test")
        {
            AL_DELETE(object);
            return false;
        }

        if (LifecycleObject::s_constructor_count.load() != 1u)
        {
            AL_DELETE(object);
            return false;
        }

        AL_DELETE(object);

        return object == nullptr && LifecycleObject::s_destructor_count.load() == 1u;
    }

    template<typename T>
    bool TestTypeAlignment()
    {
        T *ptr = AL_NEW(T);
        if (ptr == nullptr)
            return false;

        const bool aligned = IsAligned(ptr, alignof(T));
        AL_DELETE(ptr);

        return aligned && ptr == nullptr;
    }

    bool TestExplicitAlignments()
    {
        constexpr std::array<u64, 6u> kAlignments = {
            8u,
            16u,
            32u,
            64u,
            128u,
            256u,
        };

        for (u64 alignment : kAlignments)
        {
            u8 *ptr = AL_ALIGN_ALLOC(u8, 257u, alignment);
            if (ptr == nullptr)
                return false;

            const bool aligned = IsAligned(ptr, alignment);
            FillPattern(ptr, 257u, static_cast<u8>(alignment));

            if (!aligned || !CheckPattern(ptr, 257u, static_cast<u8>(alignment)))
            {
                AL_FREE(ptr);
                return false;
            }

            AL_FREE(ptr);

            if (ptr != nullptr)
                return false;
        }

        return true;
    }

    bool TestBoundarySizes()
    {
        // 覆盖常见 Bin 分界和小对象/系统分配边界。
        constexpr std::array<u64, 43u> kSizes = {
            1u,    2u,    3u,    7u,    8u,    9u,    15u,   16u,   17u,   31u,   32u,
            33u,   63u,   64u,   65u,   127u,  128u,  129u,  159u,  160u,  161u,  191u,
            192u,  193u,  255u,  256u,  257u,  511u,  512u,  513u,  575u,  576u,  577u,
            1023u, 1024u, 1025u, 2047u, 2048u, 2049u, 4087u, 4095u, 4096u, 4097u,
        };

        for (u64 size : kSizes)
        {
            u8 *ptr = AL_ALLOC(u8, size);
            if (ptr == nullptr)
                return false;

            const u8 pattern = static_cast<u8>((size * 31u) & 0xffu);
            FillPattern(ptr, size, pattern);

            if (!CheckPattern(ptr, size, pattern))
            {
                AL_FREE(ptr);
                return false;
            }

            AL_FREE(ptr);

            if (ptr != nullptr)
                return false;
        }

        return true;
    }

    bool TestMultipleLiveAllocations()
    {
        constexpr u32 kAllocationCount = 5000u;

        std::vector<AllocationRecord> records;
        records.reserve(kAllocationCount);

        for (u32 i = 0u; i < kAllocationCount; ++i)
        {
            const u64 size = 1u + i % 2048u;
            const u8 pattern = static_cast<u8>((i * 17u) & 0xffu);

            u8 *ptr = AL_ALLOC(u8, size);
            if (ptr == nullptr)
                return false;

            FillPattern(ptr, size, pattern);
            records.push_back({ptr, size, pattern});
        }

        for (const AllocationRecord &record : records)
        {
            if (!CheckPattern(record._ptr, record._size, record._pattern))
            {
                for (AllocationRecord &cleanup_record : records)
                    AL_FREE(cleanup_record._ptr);

                return false;
            }
        }

        for (AllocationRecord &record : records)
            AL_FREE(record._ptr);

        for (const AllocationRecord &record : records)
        {
            if (record._ptr != nullptr)
                return false;
        }

        return true;
    }

    bool TestPageExpansionAndReuse()
    {
        // 64 字节对象一页大约可容纳 1000 个左右。
        // 12000 个对象足以迫使 Bin 创建多页，并在全部释放时触发空 Page 裁剪。
        constexpr u32 kAllocationCount = 12000u;
        constexpr u64 kAllocationSize = 64u;

        std::vector<u8 *> pointers;
        pointers.reserve(kAllocationCount);

        for (u32 round = 0u; round < 4u; ++round)
        {
            for (u32 i = 0u; i < kAllocationCount; ++i)
            {
                u8 *ptr = AL_ALLOC(u8, kAllocationSize);
                if (ptr == nullptr)
                    return false;

                const u8 pattern = static_cast<u8>((round * 53u + i) & 0xffu);
                FillPattern(ptr, kAllocationSize, pattern);
                pointers.push_back(ptr);
            }

            for (u32 i = 0u; i < kAllocationCount; ++i)
            {
                const u8 pattern = static_cast<u8>((round * 53u + i) & 0xffu);
                if (!CheckPattern(pointers[i], kAllocationSize, pattern))
                    return false;
            }

            // 采用乱序释放，避免只验证简单的 LIFO free-list 路径。
            std::mt19937 random_engine(0x12345678u + round);
            std::shuffle(pointers.begin(), pointers.end(), random_engine);

            for (u8 *&ptr : pointers)
                AL_FREE(ptr);

            pointers.clear();
        }

        return true;
    }

    bool TestRandomStress()
    {
        constexpr u32 kOperationCount = 300000u;
        constexpr u32 kMaxLiveAllocations = 5000u;

        std::mt19937_64 random_engine(0xbadc0ffeeull);
        std::uniform_int_distribution<u64> size_distribution(1u, 8192u);
        std::uniform_int_distribution<u32> operation_distribution(0u, 99u);
        std::uniform_int_distribution<u32> pattern_distribution(0u, 255u);

        std::vector<AllocationRecord> records;
        records.reserve(kMaxLiveAllocations);

        for (u32 operation_index = 0u; operation_index < kOperationCount; ++operation_index)
        {
            const bool should_allocate =
                records.empty() ||
                (records.size() < kMaxLiveAllocations && operation_distribution(random_engine) < 60u);

            if (should_allocate)
            {
                const u64 size = size_distribution(random_engine);
                const u8 pattern = static_cast<u8>(pattern_distribution(random_engine));

                u8 *ptr = AL_ALLOC(u8, size);
                if (ptr == nullptr)
                    return false;

                FillPattern(ptr, size, pattern);
                records.push_back({ptr, size, pattern});
            }
            else
            {
                std::uniform_int_distribution<size_t> index_distribution(0u, records.size() - 1u);
                const size_t index = index_distribution(random_engine);
                AllocationRecord &record = records[index];

                if (!CheckPattern(record._ptr, record._size, record._pattern))
                    return false;

                AL_FREE(record._ptr);

                records[index] = records.back();
                records.pop_back();
            }

            if ((operation_index % 4096u) == 0u)
            {
                for (const AllocationRecord &record : records)
                {
                    if (!CheckPattern(record._ptr, record._size, record._pattern))
                        return false;
                }
            }
        }

        for (AllocationRecord &record : records)
        {
            if (!CheckPattern(record._ptr, record._size, record._pattern))
                return false;

            AL_FREE(record._ptr);
        }

        return true;
    }

    bool TestMultiThreadAllocation()
    {
        constexpr u32 kThreadCount = 8u;
        constexpr u32 kIterationCount = 50000u;

        std::atomic<bool> succeeded = true;
        std::vector<std::thread> threads;
        threads.reserve(kThreadCount);

        for (u32 thread_index = 0u; thread_index < kThreadCount; ++thread_index)
        {
            threads.emplace_back(
                [thread_index, &succeeded]()
                {
                    std::mt19937 random_engine(0x1000u + thread_index);
                    std::uniform_int_distribution<u32> size_distribution(1u, 4096u);

                    for (u32 i = 0u; i < kIterationCount && succeeded.load(); ++i)
                    {
                        const u64 size = size_distribution(random_engine);
                        const u8 pattern = static_cast<u8>((thread_index * 31u + i) & 0xffu);

                        u8 *ptr = AL_ALLOC(u8, size);
                        if (ptr == nullptr)
                        {
                            succeeded.store(false);
                            return;
                        }

                        FillPattern(ptr, size, pattern);

                        if (!CheckPattern(ptr, size, pattern))
                        {
                            succeeded.store(false);
                            AL_FREE(ptr);
                            return;
                        }

                        AL_FREE(ptr);

                        if (ptr != nullptr)
                        {
                            succeeded.store(false);
                            return;
                        }
                    }
                });
        }

        for (std::thread &thread : threads)
            thread.join();

        return succeeded.load();
    }

    bool TestCrossThreadFree()
    {
        constexpr u32 kAllocationCount = 20000u;
        constexpr u64 kAllocationSize = 96u;

        std::vector<u8 *> pointers;
        pointers.reserve(kAllocationCount);

        for (u32 i = 0u; i < kAllocationCount; ++i)
        {
            u8 *ptr = AL_ALLOC(u8, kAllocationSize);
            if (ptr == nullptr)
                return false;

            FillPattern(ptr, kAllocationSize, static_cast<u8>(i & 0xffu));
            pointers.push_back(ptr);
        }

        std::atomic<bool> succeeded = true;
        std::thread free_thread(
            [&pointers, &succeeded]()
            {
                for (u32 i = 0u; i < pointers.size(); ++i)
                {
                    u8 *&ptr = pointers[i];

                    if (!CheckPattern(ptr, kAllocationSize, static_cast<u8>(i & 0xffu)))
                    {
                        succeeded.store(false);
                        return;
                    }

                    AL_FREE(ptr);

                    if (ptr != nullptr)
                    {
                        succeeded.store(false);
                        return;
                    }
                }
            });

        free_thread.join();

        if (!succeeded.load())
            return false;

        // 再次从主线程申请，验证跨线程归还的 Block 和 Page 状态可继续使用。
        for (u32 i = 0u; i < kAllocationCount; ++i)
        {
            u8 *ptr = AL_ALLOC(u8, kAllocationSize);
            if (ptr == nullptr)
                return false;

            FillPattern(ptr, kAllocationSize, 0xa5u);

            if (!CheckPattern(ptr, kAllocationSize, 0xa5u))
            {
                AL_FREE(ptr);
                return false;
            }

            AL_FREE(ptr);
        }

        return true;
    }

    bool TestAllocatedByteCount()
    {
        const u64 before = Allocator::Get().TotalAllocated();

        u8 *small_ptr = AL_ALLOC(u8, 256u);
        u8 *large_ptr = AL_ALLOC(u8, 8192u);

        if (small_ptr == nullptr || large_ptr == nullptr)
        {
            AL_FREE(small_ptr);
            AL_FREE(large_ptr);
            return false;
        }

        const u64 during = Allocator::Get().TotalAllocated();
        if (during < before + 256u + 8192u)
        {
            AL_FREE(small_ptr);
            AL_FREE(large_ptr);
            return false;
        }

        AL_FREE(small_ptr);
        AL_FREE(large_ptr);

        return Allocator::Get().TotalAllocated() == before;
    }

    bool TestSpriteBatchOffsetsForMultiTextureAndMaterial()
    {
        using namespace Ailu::Render;

        Vector<SpriteRenderData> render_data(5u);
        auto *material_a = reinterpret_cast<Material *>(static_cast<uintptr_t>(0x1000u));
        auto *material_b = reinterpret_cast<Material *>(static_cast<uintptr_t>(0x2000u));
        auto *texture_a = reinterpret_cast<Texture *>(static_cast<uintptr_t>(0x3000u));
        auto *texture_b = reinterpret_cast<Texture *>(static_cast<uintptr_t>(0x4000u));

        render_data[0]._material = material_a;
        render_data[0]._texture = texture_a;
        render_data[1]._material = material_b;
        render_data[1]._texture = texture_a;
        render_data[2]._material = material_b;
        render_data[2]._texture = texture_a;
        render_data[3]._material = material_b;
        render_data[3]._texture = texture_b;
        render_data[4]._material = material_a;
        render_data[4]._texture = texture_a;

        const auto batches = SpriteBatcher::BuildBatchesForTesting(render_data);
        if (batches.size() != 4u)
            return false;

        return batches[0]._instance_offset == 0u && batches[0]._instance_count == 1u &&
               batches[1]._instance_offset == 1u && batches[1]._instance_count == 2u &&
               batches[2]._instance_offset == 3u && batches[2]._instance_count == 1u &&
               batches[3]._instance_offset == 4u && batches[3]._instance_count == 1u;
    }

    bool TestSpriteBatchOffsetsRemainSplitAfterSorting()
    {
        using namespace Ailu::Render;

        Vector<SpriteRenderData> render_data(4u);
        auto *material = reinterpret_cast<Material *>(static_cast<uintptr_t>(0x5000u));
        auto *texture_a = reinterpret_cast<Texture *>(static_cast<uintptr_t>(0x6000u));
        auto *texture_b = reinterpret_cast<Texture *>(static_cast<uintptr_t>(0x7000u));

        render_data[0]._material = material;
        render_data[0]._texture = texture_a;
        render_data[1]._material = material;
        render_data[1]._texture = texture_a;
        render_data[2]._material = material;
        render_data[2]._texture = texture_b;
        render_data[3]._material = material;
        render_data[3]._texture = texture_b;

        const auto batches = SpriteBatcher::BuildBatchesForTesting(render_data);
        if (batches.size() != 2u)
            return false;

        return batches[0]._instance_offset == 0u && batches[0]._instance_count == 2u &&
               batches[1]._instance_offset == 2u && batches[1]._instance_count == 2u;
    }

    bool TestInputSystemButtonAction()
    {
        InputActionAsset asset("TestInputActions");

        InputAction jump_action("Jump");
        jump_action.SetId(1001u);
        jump_action.SetActionType(EInputActionType::kButton);
        jump_action.SetValueType(EInputValueType::kButton);

        InputBinding jump_binding;
        jump_binding._name = "KeyboardSpace";
        jump_binding._control_path = "<Keyboard>/space";
        jump_action.AddBinding(std::move(jump_binding));

        InputActionMap gameplay_map("Gameplay");
        gameplay_map.SetId(101u);
        gameplay_map.AddAction(std::move(jump_action));
        asset.AddActionMap(std::move(gameplay_map));

        InputContext gameplay_context("Gameplay");
        gameplay_context.SetPriority(10);
        gameplay_context.SetConsumeInput(true);
        gameplay_context.AddActionMap(MakeRef<InputActionMap>("Gameplay"));
        asset.AddContext(std::move(gameplay_context));

        InputSystem input_system;
        auto keyboard = MakeScope<FakeKeyboardDevice>();
        FakeKeyboardDevice *keyboard_ptr = keyboard.get();
        input_system.RegisterDevice(std::move(keyboard));
        input_system.LoadAsset(asset);
        input_system.PushContext("Gameplay");

        if (input_system.FindContext("Gameplay") == nullptr)
            return false;
        if (input_system.FindActionById(1001u) == nullptr)
            return false;

        u32 performed_count = 0u;
        input_system.AddActionEventListener(
            [&performed_count](const InputActionEvent &event)
            {
                if (event._action != nullptr && event._action->GetName() == "Jump" &&
                    event._phase == EInputActionPhase::kPerformed)
                {
                    ++performed_count;
                }
            });

        keyboard_ptr->SetSpacePressed(false);
        input_system.Update(1.0f / 60.0f);
        InputAction *jump = input_system.FindAction("Jump");
        if (jump == nullptr || jump->WasPerformedThisFrame())
            return false;

        keyboard_ptr->SetSpacePressed(true);
        input_system.Update(1.0f / 60.0f);
        if (!jump->WasPerformedThisFrame() || !jump->GetValue().AsButton())
            return false;

        input_system.Update(1.0f / 60.0f);
        if (jump->WasPerformedThisFrame())
            return false;

        keyboard_ptr->SetSpacePressed(false);
        input_system.Update(1.0f / 60.0f);
        if (jump->WasPerformedThisFrame())
            return false;

        return performed_count == 1u;
    }

    bool TestGraphDocumentAddLinkAndReplaceInput()
    {
        GraphAsset asset("GraphDocumentTest");
        GraphDocument document;
        if (!document.Open(&asset))
            return false;

        const Guid entry_id = document.AddNode("Flow.Entry", {0.0f, 0.0f});
        const Guid branch_id = document.AddNode("Flow.Branch", {240.0f, 0.0f});
        const Guid print_id = document.AddNode("Flow.Print", {480.0f, 0.0f});
        const Guid sequence_id = document.AddNode("Flow.Sequence", {-240.0f, 0.0f});
        if (entry_id == Guid::EmptyGuid() || branch_id == Guid::EmptyGuid() || print_id == Guid::EmptyGuid() ||
            sequence_id == Guid::EmptyGuid())
        {
            return false;
        }

        const GraphNodeData *entry = document.FindNode(entry_id);
        const GraphNodeData *branch = document.FindNode(branch_id);
        const GraphNodeData *print = document.FindNode(print_id);
        const GraphNodeData *sequence = document.FindNode(sequence_id);
        if (entry == nullptr || branch == nullptr || print == nullptr || sequence == nullptr)
            return false;

        const Guid entry_then = entry->_pins[0]._id;
        const Guid branch_exec = branch->_pins[0]._id;
        const Guid branch_true = branch->_pins[2]._id;
        const Guid print_exec = print->_pins[0]._id;
        const Guid sequence_then = sequence->_pins[1]._id;

        const Guid entry_to_branch = document.AddLink(entry_then, branch_exec);
        const Guid branch_to_print = document.AddLink(branch_true, print_exec);
        if (entry_to_branch == Guid::EmptyGuid() || branch_to_print == Guid::EmptyGuid() ||
            document.Links().size() != 2u)
            return false;

        const GraphConnectionResponse replace_response = document.CanConnect(sequence_then, branch_exec);
        if (replace_response._action != EGraphConnectionAction::kReplaceInput)
            return false;

        const Guid sequence_to_branch = document.AddLink(sequence_then, branch_exec);
        if (sequence_to_branch == Guid::EmptyGuid() || document.Links().size() != 2u)
            return false;

        for (const GraphLinkData &link : document.Links())
        {
            if (link._id == entry_to_branch)
                return false;
            if (link._input_pin == branch_exec && link._output_pin != sequence_then)
                return false;
        }
        return document.IsDirty();
    }

    bool TestGraphDocumentRejectsInvalidConnection()
    {
        GraphAsset asset("GraphInvalidConnectionTest");
        GraphDocument document;
        document.Open(&asset);

        const Guid branch_id = document.AddNode("Flow.Branch", {0.0f, 0.0f});
        const Guid literal_id = document.AddNode("Literal.Float", {240.0f, 0.0f});
        const GraphNodeData *branch = document.FindNode(branch_id);
        const GraphNodeData *literal = document.FindNode(literal_id);
        if (branch == nullptr || literal == nullptr)
            return false;

        const GraphPinData &condition = branch->_pins[1];
        const GraphPinData &float_value = literal->_pins[0];
        const GraphConnectionResponse response = document.CanConnect(float_value._id, condition._id);
        if (response._action != EGraphConnectionAction::kDisallow)
            return false;
        return document.AddLink(float_value._id, condition._id) == Guid::EmptyGuid() && document.Links().empty();
    }

    bool TestGraphDocumentRemoveNodeCleansLinks()
    {
        GraphAsset asset("GraphRemoveNodeTest");
        GraphDocument document;
        document.Open(&asset);

        const Guid entry_id = document.AddNode("Flow.Entry", {0.0f, 0.0f});
        const Guid branch_id = document.AddNode("Flow.Branch", {240.0f, 0.0f});
        const GraphNodeData *entry = document.FindNode(entry_id);
        const GraphNodeData *branch = document.FindNode(branch_id);
        if (entry == nullptr || branch == nullptr)
            return false;

        const Guid link_id = document.AddLink(entry->_pins[0]._id, branch->_pins[0]._id);
        if (link_id == Guid::EmptyGuid() || document.Links().size() != 1u)
            return false;

        const std::array<Guid, 1u> remove_ids = {branch_id};
        if (!document.RemoveNodes(remove_ids))
            return false;
        return document.FindNode(branch_id) == nullptr && document.Links().empty();
    }

    bool TestGraphDocumentRemoveLinks()
    {
        GraphAsset asset("GraphRemoveLinkTest");
        GraphDocument document;
        document.Open(&asset);

        const Guid entry_id = document.AddNode("Flow.Entry", {0.0f, 0.0f});
        const Guid print_id = document.AddNode("Flow.Print", {240.0f, 0.0f});
        const GraphNodeData *entry = document.FindNode(entry_id);
        const GraphNodeData *print = document.FindNode(print_id);
        if (entry == nullptr || print == nullptr)
            return false;

        const Guid link_id = document.AddLink(entry->_pins[0]._id, print->_pins[0]._id);
        if (link_id == Guid::EmptyGuid() || document.FindLink(link_id) == nullptr)
            return false;

        const std::array<Guid, 1u> remove_ids = {link_id};
        return document.RemoveLinks(remove_ids) && document.FindLink(link_id) == nullptr && document.Links().empty();
    }

    bool TestGraphDocumentSetNodePositions()
    {
        GraphAsset asset("GraphMoveNodeTest");
        GraphDocument document;
        document.Open(&asset);

        const Guid entry_id = document.AddNode("Flow.Entry", {0.0f, 0.0f});
        const Guid print_id = document.AddNode("Flow.Print", {240.0f, 0.0f});
        const std::array<GraphNodePosition, 2u> positions = {{{entry_id, {16.0f, 32.0f}},
                                                              {print_id, {304.0f, 48.0f}}}};
        if (!document.SetNodePositions(positions))
            return false;

        const GraphNodeData *entry = document.FindNode(entry_id);
        const GraphNodeData *print = document.FindNode(print_id);
        if (entry == nullptr || print == nullptr)
            return false;
        return entry->_position == Vector2f(16.0f, 32.0f) && print->_position == Vector2f(304.0f, 48.0f) &&
               document.IsDirty();
    }

    bool TestGraphCommandStackUndoRedo()
    {
        GraphAsset asset("GraphCommandStackTest");
        GraphDocument document;
        document.Open(&asset);

        auto add_entry = MakeScope<AddGraphNodeCommand>("Flow.Entry", Vector2f(0.0f, 0.0f));
        AddGraphNodeCommand *add_entry_ptr = add_entry.get();
        if (!document.Commands().Execute(std::move(add_entry)))
            return false;
        const Guid entry_id = add_entry_ptr->NodeId();
        if (entry_id == Guid::EmptyGuid() || document.FindNode(entry_id) == nullptr || !document.Commands().CanUndo())
            return false;

        document.Commands().Undo();
        if (document.FindNode(entry_id) != nullptr || !document.Commands().CanRedo())
            return false;
        document.Commands().Redo();
        if (document.FindNode(entry_id) == nullptr)
            return false;

        auto add_print = MakeScope<AddGraphNodeCommand>("Flow.Print", Vector2f(240.0f, 0.0f));
        AddGraphNodeCommand *add_print_ptr = add_print.get();
        if (!document.Commands().Execute(std::move(add_print)))
            return false;
        const Guid print_id = add_print_ptr->NodeId();
        const GraphNodeData *entry = document.FindNode(entry_id);
        const GraphNodeData *print = document.FindNode(print_id);
        if (entry == nullptr || print == nullptr)
            return false;

        if (!document.Commands().Execute(MakeScope<AddGraphLinkCommand>(entry->_pins[0]._id, print->_pins[0]._id)) ||
            document.Links().size() != 1u)
        {
            return false;
        }
        document.Commands().Undo();
        if (!document.Links().empty())
            return false;
        document.Commands().Redo();
        if (document.Links().size() != 1u)
            return false;

        Vector<GraphNodePosition> start_positions = {{entry_id, {0.0f, 0.0f}}};
        Vector<GraphNodePosition> target_positions = {{entry_id, {64.0f, 32.0f}}};
        if (!document.Commands().Execute(MakeScope<MoveGraphNodesCommand>(start_positions, target_positions)))
            return false;
        if (document.FindNode(entry_id)->_position != Vector2f(64.0f, 32.0f))
            return false;
        document.Commands().Undo();
        if (document.FindNode(entry_id)->_position != Vector2f(0.0f, 0.0f))
            return false;
        document.Commands().Redo();
        if (document.FindNode(entry_id)->_position != Vector2f(64.0f, 32.0f))
            return false;

        Vector<Guid> remove_nodes = {print_id};
        if (!document.Commands().Execute(MakeScope<RemoveGraphNodesCommand>(remove_nodes)))
            return false;
        if (document.FindNode(print_id) != nullptr || !document.Links().empty())
            return false;
        document.Commands().Undo();
        return document.FindNode(print_id) != nullptr && document.Links().size() == 1u;
    }

    bool TestGraphPasteCommandRemapsGuids()
    {
        GraphAsset asset("GraphPasteCommandTest");
        GraphDocument document;
        document.Open(&asset);

        const Guid entry_id = document.AddNode("Flow.Entry", {0.0f, 0.0f});
        const Guid print_id = document.AddNode("Flow.Print", {240.0f, 0.0f});
        const GraphNodeData *entry = document.FindNode(entry_id);
        const GraphNodeData *print = document.FindNode(print_id);
        if (entry == nullptr || print == nullptr)
            return false;

        GraphNodeData pasted_entry = *entry;
        GraphNodeData pasted_print = *print;
        const Guid old_entry_pin = pasted_entry._pins[0]._id;
        const Guid old_print_pin = pasted_print._pins[0]._id;
        pasted_entry._id = Guid::Generate();
        pasted_print._id = Guid::Generate();
        for (GraphPinData &pin : pasted_entry._pins)
            pin._id = Guid::Generate();
        for (GraphPinData &pin : pasted_print._pins)
            pin._id = Guid::Generate();
        pasted_entry._position += Vector2f(32.0f, 32.0f);
        pasted_print._position += Vector2f(32.0f, 32.0f);

        GraphLinkData pasted_link;
        pasted_link._id = Guid::Generate();
        pasted_link._output_pin = pasted_entry._pins[0]._id;
        pasted_link._input_pin = pasted_print._pins[0]._id;
        Vector<GraphNodeData> pasted_nodes = {pasted_entry, pasted_print};
        Vector<GraphLinkData> pasted_links = {pasted_link};

        auto paste_command = MakeScope<PasteGraphElementsCommand>(pasted_nodes, pasted_links);
        PasteGraphElementsCommand *paste_command_ptr = paste_command.get();
        if (!document.Commands().Execute(std::move(paste_command)))
            return false;
        if (paste_command_ptr->PastedNodeIds().size() != 2u || paste_command_ptr->PastedLinkIds().size() != 1u)
            return false;
        if (document.FindNode(pasted_entry._id) == nullptr || document.FindNode(pasted_print._id) == nullptr)
            return false;

        const GraphLinkData *link = document.FindLink(pasted_link._id);
        if (link == nullptr || link->_output_pin == old_entry_pin || link->_input_pin == old_print_pin)
            return false;
        if (!(link->_output_pin == pasted_entry._pins[0]._id) || !(link->_input_pin == pasted_print._pins[0]._id))
            return false;

        document.Commands().Undo();
        if (document.FindNode(pasted_entry._id) != nullptr || document.FindLink(pasted_link._id) != nullptr)
            return false;
        document.Commands().Redo();
        return document.FindNode(pasted_entry._id) != nullptr && document.FindLink(pasted_link._id) != nullptr;
    }

    bool TestGraphValidationFindsDuplicateIds()
    {
        GraphAsset asset("GraphValidationTest");
        GraphNodeData first;
        GraphNodeData second;
        first._id = Guid::Generate();
        second._id = first._id;
        first._node_type = "Flow.Entry";
        second._node_type = "Flow.Entry";
        first._flags = GraphFlag(EGraphNodeFlag::kEntryNode);
        second._flags = GraphFlag(EGraphNodeFlag::kEntryNode);
        asset.MutableNodes().push_back(first);
        asset.MutableNodes().push_back(second);

        GraphDocument document;
        document.Open(&asset);
        bool found_duplicate_node = false;
        for (const GraphValidationMessage &message : document.ValidationMessages())
        {
            if (message._severity == EGraphValidationSeverity::kError && message._message == "Duplicate node id.")
                found_duplicate_node = true;
        }
        return found_duplicate_node;
    }

    // =========================================================================
    // Entity GUID 基础单元测试（无 GPU 依赖，headless 可运行）
    // 覆盖任务包 1：Guid 有效性判断与通用哈希器。
    // =========================================================================
    bool TestGuidIsEmptyIsValid()
    {
        // 空字符串与 "null"（含空白修饰）都应被识别为空 GUID。
        if (!Guid::EmptyGuid().IsEmpty()) return false;
        if (Guid::EmptyGuid().IsValid()) return false;
        if (!Guid("").IsEmpty()) return false;
        if (!Guid("null").IsEmpty()) return false;
        if (!Guid("  null  ").IsEmpty()) return false;
        if (Guid("").IsValid()) return false;

        // 生成 GUID 非空且有效。
        Guid g = Guid::Generate();
        if (g.IsEmpty()) return false;
        if (!g.IsValid()) return false;
        if (g == Guid::EmptyGuid()) return false;

        // 不同生成的 GUID 不应相等。
        Guid g2 = Guid::Generate();
        if (g == g2) return false;
        return true;
    }

    bool TestGuidHasher()
    {
        GuidHasher hasher;
        Guid a = Guid::Generate();
        // 同一 GUID 哈希稳定。
        if (hasher(a) != hasher(a)) return false;
        // 从同一字符串构造的 GUID 哈希一致。
        Guid b(a.ToString());
        if (hasher(a) != hasher(b)) return false;
        // 空 GUID 也应有稳定哈希（不抛异常）。
        GuidHasher empty_hasher;
        (void)empty_hasher(Guid::EmptyGuid());
        return true;
    }

    bool TestAssetRefStates()
    {
        AssetRegistry registry;
        AssetReferenceRuntime::SetHandleResolver([&registry](const Guid &guid)
        {
            return registry.GetOrCreateHandle<Object>(guid);
        });

        AssetRef<Object> reference;
        if (reference.IsAssigned() || reference.IsResolved() || reference.IsMissing())
        {
            AssetReferenceRuntime::SetHandleResolver({});
            return false;
        }

        const Guid guid = Guid::Generate();
        reference.SetGuid(guid);
        if (!reference.IsAssigned() || reference.IsResolved() || !reference.IsMissing() || reference.GetGuid() != guid)
        {
            AssetReferenceRuntime::SetHandleResolver({});
            return false;
        }

        auto object = MakeRef<Object>("Resolved");
        const AssetHandle<Object> handle = registry.GetOrCreateHandle<Object>(guid);
        if (!registry.Publish(handle, object, {}))
        {
            AssetReferenceRuntime::SetHandleResolver({});
            return false;
        }
        if (!reference.IsAssigned() || !reference.IsResolved() || reference.IsMissing() || reference.Get() != object)
        {
            AssetReferenceRuntime::SetHandleResolver({});
            return false;
        }

        AssetRef<Object> transient_reference;
        Ref<Object> transient_object = MakeRef<Object>("Transient");
        transient_reference = transient_object;
        if (!transient_reference.IsResolved())
        {
            AssetReferenceRuntime::SetHandleResolver({});
            return false;
        }
        transient_object.reset();
        if (transient_reference.IsResolved())
        {
            AssetReferenceRuntime::SetHandleResolver({});
            return false;
        }

        reference.Clear();
        const bool result = !reference.IsAssigned() && !reference.IsResolved() && !reference.IsMissing() &&
                            reference.Get() == nullptr;
        AssetReferenceRuntime::SetHandleResolver({});
        return result;
    }

    bool TestArtifactContainerRoundtrip()
    {
        AssetArtifactKey key;
        key._source_hash = 0x123456789abcdef0ull;
        key._import_setting_hash = 0x0fedcba987654321ull;
        key._dependency_hash = 0x1122334455667788ull;
        key._importer_version = 3u;
        key._artifact_version = kTextureArtifactVersion;

        const Vector<u8> source_data{1u, 2u, 3u, 5u, 8u};
        AssetArtifactWriter writer;
        writer.AddSection(42u, source_data, static_cast<u32>(source_data.size()), sizeof(u8));

        Vector<u8> serialized;
        if (!writer.Serialize(EAssetArtifactType::kTexture, kTextureArtifactVersion, key, serialized))
            return false;

        AssetArtifactReader reader;
        if (!reader.Load(serialized, key, EAssetArtifactType::kTexture))
            return false;
        const auto section = reader.GetSectionData(42u);
        if (section.size() != source_data.size() || !std::equal(section.begin(), section.end(), source_data.begin()))
            return false;

        AssetArtifactKey wrong_key = key;
        ++wrong_key._source_hash;
        if (reader.Load(serialized, wrong_key, EAssetArtifactType::kTexture))
            return false;

        serialized[0] ^= 0xffu;
        return !reader.Load(serialized, key, EAssetArtifactType::kTexture);
    }

    bool TestDerivedDataCacheRoundtrip()
    {
        const std::filesystem::path root = std::filesystem::temp_directory_path() / "ailu_ddc_roundtrip";
        std::error_code error;
        std::filesystem::remove_all(root, error);

        DerivedDataCache cache(root.wstring());
        AssetArtifactKey key;
        key._source_hash = 0xabcdef01u;
        key._importer_version = 1u;
        key._artifact_version = kTextureArtifactVersion;
        AssetArtifactWriter writer;
        const Vector<u8> source_data{9u, 7u, 5u, 3u, 1u};
        writer.AddSection(7u, source_data, static_cast<u32>(source_data.size()), sizeof(u8));
        Vector<u8> serialized;
        const bool serialized_ok = writer.Serialize(EAssetArtifactType::kTexture, kTextureArtifactVersion, key,
                                                    serialized);
        if (!serialized_ok)
            return false;

        const Guid guid = Guid::Generate();
        if (!cache.Store(guid, key, serialized) || !std::filesystem::exists(cache.GetArtifactPath(guid, key)))
            return false;

        Vector<u8> loaded;
        if (!cache.TryLoad(guid, key, loaded) || loaded != serialized)
            return false;

        serialized[0] ^= 0xffu;
        std::ofstream corrupted(cache.GetArtifactPath(guid, key), std::ios::binary | std::ios::trunc);
        corrupted.write(reinterpret_cast<const char *>(serialized.data()),
                        static_cast<std::streamsize>(serialized.size()));
        corrupted.close();
        loaded.clear();
        const bool rejected_corrupted = !cache.TryLoad(guid, key, loaded);
        std::filesystem::remove_all(root, error);
        return rejected_corrupted;
    }

    // =========================================================================
    // SceneAssetDocument 文档级测试（无需 GPU）。
    // 覆盖任务包 4：V2 场景文档自定义序列化往返 + V1 旧格式兼容反序列化。
    // =========================================================================
    void SerializeDocumentToJson(JsonArchive &ar, SceneAssetDocument &doc)
    {
        // 与修复后的 SaveAssetDocument 一致：优先使用文档类自定义 Serialize。
        doc.Serialize(ar);
    }
    void DeserializeDocumentFromJson(JsonArchive &ar, SceneAssetDocument &doc)
    {
        // 与修复后的 LoadAssetDocument 一致：优先使用文档类自定义 Deserialize。
        doc.Deserialize(ar);
    }

    bool TestSceneDocumentV2Roundtrip()
    {
        SceneAssetDocument doc;
        doc._header._guid = "doc-guid";
        doc._header._asset_type = "Scene";
        doc._header._asset_name = "test_scene";
        doc._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;

        // 全部用索引/局部变量访问，不保存跨 std::vector 扩容的引用。
        const Guid e0_guid = Guid::Generate();
        const Guid e1_guid = Guid::Generate();
        const Vector3f e0_position{1.0f, 2.0f, 3.0f};
        const String e1_inv_matrix = "1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1";

        SceneEntityDocument e0;
        e0._entity_guid = e0_guid;
        e0._tag_component._name = "Root";
        e0._tag_component._layer_mask = 7u;
        e0._has_transform_component = true;
        e0._transform_component._position = e0_position;
        e0._has_hierarchy_component = true;
        e0._hierarchy_component._parent_guid = Guid::EmptyGuid();
        e0._hierarchy_component._sibling_index = 0u;
        doc._entities.push_back(std::move(e0));

        SceneEntityDocument e1;
        e1._entity_guid = e1_guid;
        e1._tag_component._name = "Child";
        e1._has_hierarchy_component = true;
        e1._hierarchy_component._parent_guid = e0_guid;
        e1._hierarchy_component._sibling_index = 0u;
        e1._hierarchy_component._inv_matrix_attach = e1_inv_matrix;
        doc._entities.push_back(std::move(e1));

        JsonArchive ar;
        SerializeDocumentToJson(ar, doc);
        String json = ar.SaveToString();

        // V2 格式不得包含运行时句柄 `_entity_id`。
        if (json.find("_entity_id") != String::npos)
            return false;

        JsonArchive ar2;
        if (!ar2.LoadFromString(json))
            return false;
        SceneAssetDocument doc2;
        DeserializeDocumentFromJson(ar2, doc2);

        if (doc2._scene_format_version != doc._scene_format_version)
        {
            std::cout << "version mismatch: " << doc2._scene_format_version << " vs " << doc._scene_format_version << "\n";
            return false;
        }
        if (doc2._entities.size() != 2u)
        {
            std::cout << "entity count mismatch: " << doc2._entities.size() << "\n";
            return false;
        }
        const SceneEntityDocument &r0 = doc2._entities[0];
        const SceneEntityDocument &r1 = doc2._entities[1];
        if (!(r0._entity_guid == e0_guid))
        {
            std::cout << "e0 guid mismatch: '" << r0._entity_guid.ToString() << "' vs '" << e0_guid.ToString() << "'\n";
            return false;
        }
        if (r0._tag_component._name != "Root" || r0._tag_component._layer_mask != 7u)
        {
            std::cout << "e0 tag mismatch\n";
            return false;
        }
        if (!(r0._transform_component._position == e0_position))
        {
            std::cout << "e0 transform mismatch\n";
            return false;
        }
        if (!r0._hierarchy_component._parent_guid.IsEmpty())
        {
            std::cout << "e0 parent_guid not empty\n";
            return false;
        }
        if (!(r1._hierarchy_component._parent_guid == e0_guid))
        {
            std::cout << "e1 parent_guid mismatch: '" << r1._hierarchy_component._parent_guid.ToString() << "' vs '" << e0_guid.ToString() << "'\n";
            return false;
        }
        if (r1._hierarchy_component._sibling_index != 0u)
        {
            std::cout << "e1 sibling_index mismatch\n";
            return false;
        }
        if (r1._hierarchy_component._inv_matrix_attach != e1_inv_matrix)
        {
            std::cout << "e1 inv_matrix mismatch\n";
            return false;
        }
        return true;
    }

    bool TestSceneDocumentV1LegacyDeserialize()
    {
        // 模拟旧 V1 场景文档：使用 `_entity_id` 与层级链表字段，无 `_entity_guid`/`_parent_guid`。
        const String v1_json = R"({
            "_header": {"_guid": "v1-doc", "_asset_type": "Scene", "_asset_name": "legacy"},
            "_entities": [
                {
                    "_entity_id": 0,
                    "_tag_component": {"_name": "Root", "_layer_mask": 0},
                    "_has_hierarchy_component": true,
                    "_hierarchy_component": {"_first_child": 1, "_prev_sibling": 0, "_next_sibling": 0, "_parent": 0, "_children_num": 1, "_inv_matrix_attach": ""}
                },
                {
                    "_entity_id": 1,
                    "_tag_component": {"_name": "Child", "_layer_mask": 0},
                    "_has_hierarchy_component": true,
                    "_hierarchy_component": {"_first_child": 0, "_prev_sibling": 0, "_next_sibling": 0, "_parent": 0, "_children_num": 0, "_inv_matrix_attach": ""}
                }
            ]
        })";

        JsonArchive ar;
        if (!ar.LoadFromString(v1_json))
            return false;
        SceneAssetDocument doc;
        DeserializeDocumentFromJson(ar, doc);

        // 版本缺失默认 1u，进入 V1 迁移路径。
        if (doc._scene_format_version != 1u)
            return false;
        if (doc._entities.size() != 2u)
            return false;
        // legacy 字段被读入，V2 GUID 字段为空。
        if (doc._entities[0]._entity_id != 0u)
            return false;
        if (!doc._entities[0]._entity_guid.IsEmpty())
            return false;
        if (doc._entities[0]._hierarchy_component._first_child != 1u)
            return false;
        if (doc._entities[1]._hierarchy_component._parent != 0u)
            return false;
        return true;
    }

    // =========================================================================
    // EntityReference 持久引用测试（无需 GPU）。
    // 覆盖任务包 8：IsValid 语义 + GUID 序列化往返（不出现运行时 Entity 数值）。
    // =========================================================================
    bool TestEntityReferenceIsValid()
    {
        EntityReference ref;
        if (ref.IsValid())
            return false;
        ref._entity_guid = Guid::Generate();
        if (!ref.IsValid())
            return false;
        ref._entity_guid = Guid::EmptyGuid();
        if (ref.IsValid())
            return false;
        // 只有 entity_guid 有效即视为有效引用（同场景引用允许 scene_guid 为空）。
        ref._scene_guid = Guid::Generate();
        ref._entity_guid = Guid::Generate();
        if (!ref.IsValid())
            return false;
        return true;
    }

    bool TestEntityReferenceSerializationRoundtrip()
    {
        EntityReference ref;
        ref._scene_guid = Guid::Generate();
        ref._entity_guid = Guid::Generate();

        String name = "_ref";
        JsonArchive ar;
        SerializerWrapper<EntityReference>::Serialize(&ref, ar, &name);
        String json = ar.SaveToString();

        // 引用数据不得包含运行时 Entity 数值（只含两个 GUID 字段）。
        if (json.find("_entity_id") != String::npos)
            return false;

        JsonArchive ar2;
        if (!ar2.LoadFromString(json))
            return false;
        EntityReference out;
        SerializerWrapper<EntityReference>::Deserialize(&out, ar2, &name);
        if (!(out._scene_guid == ref._scene_guid))
            return false;
        if (!(out._entity_guid == ref._entity_guid))
            return false;
        return true;
    }

    bool TestUIElementTreeSerializationRoundtrip()
    {
        Enum::InitTypeInfo();

        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");

        UI::VerticalBox *content = root->AddChild<UI::VerticalBox>();
        content->Name("Content");
        auto &content_slot = content->GetSlotAs<UI::CanvasSlot>();
        content_slot.Position({32.0f, 48.0f}).Size({320.0f, 180.0f}).Anchor({0.25f, 0.5f});

        UI::Text *label = content->AddChild<UI::Text>("Widget editor round-trip");
        label->Name("Title");
        label->GetSlotAs<UI::LinearSlot>().Size({300.0f, 24.0f})
             .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).FillRate(2.0f);

        UI::Button *button = content->AddChild<UI::Button>("Confirm");
        button->Name("ConfirmButton");
        button->GetSlotAs<UI::LinearSlot>().Size({300.0f, 36.0f})
              .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).FillRate(1.0f);

        const String root_name = "_ui_element_root";
        JsonArchive save_archive;
        SerializerWrapper<UI::UIElement>::Serialize(root.get(), save_archive, &root_name);
        const String json = save_archive.SaveToString();
        if (json.find("RootCanvas") == String::npos)
        {
            s_ui_element_roundtrip_failure = 11;
            return false;
        }

        JsonArchive load_archive;
        if (!load_archive.LoadFromString(json))
        {
            s_ui_element_roundtrip_failure = 2;
            return false;
        }

        auto loaded_root = MakeRef<UI::Canvas>();
        SerializerWrapper<UI::UIElement>::Deserialize(loaded_root.get(), load_archive, &root_name);
        if (loaded_root->Name() != "RootCanvas")
        {
            s_ui_element_roundtrip_failure = 3;
            return false;
        }
        if (loaded_root->GetChildren().size() != 1u)
        {
            s_ui_element_roundtrip_failure = 10;
            return false;
        }

        UI::UIElement *loaded_content_element = loaded_root->ChildAt(0);
        if (loaded_content_element == nullptr)
        {
            s_ui_element_roundtrip_failure = 4;
            return false;
        }
        UI::VerticalBox *loaded_content = loaded_content_element->As<UI::VerticalBox>();
        if (loaded_content == nullptr || loaded_content->Name() != "Content" ||
            loaded_content->GetParent() != loaded_root.get() || loaded_content->GetHierarchyDepth() != 1u)
        {
            s_ui_element_roundtrip_failure = 4;
            return false;
        }

        const auto &loaded_content_slot = loaded_content->GetSlot();
        const auto *loaded_canvas_slot = dynamic_cast<const UI::CanvasSlot *>(loaded_content_slot.get());
        if (loaded_canvas_slot == nullptr || loaded_canvas_slot->_position != Vector2f(32.0f, 48.0f) ||
            loaded_canvas_slot->_size != Vector2f(320.0f, 180.0f) ||
            loaded_canvas_slot->_anchor != Vector2f(0.25f, 0.5f))
        {
            s_ui_element_roundtrip_failure = 5;
            return false;
        }

        if (loaded_content->GetChildren().size() != 2u)
        {
            s_ui_element_roundtrip_failure = 6;
            return false;
        }

        UI::UIElement *loaded_label_element = loaded_content->ChildAt(0);
        UI::UIElement *loaded_button_element = loaded_content->ChildAt(1);
        if (loaded_label_element == nullptr || loaded_button_element == nullptr)
        {
            s_ui_element_roundtrip_failure = 7;
            return false;
        }
        UI::Text *loaded_label = loaded_label_element->As<UI::Text>();
        UI::Button *loaded_button = loaded_button_element->As<UI::Button>();
        if (loaded_label == nullptr || loaded_button == nullptr ||
            loaded_label->GetText() != "Widget editor round-trip" || loaded_button->GetText() != "Confirm" ||
            loaded_label->GetParent() != loaded_content ||
            loaded_button->GetParent() != loaded_content || loaded_label->GetHierarchyDepth() != 2u ||
            loaded_button->GetHierarchyDepth() != 2u)
        {
            s_ui_element_roundtrip_failure = 7;
            return false;
        }

        const auto *loaded_linear_slot = dynamic_cast<const UI::LinearSlot *>(loaded_label->GetSlot().get());
        if (loaded_linear_slot == nullptr || loaded_linear_slot->_size != Vector2f(300.0f, 24.0f) ||
            loaded_linear_slot->_size_policy_h != UI::ESizePolicy::kFill ||
            loaded_linear_slot->_size_policy_v != UI::ESizePolicy::kFixed || loaded_linear_slot->_fill_rate != 2.0f)
        {
            s_ui_element_roundtrip_failure = 8;
            return false;
        }

        loaded_root->Arrange(0.0f, 0.0f, 640.0f, 360.0f);
        if (loaded_root->GetArrangeRect() != Vector4f(0.0f, 0.0f, 640.0f, 360.0f))
        {
            s_ui_element_roundtrip_failure = 9;
            return false;
        }
        return true;
    }

    bool TestWidgetAssetDocumentSerializationRoundtrip()
    {
        Enum::InitTypeInfo();

        WidgetAsset asset("MainHud");
        if (asset.DesignSize() != Vector2f(1920.0f, 1080.0f) || asset.Root() == nullptr ||
            asset.Root()->As<UI::Canvas>() == nullptr || asset.Root()->Name() != "RootCanvas")
        {
            s_widget_asset_roundtrip_failure = 1;
            return false;
        }

        asset.SetDesignSize({1280.0f, 720.0f});
        UI::Text *title = asset.Root()->AddChild<UI::Text>("Widget Asset");
        title->Name("Title");
        title->GetSlotAs<UI::CanvasSlot>().Position({64.0f, 32.0f}).Size({400.0f, 48.0f});

        WidgetAssetDocument source;
        source._header._asset_name = asset.Name();
        source._header._asset_type = WidgetAsset::StaticType()->FullName();
        source._design_size = asset.DesignSize();
        source._root = asset.RootRef();

        const String document_name = "_widget_asset";
        JsonArchive save_archive;
        SerializerWrapper<WidgetAssetDocument>::Serialize(&source, save_archive, &document_name);
        const String json = save_archive.SaveToString();
        if (json.find("RootCanvas") == String::npos || json.find("Widget Asset") == String::npos)
        {
            s_widget_asset_roundtrip_failure = 2;
            return false;
        }

        JsonArchive load_archive;
        if (!load_archive.LoadFromString(json))
        {
            s_widget_asset_roundtrip_failure = 3;
            return false;
        }

        WidgetAssetDocument loaded;
        SerializerWrapper<WidgetAssetDocument>::Deserialize(&loaded, load_archive, &document_name);
        if (loaded._header._asset_name != "MainHud" || loaded._header._asset_type != WidgetAsset::StaticType()->FullName() ||
            loaded._design_size != Vector2f(1280.0f, 720.0f) || loaded._root == nullptr ||
            loaded._root->As<UI::Canvas>() == nullptr || loaded._root->Name() != "RootCanvas" ||
            loaded._root->GetChildren().size() != 1u)
        {
            s_widget_asset_roundtrip_failure = 4;
            return false;
        }

        UI::Text *loaded_title = loaded._root->ChildAt(0)->As<UI::Text>();
        const auto *slot = loaded_title != nullptr ? dynamic_cast<const UI::CanvasSlot *>(loaded_title->GetSlot().get()) : nullptr;
        const bool is_valid = loaded_title != nullptr && loaded_title->Name() == "Title" &&
                              loaded_title->GetText() == "Widget Asset" && slot != nullptr &&
                              slot->_position == Vector2f(64.0f, 32.0f) && slot->_size == Vector2f(400.0f, 48.0f);
        if (!is_valid)
            s_widget_asset_roundtrip_failure = 5;
        return is_valid;
    }

    bool TestWidgetAssetHierarchyRoundtrip()
    {
        Enum::InitTypeInfo();

        WidgetAsset asset("HierarchyWidget");
        UI::Text *first = asset.Root()->AddChild<UI::Text>("First");
        first->Name("First");
        UI::Text *second = asset.Root()->AddChild<UI::Text>("Second");
        second->Name("Second");
        UI::VerticalBox *panel = asset.Root()->AddChild<UI::VerticalBox>();
        panel->Name("Panel");
        if (!asset.Root()->MoveChild(panel, 0u)) return false;

        Ref<UI::UIElement> second_ref;
        for (const Ref<UI::UIElement> &child : asset.Root()->GetChildren())
        {
            if (child.get() == second)
            {
                second_ref = child;
                break;
            }
        }
        if (second_ref == nullptr) return false;
        panel->AddChild(std::move(second_ref));

        WidgetAssetDocument source;
        source._header._asset_name = asset.Name();
        source._header._asset_type = WidgetAsset::StaticType()->FullName();
        source._root = asset.RootRef();
        const String document_name = "_widget_hierarchy";
        JsonArchive save_archive;
        SerializerWrapper<WidgetAssetDocument>::Serialize(&source, save_archive, &document_name);

        JsonArchive load_archive;
        if (!load_archive.LoadFromString(save_archive.SaveToString())) return false;
        WidgetAssetDocument loaded;
        SerializerWrapper<WidgetAssetDocument>::Deserialize(&loaded, load_archive, &document_name);
        if (loaded._root == nullptr || loaded._root->GetChildren().size() != 2u || loaded._root->ChildAt(0)->Name() != "Panel" ||
            loaded._root->ChildAt(1)->Name() != "First")
            return false;

        UI::UIElement *loaded_panel = loaded._root->ChildAt(0);
        return loaded_panel->GetChildren().size() == 1u && loaded_panel->ChildAt(0)->Name() == "Second" &&
               loaded_panel->ChildAt(0)->GetParent() == loaded_panel;
    }

    bool TestWidgetAssetRuntimeInstantiation()
    {
        Enum::InitTypeInfo();

        WidgetAsset asset("MainHud");
        asset.SetDesignSize({1280.0f, 720.0f});
        UI::Text *title = asset.Root()->AddChild<UI::Text>("Runtime title");
        title->Name("Title");
        title->GetSlotAs<UI::CanvasSlot>().Position({64.0f, 32.0f}).Size({400.0f, 48.0f});

        Ref<UI::Widget> instance = asset.CreateInstance();
        if (instance == nullptr || instance->GetSize() != Vector2f(1280.0f, 720.0f) || instance->Root() == nullptr ||
            instance->Root() == asset.Root() || instance->Root()->As<UI::Canvas>() == nullptr ||
            instance->Root()->GetChildren().size() != 1u)
            return false;

        UI::Text *instance_title = instance->Root()->ChildAt(0)->As<UI::Text>();
        if (instance_title == nullptr || instance_title == title || instance_title->GetParent() != instance->Root() ||
            instance_title->GetText() != "Runtime title")
            return false;

        instance_title->Name("RuntimeOnlyTitle");
        instance_title->GetSlotAs<UI::CanvasSlot>().Position({128.0f, 64.0f});
        const UI::CanvasSlot &asset_slot = title->GetSlotAs<UI::CanvasSlot>();
        return title->Name() == "Title" && asset_slot._position == Vector2f(64.0f, 32.0f);
    }

    bool TestWidgetAssetGuidPersistence()
    {
        Enum::InitTypeInfo();

        WidgetAsset asset("GuidWidget");
        UI::Text *title = asset.Root()->AddChild<UI::Text>("Guid title");
        title->Name("Title");
        const Guid root_guid = asset.Root()->GuidValue();
        const Guid title_guid = title->GuidValue();
        if (root_guid.IsEmpty() || title_guid.IsEmpty() || root_guid == title_guid)
            return false;

        WidgetAssetDocument source;
        source._header._asset_name = asset.Name();
        source._header._asset_type = WidgetAsset::StaticType()->FullName();
        source._root = asset.RootRef();
        const String document_name = "_widget_guid";
        JsonArchive save_archive;
        SerializerWrapper<WidgetAssetDocument>::Serialize(&source, save_archive, &document_name);

        JsonArchive load_archive;
        if (!load_archive.LoadFromString(save_archive.SaveToString()))
            return false;
        WidgetAssetDocument loaded;
        SerializerWrapper<WidgetAssetDocument>::Deserialize(&loaded, load_archive, &document_name);
        return loaded._root != nullptr && loaded._root->GuidValue() == root_guid &&
               loaded._root->FindChildByGuid(title_guid) != nullptr &&
               loaded._root->FindChildByGuid(title_guid)->Name() == "Title";
    }

    bool TestWidgetAssetCloneAndDuplicateGuid()
    {
        Enum::InitTypeInfo();

        WidgetAsset asset("CloneWidget");
        UI::Text *title = asset.Root()->AddChild<UI::Text>("Clone title");
        const Guid root_guid = asset.Root()->GuidValue();
        const Guid title_guid = title->GuidValue();
        Ref<UI::UIElement> runtime_clone = CloneUIElementTree(asset.RootRef());
        if (runtime_clone == nullptr || runtime_clone.get() == asset.Root() || runtime_clone->GuidValue() != root_guid ||
            runtime_clone->FindChildByGuid(title_guid) == nullptr)
            return false;

        Ref<UI::UIElement> duplicate = CloneUIElementTree(asset.RootRef());
        if (duplicate == nullptr)
            return false;
        duplicate->RegenerateGuidRecursive();
        return duplicate->GuidValue() != root_guid && duplicate->FindChildByGuid(title_guid) == nullptr &&
               duplicate->GetChildren().size() == 1u && duplicate->ChildAt(0)->GuidValue() != title_guid;
    }

    bool TestSpriteAtlasDocumentSerializationRoundtrip()
    {
        Enum::InitTypeInfo();
        SpriteAtlasAssetDocument source;
        source._header._guid = Guid::Generate().ToString();
        source._header._asset_type = "Ailu::Render::SpriteAtlas";
        source._header._asset_name = "TestAtlas";
        source._texture = Guid::Generate();
        SpriteAtlasEntryDocument entry;
        entry._guid = Guid::Generate();
        entry._name = "idle_00";
        entry._uv_rect = Vector4f(0.25f, 0.5f, 0.25f, 0.5f);
        entry._pivot = Vector2f(0.25f, 0.75f);
        entry._size = 2.0f;
        entry._border = Vector4f(1.0f, 2.0f, 3.0f, 4.0f);
        source._sprites.push_back(entry);

        const String document_name = "_sprite_atlas";
        JsonArchive save_archive;
        SerializerWrapper<SpriteAtlasAssetDocument>::Serialize(&source, save_archive, &document_name);
        JsonArchive load_archive;
        if (!load_archive.LoadFromString(save_archive.SaveToString()))
            return false;

        SpriteAtlasAssetDocument loaded;
        SerializerWrapper<SpriteAtlasAssetDocument>::Deserialize(&loaded, load_archive, &document_name);
        return loaded._header._guid == source._header._guid && loaded._header._asset_name == "TestAtlas" &&
               loaded._texture == source._texture && loaded._sprites.size() == 1u &&
               loaded._sprites[0]._guid == entry._guid && loaded._sprites[0]._name == entry._name &&
               loaded._sprites[0]._uv_rect == entry._uv_rect && loaded._sprites[0]._pivot == entry._pivot &&
               loaded._sprites[0]._size == entry._size && loaded._sprites[0]._border == entry._border;
    }

    bool TestSpriteAtlasSubAssetGuidLookup()
    {
        Enum::InitTypeInfo();
        ResourceMgr resource_mgr;
        const Guid owner_guid = Guid::Generate();
        const Guid sprite_guid = Guid::Generate();
        Asset owner(owner_guid, Render::SpriteAtlas::StaticType(), "project://TestAtlas.alasset");
        auto sprite = MakeRef<Render::Sprite>("idle_00");
        resource_mgr.RegisterSubAsset(&owner, sprite_guid, sprite, sprite->Name());
        return resource_mgr.Get<Render::Sprite>(sprite_guid) == sprite.get() &&
               resource_mgr.GetRef<Render::Sprite>(sprite_guid) == sprite &&
               resource_mgr.GetAssetGuid(sprite.get()) == sprite_guid;
    }

    bool TestAssetRegistrySnapshotPublish()
    {
        AssetRegistry registry;
        const auto handle = registry.GetOrCreateHandle<Object>(Guid::Generate());
        const Ref<Object> first = MakeRef<Object>("first");
        const Ref<Object> second = MakeRef<Object>("second");
        AssetArtifactKey first_key;
        first_key._source_hash = 11u;
        if (!registry.Publish(handle, first, first_key) || handle.GetRevision() != 1u ||
            registry.GetArtifactKey(handle) != first_key)
            return false;

        const Ref<const Object> first_snapshot = handle.Resolve();
        if (!registry.Publish(handle, second, {}) || handle.GetRevision() != 2u)
            return false;

        return handle.IsValid() && first_snapshot == first && handle.Resolve() == second;
    }

    bool TestAssetRegistryFailedUpdateKeepsSnapshot()
    {
        AssetRegistry registry;
        const auto handle = registry.GetOrCreateHandle<Object>(Guid::Generate());
        const Ref<Object> snapshot = MakeRef<Object>("last-known-good");
        if (!registry.Publish(handle, snapshot, {}))
            return false;

        (void)registry.MarkUpdating(handle);
        registry.MarkUpdateFailed(handle, "synthetic load failure");
        return registry.GetState(handle) == EAssetLoadState::kReady && handle.Resolve() == snapshot &&
               handle.GetRevision() == 1u;
    }

    bool TestAssetRegistryRejectsStaleUpdate()
    {
        AssetRegistry registry;
        const auto handle = registry.GetOrCreateHandle<Object>(Guid::Generate());
        const Ref<Object> stable = MakeRef<Object>("stable");
        if (!registry.Publish(handle, stable, {}))
            return false;
        const u64 first_request = registry.MarkUpdating(handle);
        const u64 second_request = registry.MarkUpdating(handle);
        const Ref<Object> first = MakeRef<Object>("first");
        const Ref<Object> second = MakeRef<Object>("second");
        if (registry.Publish(handle, first, {}, EAssetUpdateReason::kSourceChanged, first_request))
            return false;
        registry.MarkUpdateFailed(handle, "stale request", first_request);
        return registry.GetState(handle) == EAssetLoadState::kUpdating && handle.Resolve() == stable &&
               registry.Publish(handle, second, {}, EAssetUpdateReason::kSourceChanged, second_request) &&
               handle.Resolve() == second;
    }

    bool TestAssetRegistryConcurrentResolve()
    {
        AssetRegistry registry;
        const auto handle = registry.GetOrCreateHandle<Object>(Guid::Generate());
        const Ref<Object> first = MakeRef<Object>("first");
        const Ref<Object> second = MakeRef<Object>("second");
        if (!registry.Publish(handle, first, {}))
            return false;

        std::atomic<bool> snapshot_acquired = false;
        std::atomic<bool> published = false;
        Ref<const Object> old_snapshot;
        std::thread resolver([&]()
        {
            old_snapshot = handle.Resolve();
            snapshot_acquired.store(true, std::memory_order_release);
            while (!published.load(std::memory_order_acquire))
                std::this_thread::yield();
        });

        while (!snapshot_acquired.load(std::memory_order_acquire))
            std::this_thread::yield();
        const bool publish_succeeded = registry.Publish(handle, second, {});
        published.store(true, std::memory_order_release);
        resolver.join();

        return publish_succeeded && old_snapshot == first && handle.Resolve() == second;
    }

    bool TestAssetRegistrySlotReuseInvalidatesHandle()
    {
        AssetRegistry registry;
        const Guid first_guid = Guid::Generate();
        const auto first_handle = registry.GetOrCreateHandle<Object>(first_guid);
        registry.Unregister(first_guid);
        const auto second_handle = registry.GetOrCreateHandle<Object>(Guid::Generate());
        return !first_handle.IsValid() && second_handle.IsValid() && first_handle._index == second_handle._index &&
               first_handle._slot_generation != second_handle._slot_generation;
    }

    bool TestAssetRegistryPublishEvent()
    {
        AssetRegistry registry;
        const auto handle = registry.GetOrCreateHandle<Object>(Guid::Generate());
        AssetPublishedEvent event;
        const u64 listener_id = registry.AddPublishedListener([&event](const AssetPublishedEvent &published)
        {
            event = published;
        });
        const Ref<Object> snapshot = MakeRef<Object>("event");
        registry.Publish(handle, snapshot, {}, EAssetUpdateReason::kManualReimport);
        registry.RemovePublishedListener(listener_id);
        return event._asset.IsValid() && event._old_revision == 0u && event._new_revision == 1u &&
               event._reason == EAssetUpdateReason::kManualReimport;
    }

    bool TestAssetRegistryDependencyGraph()
    {
        AssetRegistry registry;
        const Guid material_guid = Guid::Generate();
        const Guid first_texture_guid = Guid::Generate();
        const Guid second_texture_guid = Guid::Generate();
        const auto material_handle = registry.GetOrCreateHandle<Object>(material_guid);
        const auto first_texture_handle = registry.GetOrCreateHandle<Object>(first_texture_guid);
        const auto second_texture_handle = registry.GetOrCreateHandle<Object>(second_texture_guid);
        registry.SetDependencies(material_handle, {{first_texture_guid, EAssetDependencyType::kRuntime}});
        registry.SetDependencies(material_handle, {{second_texture_guid, EAssetDependencyType::kRuntime}});
        const Vector<AssetDependency> dependencies = registry.GetDependencies(material_handle);
        const Vector<AssetDependency> old_dependents = registry.GetDependents(first_texture_handle);
        const Vector<AssetDependency> dependents = registry.GetDependents(second_texture_handle);
        return dependencies.size() == 1u && dependencies[0]._guid == second_texture_guid && old_dependents.empty() &&
               dependents.size() == 1u && dependents[0]._guid == material_guid;
    }

    void RunEntityGuidUnitTests()
    {
        TestResult result;

        RunTest(result, "Guid::IsEmpty/IsValid", TestGuidIsEmptyIsValid);
        RunTest(result, "GuidHasher stable", TestGuidHasher);
        RunTest(result, "AssetRef state transitions", TestAssetRefStates);
        RunTest(result, "AssetArtifact container roundtrip", TestArtifactContainerRoundtrip);
        RunTest(result, "DerivedDataCache roundtrip", TestDerivedDataCacheRoundtrip);
        RunTest(result, "SceneDocument V2 roundtrip", TestSceneDocumentV2Roundtrip);
        RunTest(result, "SceneDocument V1 legacy deserialize", TestSceneDocumentV1LegacyDeserialize);
        RunTest(result, "EntityReference IsValid", TestEntityReferenceIsValid);
        RunTest(result, "EntityReference serialization roundtrip", TestEntityReferenceSerializationRoundtrip);
        RunTest(result, "UIElement tree serialization roundtrip", TestUIElementTreeSerializationRoundtrip);
        RunTest(result, "WidgetAsset document serialization roundtrip", TestWidgetAssetDocumentSerializationRoundtrip);
        RunTest(result, "WidgetAsset hierarchy roundtrip", TestWidgetAssetHierarchyRoundtrip);
        RunTest(result, "WidgetAsset runtime instantiation", TestWidgetAssetRuntimeInstantiation);
        RunTest(result, "WidgetAsset Guid persistence", TestWidgetAssetGuidPersistence);
        RunTest(result, "WidgetAsset clone and duplicate Guid", TestWidgetAssetCloneAndDuplicateGuid);
        RunTest(result, "SpriteAtlas document serialization roundtrip", TestSpriteAtlasDocumentSerializationRoundtrip);
        RunTest(result, "SpriteAtlas SubAsset GUID lookup", TestSpriteAtlasSubAssetGuidLookup);
        RunTest(result, "AssetRegistry snapshot publish", TestAssetRegistrySnapshotPublish);
        RunTest(result, "AssetRegistry failed update keeps snapshot", TestAssetRegistryFailedUpdateKeepsSnapshot);
        RunTest(result, "AssetRegistry rejects stale update", TestAssetRegistryRejectsStaleUpdate);
        RunTest(result, "AssetRegistry concurrent resolve", TestAssetRegistryConcurrentResolve);
        RunTest(result, "AssetRegistry slot reuse invalidates handle", TestAssetRegistrySlotReuseInvalidatesHandle);
        RunTest(result, "AssetRegistry publish event", TestAssetRegistryPublishEvent);
        RunTest(result, "AssetRegistry dependency graph", TestAssetRegistryDependencyGraph);

        std::cout << "========================================\n";
        std::cout << "Entity GUID unit tests passed: " << result._passed << '\n';
        std::cout << "Entity GUID unit tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";

        if (result._failed != 0u)
            std::exit(EXIT_FAILURE);
    }

    bool RunAutomationCoreTests()
    {
        using namespace Ailu::Editor::AutomationCoreTests;
        TestResult result;
        RunTest(result, "AutomationValue primitives", TestAutomationValuePrimitives);
        RunTest(result, "AutomationValue array/object", TestAutomationValueArrayObject);
        RunTest(result, "AutomationValue equality", TestAutomationValueEquality);
        RunTest(result, "AutomationRegistry register/invoke", TestAutomationRegistry);
        RunTest(result, "Automation permission sets", TestPermissionSets);
        RunTest(result, "Automation permission gate", TestRegistryPermissionGate);
        RunTest(result, "Automation nested schema validation", TestSchemaValidation);
        RunTest(result, "Automation list_methods schema", TestListMethodsSchema);
        RunTest(result, "Automation service trusted policy", TestServiceTrustedPolicyAndReadiness);
        RunTest(result, "Automation service shutdown cancels pending", TestServiceFinalizePending);
        RunTest(result, "AutomationService submit/tick", TestAutomationServiceSubmitTick);

        std::cout << "========================================\n";
        std::cout << "Automation core tests passed: " << result._passed << '\n';
        std::cout << "Automation core tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";
        return result._failed == 0u;
    }

    void RunAutomationReadModelTests()
    {
        using namespace Ailu::Editor::AutomationReadModelTests;
        TestResult result;
        RunTest(result, "Type name normalization", TestTypeNameNormalization);
        RunTest(result, "Value conversions", TestValueConversions);
        RunTest(result, "Component stable name", TestComponentStableName);
        RunTest(result, "Component descriptor read", TestComponentDescriptorRead);

        std::cout << "========================================\n";
        std::cout << "Automation read-model tests passed: " << result._passed << '\n';
        std::cout << "Automation read-model tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";
    }

    void RunAutomationAdapterTests()
    {
        using namespace Ailu::Editor::AutomationAdapterTests;
        TestResult result;
        RunTest(result, "Adapter resolve", TestAdapterResolve);
        RunTest(result, "Adapter describe component", TestAdapterDescribeComponent);
        RunTest(result, "Adapter read component", TestAdapterReadComponent);

        std::cout << "========================================\n";
        std::cout << "Automation adapter tests passed: " << result._passed << '\n';
        std::cout << "Automation adapter tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";
    }

    bool RunAutomationTransportTests()
    {
        using namespace Ailu::Editor::AutomationTransportTests;
        TestResult result;
        RunTest(result, "AutomationJson roundtrip", TestJsonRoundtrip);
        RunTest(result, "Request/Result JSON", TestRequestResultJson);
        RunTest(result, "Session file", TestSessionFile);
        RunTest(result, "Named pipe round trip", TestPipeRoundTrip);
        RunTest(result, "Named pipe permission and reconnect", TestPipePermissionAndReconnect);
        RunTest(result, "Named pipe request timeout", TestPipeTimeout);
        RunTest(result, "Named pipe finalize without client", TestPipeFinalizeWithoutClient);

        std::cout << "========================================\n";
        std::cout << "Automation transport tests passed: " << result._passed << '\n';
        std::cout << "Automation transport tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";
        return result._failed == 0u;
    }

    bool RunAutomationCommandTests()
    {
        using namespace Ailu::Editor::AutomationCommandTests;
        TestResult result;
        RunTest(result, "Command manager lifecycle", TestCommandManagerLifecycle);
        RunTest(result, "Command event notification", TestCommandEventNotification);
        RunTest(result, "SetProperty validation", TestSetPropertyCommandValidation);
        RunTest(result, "Adapter write component", TestAdapterWriteComponent);
        RunTest(result, "Value conversions", TestValueConversions);
        RunTest(result, "Permission gate", TestPermissionGate);

        std::cout << "========================================\n";
        std::cout << "Automation command tests passed: " << result._passed << '\n';
        std::cout << "Automation command tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";
        return result._failed == 0u;
    }

    bool RunAIAssistantTests()
    {
        using namespace Ailu::Editor::AIAssistantTests;
        TestResult result;
        RunTest(result, "AI loop read+preview+apply", TestAILoopReadAndPreview);
        RunTest(result, "AI reject", TestAIReject);
        RunTest(result, "AI immediate finish (read-only)", TestAIImmediateFinishForReadOnly);

        std::cout << "========================================\n";
        std::cout << "AI assistant tests passed: " << result._passed << '\n';
        std::cout << "AI assistant tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";
        return result._failed == 0u;
    }

    void RunAnimationTests()
    {
        using namespace Ailu::AnimationTests;
        TestResult result;
        RunTest(result, "BlendSpace 2D sampling", TestBlendSpace2DSampling);
        RunTest(result, "AnimationController entry and clip evaluation", TestControllerEntryAndClipEvaluation);
        RunTest(result, "AnimationController crossfade weights", TestControllerCrossFadeWeights);
        RunTest(result, "AnimationController trigger consumption", TestControllerTriggerConsumption);
        RunTest(result, "Animation event loop wrap", TestAnimationEventLoopWrap);
        RunTest(result, "Root Motion extraction", TestRootMotionExtraction);
        RunTest(result, "Root Motion loop wrap", TestRootMotionLoopWrap);
        RunTest(result, "Root Motion binding modes", TestRootMotionBindingModes);
        RunTest(result, "Animator root motion mode serialization", TestAnimatorRootMotionModeSerialization);
        RunTest(result, "Sprite animation track sampling", TestSpriteAnimationTrackSampling);
        RunTest(result, "Track end frame sampling", TestTrackEndFrameSampling);
        RunTest(result, "Sparse transform track semantics", TestSparseTransformTrackSemantics);
        RunTest(result, "Sparse animation document roundtrip", TestSparseAnimationDocumentRoundtrip);
        RunTest(result, "Skeleton asset document roundtrip", TestSkeletonAssetDocumentRoundtrip);
        RunTest(result, "Animation key reduction", TestAnimationKeyReduction);
        RunTest(result, "Animation clip artifact roundtrip", TestAnimationClipArtifactRoundtrip);

        std::cout << "========================================\n";
        std::cout << "Animation tests passed: " << result._passed << '\n';
        std::cout << "Animation tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";

        if (result._failed != 0u)
            std::exit(EXIT_FAILURE);
    }

    void RunAllocatorTests()
    {
        TestResult result;

        RunTest(result, "Basic allocation", TestBasicAllocation);
        RunTest(result, "Object constructor/destructor", TestObjectLifecycle);
        RunTest(result, "alignas(16) object", TestTypeAlignment<Aligned16>);
        RunTest(result, "alignas(32) object", TestTypeAlignment<Aligned32>);
        RunTest(result, "alignas(64) object", TestTypeAlignment<Aligned64>);
        RunTest(result, "Explicit alignments", TestExplicitAlignments);
        RunTest(result, "Boundary sizes", TestBoundarySizes);
        RunTest(result, "Multiple live allocations", TestMultipleLiveAllocations);
        RunTest(result, "Page expansion and reuse", TestPageExpansionAndReuse);
        RunTest(result, "Random stress", TestRandomStress);
        RunTest(result, "Multi-thread allocation", TestMultiThreadAllocation);
        RunTest(result, "Cross-thread free", TestCrossThreadFree);
        RunTest(result, "Allocated byte count", TestAllocatedByteCount);
        RunTest(result, "Sprite batch offsets with multi texture/material",
                TestSpriteBatchOffsetsForMultiTextureAndMaterial);
        RunTest(result, "Sprite batch offsets remain split after sorting",
                TestSpriteBatchOffsetsRemainSplitAfterSorting);
        RunTest(result, "InputSystem button action smoke", TestInputSystemButtonAction);
        RunTest(result, "GraphDocument add link and replace input", TestGraphDocumentAddLinkAndReplaceInput);
        RunTest(result, "GraphDocument rejects invalid connection", TestGraphDocumentRejectsInvalidConnection);
        RunTest(result, "GraphDocument remove node cleans links", TestGraphDocumentRemoveNodeCleansLinks);
        RunTest(result, "GraphDocument remove links", TestGraphDocumentRemoveLinks);
        RunTest(result, "GraphDocument set node positions", TestGraphDocumentSetNodePositions);
        RunTest(result, "GraphCommandStack undo redo", TestGraphCommandStackUndoRedo);
        RunTest(result, "Graph paste command remaps guids", TestGraphPasteCommandRemapsGuids);
        RunTest(result, "GraphValidation finds duplicate ids", TestGraphValidationFindsDuplicateIds);

        std::cout << "\nAllocator page state:\n";
        std::cout << Allocator::Get().GetPageMgr().Dump() << '\n';

        std::cout << "========================================\n";
        std::cout << "Allocator tests passed: " << result._passed << '\n';
        std::cout << "Allocator tests failed: " << result._failed << '\n';
        std::cout << "========================================\n";

        Allocator::Shutdown();
        LogMgr::Shutdown();

        if (result._failed != 0u)
            std::exit(EXIT_FAILURE);
    }

    // ============================================================
    // FBX import diagnostics (mesh import debugging)
    // ============================================================
    static void PrintFbxVec(const FbxVector4 &v)
    {
        std::cout << '(' << v[0] << ", " << v[1] << ", " << v[2] << ')';
    }

    template<typename TLayerElement>
    static void DumpFbxLayerElement(const char *label, TLayerElement *element)
    {
        if (element == nullptr)
        {
            std::cout << "      " << label << "=none\n";
            return;
        }
        std::cout << "      " << label << " mapping=" << static_cast<int>(element->GetMappingMode())
                  << " reference=" << static_cast<int>(element->GetReferenceMode())
                  << " direct_count=" << element->GetDirectArray().GetCount()
                  << " index_count=" << element->GetIndexArray().GetCount() << '\n';
    }

    static void DumpFbxMeshInfo(FbxNode *node)
    {
        FbxMesh *mesh = node->GetMesh();
        if (mesh == nullptr)
            return;
        const int cp_count = mesh->GetControlPointsCount();
        FbxVector4 mn(0, 0, 0), mx(0, 0, 0);
        if (cp_count > 0)
        {
            const FbxVector4 *points = mesh->GetControlPoints();
            for (int axis = 0; axis < 3; ++axis)
            {
                mn[axis] = points[0][axis];
                mx[axis] = points[0][axis];
            }
            for (int i = 1; i < cp_count; ++i)
            {
                for (int axis = 0; axis < 3; ++axis)
                {
                    mn[axis] = std::min(mn[axis], points[i][axis]);
                    mx[axis] = std::max(mx[axis], points[i][axis]);
                }
            }
        }
        std::cout << "      mesh=" << mesh->GetName() << " cp=" << cp_count
                  << " polys=" << mesh->GetPolygonCount()
                  << " node_mats=" << node->GetMaterialCount() << '\n';
        std::cout << "      geo_space_aabb=";
        PrintFbxVec(mn);
        std::cout << " .. ";
        PrintFbxVec(mx);
        std::cout << '\n';
        DumpFbxLayerElement("normal", mesh->GetElementNormalCount() > 0 ? mesh->GetElementNormal(0) : nullptr);
        DumpFbxLayerElement("uv0", mesh->GetElementUVCount() > 0 ? mesh->GetElementUV(0) : nullptr);
        DumpFbxLayerElement("tangent", mesh->GetElementTangentCount() > 0 ? mesh->GetElementTangent(0) : nullptr);
        const int mat_element_count = mesh->GetElementMaterialCount();
        std::cout << "      material_element_count=" << mat_element_count;
        if (mat_element_count > 0)
        {
            auto *mat_element = mesh->GetElementMaterial(0);
            std::cout << " mapping=" << static_cast<int>(mat_element->GetMappingMode())
                      << " reference=" << static_cast<int>(mat_element->GetReferenceMode())
                      << " index_count=" << mat_element->GetIndexArray().GetCount() << " indices=[";
            for (int i = 0; i < std::min<int>(mat_element->GetIndexArray().GetCount(), 24); ++i)
                std::cout << mat_element->GetIndexArray().GetAt(i) << ' ';
            std::cout << ']';
        }
        std::cout << '\n';
        for (int i = 0; i < node->GetMaterialCount(); ++i)
        {
            FbxSurfaceMaterial *material = node->GetMaterial(i);
            std::cout << "      node_mat[" << i << "]=" << (material != nullptr ? material->GetName() : "<null>")
                      << '\n';
        }
    }

    static void DumpFbxNodeRecursive(FbxNode *node, int depth)
    {
        const std::string indent(static_cast<size_t>(depth) * 2, ' ');
        FbxNodeAttribute *attribute = node->GetNodeAttribute();
        const char *type_name = attribute != nullptr ? attribute->GetTypeName() : "none";
        const FbxVector4 geo_t = node->GetGeometricTranslation(FbxNode::eSourcePivot);
        const FbxVector4 geo_r = node->GetGeometricRotation(FbxNode::eSourcePivot);
        const FbxVector4 geo_s = node->GetGeometricScaling(FbxNode::eSourcePivot);
        std::cout << indent << node->GetName() << " type=" << type_name
                  << " children=" << node->GetChildCount() << '\n';
        std::cout << indent << "  local_t=";
        PrintFbxVec(node->EvaluateLocalTransform().GetT());
        std::cout << " local_s=";
        PrintFbxVec(node->EvaluateLocalTransform().GetS());
        std::cout << " global_t=";
        PrintFbxVec(node->EvaluateGlobalTransform().GetT());
        std::cout << " global_s=";
        PrintFbxVec(node->EvaluateGlobalTransform().GetS());
        std::cout << '\n';
        std::cout << indent << "  geo_t=";
        PrintFbxVec(geo_t);
        std::cout << " geo_r=";
        PrintFbxVec(geo_r);
        std::cout << " geo_s=";
        PrintFbxVec(geo_s);
        std::cout << '\n';
        DumpFbxMeshInfo(node);
        for (int i = 0; i < node->GetChildCount(); ++i)
            DumpFbxNodeRecursive(node->GetChild(i), depth + 1);
    }

    static void DumpFbxSceneSettings(FbxScene *scene, const char *label)
    {
        const FbxAxisSystem axis = scene->GetGlobalSettings().GetAxisSystem();
        i32 up_sign = 0, front_sign = 0;
        const FbxAxisSystem::EUpVector up_axis = axis.GetUpVector(up_sign);
        const FbxAxisSystem::EFrontVector front_axis = axis.GetFrontVector(front_sign);
        const FbxAxisSystem::ECoordSystem coord_system = axis.GetCoorSystem();
        const FbxSystemUnit unit = scene->GetGlobalSettings().GetSystemUnit();
        std::cout << "scene_settings[" << label << "]: up_axis=" << static_cast<int>(up_axis)
                  << " up_sign=" << up_sign
                  << " front_axis=" << static_cast<int>(front_axis) << " front_sign=" << front_sign
                  << " coord_system=" << static_cast<int>(coord_system)
                  << " unit_to_cm=" << unit.GetConversionFactorTo(FbxSystemUnit::cm) << '\n';
    }

    static void PrintAabb(const AABB &box)
    {
        std::cout << "min(" << box._min.x << ", " << box._min.y << ", " << box._min.z << ") max(" << box._max.x
                  << ", " << box._max.y << ", " << box._max.z << ")";
    }

    static void DumpParsedMeshes(const wchar_t *path, bool combine, bool import_material)
    {
        FbxParser parser;
        MeshImportSetting setting;
        setting._import_flag = MeshImportSetting::kImportFlagMesh;
        if (import_material)
            setting._import_flag |= MeshImportSetting::kImportFlagMaterial;
        setting._is_combine_mesh = combine;
        parser.Parser(WString(path), setting);
        List<Ref<Mesh>> meshes;
        parser.GetMeshes(meshes);
        std::cout << "=== parser combine=" << combine << " import_material=" << import_material
                  << " mesh_count=" << meshes.size() << " ===\n";
        size_t mesh_index = 0u;
        for (auto mesh_iter = meshes.begin(); mesh_iter != meshes.end(); ++mesh_iter, ++mesh_index)
        {
            Mesh *mesh = mesh_iter->get();
            if (mesh == nullptr)
                continue;
            const auto vertices = mesh->GetVertices();
            const auto normals = mesh->GetNormals();
            const auto uvs = mesh->GetUVs(0);
            const auto tangents = mesh->GetTangents();
            Vector3f vertex_min(std::numeric_limits<f32>::max());
            Vector3f vertex_max(std::numeric_limits<f32>::lowest());
            f32 normal_len_min = std::numeric_limits<f32>::max();
            f32 normal_len_max = 0.0f;
            Vector2f uv_min(std::numeric_limits<f32>::max());
            Vector2f uv_max(std::numeric_limits<f32>::lowest());
            for (const auto &v: vertices)
            {
                vertex_min.x = std::min(vertex_min.x, v.x);
                vertex_min.y = std::min(vertex_min.y, v.y);
                vertex_min.z = std::min(vertex_min.z, v.z);
                vertex_max.x = std::max(vertex_max.x, v.x);
                vertex_max.y = std::max(vertex_max.y, v.y);
                vertex_max.z = std::max(vertex_max.z, v.z);
            }
            for (const auto &n: normals)
            {
                const f32 length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                normal_len_min = std::min(normal_len_min, length);
                normal_len_max = std::max(normal_len_max, length);
            }
            for (const auto &uv: uvs)
            {
                uv_min.x = std::min(uv_min.x, uv.x);
                uv_min.y = std::min(uv_min.y, uv.y);
                uv_max.x = std::max(uv_max.x, uv.x);
                uv_max.y = std::max(uv_max.y, uv.y);
            }
            std::cout << "mesh[" << mesh_index << "] name=" << mesh->Name()
                      << " type=" << (dynamic_cast<SkeletonMesh *>(mesh) != nullptr ? "SkeletonMesh" : "Mesh")
                      << " verts=" << vertices.size() << " normals=" << normals.size()
                      << " uvs=" << uvs.size() << " tangents=" << tangents.size()
                      << " submeshes=" << mesh->SubmeshCount()
                      << " cache_mats=" << mesh->GetCacheMaterials().size()
                      << " vertex_count=" << mesh->GetVertexCount() << '\n';
            std::cout << "  vertex_aabb: ";
            PrintAabb(AABB(vertex_min, vertex_max));
            std::cout << " normal_len=[" << normal_len_min << ", " << normal_len_max << "] uv_range=(" << uv_min.x
                      << ", " << uv_min.y << ")..(" << uv_max.x << ", " << uv_max.y << ")\n";
            // 面朝向统计：以网格自身顶点重心为参考，判断三角形正面朝向内侧还是外侧
            {
                Vector3f centroid(0.0f, 0.0f, 0.0f);
                for (const auto &v: vertices)
                    centroid = centroid + v;
                if (!vertices.empty())
                    centroid = centroid / static_cast<f32>(vertices.size());
                u32 outward_tris = 0u;
                u32 inward_tris = 0u;
                for (u16 submesh_index = 0u; submesh_index < mesh->SubmeshCount(); ++submesh_index)
                {
                    const auto indices = mesh->GetIndices(submesh_index);
                    for (size_t tri_index = 0u; tri_index + 2u < indices.size(); tri_index += 3u)
                    {
                        const Vector3f &v0 = vertices[indices[tri_index]];
                        const Vector3f &v1 = vertices[indices[tri_index + 1u]];
                        const Vector3f &v2 = vertices[indices[tri_index + 2u]];
                        const Vector3f geometric_normal = CrossProduct(v1 - v0, v2 - v0);
                        if (DotProduct(geometric_normal, centroid - v0) > 0.0f)
                            ++inward_tris;
                        else
                            ++outward_tris;
                    }
                }
                std::cout << "  facing: inward(toward mesh centroid)=" << inward_tris
                          << " outward=" << outward_tris << '\n';
            }
            if (vertices.size() > 0)
            {
                const auto &v = vertices[0];
                std::cout << "  v0=(" << v.x << ", " << v.y << ", " << v.z << ')';
                if (!normals.empty())
                    std::cout << " n0=(" << normals[0].x << ", " << normals[0].y << ", " << normals[0].z << ')';
                if (!uvs.empty())
                    std::cout << " uv0=(" << uvs[0].x << ", " << uvs[0].y << ')';
                if (!tangents.empty())
                    std::cout << " t0=(" << tangents[0].x << ", " << tangents[0].y << ", " << tangents[0].z
                              << ", " << tangents[0].w << ')';
                std::cout << '\n';
            }
            const auto &bounds = mesh->BoundBox();
            std::cout << "  bounds_count=" << bounds.size() << '\n';
            for (size_t bound_index = 0; bound_index < bounds.size(); ++bound_index)
            {
                std::cout << "  bounds[" << bound_index << "]: ";
                PrintAabb(bounds[bound_index]);
                std::cout << '\n';
            }
            for (u16 submesh_index = 0; submesh_index < mesh->SubmeshCount(); ++submesh_index)
            {
                const auto indices = mesh->GetIndices(submesh_index);
                u32 index_min = std::numeric_limits<u32>::max();
                u32 index_max = 0u;
                for (auto index: indices)
                {
                    index_min = std::min(index_min, index);
                    index_max = std::max(index_max, index);
                }
                std::cout << "  submesh[" << submesh_index << "] indices=" << indices.size()
                          << " tris=" << indices.size() / 3u << " index_range=[" << index_min << ", " << index_max
                          << ']';
                const auto &cache_materials = mesh->GetCacheMaterials();
                if (submesh_index < cache_materials.size())
                    std::cout << " material=" << cache_materials[submesh_index]._name
                              << " slot=" << cache_materials[submesh_index]._slot
                              << " diffuse=(" << cache_materials[submesh_index]._diffuse.r << ", "
                              << cache_materials[submesh_index]._diffuse.g << ", "
                              << cache_materials[submesh_index]._diffuse.b << ')';
                std::cout << '\n';
                u32 front_face_tris = 0u;
                u32 back_face_tris = 0u;
                for (size_t tri_index = 0u; tri_index + 2u < indices.size(); tri_index += 3u)
                {
                    const Vector3f &v0 = vertices[indices[tri_index]];
                    const Vector3f &v1 = vertices[indices[tri_index + 1u]];
                    const Vector3f &v2 = vertices[indices[tri_index + 2u]];
                    const Vector3f geometric_normal = CrossProduct(v1 - v0, v2 - v0);
                    const Vector3f &shading_normal = normals[indices[tri_index]];
                    if (DotProduct(geometric_normal, shading_normal) >= 0.0f)
                        ++front_face_tris;
                    else
                        ++back_face_tris;
                }
                std::cout << "    winding: geometric_normal_along_shading_normal=" << front_face_tris
                          << " opposite=" << back_face_tris << '\n';
            }
        }
        std::cout << std::flush;
    }

    struct TriangleKey
    {
        u32 _index[3]{};
        bool operator<(const TriangleKey &other) const
        {
            return std::tie(_index[0], _index[1], _index[2]) <
                   std::tie(other._index[0], other._index[1], other._index[2]);
        }
        bool operator==(const TriangleKey &other) const
        {
            return std::tie(_index[0], _index[1], _index[2]) ==
                   std::tie(other._index[0], other._index[1], other._index[2]);
        }
    };

    static Vector<TriangleKey> CollectTriangleKeys(const Mesh *mesh)
    {
        Vector<TriangleKey> keys;
        for (u16 submesh_index = 0u; submesh_index < mesh->SubmeshCount(); ++submesh_index)
        {
            const auto indices = mesh->GetIndices(submesh_index);
            for (size_t tri_index = 0u; tri_index + 2u < indices.size(); tri_index += 3u)
            {
                TriangleKey key{};
                key._index[0] = indices[tri_index];
                key._index[1] = indices[tri_index + 1u];
                key._index[2] = indices[tri_index + 2u];
                std::sort(std::begin(key._index), std::end(key._index));
                keys.emplace_back(key);
            }
        }
        std::sort(keys.begin(), keys.end());
        return keys;
    }

    // Verifies the runtime mesh pipeline: BVH index reorder (BuildDerivedData) and the
    // mesh artifact roundtrip used by the asset cache.
    static void DumpRuntimeMeshPipeline(const wchar_t *path)
    {
        FbxParser parser;
        MeshImportSetting setting;
        setting._import_flag = MeshImportSetting::kImportFlagMesh | MeshImportSetting::kImportFlagMaterial;
        setting._is_combine_mesh = true;
        parser.Parser(WString(path), setting);
        List<Ref<Mesh>> meshes;
        parser.GetMeshes(meshes);
        if (meshes.empty())
        {
            std::cout << "runtime pipeline: parser returned no mesh\n";
            return;
        }
        Mesh *mesh = meshes.front().get();
        Vector<TriangleKey> triangles_before = CollectTriangleKeys(mesh);
        mesh->BuildDerivedData();
        Vector<TriangleKey> triangles_after = CollectTriangleKeys(mesh);
        std::cout << "=== runtime mesh pipeline ===\n";
        std::cout << "BuildDerivedData: triangles_before=" << triangles_before.size()
                  << " triangles_after=" << triangles_after.size()
                  << " identical=" << (triangles_before == triangles_after)
                  << " triangle_count=" << mesh->GetTriangleCount()
                  << " derived_ready=" << mesh->HasDerivedData() << '\n';
        for (u16 submesh_index = 0u; submesh_index < mesh->SubmeshCount(); ++submesh_index)
            std::cout << "  submesh[" << submesh_index << "] tris=" << mesh->GetTriangleCount(submesh_index)
                      << " bvh_nodes=" << mesh->GetBVHNodeCount(submesh_index) << '\n';

        MeshArtifact artifact;
        // 模拟导入阶段回填的材质资产 guid，验证它能跟着 artifact 一起往返
        Vector<Guid> expected_material_assets;
        for (u16 slot = 0u; slot < mesh->GetCacheMaterials().size(); ++slot)
        {
            const Guid material_asset = Guid::Generate();
            mesh->SetCacheMaterialAssetGuid(slot, material_asset);
            expected_material_assets.emplace_back(material_asset);
        }
        if (!BuildMeshArtifact(*mesh, artifact))
        {
            std::cout << "BuildMeshArtifact FAILED\n";
            return;
        }
        AssetArtifactKey key;
        key._source_hash = 0x1111u;
        key._import_setting_hash = 0x2222u;
        key._dependency_hash = 0x3333u;
        key._importer_version = 3u;
        key._artifact_version = kMeshArtifactVersion;
        Vector<u8> data;
        const bool serialized = SerializeMeshArtifact(artifact, key, data);
        std::cout << "SerializeMeshArtifact=" << serialized << " bytes=" << data.size()
                  << " cache_materials=" << mesh->GetCacheMaterials().size() << '\n';
        if (!serialized)
            return;
        MeshArtifact restored;
        const bool deserialized = DeserializeMeshArtifact(data, key, restored);
        std::cout << "DeserializeMeshArtifact=" << deserialized << '\n';
        if (!deserialized)
            return;
        Ref<Mesh> rebuilt = CreateMeshFromArtifact(restored);
        std::cout << "rebuilt mesh: name=" << rebuilt->Name() << " verts=" << rebuilt->GetVertices().size()
                  << " normals=" << rebuilt->GetNormals().size() << " uvs=" << rebuilt->GetUVs(0).size()
                  << " tangents=" << rebuilt->GetTangents().size() << " submeshes=" << rebuilt->SubmeshCount()
                  << " cache_materials=" << rebuilt->GetCacheMaterials().size()
                  << " vertex_count=" << rebuilt->GetVertexCount()
                  << " triangle_count=" << rebuilt->GetTriangleCount()
                  << " derived_ready=" << rebuilt->HasDerivedData() << '\n';
        const auto rebuilt_vertices = rebuilt->GetVertices();
        Vector3f rebuilt_min(std::numeric_limits<f32>::max());
        Vector3f rebuilt_max(std::numeric_limits<f32>::lowest());
        for (const auto &v: rebuilt_vertices)
        {
            rebuilt_min.x = std::min(rebuilt_min.x, v.x);
            rebuilt_min.y = std::min(rebuilt_min.y, v.y);
            rebuilt_min.z = std::min(rebuilt_min.z, v.z);
            rebuilt_max.x = std::max(rebuilt_max.x, v.x);
            rebuilt_max.y = std::max(rebuilt_max.y, v.y);
            rebuilt_max.z = std::max(rebuilt_max.z, v.z);
        }
        std::cout << "rebuilt vertex_aabb: ";
        PrintAabb(AABB(rebuilt_min, rebuilt_max));
        std::cout << " bounds_count=" << rebuilt->BoundBox().size() << '\n';
        std::cout << "rebuilt triangles identical to source: "
                  << (CollectTriangleKeys(rebuilt.get()) == triangles_before) << '\n';
        const auto &source_materials = mesh->GetCacheMaterials();
        const auto &rebuilt_materials = rebuilt->GetCacheMaterials();
        std::cout << "material roundtrip: source=" << source_materials.size()
                  << " rebuilt=" << rebuilt_materials.size() << '\n';
        for (size_t material_index = 0u; material_index < rebuilt_materials.size(); ++material_index)
        {
            const auto &material = rebuilt_materials[material_index];
            std::cout << "  material[" << material_index << "] name=" << material._name
                      << " slot=" << material._slot << " source_id=" << material._source_id
                      << " diffuse=(" << material._diffuse.x << ", " << material._diffuse.y << ", "
                      << material._diffuse.z << ") roughness=" << material._roughness
                      << " albedo_tex=" << (material._textures[0].empty() ? "<none>" : material._textures[0])
                      << " guid_match="
                      << (material_index < expected_material_assets.size() &&
                          material._asset_guid == expected_material_assets[material_index])
                      << '\n';
        }
        std::cout << std::flush;
    }

}

int main(int argc, char **argv)
{
    // 统一初始化日志与分配器：文档反序列化路径中的 LOG_* 需要 LogMgr 就绪。
    LogMgr::Init();
    Allocator::Init();
    // DEBUG 构建下部分引擎系统（如 SceneMgr 构造的 TIMER_BLOCK）依赖 TimeMgr。
    TimeMgr::Init();

    if (argc == 2 && std::strcmp(argv[1], "--fbx-hierarchy-dump") == 0)
    {
        FbxManager *manager = FbxManager::Create();
        FbxIOSettings *settings = FbxIOSettings::Create(manager, IOSROOT);
        manager->SetIOSettings(settings);
        FbxImporter *importer = FbxImporter::Create(manager, "");
        FbxScene *scene = FbxScene::Create(manager, "hierarchy_dump");
        if (!importer->Initialize("I:\\Downloads\\Cornell_box_fbx\\Cornell_Box_-_from_real_data.fbx", -1,
                                  manager->GetIOSettings()) || !importer->Import(scene))
            return EXIT_FAILURE;

        const auto dump_node = [](FbxNode *node, const char *label)
        {
            const FbxVector4 local_translation = node->EvaluateLocalTransform().GetT();
            const FbxVector4 global_translation = node->EvaluateGlobalTransform().GetT();
            const FbxVector4 local_scale = node->EvaluateLocalTransform().GetS();
            std::cout << label << ' ' << node->GetName() << " local_t=(" << local_translation[0] << ", "
                      << local_translation[1] << ", " << local_translation[2] << ") local_s=("
                      << local_scale[0] << ", " << local_scale[1] << ", " << local_scale[2] << ") global_t=("
                      << global_translation[0] << ", " << global_translation[1] << ", " << global_translation[2]
                      << ")\n";
        };
        const auto dump_geo_mesh = [&dump_node, scene](const char *label)
        {
            FbxNode *root = scene->GetRootNode();
            for (int child_index = 0; child_index < root->GetChildCount(); ++child_index)
            {
                FbxNode *node = root->GetChild(child_index);
                if (std::strcmp(node->GetName(), "geo") != 0)
                    continue;
                dump_node(node, label);
                for (int mesh_index = 0; mesh_index < node->GetChildCount(); ++mesh_index)
                {
                    FbxNode *mesh_node = node->GetChild(mesh_index);
                    if (std::strcmp(mesh_node->GetName(), "Mesh") == 0)
                        dump_node(mesh_node, label);
                }
            }
        };

        dump_geo_mesh("raw");
        DumpFbxSceneSettings(scene, "raw");
        FbxAxisSystem::DirectX.DeepConvertScene(scene);
        dump_geo_mesh("axis");
        DumpFbxSceneSettings(scene, "axis");
        FbxSystemUnit::m.ConvertScene(scene);
        dump_geo_mesh("unit");
        DumpFbxSceneSettings(scene, "unit");
        std::cout << "\n=== full scene dump (after axis+unit convert) ===\n";
        DumpFbxNodeRecursive(scene->GetRootNode(), 0);
        importer->Destroy();
        manager->Destroy();
        const wchar_t *fbx_path = L"I:\\Downloads\\Cornell_box_fbx\\Cornell_Box_-_from_real_data.fbx";
        std::cout << "\n=== engine parser dump ===\n";
        DumpParsedMeshes(fbx_path, false, false);
        DumpParsedMeshes(fbx_path, true, false);
        DumpParsedMeshes(fbx_path, true, true);
        DumpRuntimeMeshPipeline(fbx_path);
        std::_Exit(EXIT_SUCCESS);
    }

    if (argc == 2 && std::strcmp(argv[1], "--animation-tests") == 0)
    {
        RunAnimationTests();
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return EXIT_SUCCESS;
    }

    if (argc == 2 && std::strcmp(argv[1], "--artifact-cache-tests") == 0)
    {
        TestResult result;
        RunTest(result, "AssetArtifact container roundtrip", TestArtifactContainerRoundtrip);
        RunTest(result, "DerivedDataCache roundtrip", TestDerivedDataCacheRoundtrip);
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return result._failed == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (argc == 2 && std::strcmp(argv[1], "--asset-registry-tests") == 0)
    {
        TestResult result;
        RunTest(result, "AssetRegistry snapshot publish", TestAssetRegistrySnapshotPublish);
        RunTest(result, "AssetRegistry failed update keeps snapshot", TestAssetRegistryFailedUpdateKeepsSnapshot);
        RunTest(result, "AssetRegistry rejects stale update", TestAssetRegistryRejectsStaleUpdate);
        RunTest(result, "AssetRegistry concurrent resolve", TestAssetRegistryConcurrentResolve);
        RunTest(result, "AssetRegistry slot reuse invalidates handle", TestAssetRegistrySlotReuseInvalidatesHandle);
        RunTest(result, "AssetRegistry publish event", TestAssetRegistryPublishEvent);
        RunTest(result, "AssetRegistry dependency graph", TestAssetRegistryDependencyGraph);
        RunTest(result, "AssetRef resolves registry snapshot", TestAssetRefStates);
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return result._failed == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (argc == 2 && std::strcmp(argv[1], "--ui-element-roundtrip") == 0)
    {
        TestResult result;
        RunTest(result, "UIElement tree serialization roundtrip", TestUIElementTreeSerializationRoundtrip);
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return result._failed == 0u ? EXIT_SUCCESS : s_ui_element_roundtrip_failure;
    }
    if (argc == 2 && std::strcmp(argv[1], "--widget-asset-roundtrip") == 0)
    {
        TestResult result;
        RunTest(result, "WidgetAsset document serialization roundtrip", TestWidgetAssetDocumentSerializationRoundtrip);
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return result._failed == 0u ? EXIT_SUCCESS : s_widget_asset_roundtrip_failure;
    }
    if (argc == 2 && std::strcmp(argv[1], "--widget-asset-instance") == 0)
    {
        TestResult result;
        RunTest(result, "WidgetAsset runtime instantiation", TestWidgetAssetRuntimeInstantiation);
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return result._failed == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && std::strcmp(argv[1], "--widget-hierarchy-roundtrip") == 0)
    {
        TestResult result;
        RunTest(result, "WidgetAsset hierarchy roundtrip", TestWidgetAssetHierarchyRoundtrip);
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return result._failed == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && std::strcmp(argv[1], "--widget-asset-guid") == 0)
    {
        TestResult result;
        RunTest(result, "WidgetAsset Guid persistence", TestWidgetAssetGuidPersistence);
        RunTest(result, "WidgetAsset clone and duplicate Guid", TestWidgetAssetCloneAndDuplicateGuid);
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return result._failed == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (argc == 2 && std::strcmp(argv[1], "--automation-security-tests") == 0)
    {
        const bool passed = RunAutomationCoreTests() && RunAutomationTransportTests() &&
                            RunAutomationCommandTests() && RunAIAssistantTests();
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return passed ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    RunAutomationCoreTests();
    RunAutomationReadModelTests();
    RunAutomationAdapterTests();
    RunAutomationTransportTests();
    RunAutomationCommandTests();
    RunAIAssistantTests();
    RunAnimationTests();
    RunEntityGuidUnitTests();
    RunAllocatorTests();// 内部负责 Shutdown
    return EXIT_SUCCESS;
}
