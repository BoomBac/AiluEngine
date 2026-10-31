"""Compile the production backbuffer discovery methods and test retirement/address reuse without DX12."""
import argparse
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from DockRegression import extract


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    source = (repo / 'Engine/Inc/Render/Texture.h').read_text(encoding='utf-8-sig')
    methods = '\n'.join(extract(source, marker) for marker in [
        'static RenderTexture *WindowBackBuffer(', 'static Vector<RenderTexture *> WindowBackBuffersSnapshot(',
        'static void RegisterWindowBackBuffer(', 'static void UnregisterWindowBackBuffer('])
    context = (repo / 'Engine/Src/RHI/DX12/D3DContext.cpp').read_text(encoding='utf-8-sig')
    unregister = extract(context, 'void D3DContext::UnRegisterWindow(')
    assert unregister.index('UnregisterWindowBackBuffer') < unregister.index('std::erase_if')
    swapchain = (repo / 'Engine/Src/RHI/DX12/D3DSwapchain.cpp').read_text(encoding='utf-8-sig')
    assert 'UnregisterWindowBackBuffer(_window, this)' in swapchain
    args.output.mkdir(parents=True, exist_ok=False)
    program = r'''
#include <cassert>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <unordered_map>
#include <vector>
using u64 = uint64_t;
template<class T> using Vector = std::vector<T>;
struct Window {};
struct RenderTexture {
    inline static std::unordered_map<u64, RenderTexture*> s_window_backbuffers;
    inline static std::mutex s_window_backbuffers_mtx;
''' + methods + r'''
};
int main() {
    Window address;
    RenderTexture retired, replacement;
    RenderTexture::RegisterWindowBackBuffer(&address, &retired);
    assert(RenderTexture::WindowBackBuffer(&address)==&retired);
    RenderTexture::UnregisterWindowBackBuffer(&address, &retired);
    assert(RenderTexture::WindowBackBuffersSnapshot().empty());
    RenderTexture::RegisterWindowBackBuffer(&address, &replacement);
    // The old swapchain's deferred destructor must not remove this new host at the same address.
    RenderTexture::UnregisterWindowBackBuffer(&address, &retired);
    assert(RenderTexture::WindowBackBuffer(&address)==&replacement);
    auto snapshot=RenderTexture::WindowBackBuffersSnapshot();
    assert(snapshot.size()==1 && snapshot[0]==&replacement);
    RenderTexture::UnregisterWindowBackBuffer(&address, &replacement);
    RenderTexture::UnregisterWindowBackBuffer(&address, &retired);
    assert(RenderTexture::WindowBackBuffersSnapshot().empty());
    std::cout<<"PASS immediate undiscovery, deferred old destruction, address reuse and idempotent unregister\n";
}
'''
    (args.output / 'registry.cpp').write_text(program, encoding='utf-8')
    command = args.output / 'run.cmd'
    command.write_text('@echo off\ncall "D:/VS2026/VC/Auxiliary/Build/vcvars64.bat" >nul\n'
                       'cl /nologo /utf-8 /std:c++20 /EHsc registry.cpp /Fe:registry.exe\n'
                       'exit /b %errorlevel%\n', encoding='utf-8')
    subprocess.run(['cmd.exe', '/c', str(command.resolve())], cwd=args.output, check=True)
    subprocess.run([str((args.output / 'registry.exe').resolve())], cwd=args.output, check=True)


if __name__ == '__main__':
    Main()
