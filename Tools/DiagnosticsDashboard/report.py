"""无服务器、无执行链接的 S7 HTML/JSON 离线报告。"""
import html
import json
from pathlib import Path


def Cell(value):
    if value is None:
        return '<span class="missing">unavailable</span>'
    return html.escape(str(value))


def Table(rows):
    if not rows:
        return '<p class="missing">unavailable：没有行</p>'
    columns = list(dict.fromkeys(key for row in rows for key in row))
    return '<div class="table"><table><thead><tr>' + ''.join('<th>' + Cell(key) + '</th>' for key in columns) + '</tr></thead><tbody>' + ''.join(
        '<tr>' + ''.join('<td>' + Cell(row.get(key)) + '</td>' for key in columns) + '</tr>' for row in rows) + '</tbody></table></div>'


def RenderReport(value, title="AiluEngine 性能诊断"):
    sections = []
    analysis = value.get("analysis")
    if analysis:
        sections.append('<h2>CPU 热点</h2><p>' + Cell(analysis.get("semantics")) + '</p>' + Table(analysis.get("rows")))
        sections.append('<h2>调用链（原始 Top 聚合）</h2>' + Table(analysis.get("chains")))
        sections.append('<h2>线程</h2>' + Table(analysis.get("observed_threads")))
    if "metrics" in value:
        rows = [dict(name=name, unit=metric["unit"], scope=metric["scope"], source=metric["source"], availability=metric["availability"],
                     **metric["statistics"]) for name, metric in value["metrics"].items()]
        sections.append('<h2>时间分布与计数</h2>' + Table(rows))
    if value.get("kind") == "benchmark-comparison-v1":
        result = value["result"]
        sections.append('<h2>基线对比：' + Cell(result["status"]) + '</h2>')
        rows = [dict(metric=name, percentile=quantile, **detail) for name, metric in result.get("metrics", {}).items()
                for quantile, detail in metric.items()]
        sections.append(Table(rows))
    if value.get("kind") == "immutable-frame-capture-v1":
        sections.append('<h2>事件树（parent/depth）</h2>' + Table(value.get("selected_events", value.get("events"))))
        sections.append('<h2>Pass 与版本资源依赖</h2>' + Table(value.get("edges")))
        sections.append('<h2>Barrier（原始状态位）</h2>' + Table(value.get("barriers")))
    image_rows = value.get("analyses", []) if value.get("kind") == "image-replay-v1" else [dict(image=value)] if value.get("kind") == "image-inspection-v1" else []
    for frame in image_rows:
        inspected = frame["image"]
        histogram = inspected["histogram"]
        counts = histogram["counts"]
        peak = max(counts) or 1
        bars = ''.join('<rect x="' + str(index * 512 / len(counts)) + '" y="' + str(80 - count / peak * 80) +
                       '" width="' + str(512 / len(counts)) + '" height="' + str(count / peak * 80) + '" fill="#3973b8"/>'
                       for index, count in enumerate(counts))
        sections.append('<h2>图像通道 ' + Cell(inspected["selected_channel"]) + ' · 帧 ' + Cell(frame.get("engine_frame")) + '</h2>' +
                        '<p>数值域：' + Cell(inspected["domain"]) + '；范围：' + Cell(histogram["minimum"]) + ' .. ' + Cell(histogram["maximum"]) +
                        '；均值：' + Cell(inspected["mean"]) + '</p><svg viewBox="0 0 512 80" role="img" aria-label="所选通道直方图">' +
                        bars + '</svg><p>所选像素：' + Cell(inspected["selected_pixel"]) + '</p>')
    if value.get("kind") == "benchmark-diagnostics-v1":
        sections.append('<h2>PSO 原始逐帧观测</h2>' + Table(value.get("pso_frames")))
        sections.append('<h2>PSO 累计端点</h2>' + Table([dict(name=key, **row) for key, row in value["pso_cumulative"].items()]))
        sections.append('<h2>独立内存域（不相加）</h2>' + Table(value.get("memory_observations")))
    if value.get("kind") == "memory-diagnostics-v1":
        sections.append('<h2>原始内存指标</h2>' + Table(value.get("observations")))
        sections.append('<h2>Engine 原核算结果</h2><pre>' + Cell(value.get("engine_reconciliation")) + '</pre>')
    if value.get("kind") == "pso-capture-v1":
        sections.append('<h2>捕获到的 PSO key / lookup</h2>' + Table(value.get("observations")))
    if value.get("kind") == "diagnostic-history-v1":
        sections.append('<h2>按实际 build/capture 身份浏览</h2>' + Table(value.get("artifacts")))
    data = json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False)
    sections.append('<details open><summary>来源、缺失字段与完整结果</summary><pre>' + html.escape(data) + '</pre></details>')
    style = 'body{font:15px system-ui,sans-serif;margin:24px;color:#20242a;background:#f4f6f8}h1{font-size:24px}h2{font-size:18px}'
    style += '.table{overflow:auto}table{border-collapse:collapse;background:white}th,td{padding:8px 12px;border:1px solid #ccd2da;text-align:left}'
    style += 'th{background:#e5eaf0}.missing{color:#725400}pre{white-space:pre-wrap;overflow-wrap:anywhere}details{margin-top:24px}'
    return '<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">' + \
        '<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; style-src \'unsafe-inline\'">' + \
        '<title>' + html.escape(title) + '</title><style>' + style + '</style><body><h1>' + html.escape(title) + '</h1>' + \
        '<p>离线只读诊断 · 缺失数据为 unavailable · 原测量口径和失败保持</p>' + ''.join(sections) + '</body></html>'


def WriteReports(value, output):
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    (output / "report.json").write_text(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    (output / "report.html").write_text(RenderReport(value), encoding="utf-8")
