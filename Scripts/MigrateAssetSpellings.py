"""Offline, byte-preserving migration of asset dependency names and shader metadata spellings.

Dry-run by default. --apply requires a new backup directory outside the source root.
Only AssetDocument _header._dependencies[*]._type and active HLSL metadata are changed.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import tempfile


kDependencyNames = {name: "kRuntime" for name in ("kHard", "kSoft", "kEditorOnly")}
kJsonSuffixes = {".json", ".alasset", ".almap", ".ailuproject"}
kShaderSuffixes = {".hlsl", ".hlsli"}
kExcludedDirectories = {".git", "node_modules", "ext", "library", "intermediate", "build", "saved", "out"}
kDecoder = json.JSONDecoder()


def SkipWhitespace(text, position):
    while position < len(text) and text[position].isspace():
        position += 1
    return position


def ObjectMembers(text, position):
    position = SkipWhitespace(text, position)
    if text[position] != "{":
        return
    position = SkipWhitespace(text, position + 1)
    while text[position] != "}":
        key, position = kDecoder.raw_decode(text, position)
        position = SkipWhitespace(text, position)
        if text[position] != ":":
            raise ValueError("Expected object separator")
        begin = SkipWhitespace(text, position + 1)
        value, end = kDecoder.raw_decode(text, begin)
        yield key, value, begin, end
        position = SkipWhitespace(text, end)
        if text[position] == ",":
            position = SkipWhitespace(text, position + 1)


def MigrateDocument(text):
    document = json.loads(text)
    if not isinstance(document, dict):
        return text, 0
    header = next((member for member in ObjectMembers(text, 0) if member[0] == "_header"), None)
    if header is None or not isinstance(header[1], dict):
        return text, 0
    dependencies = next((member for member in ObjectMembers(text, header[2]) if member[0] == "_dependencies"), None)
    if dependencies is None or not isinstance(dependencies[1], list):
        return text, 0
    edits = []
    position = SkipWhitespace(text, dependencies[2] + 1)
    while text[position] != "]":
        entry, end = kDecoder.raw_decode(text, position)
        if isinstance(entry, dict):
            for key, value, begin, finish in ObjectMembers(text, position):
                if key == "_type" and isinstance(value, str) and value in kDependencyNames:
                    edits.append((begin, finish, json.dumps(kDependencyNames[value])))
        position = SkipWhitespace(text, end)
        if text[position] == ",":
            position = SkipWhitespace(text, position + 1)
    for begin, end, replacement in reversed(edits):
        text = text[:begin] + replacement + text[end:]
    return text, len(edits)


def ScanLine(line, in_block):
    """Find a standalone line comment while ignoring block comments and quoted code."""
    position = 0
    has_code = False
    while position < len(line):
        if in_block:
            end = line.find("*/", position)
            if end < 0:
                return None, True
            position = end + 2
            in_block = False
        elif line.startswith("/*", position):
            in_block = True
            has_code = True
            position += 2
        elif line.startswith("//", position):
            return (position if not has_code else None), in_block
        elif line[position] in ('"', "'"):
            quote = line[position]
            has_code = True
            position += 1
            while position < len(line):
                if line[position] == "\\":
                    position += 2
                elif line[position] == quote:
                    position += 1
                    break
                else:
                    position += 1
        else:
            has_code |= not line[position].isspace()
            position += 1
    return None, in_block


def MigrateShader(text):
    lines = []
    active = False
    in_block = False
    marker_count = 0
    comparison_count = 0
    for line in text.splitlines(keepends=True):
        comment, in_block = ScanLine(line, in_block)
        if comment is not None:
            metadata = line[comment:].strip().lower()
            if re.fullmatch(r"//\s*info\s+bein", metadata):
                newline = "\r\n" if line.endswith("\r\n") else "\n" if line.endswith("\n") else ""
                line = line[:comment] + "//info begin" + newline
                marker_count += 1
                active = True
            elif metadata == "//info begin":
                active = True
            elif metadata == "//info end":
                active = False
            elif active:
                line, count = re.subn(r"^(\s*//\s*ZTest\s*:\s*)Nevel(?=\s*$)", r"\g<1>Never", line, flags=re.IGNORECASE)
                comparison_count += count
                if re.match(r"^\s*//\s*Stencil\s*:", line, re.IGNORECASE):
                    line, count = re.subn(r"(\bComp\s*:\s*)Nevel\b", r"\g<1>Never", line, flags=re.IGNORECASE)
                    comparison_count += count
        lines.append(line)
    return "".join(lines), marker_count, comparison_count


def MigrateBytes(path, data):
    bom = data.startswith(b"\xef\xbb\xbf")
    text = data.decode("utf-8-sig")
    counts = dict(dependency_types=0, info_markers=0, shader_comparisons=0)
    if path.suffix.lower() in kJsonSuffixes:
        text, counts["dependency_types"] = MigrateDocument(text)
    elif path.suffix.lower() in kShaderSuffixes:
        text, counts["info_markers"], counts["shader_comparisons"] = MigrateShader(text)
    return (b"\xef\xbb\xbf" if bom else b"") + text.encode("utf-8"), counts


def CandidateFiles(root):
    if root.is_file():
        yield root
        return
    for directory, directories, files in root.walk(follow_symlinks=False):
        directories[:] = [name for name in directories if name.lower() not in kExcludedDirectories and not (directory / name).is_symlink() and not (directory / name).is_junction()]
        for name in sorted(files):
            path = directory / name
            if not path.is_symlink() and path.suffix.lower() in kJsonSuffixes | kShaderSuffixes:
                yield path


def Main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--apply", action="store_true")
    parser.add_argument("--check", action="store_true", help="Exit 1 when migration is needed; never writes source files.")
    parser.add_argument("--backup-dir", type=Path)
    parser.add_argument("--report", type=Path)
    options = parser.parse_args(argv)
    root = options.root.resolve(strict=True)
    source_root = root if root.is_dir() else root.parent
    if options.apply and options.check:
        parser.error("--apply and --check are mutually exclusive")
    backup = options.backup_dir.resolve() if options.backup_dir else None
    if options.apply and (backup is None or backup.exists() or backup.is_relative_to(source_root)):
        parser.error("--apply requires a new --backup-dir outside the source root")
    plans = []
    errors = []
    for path in CandidateFiles(root):
        data = path.read_bytes()
        # Ignore unrelated/binary documents; a matching malformed candidate is reported before any writes.
        if path.suffix.lower() in kJsonSuffixes and not any(name.encode() in data for name in kDependencyNames) and b"\\u" not in data:
            continue
        try:
            changed, counts = MigrateBytes(path, data)
        except (UnicodeError, ValueError) as error:
            errors.append(dict(path=str(path), error=str(error)))
            continue
        if data != changed:
            plans.append((path, data, changed, counts))
    records = [dict(path=str(path), changes=counts, before_sha256=hashlib.sha256(data).hexdigest(), after_sha256=hashlib.sha256(changed).hexdigest())
               for path, data, changed, counts in plans]
    if options.apply and not errors and plans:
        backup.mkdir(parents=True)
        for path, data, _, _ in plans:
            if path.read_bytes() != data:
                raise RuntimeError("Source changed during planning: " + str(path))
            destination = backup / path.relative_to(source_root)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        (backup / "migration.json").write_text(json.dumps(records, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        for path, original, changed, _ in plans:
            if path.read_bytes() != original:
                raise RuntimeError("Source changed before replacement: " + str(path))
            temporary = None
            try:
                with tempfile.NamedTemporaryFile(dir=path.parent, prefix=path.name + ".migrate-", delete=False) as file:
                    temporary = Path(file.name)
                    file.write(changed)
                temporary.replace(path)
            finally:
                if temporary is not None:
                    temporary.unlink(missing_ok=True)
    report = dict(root=str(root), applied=options.apply and not errors, changed_files=len(plans), files=records, errors=errors)
    if options.report:
        options.report.parent.mkdir(parents=True, exist_ok=True)
        options.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(dict(changed_files=len(plans), applied=report["applied"], errors=errors), ensure_ascii=False))
    return 2 if errors else 1 if options.check and plans else 0


if __name__ == "__main__":
    sys.exit(Main())
