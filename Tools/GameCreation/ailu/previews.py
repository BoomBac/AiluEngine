"""Explicit bounded native asset previews and a contact sheet of actual PNG captures."""
import base64
import hashlib
import html
import json
import math
import struct
from pathlib import Path
import time

from .sdk import _Guid
from .transport import McpError


class AssetPreviews:
    def __init__(self, game, catalog):
        self._game = game
        self._catalog = catalog

    def Capture(self, asset, *, project_guid, resolution=256, timeout=60):
        """Capture the native published snapshot; source_match is reported separately."""
        if resolution not in (128, 256) or type(resolution) is not int:
            raise ValueError("Preview resolution must be 128 or 256")
        if type(timeout) not in (int, float) or not math.isfinite(timeout) or not 0 < timeout <= 60:
            raise ValueError("Preview timeout must be positive and at most 60 seconds")
        record = self._catalog.GetCurrent(asset)
        project_guid = _Guid(project_guid)
        start = self._game.Call("asset.preview", {"project_guid": project_guid, "asset_guid": record["guid"],
                                 "expected_revision": record["revision"], "expected_snapshot_revision": record["published_revision"],
                                 "resolution": resolution})
        request_id = _Guid(start["request_id"])
        arguments = {"project_guid": project_guid, "request_id": request_id}
        deadline = time.monotonic() + timeout
        status = start
        try:
            while status.get("status") != "completed":
                if status.get("status") in ("failed", "cancelled"):
                    raise RuntimeError("Native asset preview failed: " + str(status))
                if time.monotonic() >= deadline:
                    raise TimeoutError("Asset preview did not complete")
                time.sleep(min(0.1, max(0, deadline - time.monotonic())))
                status = self._game.Call("asset.preview_status", arguments)
        except BaseException:
            try:
                self._game.Call("asset.preview_cancel", arguments)
            except Exception:
                pass
            raise
        current = self._catalog._Metadata(record["guid"])
        if any(current[key] != record[key] for key in ("guid", "uri", "type", "revision", "source_hash")):
            raise ValueError("Asset identity or source changed during preview; refresh the catalog")
        if current["published_revision"] != status.get("snapshot_revision"):
            raise ValueError("Published snapshot changed during preview; refresh the catalog")
        # Explicit preview may cold-load and publish the selected asset. Observe that publication
        # only after checking the unchanged authoring/source identity, without refreshing stale write tokens.
        if self._catalog._ThumbnailProof(record) == self._catalog._ThumbnailProof(current):
            current["thumbnail"] = record.get("thumbnail")
        self._catalog._records[record["guid"]] = current
        record.update(current)
        # The source hash is not automatically proof of the published snapshot's source.
        # Native source_match=unknown remains explicit and is never a persistent content cache hit.
        response = self._game._transport.CallRaw("asset.preview_read", dict(arguments, max_bytes=8 * 1024 * 1024))
        if response.get("isError"):
            structured = response.get("structuredContent") or {}
            error = structured.get("error") or {}
            raise McpError(error.get("code", "tool_error"), error.get("message", "Asset preview read failed"),
                           error.get("details"), structured.get("request_id"), response)
        images = [part for part in response.get("content", []) if part.get("type") == "image" and part.get("mimeType") == "image/png"]
        if len(images) != 1 or len(images[0].get("data", "")) > 12 * 1024 * 1024:
            raise ValueError("Asset preview did not return one bounded PNG")
        data = base64.b64decode(images[0]["data"], validate=True)
        if len(data) > 8 * 1024 * 1024 or not data.startswith(b"\x89PNG\r\n\x1a\n"):
            raise ValueError("Invalid asset preview PNG")
        if len(data) < 24 or data[12:16] != b"IHDR" or struct.unpack(">II", data[16:24]) != (resolution, resolution):
            raise ValueError("Asset preview dimensions differ from the requested resolution")
        proof = response.get("structuredContent") or {}
        digest = hashlib.sha256(data).hexdigest()
        if proof.get("sha256", "").lower() != digest or proof.get("byte_count") != len(data):
            raise ValueError("Asset preview PNG integrity mismatch")
        return {"record": record, "status": status, "png": data, "sha256": digest,
                "source_match": status.get("source_match", "unknown"), "snapshot_revision": status.get("snapshot_revision")}

    def ContactSheet(self, assets, *, project_guid, output, resolution=256, timeout=60):
        """Create at most eight real native PNGs and a portable HTML sheet; never edits source assets."""
        if not isinstance(assets, (tuple, list)) or not 1 <= len(assets) <= 8 or len(set(assets)) != len(assets):
            raise ValueError("A contact sheet requires 1..8 distinct asset GUIDs or exact URIs")
        directory = Path(output).resolve()
        project = Path(self._game._project).resolve()
        # Derived artifacts belong to this project's writable cache, not arbitrary disk locations.
        cache = (project / ".ailu" / "game-creation" / "previews").resolve()
        if not cache.is_relative_to(project) or not directory.is_relative_to(cache) or directory == cache:
            raise ValueError("Contact sheet must use a new project/.ailu/game-creation/previews/<run> directory")
        if directory.exists():
            raise ValueError("Contact sheet output already exists")
        directory.mkdir(parents=True, exist_ok=False)
        records = []
        cards = []
        try:
            for index, asset in enumerate(assets):
                captured = self.Capture(asset, project_guid=project_guid, resolution=resolution, timeout=timeout)
                filename = f"{index:02d}-{captured['record']['guid']}.png"
                (directory / filename).write_bytes(captured.pop("png"))
                captured["record"]["thumbnail"] = self._catalog.RecordThumbnail(
                    captured["record"]["guid"], directory / filename, sha256=captured["sha256"],
                    source_hash=captured["record"]["source_hash"], revision=captured["record"]["revision"],
                    published_revision=captured["snapshot_revision"], source_match=captured["source_match"])
                records.append(dict(captured, file=filename))
                label = html.escape(captured["record"]["uri"])
                source_match = html.escape(str(captured["source_match"]))
                cards.append(f'<figure><img src="{filename}" width="{resolution}" height="{resolution}" alt="{label}">'
                             f'<figcaption>{label}<br>snapshot {captured["snapshot_revision"]}; source match: {source_match}</figcaption></figure>')
            document = ('<!doctype html><meta charset="utf-8"><title>Asset previews</title>'
                        '<style>body{background:#222;color:#eee;font:14px sans-serif}main{display:flex;flex-wrap:wrap}'
                        'figure{margin:12px;width:280px}img{object-fit:contain}figcaption{overflow-wrap:anywhere}</style><main>'
                        + "".join(cards) + '</main>')
            (directory / "index.html").write_text(document, encoding="utf-8")
            result = {"status": "completed", "count": len(records), "items": records, "contact_sheet": str(directory / "index.html")}
            (directory / "manifest.json").write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
            return result
        except BaseException:
            (directory / "failure.json").write_text(json.dumps({"status": "failed", "completed": records}, ensure_ascii=False, indent=2),
                                                   encoding="utf-8")
            raise
