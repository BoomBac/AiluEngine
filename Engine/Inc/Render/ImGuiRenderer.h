#include "Framework/Core/CoreMinimal.h"
namespace Ailu::RHI::DX12 { struct DescriptorRecording; class D3DDescriptorMgr; }

namespace Ailu
{
    namespace Render
    {
        class RHICommandBuffer;
        class RenderTexture;
        class AILU_API ImGuiRenderer
        {
        public:
            static void Init();
            static void Shutdown();
            static bool IsInitialized();
            static ImGuiRenderer &Get();
            ImGuiRenderer();
            ~ImGuiRenderer();
            void Render(RHICommandBuffer* cmd);
            void BeginFrame();
            void RecordImguiUsedTexture(RenderTexture *tex);
        private:
            friend class RHI::DX12::D3DDescriptorMgr;
            Ref<RHI::DX12::DescriptorRecording> DescriptorRecording();
            Ref<RHI::DX12::DescriptorRecording> _descriptor_recording;
            bool _frame_open = false;
        };
    }
}
