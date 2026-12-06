#pragma once

#include <d3d12shader.h>
#include <d3dcompiler.h>
#include <dxcapi.h>
#include <wrl/client.h>

#include "Framework/Common/Path.h"
#include "Render/RenderConstants.h"
#include "Render/ShaderArtifact.h"


namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;
    struct D3DShaderCompileDesc
    {
        Path _filename;
        std::string _entry_point;
        std::string _target;
        Vector<D3D_SHADER_MACRO> _keywords;
        bool _is_load_cache = true;
        bool _skip_entry_point = false;
        Render::EShaderCompileMode _compile_mode = Render::kRuntimeShaderCompileMode;
        Vector<WString> _include_search_paths;
    };

    struct D3DShaderCompileOutput
    {
        ComPtr<ID3DBlob> _byte_code;
        ComPtr<ID3DBlob> _reflection_blob;
        ComPtr<ID3D12ShaderReflection> _shader_reflection;
        ComPtr<ID3D12LibraryReflection> _library_reflection;
        ComPtr<IDxcBlob> _pdb;
        std::set<WString> _include_files;
    };

    Vector<WString> GetEngineShaderIncludePaths(const Path &engine_root);

    bool ParseIncludeDependencies(const WString &source_file_path,
                                  std::set<WString> &include_files,
                                  const Vector<WString> &search_paths = {});

    bool CreateFromFileDXC(const D3DShaderCompileDesc &desc, D3DShaderCompileOutput &output);

    bool CompileDxcStage(const D3DShaderCompileDesc &desc, D3DShaderCompileOutput &output);

    bool CreateFromFileFXC(const D3DShaderCompileDesc &desc, D3DShaderCompileOutput &output);

    bool CreateFromFileDXC(const std::wstring &filename, const std::string &entryPoint, const std::string &target,
                           const Vector<D3D_SHADER_MACRO> &keywords, ComPtr<ID3DBlob> &p_blob,
                           ComPtr<ID3D12ShaderReflection> &shader_reflection,
                           std::set<WString> &include_files,
                           bool is_load_cache = true, Render::EShaderCompileMode compile_mode = Render::kRuntimeShaderCompileMode,
                           const Vector<WString> &include_search_paths = {});

    bool CreateFromFileFXC(const std::wstring &filename, const std::string &entryPoint, const std::string &target,
                           const Vector<D3D_SHADER_MACRO> &keywords, ComPtr<ID3DBlob> &p_blob,
                           ComPtr<ID3D12ShaderReflection> &shader_reflection,
                           std::set<WString> &include_files,
                           bool is_load_cache = true, const Vector<WString> &include_search_paths = {});
}
