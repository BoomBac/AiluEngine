"""无服务器、无执行链接的 S7 HTML/JSON 离线报告。"""
import html
import json
from pathlib import Path


def Cell(value):
    if value is None:
        return '<span class="missing">unavailable</span>'
    return html.escape(str(value))


def TableCell(key, value):
    numeric = isinstance(value, (int, float)) and not isinstance(value, bool)
    numeric_text = isinstance(value, str) and value.isdecimal()
    compact = key in ("unit", "availability", "status", "execution_state", "source_frame_id", "event_type")
    if numeric:
        displayed = format(value, ".8g") if isinstance(value, float) else str(value)
        return '<td class="number" title="' + html.escape(str(value), quote=True) + '">' + html.escape(displayed) + '</td>'
    if numeric_text or compact or value is None:
        return '<td class="compact">' + Cell(value) + '</td>'
    return '<td>' + Cell(value) + '</td>'


def Table(rows):
    if not rows:
        return '<p class="missing">unavailable：没有行</p>'
    total = len(rows)
    rows = rows[:500]
    notice = "<p>显示前 500 / " + str(total) + " 行；完整数据保存在 report.json。</p>" if total > 500 else ""
    columns = list(dict.fromkeys(key for row in rows for key in row))
    return notice + '<div class="table"><table><thead><tr>' + ''.join('<th>' + Cell(key) + '</th>' for key in columns) + \
        '</tr></thead><tbody>' + ''.join('<tr>' + ''.join(TableCell(key, row.get(key)) for key in columns) + '</tr>' for row in rows) + \
        '</tbody></table></div>'

def RenderReport(value, title="AiluEngine 性能诊断", theme="auto"):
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
    if value.get("kind") == "image-replay-v1":
        image_rows = value.get("analyses", [])
    elif value.get("kind") == "image-inspection-v1":
        image_rows = [dict(image=value)]
    else:
        image_rows = []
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
    sources = list(value.get("sources", []))
    for key in ("profile", "capture"):
        sources.extend(value.get(key, {}).get("sources", []))
    for entry in value.get("analyses", []):
        sources.append(entry["image"]["source"])
    if value.get("source") and isinstance(value["source"], dict) and value["source"].get("path"):
        sources.append(value["source"])
    evidence_links = []
    for source in sources:
        path = Path(source["path"])
        if path.is_absolute() and path.suffix.lower() in (".json", ".jsonl", ".csv", ".png", ".dds", ".txt", ".md"):
            evidence_links.append('<li><a href="' + html.escape(path.as_uri(), quote=True) + '">' + Cell(path) +
                                  '</a><br><small>SHA256: ' + Cell(source.get("sha256")) + '</small></li>')
    if evidence_links:
        sections.insert(0, '<details><summary>原始证据路径与 SHA256</summary><ul>' + ''.join(evidence_links) + '</ul></details>')
    if value.get("kind") == "diagnostic-bundle-v1":
        sections.insert(0, '<h2>真实数据报告</h2><ul>' + ''.join('<li><a href="' + html.escape(row["relative_report"], quote=True) +
                        '">' + Cell(row["kind"]) + '</a> · ' + Cell(row["input"]) + '</li>' for row in value["documents"]) + '</ul>')
    data = json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False)
    preview = data[:131072]
    note = '（仅预览前 128 KiB，完整数据见 report.json）' if len(data) > len(preview) else ''
    sections.append('<details><summary>来源、缺失字段与完整结果' + note + '</summary><pre>' + html.escape(preview) + '</pre></details>')
    style = ':root{--bg:#e9e7e1;--surface:#f7f6f2;--text:#1c1b18;--muted:#6b675e;--border:#d3cfc4;--rail:#efede7;--accent:#d63d14}'
    dark = '--bg:#0b0c0f;--surface:#17181c;--text:#ecebe6;--muted:#8e94a2;--border:#30343d;--rail:#1e2027;--accent:#22d3ee'
    style += 'html[data-theme="dark"]{' + dark + '}@media(prefers-color-scheme:dark){html[data-theme="auto"]{' + dark + '}}'
    style += 'body{font:14px system-ui,sans-serif;margin:24px;color:var(--text);background:var(--bg)}h1{font-size:24px}h2{font-size:18px}'
    style += '.table{overflow:auto;max-width:100%}table{border-collapse:collapse;background:var(--surface)}'
    style += 'th,td{padding:8px 12px;border:1px solid var(--border);text-align:left;max-width:440px;overflow-wrap:anywhere}'
    style += 'th{white-space:nowrap;background:var(--rail)}td.number,td.compact{white-space:nowrap;overflow-wrap:normal}.missing,small{color:var(--muted)}pre{white-space:pre-wrap;overflow-wrap:anywhere}'
    style += 'details{margin:16px 0}a{color:var(--accent)}a:focus-visible,summary:focus-visible{outline:2px solid var(--accent)}'
    style += 'nav{display:flex;gap:16px;padding:12px 0;border-bottom:1px solid var(--border)}svg{max-width:700px;width:100%;height:100px}'
    return '<!doctype html><html lang="zh-CN" data-theme="' + html.escape(theme, quote=True) + '"><meta charset="utf-8">' + \
        '<meta name="viewport" content="width=device-width,initial-scale=1">' + \
        '<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; style-src \'unsafe-inline\'">' + \
        '<title>' + html.escape(title) + '</title><style>' + style + '</style><body><h1>' + html.escape(title) + '</h1>' + \
        '<nav><a href="report.light.html">Light</a><a href="report.dark.html">Dark</a><a href="report.json">完整 JSON</a></nav>' + \
        '<p>离线只读诊断 · 缺失数据为 unavailable · 原测量口径和失败保持 · 浮点展示8位有效数字，完整值见悬停/JSON</p>' + ''.join(sections) + '</body></html>'


class CancelledError(Exception):
    pass


def CheckCancelled(marker=None):
    if marker and Path(marker).exists():
        raise CancelledError("请求已取消；不继续解析或写入报告")


def WriteReports(value, output, cancel_check=None):
    cancel_check = cancel_check or (lambda: None)
    cancel_check()
    payload = json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n"
    pages = {name: RenderReport(value, theme=theme) for name, theme in
             (("report.html", "auto"), ("report.light.html", "light"), ("report.dark.html", "dark"))}
    cancel_check()
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    status = output / "report-status.json"
    status.write_text('{"status":"WRITING"}', encoding="utf-8")
    try:
        (output / "report.json").write_text(payload, encoding="utf-8")
        for name, page in pages.items():
            cancel_check()
            (output / name).write_text(page, encoding="utf-8")
        status.write_text('{"status":"COMPLETE"}', encoding="utf-8")
    except (CancelledError, KeyboardInterrupt):
        status.write_text('{"status":"CANCELLED"}', encoding="utf-8")
        raise
    except Exception:
        status.write_text('{"status":"FAIL"}', encoding="utf-8")
        raise
