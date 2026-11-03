Add-Type -AssemblyName System.Drawing
if (-not ('RhiGpuCaptureDriver' -as [type])) {
    Add-Type @'
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Text;
public static class RhiGpuCaptureDriver {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int _left, _top, _right, _bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int _x, _y; }
    [StructLayout(LayoutKind.Sequential)] private struct MouseInput {
        public int _x, _y; public uint _data, _flags, _time; public UIntPtr _extra_info;
    }
    [StructLayout(LayoutKind.Sequential)] private struct KeyboardInput {
        public ushort _virtual_key, _scan_code; public uint _flags, _time; public UIntPtr _extra_info;
    }
    [StructLayout(LayoutKind.Explicit, Size=40)] private struct Input {
        [FieldOffset(0)] public uint _type; [FieldOffset(8)] public KeyboardInput _keyboard;
        [FieldOffset(8)] public MouseInput _mouse;
    }
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")] private static extern bool ShowWindowAsync(IntPtr window, int command);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rectangle);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] private static extern bool PostMessage(IntPtr window, uint message, UIntPtr wparam, IntPtr lparam);
    public static bool RequestClose(IntPtr window, uint process) {
        return OwnsWindow(window, process) && PostMessage(window, 0x10, UIntPtr.Zero, IntPtr.Zero);
    }
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern int GetClassName(IntPtr window, StringBuilder name, int count);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr window, ref Point point);
    [DllImport("user32.dll")] private static extern bool ScreenToClient(IntPtr window, ref Point point);
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr window, out Rect rectangle);
    [DllImport("user32.dll")] private static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point point);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll", SetLastError=true)] private static extern uint SendInput(uint count, Input[] input, int size);
    [DllImport("user32.dll")] private static extern bool EnumWindows(EnumWindowsProc callback, IntPtr parameter);
    private delegate bool EnumWindowsProc(IntPtr window, IntPtr parameter);
    public static bool OwnsWindow(IntPtr window, uint process) {
        uint owner; GetWindowThreadProcessId(window, out owner); return owner == process;
    }
    public static bool CanTargetPoint(IntPtr window, uint process, int x, int y) {
        if (!OwnsWindow(window, process) || !OwnsWindow(GetForegroundWindow(), process)) return false;
        Rect rectangle; var point = new Point { _x = x, _y = y };
        if (!GetClientRect(window, out rectangle) || !ScreenToClient(window, ref point)) return false;
        if (point._x < rectangle._left || point._x >= rectangle._right || point._y < rectangle._top || point._y >= rectangle._bottom) return false;
        return OwnsWindow(WindowFromPoint(new Point { _x = x, _y = y }), process);
    }
    public static uint MoveAt(IntPtr window, uint process, int x, int y) {
        if (!CanTargetPoint(window, process, x, y) || !SetCursorPos(x, y) || !CanTargetPoint(window, process, x, y)) return 0;
        var input = new Input[1]; input[0]._mouse._flags = 0x2001;
        return SendInput(1, input, Marshal.SizeOf<Input>());
    }
    public static uint ClickAt(IntPtr window, uint process, int x, int y) {
        if (MoveAt(window, process, x, y) != 1 || !CanTargetPoint(window, process, x, y)) return 0;
        var input = new Input[1]; input[0]._mouse._flags = 2;
        uint sent = SendInput(1, input, Marshal.SizeOf<Input>());
        System.Threading.Thread.Sleep(80);
        input[0]._mouse._flags = 4;
        return sent + SendInput(1, input, Marshal.SizeOf<Input>());
    }
    public static uint WheelAt(IntPtr window, uint process, int x, int y, int delta) {
        if (MoveAt(window, process, x, y) != 1 || !CanTargetPoint(window, process, x, y)) return 0;
        var input = new Input[1]; input[0]._mouse._flags = 0x800; input[0]._mouse._data = unchecked((uint)delta);
        return SendInput(1, input, Marshal.SizeOf<Input>());
    }
    public static uint TapKey(ushort key) {
        var input = new Input[2]; input[0]._type = input[1]._type = 1;
        input[0]._keyboard._virtual_key = input[1]._keyboard._virtual_key = key;
        input[1]._keyboard._flags = 2;
        return SendInput(2, input, Marshal.SizeOf<Input>());
    }
    private static readonly HashSet<IntPtr> s_input_targets = new HashSet<IntPtr>();
    public static bool Activate(IntPtr window) {
        if (GetForegroundWindow() == window) return true;
        ShowWindowAsync(window, 9); SetForegroundWindow(window);
        if (GetForegroundWindow() == window) return true;
        if (!IsWindowVisible(window)) return false;
        // Match the baseline's bounded handoff; repeated activation failures must not keep sending ALT to another application.
        if (s_input_targets.Add(window)) TapKey(0x12);
        for (int attempt = 0; attempt < 5; ++attempt) {
            System.Threading.Thread.Sleep(50);
            SetForegroundWindow(window);
            if (GetForegroundWindow() == window) return true;
        }
        return false;
    }
    public static IntPtr FindWindow(uint process) {
        IntPtr result = IntPtr.Zero; long largest = 0;
        EnumWindows((window, parameter) => {
            uint owner; GetWindowThreadProcessId(window, out owner); Rect rectangle; var class_name = new StringBuilder(256);
            GetClassName(window, class_name, class_name.Capacity);
            if (owner == process && class_name.ToString() == "AiluEngineClass" && GetWindowRect(window, out rectangle)) {
                long area = (long)(rectangle._right - rectangle._left) * (rectangle._bottom - rectangle._top);
                if (area > largest) { largest = area; result = window; }
            }
            return true;
        }, IntPtr.Zero);
        return result;
    }
    private static void ReadExact(NamedPipeClientStream pipe, byte[] bytes) {
        int offset = 0;
        while (offset < bytes.Length) {
            var pending = pipe.ReadAsync(bytes, offset, bytes.Length - offset);
            if (!pending.Wait(10000)) throw new TimeoutException("Editor pipe read exceeded 10 seconds");
            if (pending.Result == 0) throw new EndOfStreamException("Editor pipe closed during response");
            offset += pending.Result;
        }
    }
    public static string Invoke(string pipe_name, string request) {
        const string prefix = @"\\.\pipe\";
        if (pipe_name.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)) pipe_name = pipe_name.Substring(prefix.Length);
        using (var pipe = new NamedPipeClientStream(".", pipe_name, PipeDirection.InOut, PipeOptions.Asynchronous)) {
            pipe.Connect(1000);
            var payload = Encoding.UTF8.GetBytes(request); var size = BitConverter.GetBytes((uint)payload.Length);
            pipe.Write(size, 0, 4); pipe.Write(payload, 0, payload.Length); pipe.Flush();
            ReadExact(pipe, size); uint length = BitConverter.ToUInt32(size, 0);
            if (length > 16 * 1024 * 1024) throw new InvalidDataException("Editor response exceeds 16 MiB");
            var response = new byte[length]; ReadExact(pipe, response); return Encoding.UTF8.GetString(response);
        }
    }
}
'@
}

