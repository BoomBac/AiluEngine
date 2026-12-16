"""A derived, project-local asset index. AssetSystem remains the source of truth."""
import copy
from contextlib import contextmanager
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import re
import uuid

from .sdk import _Guid, _Uri


kTypes = ("Ailu.Render.Mesh", "Ailu.Render.Material", "Ailu.PrefabAssetDocument", "Ailu.Render.Texture2D", "Ailu.Render.Sprite")
kMaxBytes = 64 * 1024 * 1024
kMaxThumbnailBytes = 16 * 1024 * 1024
kAliases = {
    "mesh": kTypes[0], "material": kTypes[1], "prefab": kTypes[2], "texture": kTypes[3],
    "texture2d": kTypes[3], "sprite": kTypes[4],
}
kWords = {
    "低多边形": "lowpoly", "低模": "lowpoly", "low poly": "lowpoly", "low_poly": "lowpoly",
    "户外": "outdoor", "室外": "outdoor", "室内": "indoor", "树木": "tree", "树": "tree",
    "木质": "wood", "木制": "wood", "木": "wood", "桌子": "table", "木桌": "wood table", "桌": "table",
    "座椅": "chair", "椅子": "chair", "椅": "chair", "长椅": "bench", "灯": "lamp",
    "草地": "grass", "石头": "rock", "道路": "path", "花园": "garden",
    "游戏": "", "游客": "", "使用的": "", "尺寸": "", "的": "",
}


def _Tokens(text):
    if not isinstance(text, str) or len(text) > 512:
        raise ValueError("Search text must contain at most 512 characters")
    text = re.sub(r"([a-z])([A-Z])", r"\1 \2", text).lower()
    for word, replacement in sorted(kWords.items(), key=lambda pair: -len(pair[0])):
        text = text.replace(word, " " + replacement + " ")
    words = set(re.findall(r"[a-z0-9]+|[\u4e00-\u9fff]+", text))
    aliases = {"trees": "tree", "chairs": "chair", "seating": "chair", "seat": "chair", "seats": "chair",
               "tables": "table", "wooden": "wood", "lamps": "lamp", "rocks": "rock", "paths": "path"}
    return {aliases.get(word, word) for word in words}


def _Type(value):
    return kAliases.get(value.lower(), value) if isinstance(value, str) else value


def _Bounds(value):
    if not isinstance(value, dict) or value.get("unit") != "m" or value.get("space") != "local":
        return None
    low, high = value.get("min"), value.get("max")
    if not isinstance(low, list) or not isinstance(high, list) or len(low) != 3 or len(high) != 3:
        return None
    if any(type(n) not in (int, float) or not math.isfinite(n) for n in low + high) or any(a > b for a, b in zip(low, high)):
        return None
    return {"min": low, "max": high, "unit": "m", "space": "local"}


class Catalog:
    """Read-only native discovery with a disposable cache and independently maintained annotations."""

    def __init__(self, game, project=None, *, max_items=10000):
        if type(max_items) is not int or not 1 <= max_items <= 50000:
            raise ValueError("max_items must be 1..50000")
        self._game = game
        self._project = Path(project if project is not None else game._project).resolve()
        if self._project != Path(game._project).resolve():
            raise ValueError("Catalog project must match the connected Editor project")
        self._max_items = max_items
        self._records = None

    def _Contained(self, relative):
        path = (self._project / relative).resolve()
        try:
            path.relative_to(self._project)
        except ValueError as error:
            raise ValueError("Catalog paths must remain inside the project") from error
        return path

    def _Path(self, name):
        return self._Contained(Path(".ailu") / "game-creation" / name)

    def _Read(self, name):
        path = self._Path(name)
        if not path.exists():
            return None
        if path.stat().st_size > kMaxBytes:
            raise ValueError("Catalog file exceeds the size limit")
        return json.loads(path.read_text(encoding="utf-8"))

    def _Write(self, name, value):
        path = self._Path(name)
        data = json.dumps(value, ensure_ascii=False, sort_keys=True, indent=2, allow_nan=False).encode("utf-8")
        if len(data) > kMaxBytes:
            raise ValueError("Catalog file exceeds the size limit")
        path.parent.mkdir(parents=True, exist_ok=True)
        path = self._Path(name)
        temporary = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
        try:
            with temporary.open("xb") as stream:
                stream.write(data)
            os.replace(temporary, path)
        finally:
            temporary.unlink(missing_ok=True)

    def _Cache(self):
        if self._records is not None:
            return self._records
        try:
            data = self._Read("asset-catalog-v1.json")
            if data is None:
                return None
            if not isinstance(data, dict) or data.get("version") != 1 or not isinstance(data.get("records"), dict) or len(data["records"]) > self._max_items:
                raise ValueError("Invalid catalog")
            records = data["records"]
            for key, item in records.items():
                if _Guid(key) != item["guid"] or _Uri(item["uri"]) != item["uri"] or item["type"] not in kTypes:
                    raise ValueError("Invalid catalog identity")
                if item.get("bounds") is not None and _Bounds(item["bounds"]) != item["bounds"]:
                    raise ValueError("Invalid cached bounds")
            self._records = records
        except (ValueError, TypeError, KeyError, OSError):
            return None
        return self._records

    def _Labels(self):
        data = self._Read("asset-labels-v1.json")
        if data is None:
            return {}
        if not isinstance(data, dict) or data.get("version") != 1 or not isinstance(data.get("labels"), dict):
            raise ValueError("Invalid manual labels file; repair it before editing labels")
        return data["labels"]

    def _Metadata(self, guid, *, prepare_mesh=False):
        arguments = {"asset_guid": _Guid(guid)}
        if prepare_mesh:
            arguments["prepare_mesh"] = True
        data = self._game.Call("asset.catalog_metadata", arguments)
        uri = _Uri(data["path"])
        if _Guid(data["asset_guid"]) != guid or data["type"] not in kTypes:
            raise ValueError("Asset metadata identity or type mismatch")
        return {
            "guid": guid, "uri": uri, "type": data["type"], "name": data.get("name") or uri.rsplit("/", 1)[-1],
            "revision": data.get("revision"), "published_revision": data.get("published_revision"),
            "source_hash": data.get("source_hash"), "bounds": _Bounds(data.get("bounds")),
            "bounds_basis": data.get("bounds_basis"), "artifact_key": data.get("artifact_key"),
            "snapshot_source_matches": data.get("snapshot_source_matches"),
            "geometry_source_matches": data.get("geometry_source_matches"),
            "metadata_error": data.get("metadata_error"),
            "metadata_status": data.get("metadata_status") or "unknown",
            "prefab_member_count": data.get("member_count"), "prefab_root_index": data.get("root_index"),
            "thumbnail": data.get("thumbnail"), "stale": False, "stale_reason": None,
        }

    @staticmethod
    def _ThumbnailProof(record):
        return {key: record.get(key) for key in ("guid", "uri", "type", "source_hash", "revision", "published_revision",
                                                 "snapshot_source_matches")}

    def _ThumbnailFile(self, filename):
        if not isinstance(filename, (str, Path)) or len(str(filename)) > 1024:
            raise ValueError("Invalid thumbnail path")
        path = self._Contained(filename)
        if path.suffix.lower() != ".png" or not path.is_file() or not 24 <= path.stat().st_size <= kMaxThumbnailBytes:
            raise ValueError("Thumbnail must be a bounded project PNG")
        with path.open("rb") as stream:
            header = stream.read(24)
            if header[:8] != b"\x89PNG\r\n\x1a\n" or header[8:16] != b"\x00\x00\x00\x0dIHDR":
                raise ValueError("Invalid PNG header")
            width, height = int.from_bytes(header[16:20], "big"), int.from_bytes(header[20:24], "big")
            if not 1 <= width <= 8192 or not 1 <= height <= 8192:
                raise ValueError("Thumbnail dimensions exceed the limit")
            digest = hashlib.sha256(header)
            total = len(header)
            for chunk in iter(lambda: stream.read(65536), b""):
                total += len(chunk)
                if total > kMaxThumbnailBytes:
                    raise ValueError("Thumbnail exceeds the size limit")
                digest.update(chunk)
        return path, digest.hexdigest()

    def RecordThumbnail(self, guid_or_exact_uri, path, *, sha256, source_hash, revision, published_revision,
                        source_match, scope="published_snapshot", persist=True):
        """Record an existing capture after verifying its asset proof and PNG digest."""
        record = self.Get(guid_or_exact_uri)
        if record["stale"] or scope != "published_snapshot" or source_match not in ("matched", "unknown"):
            raise ValueError("Thumbnail requires a current published snapshot and explicit source match")
        current = self._Metadata(record["guid"])
        proof = self._ThumbnailProof(current)
        expected_match = "matched" if proof["snapshot_source_matches"] is True else "unknown"
        if (not source_hash or type(revision) is not int or type(published_revision) is not int or
                published_revision <= 0 or any(record.get(key) != value for key, value in proof.items()) or
                (source_hash, revision, published_revision, source_match) !=
                (proof["source_hash"], proof["revision"], proof["published_revision"], expected_match)):
            raise ValueError("Thumbnail asset proof changed; capture again")
        actual_path, digest = self._ThumbnailFile(path)
        if not isinstance(sha256, str) or digest != sha256.lower():
            raise ValueError("Thumbnail SHA-256 mismatch")
        ref = {"path": actual_path.relative_to(self._project).as_posix(), "sha256": digest,
               "scope": scope, "source_match": source_match, "proof": proof}
        self._Ensure()[record["guid"]]["thumbnail"] = ref
        if persist:
            self._Write("asset-catalog-v1.json", {"version": 1, "records": self._records})
        return copy.deepcopy(ref)

    def GetThumbnail(self, guid_or_exact_uri):
        """Return a verified local PNG path, rechecking the asset proof and file digest."""
        record = self.Get(guid_or_exact_uri)
        ref = record.get("thumbnail")
        if record["stale"] or not isinstance(ref, dict) or ref.get("scope") != "published_snapshot":
            raise ValueError("No current thumbnail is recorded")
        current = self._Metadata(record["guid"])
        if self._ThumbnailProof(current) != ref.get("proof") or self._ThumbnailProof(record) != ref.get("proof"):
            raise ValueError("Thumbnail asset proof changed")
        path, digest = self._ThumbnailFile(ref.get("path"))
        if digest != ref.get("sha256"):
            raise ValueError("Thumbnail SHA-256 mismatch")
        return path

    def _Scan(self, previous, persist):
        records = {}
        for asset_type in kTypes:
            for domain in ("project", "engine"):
                after = ""
                while True:
                    args = {"type": asset_type, "domain": domain, "limit": 500}
                    if after:
                        args["after_path"] = after
                    page = self._game.Call("asset.query", args)
                    items = page.get("items")
                    if not isinstance(items, list) or len(items) > 500:
                        raise ValueError("Invalid asset query page")
                    for item in items:
                        guid = _Guid(item["asset_guid"])
                        if guid in records or len(records) >= self._max_items:
                            raise ValueError("Duplicate identity or catalog scan limit exceeded")
                        current = self._Metadata(guid)
                        if current["type"] != asset_type or current["uri"] != item["path"]:
                            raise ValueError("Asset changed during scan; refresh again")
                        old = previous.get(guid)
                        if old and (old["type"] != current["type"] or old.get("stale_reason") == "type_changed"):
                            current["stale"], current["stale_reason"] = True, "type_changed"
                        if old and not current["stale"] and self._ThumbnailProof(old) == self._ThumbnailProof(current):
                            current["thumbnail"] = old.get("thumbnail")
                        records[guid] = current
                    if not page.get("has_more"):
                        break
                    cursor = page.get("next_after_path")
                    if not items or not isinstance(cursor, str) or cursor <= after:
                        raise ValueError("Asset query cursor did not advance")
                    after = cursor
        for guid, old in previous.items():
            if guid not in records:
                records[guid] = dict(old, stale=True, stale_reason="deleted_or_unavailable")
        if len(records) > self._max_items:
            raise ValueError("Catalog including stale records exceeds the limit; rebuild explicitly")
        self._records = records
        if persist:
            try:
                self._Write("asset-catalog-v1.json", {"version": 1, "records": records})
            except OSError:
                # Discovery remains available in memory on a read-only project.
                pass
        return self.Status()

    def Rebuild(self, *, persist=True):
        """Recreate the derived index; manual labels are untouched."""
        return self._Scan({}, persist)

    def Refresh(self, *, persist=True):
        """Refresh by GUID, retaining missing and retyped records as stale."""
        return self._Scan(self._Cache() or {}, persist)

    def Status(self):
        records = self._Cache()
        return {"loaded": records is not None, "count": len(records or {}),
                "stale": sum(bool(item.get("stale")) for item in (records or {}).values())}

    def _Ensure(self):
        if self._Cache() is None:
            self.Refresh(persist=False)
        return self._records

    def _Notice(self, license_info, notices):
        unknown = {"status": "unknown", "id": None, "source": None}
        if not isinstance(license_info, dict):
            return unknown
        try:
            source = license_info["source"]
            if not isinstance(source, str) or Path(source).is_absolute() or ".." in Path(source).parts:
                return unknown
            path = self._Contained(source)
            if source not in notices:
                if not path.is_file() or path.stat().st_size > 4 * 1024 * 1024:
                    notices[source] = None
                else:
                    notices[source] = hashlib.sha256(path.read_bytes()).hexdigest()
            if not notices[source] or notices[source] != license_info.get("sha256") or not license_info.get("id"):
                return dict(unknown, source=source)
            return {"status": "local_notice", "id": license_info["id"], "source": source, "sha256": notices[source]}
        except (KeyError, OSError, ValueError, TypeError):
            return unknown

    def _Decorate(self, record, labels, notices):
        result = copy.deepcopy(record)
        label = labels.get(record["guid"], {})
        if not isinstance(label, dict) or label.get("type") != record["type"]:
            label = {}
        suggested = sorted(_Tokens(record["uri"].split("://", 1)[-1]) & {
            "tree", "wood", "table", "chair", "bench", "lamp", "grass", "rock", "path", "garden",
            "outdoor", "indoor", "lowpoly",
        })
        result["suggested_tags"] = suggested
        raw_tags = label.get("tags", suggested)
        if not isinstance(raw_tags, list) or len(raw_tags) > 32 or any(not isinstance(tag, str) or len(tag) > 64 for tag in raw_tags):
            raise ValueError("Invalid manual tags")
        result["tags"] = list(raw_tags)
        result["style"] = label.get("style", "lowpoly" if "lowpoly" in suggested else None)
        result["pivot_hint"] = label.get("pivot_hint")
        result["placement"] = label.get("placement")
        result["label_provenance"] = {key: label.get(key) for key in ("source", "date", "revision")} if label else None
        result["source_license"] = self._Notice(label.get("license"), notices)
        return result

    def Get(self, guid_or_exact_uri):
        records = self._Ensure()
        if isinstance(guid_or_exact_uri, str) and guid_or_exact_uri.startswith(("project://", "engine://")):
            uri = _Uri(guid_or_exact_uri)
            matches = [item for item in records.values() if item["uri"] == uri]
            if len(matches) != 1:
                raise KeyError("Exact asset URI not found or ambiguous: " + uri)
            record = matches[0]
        else:
            record = records.get(_Guid(guid_or_exact_uri))
            if record is None:
                raise KeyError("Asset GUID not found")
        return self._Decorate(record, self._Labels(), {})

    def GetCurrent(self, guid_or_exact_uri):
        """Recheck cached identity and content proof before using a record for placement."""
        record = self.Get(guid_or_exact_uri)
        if record["stale"]:
            raise ValueError("Catalog entry is stale; refresh or rebuild")
        current = self._Metadata(record["guid"])
        for key in ("uri", "type", "revision", "published_revision", "source_hash", "bounds", "bounds_basis", "metadata_status",
                    "artifact_key", "snapshot_source_matches", "geometry_source_matches", "prefab_member_count", "prefab_root_index"):
            if current.get(key) != record.get(key):
                raise ValueError("Asset " + key + " changed; refresh the catalog")
        if not current.get("source_hash"):
            raise ValueError("Asset source proof is unavailable")
        return record

    def Measure(self, guid_or_exact_uri, *, persist=True):
        """Explicitly prepare CPU mesh bounds for one current asset; this may be expensive."""
        record = self.Get(guid_or_exact_uri)
        if record["stale"] or record["type"] != kTypes[0]:
            raise ValueError("Measurement requires a current static Mesh")
        identity = ("guid", "uri", "type", "revision", "published_revision", "source_hash")
        current = self._Metadata(record["guid"])
        if not current.get("source_hash") or any(current.get(key) != record.get(key) for key in identity):
            raise ValueError("Asset identity or source changed; refresh the catalog")
        measured = self._Metadata(record["guid"], prepare_mesh=True)
        if any(measured.get(key) != current.get(key) for key in identity):
            raise ValueError("Asset changed during measurement; refresh the catalog")
        if measured["metadata_status"] != "ready" or measured["bounds"] is None:
            raise ValueError("The native owner could not establish current Mesh bounds")
        records = self._Ensure()
        if self._ThumbnailProof(record) == self._ThumbnailProof(measured):
            measured["thumbnail"] = record.get("thumbnail")
        records[record["guid"]] = measured
        if persist:
            try:
                self._Write("asset-catalog-v1.json", {"version": 1, "records": records})
            except OSError:
                pass
        return self.Get(record["guid"])

    def Search(self, query="", *, type=None, tags=(), style=None, size_min=None, size_max=None, limit=20):
        if type is not None and not isinstance(type, str):
            raise ValueError("type must be a string")
        if not isinstance(tags, (tuple, list)) or len(tags) > 32 or any(not isinstance(t, str) for t in tags):
            raise ValueError("tags must be a list of at most 32 strings")
        if not isinstance(limit, int) or isinstance(limit, bool) or not 1 <= limit <= 100:
            raise ValueError("limit must be 1..100")
        for size in (size_min, size_max):
            if size is not None and (isinstance(size, bool) or not isinstance(size, (int, float)) or not math.isfinite(size) or size < 0):
                raise ValueError("Size limits must be finite nonnegative meters")
        if size_min is not None and size_max is not None and size_min > size_max:
            raise ValueError("size_min exceeds size_max")
        if not isinstance(query, str) or len(query) > 512:
            raise ValueError("Invalid search query")
        exact = query.startswith(("project://", "engine://"))
        candidates = [self.Get(query)] if exact else None
        words = set() if exact else _Tokens(query)
        required_tags = set().union(*(_Tokens(tag) for tag in tags)) if tags else set()
        style_tokens = _Tokens(style) if style is not None else set()
        labels, notices = self._Labels(), {}
        if candidates is None:
            candidates = (self._Decorate(item, labels, notices) for item in self._Ensure().values())
        matches = []
        for item in candidates:
            if item["stale"] or (type is not None and item["type"] != _Type(type)):
                continue
            tag_words = set().union(*(_Tokens(t) for t in item["tags"])) if item["tags"] else set()
            style_words = _Tokens(item["style"]) if item.get("style") else set()
            name_words = _Tokens(item["name"] + " " + item["uri"].split("://", 1)[-1])
            if not required_tags <= tag_words or not style_tokens <= style_words:
                continue
            bounds = item["bounds"]
            if size_min is not None or size_max is not None:
                if bounds is None:
                    continue
                size = max(b - a for a, b in zip(bounds["min"], bounds["max"]))
                if (size_min is not None and size < size_min) or (size_max is not None and size > size_max):
                    continue
            reasons = sorted(words & (name_words | tag_words | style_words))
            if words and not reasons:
                continue
            score = 10 * len(words & name_words) + 5 * len(words & tag_words) + 3 * len(words & style_words)
            matches.append(dict(item, score=score, reasons=["exact_uri"] if exact else reasons))
        matches.sort(key=lambda item: (-item["score"], item["uri"], item["guid"]))
        return matches[:limit]

    @contextmanager
    def _LabelLock(self):
        path = self._Path("asset-labels-v1.lock")
        path.parent.mkdir(parents=True, exist_ok=True)
        descriptor = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        os.close(descriptor)
        try:
            yield
        finally:
            path.unlink(missing_ok=True)

    def SetLabel(self, guid, *, source, date, expected_revision, tags=None, style=None, pivot_hint=None, placement=None, license=None):
        """Update one annotation using its revision. Cooperating writers share an exclusive lock."""
        with self._LabelLock():
            return self._SetLabel(guid, source=source, date=date, expected_revision=expected_revision, tags=tags,
                                  style=style, pivot_hint=pivot_hint, placement=placement, license=license)

    def _SetLabel(self, guid, *, source, date, expected_revision, tags=None, style=None, pivot_hint=None, placement=None, license=None):
        record = self.Get(guid)
        if record["stale"]:
            raise ValueError("Cannot label a stale asset")
        if not isinstance(source, str) or not source or len(source) > 256:
            raise ValueError("A short label source is required")
        datetime.date.fromisoformat(date)
        if type(expected_revision) is not int or expected_revision < 0:
            raise ValueError("A nonnegative label revision is required")
        labels = self._Labels()
        old = labels.get(record["guid"], {})
        if old.get("revision", 0) != expected_revision or (old and old.get("type") != record["type"]):
            raise ValueError("Label revision or asset type changed")
        if tags is not None and (not isinstance(tags, (list, tuple)) or len(tags) > 32 or
                                 any(not isinstance(t, str) or not t or len(t) > 64 for t in tags)):
            raise ValueError("Invalid labels")
        label = dict(old, type=record["type"], source=source, date=date, revision=expected_revision + 1)
        for key, value in (("tags", list(tags) if tags is not None else None), ("style", style),
                           ("pivot_hint", pivot_hint), ("placement", placement)):
            if value is not None:
                if key != "tags" and (not isinstance(value, str) or len(value) > 64):
                    raise ValueError("Invalid label value")
                label[key] = value
        if license is not None:
            if not isinstance(license, dict) or not isinstance(license.get("id"), str) or not license["id"]:
                raise ValueError("A license ID and local notice source are required")
            notice = license.get("source")
            if not isinstance(notice, str) or Path(notice).is_absolute() or ".." in Path(notice).parts:
                raise ValueError("Notice must be project relative")
            path = self._Contained(notice)
            if not path.is_file() or path.stat().st_size > 4 * 1024 * 1024:
                raise ValueError("Local license notice is missing or too large")
            label["license"] = {"id": license["id"], "source": notice, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
        labels[record["guid"]] = label
        self._Write("asset-labels-v1.json", {"version": 1, "labels": labels})
        return self.Get(record["guid"])
