"""Show only the pinned private Editor window reported by its read-only chrome RPC.

Used after Start-Process Hidden for explicitly requested native interactive acceptance. No window is enumerated or guessed.
"""
import argparse
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import sys
import time

sys.dont_write_bytecode = True

from GraphicsAnalyzerFixture import FixtureClient


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path, required=True)
    parser.add_argument('--expected-hwnd', type=int)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    artifact_root = Path('F:/AiluEngine/TestArtifacts').resolve()
    project = args.project.resolve()
    executable = args.expected_executable.resolve()
    output = args.output.resolve()
    if not all(path.is_relative_to(artifact_root) for path in (project, executable, output)):
        parser.error('All paths must identify private F:/AiluEngine/TestArtifacts files')
    if args.expected_pid <= 0 or executable.name.lower() != 'editor.exe':
        parser.error('Use a positive private Editor PID and its explicit Editor.exe path')
    output.mkdir(parents=True, exist_ok=False)
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    user = ctypes.WinDLL('user32', use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    kernel.QueryFullProcessImageNameW.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.IsWindowVisible.argtypes = [wintypes.HWND]
    user.ShowWindowAsync.argtypes = [wintypes.HWND, ctypes.c_int]
    user.ShowWindowAsync.restype = wintypes.BOOL
    process = kernel.OpenProcess(0x1000, False, args.expected_pid)
    if not process:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        size = wintypes.DWORD(32768)
        buffer = ctypes.create_unicode_buffer(size.value)
        if not kernel.QueryFullProcessImageNameW(process, 0, buffer, ctypes.byref(size)):
            raise ctypes.WinError(ctypes.get_last_error())
        actual_executable = Path(buffer.value).resolve()
        if actual_executable != executable:
            raise RuntimeError('Pinned PID executable differs from the expected private Editor')
        client = FixtureClient(project, args.expected_pid, output)
        chrome = client.Rpc('editor.chrome', {})
        toolbar = [widget for widget in chrome.get('widgets', []) if widget.get('name') == 'EditorToolbar']
        if len(toolbar) != 1:
            raise RuntimeError('Read-only chrome did not report exactly one main EditorToolbar')
        hwnd = int(toolbar[0]['native_handle'])
        if args.expected_hwnd is not None and hwnd != args.expected_hwnd:
            raise RuntimeError('Read-only chrome main HWND differs from --expected-hwnd')
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value != args.expected_pid:
            raise RuntimeError('Read-only chrome HWND does not belong to the pinned private Editor PID')
        was_visible = bool(user.IsWindowVisible(hwnd))
        # SW_SHOWNOACTIVATE makes the explicitly tested native window visible without changing another window's focus.
        if not was_visible and not user.ShowWindowAsync(hwnd, 4):
            raise ctypes.WinError(ctypes.get_last_error())
        deadline = time.monotonic() + 10
        while not user.IsWindowVisible(hwnd) and time.monotonic() < deadline:
            time.sleep(.1)
        if not user.IsWindowVisible(hwnd):
            raise RuntimeError('Owned private Editor window remained hidden')
        result = dict(pid=args.expected_pid, hwnd=hwnd, executable=str(executable), was_visible=was_visible,
                      visible=True, identity_source='read-only editor.chrome EditorToolbar', show_mode='SW_SHOWNOACTIVATE')
        (output / 'native-window.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
        print(json.dumps(result))
        return 0
    finally:
        kernel.CloseHandle(process)


if __name__ == '__main__':
    raise SystemExit(Main())
