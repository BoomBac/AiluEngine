"""Install versioned gameplay scripts through the asset owner."""
import hashlib
import json
import os
from pathlib import Path
import re
import uuid

from .sdk import _Guid
from .transport import McpError


kBundle = Path(__file__).resolve().parent.parent / "kits" / "gameplay-1.0.0"
kManifest = Path(".ailu") / "game-creation" / "gameplay-kit.json"
kMaxManifestBytes = 256 * 1024
kMaxSourceBytes = 256 * 1024


class KitInstallError(RuntimeError):
    """A partial install may have succeeded. Inspect receipts before retrying."""

    def __init__(self, message, receipts):
        super().__init__(message)
        self.receipts = receipts


def _Sha(data):
    return hashlib.sha256(data).hexdigest()


def _OwnerHash(data):
    # Matches AutomationContentService::HashHex, which guards script source writes.
    value = 1469598103934665603
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return f"{value:016x}"


class GameplayKit:
    def __init__(self, game):
        self._game = game
        self._project = Path(game._project).resolve()

    def _Contained(self, relative):
        path = (self._project / relative).resolve()
        try:
            path.relative_to(self._project)
        except ValueError as error:
            raise ValueError("Kit paths must remain inside the project") from error
        return path

    def _AssetRoot(self):
        descriptors = list(self._project.glob("*.ailuproject"))
        if len(descriptors) != 1 or descriptors[0].stat().st_size > kMaxManifestBytes:
            raise ValueError("Kit installation requires one readable project descriptor")
        descriptor = json.loads(descriptors[0].read_text(encoding="utf-8-sig"))
        directory = descriptor.get("_asset_directory")
        if (not isinstance(directory, str) or not directory or "\\" in directory or ":" in directory or
                any(part in ("", ".", "..") for part in directory.split("/"))):
            raise ValueError("Invalid project asset directory")
        return self._Contained(Path(directory))

    def _ReadManifest(self):
        path = self._Contained(kManifest)
        if not path.exists():
            return None, {"schema": 1, "kit": "gameplay", "modules": {}}
        if not path.is_file() or path.stat().st_size > kMaxManifestBytes:
            raise ValueError("Invalid gameplay kit manifest size")
        raw = path.read_bytes()
        data = json.loads(raw.decode("utf-8"))
        if (not isinstance(data, dict) or data.get("schema") != 1 or data.get("kit") != "gameplay" or
                not isinstance(data.get("modules"), dict) or len(data["modules"]) > 32):
            raise ValueError("Invalid gameplay kit manifest; inspect it before installing")
        for name, item in data["modules"].items():
            if (not re.fullmatch(r"[a-z][a-z0-9_]{0,31}", name) or not isinstance(item, dict) or
                    item.get("asset_path") != f"project://Scripts/gameplay/{name}.alasset" or
                    not re.fullmatch(r"[0-9a-f]{64}", item.get("sha256", ""))):
                raise ValueError("Invalid gameplay kit manifest entry")
            _Guid(item.get("asset_guid"))
        return raw, data

    def _Bundle(self):
        path = kBundle / "kit.json"
        if path.stat().st_size > kMaxManifestBytes:
            raise ValueError("Gameplay bundle manifest is too large")
        data = json.loads(path.read_text(encoding="utf-8"))
        modules = data.get("modules")
        if (data.get("id") != "gameplay" or data.get("version") != "1.0.0" or
                not isinstance(data.get("license"), str) or not data["license"] or
                not isinstance(data.get("source_uri"), str) or not data["source_uri"] or
                not isinstance(modules, dict) or not 1 <= len(modules) <= 32):
            raise ValueError("Invalid gameplay bundle manifest")
        for name, item in modules.items():
            if (not re.fullmatch(r"[a-z][a-z0-9_]{0,31}", name) or not isinstance(item, dict) or
                    item.get("source") != f"gameplay/{name}.lua" or
                    not re.fullmatch(r"[0-9a-f]{64}", item.get("sha256", "")) or
                    not isinstance(item.get("dependencies"), list) or len(item["dependencies"]) > 32 or
                    not isinstance(item.get("api"), list) or not item["api"] or
                    any(not isinstance(api, str) or not api for api in item["api"])):
                raise ValueError("Invalid gameplay bundle module")
            if any(not isinstance(dep, str) or dep not in modules for dep in item["dependencies"]):
                raise ValueError(f"Invalid dependency in gameplay module {name}")
        return data

    def _Prepare(self, requested, bundle):
        modules = bundle["modules"]
        ordered, visiting = [], set()

        def Visit(name):
            if name not in modules:
                raise ValueError(f"Unknown gameplay module: {name}")
            if name in visiting:
                raise ValueError(f"Gameplay dependency cycle at {name}")
            if name in ordered:
                return
            visiting.add(name)
            for dep in modules[name]["dependencies"]:
                Visit(dep)
            visiting.remove(name)
            ordered.append(name)

        for name in requested:
            Visit(name)
        prepared = {}
        for name in ordered:
            item = modules[name]
            path = (kBundle / item["source"]).resolve()
            path.relative_to(kBundle.resolve())
            if not path.is_file() or path.stat().st_size > kMaxSourceBytes:
                raise ValueError(f"Invalid gameplay source: {name}")
            # Normalize checkout line endings before verifying and sending the source.
            source = path.read_text(encoding="utf-8").encode("utf-8")
            if not source or b"\0" in source or _Sha(source) != item["sha256"]:
                raise ValueError(f"Gameplay bundle hash mismatch: {name}")
            record = {"asset_path": f"project://Scripts/gameplay/{name}.alasset", "sha256": item["sha256"],
                      "version": bundle["version"], "license": bundle["license"],
                      "source_uri": bundle["source_uri"].rstrip("/") + "/" + item["source"],
                      "dependencies": item["dependencies"], "api": item["api"]}
            prepared[name] = (record, source)
        return prepared

    def _Preflight(self, prepared, manifest):
        for name, (record, source) in prepared.items():
            existing = manifest["modules"].get(name)
            uri = record["asset_path"]
            if existing is not None:
                if any(existing.get(key) != value for key, value in record.items()):
                    raise ValueError(f"Gameplay module {name} conflicts with the installed version; copy or upgrade explicitly")
                info = self._game.Call("asset.inspect", {"asset_path": uri})
                if (info.get("path") != uri or info.get("type") != "Ailu.ScriptAsset" or
                        _Guid(info.get("asset_guid")) != existing["asset_guid"] or
                        info.get("revision") != existing.get("revision")):
                    raise ValueError(f"Gameplay module {name} identity or revision changed")
                status = self._game.ScriptStatus(uri)
                path = self._Contained(self._AssetRoot() / "Scripts" / "gameplay" / (name + ".lua"))
                if (status.get("asset_guid") != existing["asset_guid"] or
                        status.get("source_path") != f"project://Scripts/gameplay/{name}.lua" or
                        status.get("source_hash") != _OwnerHash(source) or
                        not path.is_file() or path.stat().st_size > kMaxSourceBytes or _Sha(path.read_bytes()) != record["sha256"]):
                    raise ValueError(f"Gameplay module {name} source was changed; copy or upgrade explicitly")
            else:
                try:
                    self._game.Call("asset.inspect", {"asset_path": uri})
                except McpError as error:
                    if error.code != "asset_not_found":
                        raise
                else:
                    raise ValueError(f"Untracked asset occupies gameplay module {name}")
                for extension in (".lua", ".alasset"):
                    path = self._Contained(self._AssetRoot() / "Scripts" / "gameplay" / (name + extension))
                    if path.exists():
                        raise ValueError(f"Untracked file occupies gameplay module {name}")

    def _WriteManifest(self, previous, manifest):
        path = self._Contained(kManifest)
        raw = json.dumps(manifest, ensure_ascii=False, sort_keys=True, indent=2, allow_nan=False).encode("utf-8")
        if len(raw) > kMaxManifestBytes:
            raise ValueError("Gameplay kit manifest exceeds its size limit")
        current = path.read_bytes() if path.exists() else None
        if current != previous:
            raise ValueError("Gameplay kit manifest changed during installation")
        temporary = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
        try:
            with temporary.open("xb") as stream:
                stream.write(raw)
            os.replace(temporary, path)
        finally:
            temporary.unlink(missing_ok=True)
        return raw

    def Install(self, module_names):
        """Install selected modules and their dependencies without replacing any existing source."""
        if (not isinstance(module_names, (list, tuple)) or not 1 <= len(module_names) <= 32 or
                any(not isinstance(name, str) for name in module_names)):
            raise ValueError("Supply 1..32 gameplay module names")
        if not self._game._allow_write or self._game._write_blocked:
            raise PermissionError("An authorized writable Editor connection is required")
        state = self._game.Call("editor.get_state")
        if state.get("editor_mode") != "edit" or Path(state["project_path"]).resolve() != self._project:
            raise ValueError("Kit installation requires the connected project in edit mode")
        bundle = self._Bundle()
        prepared = self._Prepare(module_names, bundle)
        previous, manifest = self._ReadManifest()
        self._Preflight(prepared, manifest)
        lock_path = self._Contained(kManifest.with_suffix(".lock"))
        lock_path.parent.mkdir(parents=True, exist_ok=True)
        with lock_path.open("xb"):
            pass
        receipts = []
        try:
            # Recheck after acquiring the cooperative lock.
            previous, manifest = self._ReadManifest()
            self._Preflight(prepared, manifest)
            created, reused = [], []
            for name, (record, source) in prepared.items():
                if name in manifest["modules"]:
                    reused.append(name)
                    continue
                uri = record["asset_path"]
                result = self._game.ScriptCreate(uri, source.decode("utf-8"))
                receipts.append({"module": name, "result": result})
                guid = _Guid(result.get("asset_guid"))
                info = self._game.Call("asset.inspect", {"asset_path": uri})
                if (result.get("asset_path") != uri or result.get("content_hash") != _OwnerHash(source) or
                        info.get("path") != uri or info.get("type") != "Ailu.ScriptAsset" or
                        _Guid(info.get("asset_guid")) != guid or type(info.get("revision")) is not int):
                    raise ValueError(f"Could not verify created gameplay module {name}")
                status = self._game.ScriptStatus(uri)
                path = self._Contained(self._AssetRoot() / "Scripts" / "gameplay" / (name + ".lua"))
                if (status.get("asset_guid") != guid or status.get("source_hash") != _OwnerHash(source) or
                        status.get("source_path") != f"project://Scripts/gameplay/{name}.lua" or
                        not path.is_file() or path.stat().st_size > kMaxSourceBytes or _Sha(path.read_bytes()) != record["sha256"]):
                    raise ValueError(f"Could not verify created gameplay source {name}")
                manifest["modules"][name] = dict(record, asset_guid=guid, revision=info["revision"])
                previous = self._WriteManifest(previous, manifest)
                created.append(name)
            selected = {name: manifest["modules"][name] for name in prepared}
            return {"kit": "gameplay", "version": bundle["version"], "modules": selected, "created": created, "reused": reused}
        except Exception as error:
            if receipts:
                raise KitInstallError(f"Gameplay installation stopped. Inspect assets and receipts before retrying. {error}",
                                      receipts) from error
            raise
        finally:
            lock_path.unlink(missing_ok=True)

    install = Install
