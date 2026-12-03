"""Check public RHI isolation and audited Render/native include seams; optionally compile every header alone.

Run --compile --output-directory <fresh-artifact-directory> from a C++20 compiler environment.
The default is a read-only dependency check, suitable for CI without the Windows SDK.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess


# Exact include edges, not whole-file exemptions. See Doc/architecture/rhi-dx12.md: Public header isolation and maintenance.
kRenderNativeIncludes = {
    "Buffer.cpp": {"RHI/DX12/D3DBuffer.h", "RHI/DX12/UploadBuffer.h"},
    "CommandBuffer.cpp": {"RHI/DX12/D3DCommandBuffer.h"},
    "FrameResource.cpp": {"RHI/DX12/UploadBuffer.h"},
    "GraphicsContext.cpp": {"RHI/DX12/D3DContext.h", "RHI/DX12/GPUResourceManager.h"},
    "GraphicsPipelineStateObject.cpp": {"RHI/DX12/D3DFormat.h", "RHI/DX12/D3DPipelineDesc.h",
                                        "RHI/DX12/D3DGraphicsPipelineState.h", "RHI/DX12/D3DShader.h"},
    "ImGuiRenderer.cpp": {"RHI/DX12/D3DFormat.h", "RHI/DX12/D3DContext.h", "RHI/DX12/DescriptorManager.h",
                          "RHI/DX12/D3DCommandBuffer.h", "RHI/DX12/D3DTexture.h"},
    "ImageCapture/DdsCaptureEncoder.cpp": {"RHI/DX12/D3DFormat.h"},
    "RayTracing/RayTracingGeometry.cpp": {"RHI/DX12/RayTracing/D3DRayTracingGeometry.h"},
    "RayTracing/RayTracingScene.cpp": {"RHI/DX12/RayTracing/D3DRayTracingScene.h"},
    "RayTracing/RayTracingShader.cpp": {"RHI/DX12/RayTracing/D3DRayTracingShader.h"},
    "StreamlineSR.cpp": {"RHI/DX12/StreamlineDx12Bridge.h", "RHI/DX12/StreamlineRuntime.h",
                         "RHI/DX12/D3DContext.h", "RHI/DX12/D3DCommandBuffer.h"},
    "Shader.cpp": {"RHI/DX12/D3DShader.h"},
    "Texture.cpp": {"RHI/DX12/D3DTexture.h"},
    "Denoiser/OIDN/OidnGpuDenoiser.cpp": {"../../../RHI/DX12/OidnGpuInteropD3D12.h", "RHI/DX12/D3DCommandBuffer.h",
                                         "RHI/DX12/D3DContext.h", "RHI/DX12/D3DTexture.h", "d3dcompiler.h"},
}
kIncludes = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.M)
kNativeInclude = re.compile(r"(?:^|/)(?:d3d[^/]*|dxgi[^/]*|dxcapi|wrl|winnt|windows)\.h$|(?:^|/)(?:RHI/DX12|wrl)/", re.I)
kGraphicsInclude = re.compile(r"(?:^|/)(?:d3d[^/]*|dxgi[^/]*|dxcapi|wrl)\.h$|(?:^|/)(?:RHI/DX12|wrl)/", re.I)
kFrontendInclude = re.compile(r"(?:^|/)(?:Render|Scene|Assets)/", re.I)
kNativeToken = re.compile(r"\b(?:D3D12_\w+|DXGI_\w+|ID3D\w+|IDXGI\w+|HRESULT|HWND|HANDLE)\b")


def ReadCode(path):
    # Ignore commented includes/tokens, but keep line counts for diagnostics.
    source = path.read_text(encoding="utf-8-sig")
    return re.sub(r'/\*.*?\*/|//[^\n]*', lambda match: "\n" * match.group().count("\n"), source, flags=re.S)


def CheckDependencies(root, roots):
    inc = root / "Engine/Inc"
    pending, visited, errors = roots[:], set(), []
    while pending:
        header = pending.pop().resolve()
        if header in visited:
            continue
        visited.add(header)
        source = ReadCode(header)
        for match in kNativeToken.finditer(source):
            errors.append(f"{header.relative_to(inc)}:{source.count(chr(10), 0, match.start()) + 1}: native token {match.group()}")
        for included in kIncludes.findall(source):
            normalized = included.replace("\\", "/")
            if kNativeInclude.search(normalized) or kFrontendInclude.search(normalized):
                errors.append(f"{header.relative_to(inc)} -> {included}")
            candidate = (inc / included).resolve()
            if not candidate.is_file():
                candidate = (header.parent / included).resolve()
            # A relative path must not bypass the lexical check, even if the target is missing.
            relative = candidate.relative_to(inc).as_posix() if candidate.is_relative_to(inc) else candidate.as_posix()
            if kNativeInclude.search(relative) or kFrontendInclude.search(relative):
                errors.append(f"{header.relative_to(inc)} -> resolved {relative}")
            if candidate.is_file():
                pending.append(candidate)
    return visited, errors


def CheckRenderIncludes(root):
    errors, observed = [], set()
    for directory in (root / "Engine/Inc/Render", root / "Engine/Src/Render"):
        for source_path in sorted(directory.rglob("*")):
            if source_path.suffix not in (".h", ".hpp", ".cpp", ".inl"):
                continue
            source_key = source_path.relative_to(directory).as_posix()
            for included in kIncludes.findall(ReadCode(source_path)):
                normalized = included.replace("\\", "/")
                candidate = (source_path.parent / normalized).resolve()
                native_path = candidate.is_relative_to(root / "Engine/Inc/RHI/DX12") or candidate.is_relative_to(root / "Engine/Src/RHI/DX12")
                if not kGraphicsInclude.search(normalized) and not native_path:
                    continue
                edge = (source_key, normalized)
                # Exemptions are implementation-only; public Render headers have no exceptions.
                if directory == root / "Engine/Src/Render" and normalized in kRenderNativeIncludes.get(source_key, set()):
                    observed.add(edge)
                else:
                    errors.append(f"{source_path.relative_to(root)} -> unaudited native include {included}")
    expected = {(source, included) for source, includes in kRenderNativeIncludes.items() for included in includes}
    for source, included in sorted(expected - observed):
        errors.append(f"stale native include exception: {source} -> {included}")
    return observed, errors


def CompileHeaders(root, roots, compiler, output_directory):
    compiler_path = shutil.which(compiler)
    if not compiler_path:
        return [{"error": f"Compiler not found: {compiler}; initialize its C++20 environment first"}]
    output_directory.mkdir(parents=True, exist_ok=False)
    msvc = Path(compiler_path).stem.lower() in ("cl", "clang-cl")
    results = []
    for index, header in enumerate(roots):
        include = header.relative_to(root / "Engine/Inc").as_posix()
        source = output_directory / f"header-{index:02}.cpp"
        source.write_text(f'#include "{include}"\n', encoding="utf-8")
        command = ([compiler_path, "/nologo", "/std:c++20", "/EHsc", "/permissive-", "/Zs", f'/I{root / "Engine/Inc"}', str(source)] if msvc else
                   [compiler_path, "-std=c++20", "-fsyntax-only", "-I", str(root / "Engine/Inc"), str(source)])
        result = subprocess.run(command, cwd=output_directory, capture_output=True, text=True, errors="replace")
        (output_directory / f"header-{index:02}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        results.append({"header": include, "exit_code": result.returncode, "command": command})
        print(f"{'PASS' if result.returncode == 0 else 'FAIL'} standalone {include}")
    (output_directory / "compile-results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compile", action="store_true", help="Compile each public header alone, without PCH or Engine/Ext includes")
    parser.add_argument("--compiler", default="cl", help="C++20 compiler in the initialized environment (default: cl)")
    parser.add_argument("--output-directory", type=Path, help="Fresh artifact directory required by --compile")
    args = parser.parse_args()
    if args.compile and args.output_directory is None:
        parser.error("--compile requires --output-directory")
    root = Path(__file__).resolve().parents[1]
    roots = sorted(path for path in (root / "Engine/Inc/RHI").rglob("*.h") if not {"DX12", "generated"}.intersection(path.parts))
    visited, errors = CheckDependencies(root, roots)
    observed, render_errors = CheckRenderIncludes(root)
    errors += render_errors
    for error in errors:
        print("FAIL", error)
    print(f"RHI public dependency check: roots={len(roots)} headers={len(visited)} native_seams={len(observed)} errors={len(errors)}")
    if args.compile and not errors:
        results = CompileHeaders(root, roots, args.compiler, args.output_directory.resolve())
        for result in results:
            if "error" in result:
                print("FAIL", result["error"])
        errors += [result for result in results if result.get("exit_code", 1) != 0]
    return bool(errors)


if __name__ == "__main__":
    raise SystemExit(main())
