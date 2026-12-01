#include "Widgets/GraphicsAnalyzerModel.h"
#include "Widgets/GraphicsAnalyzerPreviewState.h"
#include "Render/FrameDebugger/FrameCaptureFinalizer.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#include <array>
#include <exception>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Editor;
using namespace Ailu::Render::FrameDebugger;
using namespace Ailu::Render::RDG;

namespace
{
    u32 s_check_count = 0u;
    constexpr u32 kPrimaryRecord = 7u;
    constexpr u32 kOtherRecord = 11u;
    constexpr std::array<u64, 3> kExecutions{101u, 102u, 201u};
    constexpr std::array<u64, 3> kViews{11u, 11u, 22u};

    void Require(bool condition, const char *message)
    {
        ++s_check_count;
        if (!condition)
            throw std::runtime_error(message);
    }

    RenderGraphDebugSnapshot MakeGraph(u64 execution_id, u64 view_id, u32 output_version = 2u)
    {
        RenderGraphDebugSnapshot graph;
        graph._execution_id = execution_id;
        graph._view_id = view_id;
        graph._camera_name = "RepeatedCamera";
        RenderGraphTextureSnapshot texture;
        texture._handle = {5u, output_version};
        texture._name = "RepeatedTexture";
        texture._has_physical_desc = true;
        texture._physical_desc._extent = {64u, 64u, 1u};
        texture._physical_desc._mip_levels = 4u;
        texture._physical_desc._array_layers = 6u;
        graph._textures.push_back(texture);
        for (u32 record_index : {kPrimaryRecord, kOtherRecord})
        {
            RenderGraphPassSnapshot pass;
            pass._name = "RepeatedPass";
            pass._record_index = record_index;
            pass._name_ordinal = record_index == kPrimaryRecord ? 0u : 1u;
            pass._sorted_index = record_index == kPrimaryRecord ? 1u : 0u;
            for (bool is_output : {false, true})
            {
                RenderGraphPassAccessSnapshot access;
                access._handle = {5u, is_output ? output_version : 1u};
                access._resource_name = "RepeatedTexture";
                access._access_index = 0u;
                access._is_output = is_output;
                access._is_texture = true;
                access._access._mip_level = is_output ? 2u : 0u;
                access._access._array_slice = is_output ? 3u : 0u;
                pass._accesses.push_back(access);
            }
            graph._passes.push_back(pass);
        }
        return graph;
    }

    Ref<const FrameCapture> MakeCapture(u32 revision)
    {
        FrameCaptureOptions options;
        options._output_mode = EFrameCaptureOutputMode::kMetadataOnly;
        FrameCaptureSession session(options);
        for (u32 index = 0u; index < kExecutions.size(); ++index)
        {
            auto graph = MakeGraph(kExecutions[index], kViews[index]);
            auto owned_graph = session.CaptureGraphSnapshot(graph);
            Require(owned_graph != nullptr, "fixture: metadata snapshot was rejected");
            graph._passes.clear();
            Require(owned_graph->_passes.size() == 2u, "fixture: snapshot aliases mutable producer storage");
            auto *writer = session.CreateWriter(index, "RepeatedCommandGroup");
            Require(writer != nullptr, "fixture: writer allocation failed");
            RenderGraphPassCapture pass;
            pass._name = writer->InternString("RepeatedPass");
            pass._view_id = kViews[index];
            pass._graph_execution_id = kExecutions[index];
            pass._pass_record_index = kPrimaryRecord;
            // Finalizer sorts these commands in reverse creation order, making IDs differ from vector offsets.
            writer->SetCommandIndex(90u);
            const u32 pass_event = writer->RecordRenderGraphPassEvent(pass);
            writer->SetCommandIndex(80u);
            const u32 scope_event = writer->BeginEvent(EFrameEventType::kProfilerScope, writer->InternString("NestedScope"), pass_event);
            writer->SetCurrentParentEventId(scope_event);
            writer->SetCommandIndex(30u);
            writer->RecordDrawEvent({}, 0u, 0u);
            writer->SetCommandIndex(20u);
            writer->RecordDispatchEvent({});
            writer->SetCommandIndex(10u);
            writer->RecordBarrierEvent({});
            writer->SetCommandIndex(5u);
            pass._pass_record_index = kOtherRecord;
            writer->RecordRenderGraphPassEvent(pass);
            writer->SetCommandIndex(1u);
            writer->BeginEvent(EFrameEventType::kCommandGroup, writer->InternString("OutsideGraph"));
        }
        auto capture = MakeRef<FrameCapture>();
        FrameCaptureFinalizer::Finalize(session, *capture);
        capture->CalculateStatistics();
        capture->Statistics()._capture_revision = revision;
        Require(!session.IsTruncated(), "fixture: capture was unexpectedly truncated");
        Require(capture->Graphs().size() == 3u && capture->RGPasses().size() == 6u, "fixture: finalizer lost graph/pass metadata");
        Require(capture->Events().size() == 21u, "fixture: finalizer lost events");
        Require(capture->Events().front()._event_id == 6u, "fixture: IDs unexpectedly equal sorted vector offsets");
        return capture;
    }

    void RequireCleared(const GraphicsAnalyzerModel &model, const char *message)
    {
        const auto &selection = model.Selection();
        Require(selection._event_id == kInvalidFrameEventId && selection._pass_record_index == ~0u &&
                    selection._access_index == ~0u && !selection._resource_handle.IsValid() &&
                    selection._mip_level == 0u && selection._array_slice == 0u, message);
    }

    void CheckCapturedNavigation()
    {
        auto capture = MakeCapture(41u);
        GraphicsAnalyzerModel model;
        model.SetCapture(capture);
        Require(model.Capture() == capture && model.Graph() == capture->Graphs().front(), "capture/source references disagree");
        Require(model.Selection()._capture_revision == 41u && model.Selection()._frame_index == 0u, "capture identity was not propagated");
        RequireCleared(model, "new capture retained selection");
        for (u32 index = 0u; index < kExecutions.size(); ++index)
        {
            const u32 base_event = index * 7u;
            Require(model.SelectGraph(kExecutions[index]), "execution ID selection failed");
            Require(model.Selection()._view_id == kViews[index], "same-name graph selected the wrong View");
            Require(model.Pass(kPrimaryRecord) && model.Pass(kPrimaryRecord)->_sorted_index == 1u, "pass record ID was treated as an offset");
            Require(model.Event(base_event + 2u) && model.Event(base_event + 2u)->_type == EFrameEventType::kDraw, "event ID was treated as an offset");
            // Each child traverses a profiler ancestor before reaching its pass payload.
            for (u32 child_offset : {2u, 3u, 4u})
            {
                Require(model.SelectEvent(base_event + child_offset), "nested event selection failed");
                Require(model.Selection()._event_id == base_event + child_offset && model.Selection()._view_id == kViews[index] &&
                            model.Selection()._graph_execution_id == kExecutions[index] && model.Selection()._pass_record_index == kPrimaryRecord,
                        "nested event resolved another execution's same-name pass");
            }
            Require(model.SelectPass(kOtherRecord), "same-name second pass selection failed");
            Require(model.Selection()._event_id == base_event + 5u, "pass-to-event payload mapping used name or sorted offset");
            Require(model.SelectAccess(kPrimaryRecord, 0u, false), "input access selection failed");
            Require(model.Selection()._resource_handle == RGHandle{5u, 1u} && !model.Selection()._is_output, "input handle version was lost");
            Require(model.SelectAccess(kPrimaryRecord, 0u, true), "output access selection failed");
            Require(model.Selection()._resource_handle == RGHandle{5u, 2u} && model.Selection()._is_output &&
                        model.Selection()._mip_level == 2u && model.Selection()._array_slice == 3u, "output access/subresource identity was lost");
            model.SelectSubresource(99u, 99u);
            Require(model.Selection()._mip_level == 3u && model.Selection()._array_slice == 5u, "subresource selection exceeded physical descriptor");
            Require(!model.SelectResource({5u, 99u}), "resource selection ignored handle version");
            Require(model.SelectResource({5u, 1u}) && !model.Selection()._is_output, "resource version selected wrong access direction");
            Require(!model.SelectAccess(kPrimaryRecord, 99u, true) && !model.SelectPass(999u), "missing access/pass was accepted");
        }
        Require(model.SelectAccess(kPrimaryRecord, 0u, true), "selection setup failed");
        const u64 revision_before_invalid = model.Revision();
        Require(!model.SelectGraph(999u) && !model.SelectEvent(999u), "missing graph/event was accepted");
        Require(model.Revision() == revision_before_invalid && model.Selection()._graph_execution_id == 201u, "invalid lookup mutated navigation");
        Require(model.SelectGraph(101u), "View switch failed");
        RequireCleared(model, "View switch retained a previous execution's access");
        Require(model.SelectAccess(kPrimaryRecord, 0u, true) && model.SelectGraph(102u), "same-View execution switch failed");
        RequireCleared(model, "same-View execution switch retained resource selection");
        Require(model.SelectEvent(6u) && !model.Graph() && model.Selection()._event_id == 6u, "non-graph event inherited unrelated graph context");
        Require(model.Selection()._pass_record_index == ~0u && !model.Selection()._resource_handle.IsValid(), "non-graph event retained pass/resource");
        Require(model.SelectGraph(201u) && model.SelectAccess(kPrimaryRecord, 0u, true), "capture replacement setup failed");
        model.SetCapture(MakeCapture(42u));
        Require(model.Selection()._capture_revision == 42u && model.Selection()._graph_execution_id == 101u, "replacement capture identity was stale");
        RequireCleared(model, "new capture revision retained previous selection");
        model.SetCapture(nullptr);
        Require(!model.Graph() && model.Graphs().empty() && !model.Capture(), "cleared capture retained immutable references");
        RequireCleared(model, "cleared capture retained selection");
    }

    void CheckLiveIsolation()
    {
        GraphicsAnalyzerModel no_capture;
        no_capture.SetLiveSnapshots({MakeGraph(701u, 11u)});
        Require(no_capture.Source() == EFrameAnalysisSource::kCaptured && !no_capture.Capture() &&
                    !no_capture.Graph() && no_capture.Graphs().empty(), "captured source without capture exposed live graphs");
        no_capture.SetSource(EFrameAnalysisSource::kLive);
        Require(no_capture.SelectAccess(kPrimaryRecord, 0u, true), "no-capture live source setup failed");
        no_capture.SetSource(EFrameAnalysisSource::kCaptured);
        Require(!no_capture.Graph() && no_capture.Graphs().empty(), "switching to absent capture retained a live graph");
        RequireCleared(no_capture, "switching to absent capture retained live access selection");

        auto capture = MakeCapture(51u);
        GraphicsAnalyzerModel model;
        model.SetCapture(capture);
        model.SetLiveSnapshots({MakeGraph(901u, 22u, 4u), MakeGraph(801u, 11u, 3u)});
        Require(model.Graph() == capture->Graphs().front(), "live publication overwrote captured graph");
        model.SetSource(EFrameAnalysisSource::kLive);
        Require(model.Graphs().size() == 2u && model.Selection()._capture_revision == 0u, "live source retained captured revision");
        Require(model.SelectGraph(901u) && model.SelectAccess(kPrimaryRecord, 0u, true), "live access selection failed");
        Require(model.Selection()._resource_handle == RGHandle{5u, 4u} && model.Selection()._event_id == kInvalidFrameEventId,
                "live access resolved historical event/handle");
        model.SelectSubresource(3u, 5u);
        Require(model.Selection()._mip_level == 3u && model.Selection()._array_slice == 5u, "custom live subresource setup failed");
        Require(!model.SelectEvent(2u) && !model.SelectGraph(101u), "live source accepted historical event/execution");
        const auto live_graph = model.Graph();
        model.SetCapture(MakeCapture(52u));
        Require(model.Graph() == live_graph && model.Selection()._graph_execution_id == 901u, "capture publication stole live selection");
        model.SetLiveSnapshots({MakeGraph(811u, 11u, 7u), MakeGraph(921u, 22u, 8u)});
        Require(model.Selection()._graph_execution_id == 921u && model.Selection()._view_id == 22u &&
                    model.Selection()._resource_handle == RGHandle{5u, 8u}, "live refresh did not follow View/access with fresh identity");
        Require(model.Selection()._mip_level == 3u && model.Selection()._array_slice == 5u,
                "live refresh replaced user's mip/slice with access defaults");
        auto reduced_texture = MakeGraph(922u, 22u, 9u);
        reduced_texture._textures.front()._physical_desc._mip_levels = 2u;
        reduced_texture._textures.front()._physical_desc._array_layers = 2u;
        for (auto &pass : reduced_texture._passes)
            for (auto &access : pass._accesses)
            {
                access._access._mip_level = 0u;
                access._access._array_slice = 0u;
            }
        model.SetLiveSnapshots({reduced_texture});
        Require(model.Selection()._graph_execution_id == 922u && model.Selection()._resource_handle == RGHandle{5u, 9u} &&
                    model.Selection()._pass_record_index == kPrimaryRecord && model.Selection()._access_index == 0u && model.Selection()._is_output,
                "physical descriptor shrink lost the still-valid live access");
        Require(model.Selection()._mip_level == 1u && model.Selection()._array_slice == 1u,
                "live descriptor shrink did not clamp preserved user's mip/slice");
        auto vanished_slot = MakeGraph(931u, 22u);
        vanished_slot._passes.clear();
        model.SetLiveSnapshots({vanished_slot});
        RequireCleared(model, "vanished live access retained stale selection");
        model.SetSource(EFrameAnalysisSource::kCaptured);
        Require(model.Selection()._capture_revision == 52u && model.Graph() == model.Capture()->Graphs().front(), "captured source reused live snapshot");
        RequireCleared(model, "source switch retained live selection");
        Require(model.SelectGraph(201u) && model.SelectAccess(kPrimaryRecord, 0u, true) &&
                    model.Selection()._resource_handle == RGHandle{5u, 2u}, "captured handle was rebound to current live handle");
        model.SetLiveSnapshots({});
        Require(model.Selection()._graph_execution_id == 201u, "clearing live snapshots changed captured context");
        model.SetSource(EFrameAnalysisSource::kLive);
        Require(!model.Graph() && model.Graphs().empty(), "empty live source exposed historical graphs");
        RequireCleared(model, "empty live source retained historical selection");
        // This target deliberately has no Engine link: metadata navigation cannot issue a GPU/live-preview request.
    }

    void CheckLiveLifetimeSelection()
    {
        const auto fixture = [](u64 execution, u32 resource_id, u32 version)
        {
            auto graph = MakeGraph(execution, 11u);
            graph._scene_identity = 100u;
            RenderGraphResourceSnapshot resource;
            resource._handle = {resource_id, version};
            resource._name = "UnreferencedBuffer";
            resource._is_texture = false;
            graph._resources.push_back(resource);
            return graph;
        };
        GraphicsAnalyzerModel model;
        auto graph = fixture(1001u, 50u, 0u);
        model.SetLiveSnapshots({graph});
        model.SetSource(EFrameAnalysisSource::kLive);
        Require(model.SelectPass(kPrimaryRecord), "lifetime cursor setup");
        Require(model.SelectResource({50u, 0u}, false), "unreferenced lifetime resource cannot be selected");
        Require(model.Selection()._pass_record_index == kPrimaryRecord && model.Selection()._access_index == ~0u,
            "band selection changed cursor or invented an access");
        Require(!model.SelectResource({50u, 99u}, false) && model.Selection()._resource_handle == RGHandle{50u, 0u},
            "invalid band version mutated selection");
        auto next = fixture(1002u, 60u, 3u);
        // Deliberately reuse the previous ID for a different role. Identity may only follow the unique role/name and type.
        auto recycled = next._resources.front();
        recycled._handle = {50u, 0u};
        recycled._name = "DifferentBuffer";
        next._resources.push_back(recycled);
        model.SetLiveSnapshots({next});
        Require(model.Selection()._resource_handle == RGHandle{60u, 3u} && model.Selection()._pass_record_index == kPrimaryRecord &&
            model.Selection()._access_index == ~0u, "live band selection did not follow fresh role/version while retaining cursor");
        auto duplicate = fixture(1003u, 70u, 2u);
        auto ambiguous = duplicate._resources.front();
        ambiguous._handle = {71u, 1u};
        duplicate._resources.push_back(ambiguous);
        model.SetLiveSnapshots({duplicate});
        Require(!model.Selection()._resource_handle.IsValid(), "ambiguous resource name silently rebound to one allocation");
        graph = fixture(1004u, 80u, 0u);
        model.SetLiveSnapshots({graph});
        Require(model.SelectResource({80u, 0u}, false), "band reselection failed");
        auto wrong_type = fixture(1005u, 90u, 0u);
        wrong_type._resources.front()._is_texture = true;
        model.SetLiveSnapshots({wrong_type});
        Require(!model.Selection()._resource_handle.IsValid(), "same name with changed resource type retained selection");
        graph = fixture(1006u, 100u, 1u);
        model.SetLiveSnapshots({graph});
        Require(model.SelectPass(kPrimaryRecord) && model.SelectResource({100u, 1u}, false), "scene reset setup failed");
        auto other_scene = fixture(1007u, 100u, 1u);
        other_scene._scene_identity = 200u;
        model.SetLiveSnapshots({other_scene});
        RequireCleared(model, "scene switch retained coincidentally equal resource/pass identity");
        auto imported = fixture(1008u, 110u, 1u);
        imported._resources.front()._is_imported = true;
        model.SetLiveSnapshots({imported});
        Require(model.SelectResource({110u, 1u}, false), "imported band selection failed");
        auto imported_next = fixture(1009u, 120u, 2u);
        imported_next._resources.front()._is_imported = true;
        model.SetLiveSnapshots({imported_next});
        Require(model.Selection()._resource_handle == RGHandle{120u, 2u} && model.Selection()._pass_record_index == ~0u,
            "unreferenced imported resource required an invented pass or stale handle");
        auto vanished = fixture(1010u, 130u, 0u);
        vanished._resources.clear();
        model.SetLiveSnapshots({vanished});
        RequireCleared(model, "vanished resource retained a stale band selection");
    }

    void CheckPreviewOwnership()
    {
        GraphicsAnalyzerPreviewState state;
        Require(!state.Claim(0u) && !state.Release(0u) && state.Revision() == 0u, "zero owner changed preview state");
        Require(state.Claim(10u) && state.IsOwner(10u) && state.Revision() == 1u, "first preview owner claim failed");
        Require(state.Claim(10u) && state.Revision() == 1u, "repeated claim invalidated current owner's preview");
        Require(!state.Release(20u) && state.IsOwner(10u) && state.Revision() == 1u, "non-owner released current preview");
        Require(state.Claim(20u) && state.IsOwner(20u) && !state.IsOwner(10u) && state.Revision() == 2u, "explicit focus transfer failed");
        Require(!state.Release(10u) && state.IsOwner(20u) && state.Revision() == 2u, "old owner cleared successor's preview");
        Require(state.Release(20u) && !state.IsOwner(20u) && state.Revision() == 3u, "current owner release failed");
        Require(!state.Release(20u) && state.Revision() == 3u, "repeated close/release changed preview revision");
        Require(state.Claim(10u) && state.Revision() == 4u, "preview ownership could not be reclaimed");
    }

    void CheckDependencyNavigation()
    {
        auto graph = MakeGraph(801u, 11u);
        graph._passes[1]._accesses[1]._handle = {5u, 1u};
        RenderGraphDependencySnapshot dependency;
        dependency._producer_record_index = kOtherRecord;
        dependency._consumer_record_index = kPrimaryRecord;
        dependency._handle = {5u, 1u};
        dependency._access = graph._passes[0]._accesses[0]._access;
        graph._dependencies.push_back(dependency);
        dependency._is_ordering_only = true;
        graph._dependencies.push_back(dependency);
        auto repeated = graph._passes[0]._accesses[0];
        repeated._access_index = 8u;
        graph._passes[0]._accesses.push_back(repeated);
        graph._dependencies.push_back(graph._dependencies[0]);
        GraphicsAnalyzerModel model;
        model.SetLiveSnapshots({graph, MakeGraph(802u, 22u)});
        model.SetSource(EFrameAnalysisSource::kLive);
        Require(model.SelectDependency(0u), "dependency consumer navigation failed");
        Require(model.Selection()._dependency_index == 0u && model.Selection()._pass_record_index == kPrimaryRecord &&
                model.Selection()._resource_handle == RGHandle{5u, 1u} && !model.Selection()._is_output,
                "dependency selected a name-matched or wrong resource/access");
        Require(!model.SelectDependency(3u) && model.Selection()._dependency_index == 0u, "invalid dependency changed selection");
        Require(model.SelectDependency(2u) && model.Selection()._access_index == 8u, "identical repeated read did not select its own access slot");
        Require(model.SelectDependency(1u) && model.Selection()._dependency_index == 1u &&
                model.Selection()._pass_record_index == kOtherRecord && model.Selection()._is_output,
                "ordering-only edge fabricated a consumer input");
        Require(model.SelectPass(kPrimaryRecord) && model.Selection()._dependency_index == ~0u, "pass selection retained dependency");
        Require(model.SelectDependency(0u) && model.SelectGraph(802u) && model.Selection()._dependency_index == ~0u,
                "graph switch retained an old dependency identity");
        graph._dependencies[0]._access._mip_level = 3u;
        graph._execution_id = 803u;
        model.SetLiveSnapshots({graph});
        Require(!model.SelectDependency(0u), "dependency matched an incompatible subresource access");
    }
}

int main()
{
    try
    {
        CheckCapturedNavigation();
        CheckLiveIsolation();
        CheckLiveLifetimeSelection();
        CheckPreviewOwnership();
        CheckDependencyNavigation();
        std::cout << "GraphicsAnalyzerModelSmoke PASS checks=" << s_check_count << " (CPU metadata/navigation/ownership only)\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "GraphicsAnalyzerModelSmoke FAIL check=" << s_check_count << ": " << error.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cerr << "GraphicsAnalyzerModelSmoke FAIL check=" << s_check_count << ": unknown exception\n";
        return 2;
    }
}
