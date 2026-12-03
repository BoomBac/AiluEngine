"""Stage deterministic document-v1 Player fixtures through the production manifest reader.

This is a development benchmark fixture, with source shader compilation enabled. It is not a cooked release package.
"""
import os
import shutil
import subprocess
from pathlib import Path


def StagePlayerData(runtime, engine_root, project_assets, startup_scene, repository, manifest_tool):
    runtime, repository = Path(runtime), Path(repository)
    shutil.copytree(engine_root, runtime / "Data/Engine", ignore=shutil.ignore_patterns("ProjTemplate"))
    shutil.copytree(project_assets, runtime / "Data/Project")
    include_root = runtime / "Data/Inc/Render"
    include_root.mkdir(parents=True)
    shader_include_root = runtime / "Data/Engine/Shaders/Inc/Render"
    shader_include_root.mkdir(parents=True, exist_ok=True)
    for name in ("ShaderInterop.h", "ShaderInteropTypes.h", "ShaderFeatureInterop.h"):
        source = repository / "Engine/Inc/Render" / name
        shutil.copy2(source, include_root / name)
        target = shader_include_root / name if name == "ShaderInteropTypes.h" else runtime / "Data/Engine/Shaders" / name
        shutil.copy2(source, target)
    result = subprocess.run([str(manifest_tool), "document-manifest", str(runtime / "Data"), startup_scene],
                            capture_output=True, text=True, encoding="utf-8", timeout=180,
                            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
    (runtime / "manifest-stage.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    if result.returncode != 0:
        raise ValueError("Player document manifest staging failed: " + result.stdout + result.stderr)
