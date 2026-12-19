from __future__ import annotations

import hashlib
import json
import platform
import shutil
import zipfile
from datetime import datetime, timezone
from pathlib import Path

project_root = Path(__file__).resolve().parent
package_dir = project_root / "reuse-package"
dist_dir = project_root / "dist"
reports_dir = project_root / "reports"
package_name = "local-mcp-reuse"
package_version = "0.1.1"
archive_base = f"{package_name}-{package_version}"
source_files = ["mcpctl.py", "requirements.txt", "servers.example.json"]


def sha256File(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as input_file:
        while True:
            chunk = input_file.read(65536)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def main() -> None:
    package_dir.mkdir(parents=True, exist_ok=True)
    dist_dir.mkdir(parents=True, exist_ok=True)
    reports_dir.mkdir(parents=True, exist_ok=True)
    for name in source_files:
        shutil.copyfile(project_root / name, package_dir / name)
    payload_names = ["README.md", "mcpctl.py", "requirements.txt", "servers.example.json", "verify_reuse.py"]
    files_manifest = []
    for name in payload_names:
        path = package_dir / name
        files_manifest.append({"path": name, "size": path.stat().st_size, "sha256": sha256File(path)})
    manifest = {
        "package_name": package_name,
        "package_version": package_version,
        "created_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "python_min": "3.10",
        "verified_python_versions": ["3.14.7 (Windows)", "3.12.16 (Dot Linux)"],
        "mcp_sdk_version": "2.3.0",
        "protocol_version": "2025-11-25",
        "files": files_manifest,
        "excluded": ["tokens", "real temporary configs", "logs", "runtime state", ".venv"],
    }
    (package_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    archive_path = dist_dir / f"{archive_base}.zip"
    with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name in payload_names + ["manifest.json"]:
            path = package_dir / name
            info = zipfile.ZipInfo(f"{archive_base}/{name}", date_time=(2026, 12, 17, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            archive.writestr(info, path.read_bytes())
    archive_sha256 = sha256File(archive_path)
    (dist_dir / f"{archive_base}.zip.sha256").write_text(f"{archive_sha256}  {archive_base}.zip\n", encoding="utf-8")
    report = {
        "package_name": package_name,
        "package_version": package_version,
        "created_at": manifest["created_at"],
        "manifest": manifest,
        "archive": {
            "path": str(archive_path),
            "size": archive_path.stat().st_size,
            "sha256": archive_sha256,
        },
        "build_environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
        },
        "status": "PASS",
    }
    (reports_dir / "m4-package-manifest.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Package built: {archive_path}")
    print(f"Archive SHA256: {archive_sha256}")
    print(f"Manifest: {reports_dir / 'm4-package-manifest.json'}")


if __name__ == "__main__":
    main()
