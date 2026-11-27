"""把显式真实输入写成一个可导航的离线报告包；全程无需 Editor/GPU。"""
import json
from pathlib import Path
from adapters import Load
from analysis import ProfileAnalysis
from capture import LoadFrameCapture, ReplayImages
from diagnostics import LoadMemory
from report import CancelledError, RenderReport, WriteReports


def WriteBundle(inputs, output, cancel_check=None):
    cancel_check = cancel_check or (lambda: None)
    cancel_check()
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    status = output / "report-status.json"
    status.write_text('{"status":"WRITING"}', encoding="utf-8")
    summary = dict(dashboard_schema_version=1, kind="diagnostic-bundle-v1", documents=[],
                   warnings=["报告聚合只用于导航；不跨来源合计指标，不替代原算法正确性或视觉验收。"])
    try:
        for index, input_path in enumerate(inputs):
            cancel_check()
            path = Path(input_path).resolve(strict=True)
            if path.is_dir() and (path / "memory.json").is_file():
                value = LoadMemory(path)
            else:
                from adapters import ReadJson
                if path.is_file() and ReadJson(path)[0].get("capture_schema_version") == 1:
                    value = LoadFrameCapture(path)
                else:
                    value = Load(path)
                    if value["kind"] == "image-capture-legacy-v1":
                        value = ReplayImages(path, pixel=(0, 0))
                    elif value["kind"] == "diagsession-legacy-v1":
                        value = ProfileAnalysis(path)
            cancel_check()
            name = f"{index:02d}"
            WriteReports(value, output / name, cancel_check=cancel_check)
            summary["documents"].append(dict(input=str(path), kind=value.get("kind", "cpu-profile-analysis-v1"),
                                              relative_report=name + "/report.html", status=value.get("status")))
        cancel_check()
        summary["data_failures"] = [row for row in summary["documents"] if row.get("status") in ("FAIL", "INVALID", "BLOCKED")]
        (output / "report.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        for name, theme in (("report.html", "auto"), ("report.light.html", "light"), ("report.dark.html", "dark")):
            (output / name).write_text(RenderReport(summary, theme=theme), encoding="utf-8")
        status.write_text('{"status":"COMPLETE"}', encoding="utf-8")
    except (CancelledError, KeyboardInterrupt):
        status.write_text('{"status":"CANCELLED"}', encoding="utf-8")
        raise
    except Exception:
        status.write_text('{"status":"FAIL"}', encoding="utf-8")
        raise
    return summary
