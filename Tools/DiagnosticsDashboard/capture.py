"""S7 自有 immutable capture 文件回放；资源版本不合并，执行状态不推定。"""
import json
from pathlib import Path
from adapters import AdapterError, Envelope, Metadata, Number, ReadJson, LoadImageCapture
from images import InspectImage

kEventTypes = ("frame", "render_graph_pass", "command_group", "profiler_scope", "set_render_target", "clear_target", "draw", "dispatch",
               "dispatch_rays", "build_acceleration_structure", "resource_upload", "resource_barrier", "uav_barrier", "copy_counter",
               "readback", "present", "debugger_internal")
kExecutionResults = ("executed", "recorded_only", "skipped_shader_not_ready", "skipped_pso_not_ready", "skipped_invalid_dispatch",
                     "skipped_invalid_resource", "skipped_unknown")


def EnumName(value, names):
    return names[value] if type(value) is int and 0 <= value < len(names) else "unavailable"


def LoadFrameCapture(path):
    value, source = ReadJson(path)
    if (type(value.get("capture_schema_version")) is not int or value["capture_schema_version"] != 1
            or value.get("producer") != "S7 immutable FrameCapture consumer"):
        raise AdapterError("未知 immutable capture adapter 版本/producer")
    if not isinstance(value.get("events"), list) or not isinstance(value.get("passes"), list):
        raise AdapterError("缺少 events/passes")
    result = Envelope("immutable-frame-capture-v1", [source], Metadata())
    result.update(events=[], passes=value["passes"], barriers=value.get("barriers"), pso_lookups=value.get("pso_lookups"),
                  truncated=value.get("truncated"), resource_lifetime=None, physical_allocation_bytes=None, edges=[])
    index = {}
    for event in value["events"]:
        if not isinstance(event, dict):
            raise AdapterError("event 必须为对象")
        identity = Number(event.get("id"), "event.id", True)
        if identity in index:
            raise AdapterError("重复 event ID")
        row = dict(event, event_type=EnumName(event.get("type"), kEventTypes), execution_state=EnumName(event.get("execution_result"), kExecutionResults))
        index[identity] = row
        result["events"].append(row)
    for event in result["events"]:
        visited, current, depth = set(), event, 0
        while "parent" in current and current["parent"] is not None:
            parent = current["parent"]
            if parent in visited:
                raise AdapterError("event parent 存在环")
            visited.add(parent)
            if parent not in index:
                result["warnings"].append("parent 不在此 capture 中: " + str(parent))
                depth = None
                break
            current = index[parent]
            depth += 1
        event["depth"] = depth if "parent" in current else None
    pass_ids = set()
    for entry in result["passes"]:
        identity = Number(entry.get("id"), "pass.id", True)
        if identity in pass_ids:
            raise AdapterError("重复 pass ID")
        pass_ids.add(identity)
        for access in entry.get("accesses", []):
            if not all(access.get(field) is not None for field in ("handle_id", "version", "direction")):
                result["warnings"].append("资源版本/方向缺失，未产生依赖边")
                continue
            Number(access["handle_id"], "handle_id", True)
            Number(access["version"], "version", True)
            resource = "r" + str(access["handle_id"]) + "v" + str(access["version"])
            node = "p" + str(identity)
            if access["direction"] not in ("read", "write"):
                raise AdapterError("未知 access direction")
            result["edges"].append(dict(source=resource if access["direction"] == "read" else node,
                                        target=node if access["direction"] == "read" else resource,
                                        resource_id=access.get("resource_id"), handle_id=access["handle_id"], version=access["version"],
                                        usage=access.get("usage"), direction=access["direction"]))
    result["warnings"].append("executed 是 capture 的 CPU 记录状态，不证明 GPU 真执行；未从访问范围推断物理生命周期/alias/显存。")
    return result


def FilterEvents(capture, query="", event_type=None, state=None):
    return [event for event in capture["events"] if query.casefold() in str(event.get("name", "")).casefold()
            and (event_type is None or event["event_type"] == event_type) and (state is None or event["execution_state"] == state)]


def ExportDot(capture):
    lines = ["digraph capture {", "  rankdir=LR;"]
    for entry in capture["passes"]:
        lines.append("  p" + str(entry["id"]) + " [shape=box,label=" + json.dumps(entry.get("name", "unavailable"), ensure_ascii=True) + "];")
    for edge in capture["edges"]:
        lines.append("  " + edge["source"] + " -> " + edge["target"] + ";")
    lines.append("}")
    return "\n".join(lines) + "\n"


def ReplayImages(path, channel="r", pixel=None):
    capture = LoadImageCapture(path)
    frames = capture["frames"]
    expected = capture["capture"]["frame_count"]
    interval = capture["capture"]["frame_interval"]
    failures = []
    if capture["capture"]["state"] != "completed" or len(frames) != expected:
        failures.append("capture 未完成或帧数不符")
    analyses = []
    previous = None
    for index, frame in enumerate(frames):
        if frame["capture_index"] != index or (previous is not None and frame["engine_frame"] - previous != interval):
            failures.append("capture/engine frame 连续性不符")
        previous = frame["engine_frame"]
        if not frame["available"]:
            failures.append("图像文件缺失: " + frame["path"])
            continue
        try:
            analysis = InspectImage(frame["path"], channel=channel, pixel=pixel)
            if analysis["width"] != capture["capture"]["width"] or analysis["height"] != capture["capture"]["height"]:
                failures.append("manifest/image 尺寸不符")
            analyses.append(dict(capture_index=frame["capture_index"], engine_frame=frame["engine_frame"], image=analysis))
        except (OSError, ValueError) as error:
            failures.append(str(error))
    return dict(dashboard_schema_version=1, kind="image-replay-v1", capture=capture, status="FAIL" if failures else "PASS",
                failures=failures, analyses=analyses, limitations=["文件回放与数值完整性；非实时视觉/GPU渲染正确性验收。"])
