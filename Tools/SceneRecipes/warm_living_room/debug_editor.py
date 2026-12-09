"""Read-only Windows debugger: preserve OutputDebugString and exception stacks; never patch the target."""
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import subprocess
import time

root = Path('F:/AiluEngine/TestArtifacts/warm_living_room_20261203')
exe = Path('F:/AiluEngine/TestArtifacts/EditorContentAuthoring/20261201-m1/binaries/out/editor/bin/x64/debug/Editor.exe')
kernel = c.WinDLL('kernel32', use_last_error=True)
dbg = c.WinDLL('dbghelp', use_last_error=True)
class ExceptionRecord(c.Structure):
    _fields_ = [('code', w.DWORD), ('flags', w.DWORD), ('record', c.c_void_p), ('address', c.c_void_p),
                ('count', w.DWORD), ('information', c.c_ulonglong * 15)]
class ExceptionInfo(c.Structure):
    _fields_ = [('record', ExceptionRecord), ('first_chance', w.DWORD)]
class CreateInfo(c.Structure):
    _fields_ = [('file', c.c_void_p), ('process', c.c_void_p), ('thread', c.c_void_p), ('base', c.c_void_p),
                ('offset', w.DWORD), ('size', w.DWORD), ('tls', c.c_void_p), ('start', c.c_void_p), ('image', c.c_void_p), ('unicode', w.WORD)]
class StringInfo(c.Structure):
    _fields_ = [('address', c.c_void_p), ('unicode', w.WORD), ('length', w.WORD)]
class EventUnion(c.Union):
    _fields_ = [('exception', ExceptionInfo), ('create', CreateInfo), ('string', StringInfo), ('exit_code', w.DWORD), ('raw', c.c_byte * 160)]
class Event(c.Structure):
    _fields_ = [('code', w.DWORD), ('pid', w.DWORD), ('tid', w.DWORD), ('data', EventUnion)]
kernel.WaitForDebugEvent.argtypes = [c.POINTER(Event), w.DWORD]
kernel.ContinueDebugEvent.argtypes = [w.DWORD, w.DWORD, w.DWORD]
kernel.ReadProcessMemory.argtypes = [c.c_void_p,c.c_void_p,c.c_void_p,c.c_size_t,c.POINTER(c.c_size_t)]
kernel.OpenThread.argtypes = [w.DWORD,w.BOOL,w.DWORD]
kernel.OpenThread.restype = c.c_void_p
kernel.GetThreadContext.argtypes = [c.c_void_p,c.c_void_p]
kernel.CloseHandle.argtypes = [c.c_void_p]
dbg.SymInitializeW.argtypes = [c.c_void_p,w.LPCWSTR,w.BOOL]
dbg.SymFromAddr.argtypes = [c.c_void_p,c.c_ulonglong,c.POINTER(c.c_ulonglong),c.c_void_p]
dbg.SymGetLineFromAddr64.argtypes = [c.c_void_p,c.c_ulonglong,c.POINTER(w.DWORD),c.c_void_p]
dbg.SymGetModuleBase64.argtypes = [c.c_void_p,c.c_ulonglong]
dbg.SymGetModuleBase64.restype = c.c_ulonglong
dbg.StackWalk64.argtypes = [w.DWORD,c.c_void_p,c.c_void_p,c.c_void_p,c.c_void_p,c.c_void_p,c.c_void_p,c.c_void_p,c.c_void_p]
dbg.SymSetContext.argtypes=[c.c_void_p,c.c_void_p,c.c_void_p]
enum_callback=c.WINFUNCTYPE(w.BOOL,c.c_void_p,w.ULONG,c.c_void_p)
dbg.SymEnumSymbols.argtypes=[c.c_void_p,c.c_ulonglong,c.c_char_p,enum_callback,c.c_void_p]

out = (root / 'debug_events.jsonl').open('a', encoding='utf8', buffering=1)
def emit(kind, **values):
    row = dict(time=time.strftime('%Y-%m-%dT%H:%M:%S'), kind=kind, **values)
    out.write(json.dumps(row,ensure_ascii=False)+'\n')
    if kind != 'output' or 'Assert' in values.get('text','') or 'ASSERT' in values.get('text',''):
        print(json.dumps(row,ensure_ascii=False),flush=True)

def symbolize(process, address):
    buf = c.create_string_buffer(2048)
    c.c_uint32.from_buffer(buf,0).value = 88
    c.c_uint32.from_buffer(buf,80).value = 1900
    displacement = c.c_ulonglong()
    name = hex(address)
    if dbg.SymFromAddr(process,address,c.byref(displacement),buf):
        name = buf.raw[84:].split(b'\0',1)[0].decode('utf8','replace') + '+' + hex(displacement.value)
    line = c.create_string_buffer(40)
    c.c_uint32.from_buffer(line,0).value = 40
    disp = w.DWORD()
    if dbg.SymGetLineFromAddr64(process,address,c.byref(disp),line):
        pointer = c.c_void_p.from_buffer(line,24).value
        name += ' at ' + c.string_at(pointer).decode('utf8','replace') + ':' + str(c.c_uint32.from_buffer(line,16).value)
    return name

def stack(process, tid):
    dbg.SymRefreshModuleList(process)
    thread = kernel.OpenThread(0x1fffff,False,tid)
    raw = c.create_string_buffer(1280)
    address = (c.addressof(raw)+15)&~15
    c.c_uint32.from_address(address+48).value = 0x10001f
    if not kernel.GetThreadContext(thread,address):
        return ['GetThreadContext failed '+str(c.get_last_error())]
    frame = c.create_string_buffer(1024)
    for offset,value in [(0,c.c_ulonglong.from_address(address+248).value),
                         (32,c.c_ulonglong.from_address(address+160).value),(48,c.c_ulonglong.from_address(address+152).value)]:
        c.c_ulonglong.from_buffer(frame,offset).value=value
        c.c_uint32.from_buffer(frame,offset+12).value=3
    lines=[]
    for index in range(40):
        pc=c.c_ulonglong.from_buffer(frame,0).value
        if pc:
            name=symbolize(process,pc)
            lines.append(name)
            if 'BuildScenePrimitives' in name and 'operator()+0x' in name:
                scope=c.create_string_buffer(128)
                c.c_ulonglong.from_buffer(scope,0).value=pc
                frame_base=c.c_ulonglong.from_buffer(frame,32).value
                c.c_ulonglong.from_buffer(scope,16).value=frame_base
                c.c_ulonglong.from_buffer(scope,24).value=c.c_ulonglong.from_buffer(frame,48).value
                dbg.SymSetContext(process,scope,None)
                variables=[]
                @enum_callback
                def collect(symbol,size,user):
                    at=int(symbol)
                    variable=c.string_at(at+84).decode('utf8','replace')
                    if variable not in ['renderable','mesh','entity','entity_index','submesh_index','this','_Pos']: return True
                    flags=c.c_uint32.from_address(at+40).value
                    offset=c.c_longlong.from_address(at+56).value
                    register=c.c_uint32.from_address(at+64).value
                    registers={328:120,329:144,330:128,331:136,332:168,333:176,334:160,335:152,336:184,337:192,338:200,339:208,
                        340:216,341:224,342:232,343:240}
                    location=frame_base+offset if flags&32 else offset
                    if flags&16 and register in registers: location=c.c_ulonglong.from_address(address+registers[register]).value+offset
                    memory=c.create_string_buffer(128);read=c.c_size_t()
                    kernel.ReadProcessMemory(process,location,memory,128,c.byref(read))
                    row=dict(name=variable,flags=hex(flags),offset=offset,register=register,location=hex(location),bytes=memory.raw[:read.value].hex())
                    if variable in ['renderable','mesh'] and read.value>=8:
                        pointer=c.c_ulonglong.from_buffer(memory,0).value
                        target=c.create_string_buffer(1024);target_read=c.c_size_t()
                        kernel.ReadProcessMemory(process,pointer,target,1024,c.byref(target_read))
                        row['pointee_address']=hex(pointer);row['pointee_bytes']=target.raw[:target_read.value].hex()
                    variables.append(row)
                    return True
                dbg.SymEnumSymbols(process,0,None,collect,None)
                emit('frame_locals',frame=name,frame_base=hex(frame_base),variables=variables)
        if not dbg.StackWalk64(0x8664,process,thread,frame,address,None,dbg.SymFunctionTableAccess64,dbg.SymGetModuleBase64,None): break
    kernel.CloseHandle(thread)
    return lines

process = subprocess.Popen([str(exe),'F:/AiluEngine/AiluTestProj/empty.ailuproject','--automation-grant=all',
    '--editor-user-dir',str(root/'editor_profile')],cwd=str(exe.parent),creationflags=2)
handle=c.c_void_p(int(process._handle))
emit('launched',pid=process.pid)
initialized=False
initial_break=True
deadline=time.monotonic()+900
while time.monotonic()<deadline:
    event=Event()
    if not kernel.WaitForDebugEvent(c.byref(event),1000): continue
    status=0x10002
    if event.code==3:
        if event.data.create.file: kernel.CloseHandle(event.data.create.file)
    elif event.code==8:
        info=event.data.string
        data=c.create_string_buffer(info.length*(2 if info.unicode else 1)+2)
        read=c.c_size_t()
        if kernel.ReadProcessMemory(handle,info.address,data,len(data)-2,c.byref(read)):
            text=data.raw[:read.value].decode('utf-16-le' if info.unicode else 'mbcs','replace').rstrip('\0')
            emit('output',text=text)
            if 'Assert Failure' in text or 'ASSERT FAILED' in text or 'Debug Assertion Failed' in text:
                if not initialized: initialized=bool(dbg.SymInitializeW(handle,str(exe.parent),True))
                emit('assert_stack',stack=stack(handle,event.tid))
    elif event.code==1:
        info=event.data.exception
        if info.record.code==0x80000003 and initial_break:
            initial_break=False
            initialized=bool(dbg.SymInitializeW(handle,str(exe.parent),True))
            emit('ready',symbols=initialized)
        else:
            emit('exception',code=hex(info.record.code),address=hex(info.record.address or 0),first_chance=info.first_chance,
                 stack=stack(handle,event.tid) if info.record.code not in [0xe06d7363,0x406d1388] else [])
            status=0x80010001
    elif event.code==5:
        emit('exited',exit_code=event.data.exit_code)
        kernel.ContinueDebugEvent(event.pid,event.tid,status)
        break
    kernel.ContinueDebugEvent(event.pid,event.tid,status)
else:
    kernel.DebugActiveProcessStop(process.pid)
    emit('detached_after_timeout',pid=process.pid)
