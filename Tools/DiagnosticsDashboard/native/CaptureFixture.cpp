#include "CaptureExporter.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#include "Render/FrameDebugger/FrameCaptureFinalizer.h"
#include <filesystem>
#include <fstream>
#include <iostream>

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Render::FrameDebugger;
    if (argc != 2 || std::filesystem::exists(argv[1])) return 2;
    FrameCaptureSession session(FrameCaptureOptions{});
    auto *writer = session.CreateWriter(1, "Controlled CPU writer fixture; no GPU");
    if (!writer) return 3;
    int resource_tag = 0;
    const auto resource_name = writer->InternString("FixtureResource");
    const auto resource_id = writer->RegisterObject(&resource_tag, ECaptureObjectType::kTexture, resource_name);
    RenderGraphResourceAccessCapture access{};
    access._resource_id = resource_id;
    access._resource_name = resource_name;
    access._handle_id = 7;
    access._handle_version = 1;
    access._usage = 1;
    writer->RecordRenderGraphResourceAccess(access);
    writer->RecordRenderGraphResourceAccess(access);
    access._handle_version = 2;
    access._usage = 2;
    writer->RecordRenderGraphResourceAccess(access);
    RenderGraphPassCapture pass{};
    pass._name = writer->InternString("WritePass");
    pass._output_count = 1;
    auto write_event = writer->RecordRenderGraphPassEvent(pass);
    writer->EndEvent(write_event, EFrameEventExecutionResult::kExecuted);
    writer->SetCurrentParentEventId(write_event);
    DispatchEventCapture dispatch{};
    dispatch._group_num_x = dispatch._group_num_y = dispatch._group_num_z = 1;
    auto dispatch_event = writer->RecordDispatchEvent(dispatch);
    writer->EndEvent(dispatch_event, EFrameEventExecutionResult::kExecuted);
    pass._name = writer->InternString("ReadWritePass");
    pass._input_range_begin = 1;
    pass._input_count = 1;
    pass._output_range_begin = 2;
    auto read_event = writer->RecordRenderGraphPassEvent(pass);
    writer->EndEvent(read_event, EFrameEventExecutionResult::kRecordedOnly);
    writer->SetCurrentParentEventId(read_event);
    auto draw_event = writer->RecordDrawEvent(DrawEventCapture{}, 0, 0);
    writer->EndEvent(draw_event, EFrameEventExecutionResult::kSkippedPsoNotReady);
    ResourceBarrierCapture barrier{};
    barrier._resource_id = resource_id;
    barrier._resource_name = resource_name;
    barrier._before = 1;
    barrier._after = 2;
    writer->EndEvent(writer->RecordBarrierEvent(barrier), EFrameEventExecutionResult::kRecordedOnly);
    FrameCapture capture;
    FrameCaptureFinalizer::Finalize(session, capture);
    capture.CalculateStatistics();
    if (capture.Events().size() != 5 || capture.RGPasses().size() != 2 || capture.RGResourceAccesses().size() != 3) return 4;
    std::ofstream output(argv[1], std::ios::binary);
    Diagnostics::WriteCapture(output, capture);
    if (!output.good()) return 5;
    std::cout << "PASS controlled public Writer/Finalizer fixture; no GPU execution\n";
    return 0;
}
