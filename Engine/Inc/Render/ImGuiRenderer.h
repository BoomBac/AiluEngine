#include "Framework/Core/CoreMinimal.h"
#include <set>

namespace Ailu::RHI::DX12 { struct DescriptorRecording; }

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
            static ImGuiRenderer &Get();
            ImGuiRenderer();
            ~ImGuiRenderer();
            void Render(RHICommandBuffer* cmd);
            void BeginFrame();
            Ref<RHI::DX12::DescriptorRecording> DescriptorRecording();
            void RecordImguiUsedTexture(RenderTexture *tex);
        private:
            // Add any necessary private members here, such as context or state
            std::set<RenderTexture *> _imgui_used_rt;
            Ref<RHI::DX12::DescriptorRecording> _descriptor_recording;
            bool _frame_open = false;
        };
    }
}
