"""Snapshot target threads while a diagnostic assertion is blocked, then resume each thread."""
from pathlib import Path
source=Path(__file__).with_name('debug_editor.py').read_text(encoding='utf8')
exec(source.split('process = subprocess.Popen')[0])
import sys
pid=int(sys.argv[1])
kernel.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD]
kernel.OpenProcess.restype=c.c_void_p
kernel.CreateToolhelp32Snapshot.argtypes=[w.DWORD,w.DWORD]
kernel.CreateToolhelp32Snapshot.restype=c.c_void_p
kernel.SuspendThread.argtypes=[c.c_void_p]
kernel.ResumeThread.argtypes=[c.c_void_p]
handle=kernel.OpenProcess(0x1fffff,False,pid)
dbg.SymInitializeW(handle,str(exe.parent),True)
class ThreadEntry(c.Structure):
    _fields_=[('size',w.DWORD),('usage',w.DWORD),('tid',w.DWORD),('pid',w.DWORD),('priority',w.LONG),('delta',w.LONG),('flags',w.DWORD)]
kernel.Thread32First.argtypes=[c.c_void_p,c.POINTER(ThreadEntry)]
kernel.Thread32Next.argtypes=[c.c_void_p,c.POINTER(ThreadEntry)]
snapshot=kernel.CreateToolhelp32Snapshot(4,0)
entry=ThreadEntry();entry.size=c.sizeof(entry)
more=kernel.Thread32First(snapshot,c.byref(entry))
stacks=[]
while more:
    if entry.pid==pid:
        thread=kernel.OpenThread(0x1fffff,False,entry.tid)
        kernel.SuspendThread(thread)
        try: lines=stack(handle,entry.tid)
        finally: kernel.ResumeThread(thread);kernel.CloseHandle(thread)
        row=dict(tid=entry.tid,stack=lines);stacks.append(row)
        if any('Report' in x or 'Automation' in x or 'Authoring' in x or 'vector<' in x for x in lines): print(json.dumps(row),flush=True)
    more=kernel.Thread32Next(snapshot,c.byref(entry))
kernel.CloseHandle(snapshot)
(root/'thread_stacks.json').write_text(json.dumps(stacks,indent=2),encoding='utf8')
print('Captured threads',len(stacks))
