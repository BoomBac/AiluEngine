"""Validate an explicitly curated local inventory and stage its source files for native import."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil


def Digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def Contained(root, relative):
    if not isinstance(relative, str) or not relative or "\\" in relative or ":" in relative:
        raise ValueError(f"Expected a relative POSIX path: {relative}")
    parts = PurePosixPath(relative).parts
    if any(part in (".", "..", "/") for part in parts):
        raise ValueError(f"Invalid inventory path: {relative}")
    path = (root / relative).resolve(strict=True)
    if not path.is_relative_to(root.resolve()) or not path.is_file():
        raise ValueError(f"Inventory path escapes its root or is not a file: {relative}")
    return path


def Verified(root, relative, expected):
    path = Contained(root, relative)
    if not isinstance(expected, str) or Digest(path) != expected.lower():
        raise ValueError(f"SHA-256 mismatch: {relative}")
    return path


def Load(manifest):
    """Require explicit source and notice hashes. Never infer permission from a filename."""
    manifest = Path(manifest).resolve(strict=True)
    root = manifest.parent
    data = json.loads(manifest.read_text(encoding="utf-8-sig"))
    items = data.get("assets")
    if data.get("version") != 1 or not isinstance(items, list) or not 30 <= len(items) <= 40:
        raise ValueError("Inventory must contain 30..40 verified source assets")
    hashes, categories, result = set(), set(), []
    for index, item in enumerate(items):
        source = Verified(root, item["source"], item["sha256"])
        if source.suffix != ".gltf" or item["sha256"].lower() in hashes:
            raise ValueError("Each asset must be a distinct glTF source")
        hashes.add(item["sha256"].lower())
        if "original_source" in item:
            Verified(root, item["original_source"], item["original_sha256"])
        notice = Verified(root, item["notice"], item["notice_sha256"])
        if not isinstance(item.get("license"), str) or not item["license"] or item["license"].lower() == "unknown":
            raise ValueError("Each source needs an explicit reviewed license")
        tags = item.get("tags")
        if not isinstance(tags, list) or not tags or any(not isinstance(t, str) or not t for t in tags):
            raise ValueError("Each source needs reviewed semantic tags")
        category = item.get("category")
        if category not in ("tree", "table", "chair"):
            raise ValueError("Each source category must be tree, table or chair")
        categories.add(category)
        if not isinstance(item.get("style"), str) or not item["style"]:
            raise ValueError("Each source needs a reviewed style")
        document = json.loads(source.read_text(encoding="utf-8-sig"))
        if document.get("asset", {}).get("version") != "2.0":
            raise ValueError("Only glTF 2.0 sources are supported")
        required = set()
        for kind in ("buffers", "images"):
            for entry in document.get(kind, []):
                uri = entry.get("uri")
                if kind == "buffers" and isinstance(uri, str) and uri.startswith("data:application/"):
                    continue
                if not isinstance(uri, str) or uri.startswith("data:"):
                    raise ValueError("Embedded images require a supported external image source")
                required.add(uri)
        dependencies = item.get("dependencies", {})
        if not isinstance(dependencies, dict) or set(dependencies) != required:
            raise ValueError(f"Dependency manifest mismatch: {source}")
        files = {}
        for uri, digest in dependencies.items():
            files[uri] = Verified(source.parent, uri, digest)
        result.append(dict(item=item, source=source, notice=notice, files=files, index=index))
    if categories != {"tree", "table", "chair"}:
        raise ValueError("Inventory must cover trees, tables and chairs")
    return result


def Stage(entries, project):
    """Copy only reviewed source files into a fresh private project before native import."""
    staged = []
    for entry in entries:
        index = entry["index"]
        source_dir = project / "Assets/SemanticSources" / f"{index:02d}"
        source_dir.mkdir(parents=True, exist_ok=False)
        shutil.copy2(entry["source"], source_dir / "model.gltf")
        for uri, path in entry["files"].items():
            target = source_dir / uri
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
        notice_dir = project / "Assets/SemanticNotices"
        notice_dir.mkdir(parents=True, exist_ok=True)
        notice = notice_dir / f"{index:02d}.txt"
        shutil.copy2(entry["notice"], notice)
        staged.append(dict(entry["item"], index=index, source_uri=f"project://SemanticSources/{index:02d}/model.gltf",
                           notice_path=f"Assets/SemanticNotices/{index:02d}.txt"))
    return staged
