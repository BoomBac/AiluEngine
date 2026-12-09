"""Terrain M3 native-input acceptance driver. Uses an owned F-drive clone, existing IPC and real Win32 input only.

Launch writes identity/config/PID records. Subsequent actions read arranged native geometry and never invoke a new Terrain write RPC.
Capture transport and observed pixels are recorded separately from business assertions and visual sign-off.
"""
import argparse
import ctypes
from ctypes import wintypes
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import time
sys.dont_write_bytecode = True

def Write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding='utf-8')

def Require(value, message):
    if not value:
        raise RuntimeError(message)

def Main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--repo', type=Path, required=True)
    parser.add_argument('--run', type=Path, required=True)
    parser.add_argument('--editor', type=Path)
    parser.add_argument('--fixture', type=Path)
    parser.add_argument('--launch', action='store_true')
    parser.add_argument('--actions', default='[]')
    parser.add_argument('--actions-file',type=Path)
    args=parser.parse_args()
    Require(str(args.run.resolve()).replace('\\','/').startswith('F:/AiluEngine/TestArtifacts/Terrain/M3/'), 'Output must be a fresh M3 F-drive path')
    spec=importlib.util.spec_from_file_location('m2', args.repo/'Test/RunTerrainM2EditorValidation.py')
    m2=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m2)
    if args.launch:
        setup=argparse.Namespace(repo=args.repo, fixture=args.fixture, editor=args.editor, engine_res=args.repo/'Engine/Res',
              camera_position=[64,85,-95], pitch=25, yaw=0, scene='project://Scenes/Main.almap')
        run, project, user, env, command, record=m2.SetupRun(setup,args.run.parent,args.run.name,m2.Inputs(args.fixture))
        editor_config=json.loads((user/'EditorConfig.json').read_text())
        editor_config['_window_size']=[1600,1000]
        Write(user/'EditorConfig.json',editor_config)
        command+=['--graphics','hidden-compat']
        with (run/'stdout.log').open('wb') as stdout, (run/'stderr.log').open('wb') as stderr:
            process=subprocess.Popen(command,cwd=run,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
        record['pid']=process.pid
        watcher=subprocess.Popen([sys.executable,str(Path(__file__).resolve()),'--watch-exit',str(process.pid),str(run/'process-exit.json')],
                                 cwd=run,env=env,creationflags=subprocess.CREATE_NO_WINDOW)
        record['exit_watcher_pid']=watcher.pid
        record['scope']='M3 owned Editor native controls, real Win32 input; no Terrain write RPC'
        Write(run/'launch.json',record)
        print(json.dumps({'pid':process.pid,'project':str(project),'run':str(run)}))
        return
    record=json.loads((args.run/'launch.json').read_text())
    project=args.run/'project'
    session_path=project/'.ailu/editor_session.json'
    deadline=time.monotonic()+30
    while not session_path.exists() and time.monotonic()<deadline:time.sleep(.2)
    session=json.loads(session_path.read_text(encoding='utf-8-sig'))
    Require(session['pid']==record['pid'],'Owned session PID changed')
    rpc=m2.Rpc(args.repo,session['pipe_name'],args.run,20)
    # Retain chronological request logs across separate driver invocations.
    rpc._sequence=max([int(p.name.split('-')[0]) for p in (args.run/'rpc').glob('*.json')]+[0]) if (args.run/'rpc').exists() else 0
    user=ctypes.WinDLL('user32',use_last_error=True)
    user.GetWindowThreadProcessId.argtypes=[wintypes.HWND,ctypes.POINTER(wintypes.DWORD)]
    user.GetClientRect.argtypes=[wintypes.HWND,ctypes.POINTER(wintypes.RECT)]
    user.GetWindowRect.argtypes=[wintypes.HWND,ctypes.POINTER(wintypes.RECT)]
    user.ClientToScreen.argtypes=[wintypes.HWND,ctypes.POINTER(wintypes.POINT)]
    user.SetWindowPos.argtypes=[wintypes.HWND,wintypes.HWND,ctypes.c_int,ctypes.c_int,ctypes.c_int,ctypes.c_int,wintypes.UINT]
    user.SendMessageW.argtypes=[wintypes.HWND,wintypes.UINT,wintypes.WPARAM,wintypes.LPARAM]
    user.SendMessageW.restype=ctypes.c_ssize_t
    user.GetForegroundWindow.restype=wintypes.HWND
    user.SetForegroundWindow.argtypes=[wintypes.HWND]
    user.WindowFromPoint.argtypes=[wintypes.POINT];user.WindowFromPoint.restype=wintypes.HWND
    user.BringWindowToTop.argtypes=[wintypes.HWND]
    user.AttachThreadInput.argtypes=[wintypes.DWORD,wintypes.DWORD,wintypes.BOOL]
    callback_type=ctypes.WINFUNCTYPE(wintypes.BOOL,wintypes.HWND,wintypes.LPARAM)
    windows=[]
    def Collect(hwnd,_):
        pid=wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd,ctypes.byref(pid))
        rect=wintypes.RECT()
        if pid.value==record['pid'] and user.GetClientRect(hwnd,ctypes.byref(rect)) and rect.right*rect.bottom>10000:
            windows.append((rect.right*rect.bottom,hwnd))
        return True
    user.EnumWindows(callback_type(Collect),0)
    Require(windows,'No owned native window')
    _, hwnd=max(windows)
    original_cursor=wintypes.POINT()
    user.GetCursorPos(ctypes.byref(original_cursor))
    original_foreground=user.GetForegroundWindow()
    user.SetWindowPos(hwnd,0,0,0,1600,1000,0x0050)
    user.ShowWindow(hwnd,4)
    time.sleep(.3)
    os_input_used=False
    os_left_down=False
    os_pressed_keys=set()
    Write(args.run/'last-native-window.json',{'target':int(hwnd),'foreground':int(user.GetForegroundWindow() or 0),'pid':record['pid']})
    def Geometry(): return rpc.Call('editor.chrome')
    def Find(name=None,text=None,widget=None):
        geometry=Geometry()
        items=[(w,e) for w in geometry['widgets'] for e in w.get('elements',[]) if (widget is None or widget in w['name'])
               and (name is None or e['name']==name) and (text is None or e.get('text')==text)]
        visible=[(w,e) for w,e in items if e['rect'][2]>0 and e['rect'][3]>0 and
                 w['rect'][0]<=e['rect'][0]+e['rect'][2]/2<w['rect'][0]+w['rect'][2] and
                 w['rect'][1]<=e['rect'][1]+e['rect'][3]/2<w['rect'][1]+w['rect'][3]]
        Require(visible,f'No arranged control {name or text}; matches={len(items)}')
        return visible[-1][1]
    class KeyInput(ctypes.Structure):
        _fields_=[('wVk',wintypes.WORD),('wScan',wintypes.WORD),('dwFlags',wintypes.DWORD),('time',wintypes.DWORD),('dwExtraInfo',ctypes.c_size_t)]
    class MouseInput(ctypes.Structure):
        _fields_=[('dx',wintypes.LONG),('dy',wintypes.LONG),('mouseData',wintypes.DWORD),('dwFlags',wintypes.DWORD),('time',wintypes.DWORD),('dwExtraInfo',ctypes.c_size_t)]
    class InputUnion(ctypes.Union):
        _fields_=[('ki',KeyInput),('mi',MouseInput)]
    class NativeInput(ctypes.Structure):
        _fields_=[('type',wintypes.DWORD),('data',InputUnion)]
    def Key(message,key):
        user.SendMessageW(hwnd,message,key,0)
        time.sleep(.015)
    def EnsureOsTarget():
        Require(user.GetForegroundWindow()==hwnd,'Owned Editor lost foreground; abort global input')
    def OsKey(message,key):
        EnsureOsTarget()
        user.keybd_event(key,0,2 if message==0x0101 else 0,0)
        if message==0x0101:os_pressed_keys.discard(key)
        else:os_pressed_keys.add(key)
        time.sleep(.05)
    def OsMove(x,y):
        EnsureOsTarget()
        origin=wintypes.POINT();user.ClientToScreen(hwnd,ctypes.byref(origin))
        screen_width=user.GetSystemMetrics(0);screen_height=user.GetSystemMetrics(1)
        user.mouse_event(0x8001,int((origin.x+x)*65535/(screen_width-1)),int((origin.y+y)*65535/(screen_height-1)),0,0)
        time.sleep(.2)
        EnsureOsTarget()
        point=wintypes.POINT();user.GetCursorPos(ctypes.byref(point));owner=wintypes.DWORD()
        user.GetWindowThreadProcessId(user.WindowFromPoint(point),ctypes.byref(owner))
        Require(owner.value==record['pid'],'OS pointer is occluded by another process; abort')
    def Point(rect): return int(rect[0]+rect[2]/2),int(rect[1]+rect[3]/2)
    def Move(rect):
        x,y=Point(rect)
        origin=wintypes.POINT();user.ClientToScreen(hwnd,ctypes.byref(origin))
        user.SetCursorPos(origin.x+x,origin.y+y)
        user.SendMessageW(hwnd,0x0200,0,(y<<16)|(x&65535))
        time.sleep(.18)
        return x,y
    def Click(rect, right=False, double=False, hold=False):
        x,y=Move(rect);packed=(y<<16)|(x&65535)
        user.SendMessageW(hwnd,0x0204 if right else 0x0201,2 if right else 1,packed)
        time.sleep(.18)
        if hold:return
        user.SendMessageW(hwnd,0x0205 if right else 0x0202,0,packed)
        if double:
            user.SendMessageW(hwnd,0x0203,1,packed);user.SendMessageW(hwnd,0x0202,0,packed)
        time.sleep(.35)
    results=[]
    try:
        actions=json.loads(args.actions_file.read_text(encoding='utf-8')) if args.actions_file else json.loads(args.actions)
        for action in actions:
            kind=action['kind']
            output={'action':action,'input_layer':'directed native Win32 window messages; real widget hit routing'}
            if kind=='rpc': output['result']=rpc.Call(action['method'],action.get('arguments',{}))
            elif kind=='require_selection':
                state=rpc.Call('editor.get_state');output['state']=state
                Require(action['entity_guid'] in state.get('selection',[]),'Required native Terrain entity selection is absent')
            elif kind=='terrain_ready':
                deadline=time.monotonic()+25;polls=0
                while time.monotonic()<deadline:
                    status=rpc.Call('render.terrain_status');polls+=1
                    render=next((x for x in status['render_instances'] if x['asset_guid']==action['asset_guid']),None)
                    collision=next((x for x in status['collision_instances'] if x['asset_guid']==action['asset_guid']),None)
                    if render and collision:
                        revision=render['asset_revision']
                        ready=render['state']=='ready' and render['cpu_hash']==action['cpu_hash'] and revision>action['minimum_revision']
                        ready=ready and all(render.get(k)==revision for k in ['ready_revision','uploaded_revision','recorded_revision'])
                        ready=ready and collision['state']=='ready' and collision['cpu_hash']==action['cpu_hash']
                        ready=ready and collision['asset_revision']==revision and collision['applied_revision']==revision
                        if ready:
                            output.update(status=status,polls=polls,cpu_snapshot_revision=revision,
                                          render_recorded_ready=True,collision_applied_ready=True)
                            break
                    time.sleep(.1)
                Require('status' in output,'Newest discarded CPU publication did not converge in render/collision')
            elif kind=='require_no_popup':
                geometry=Geometry()
                Require(not any('PopupWidget' in w['name'] for w in geometry['widgets']),'Unexpected native popup remains')
                output['popup_absent']=True
            elif kind=='require_popup_text':
                geometry=Geometry()
                matches=[e for w in geometry['widgets'] if 'PopupWidget' in w['name'] for e in w['elements'] if e.get('text')==action['text']]
                Require(matches,'Required native modal text is absent; refusing dependent input')
                output['modal_text_observed']=action['text']
            elif kind=='dump':
                geometry=Geometry()
                Write(args.run/(action.get('label','geometry')+'.json'),geometry)
                output['geometry_file']=str(args.run/(action.get('label','geometry')+'.json'))
                output['widgets']=[{'name':w['name'],'rect':w['rect'],'element_count':len(w.get('elements',[]))}
                    for w in geometry['widgets'] if not action.get('widget') or action['widget'] in w['name']]
            elif kind in ('click','hover','type','press'):
                item=Find(action.get('name'),action.get('text'),action.get('widget')) if 'rect' not in action else {'rect':action['rect']}
                output['control']=item
                if kind=='hover': Move(item['rect'])
                else: Click(item['rect'],action.get('right',False),action.get('double',False),kind=='press')
                if kind=='type':
                    focused=[e for w in Geometry()['widgets'] for e in w['elements']
                             if e['name']==item.get('name') and e.get('focused') and 'input_text' in e]
                    Require(focused,'Native text field did not acquire focus; refusing navigation/delete keys')
                    item=focused[-1]
                    Key(0x0100,0x24);Key(0x0101,0x24)
                    for _ in range(min(4096,len(item.get('input_text','')))):
                        Key(0x0100,0x2e);Key(0x0101,0x2e)
                    for char in action['value']: Key(0x0102,ord(char))
                    Key(0x0100,13);Key(0x0101,13)
                    time.sleep(.3)
            elif kind=='release':
                x,y=Move(action['rect']);user.SendMessageW(hwnd,0x0202,0,(y<<16)|(x&65535));time.sleep(.25)
            elif kind=='key':
                Key(0x0100,action['key']);time.sleep(.12);Key(0x0101,action['key']);time.sleep(.2)
            elif kind=='scroll':
                x,y=Move(action['rect'])
                origin=wintypes.POINT(x,y);user.ClientToScreen(hwnd,ctypes.byref(origin))
                user.SendMessageW(hwnd,0x020A,(action['delta']&65535)<<16,(origin.y<<16)|(origin.x&65535));time.sleep(.3)
            elif kind=='input_state':
                point=wintypes.POINT();user.GetCursorPos(ctypes.byref(point))
                output.update(foreground=int(user.GetForegroundWindow() or 0),target=int(hwnd),cursor=[point.x,point.y])
            elif kind=='wait': time.sleep(min(30,float(action.get('seconds',1))))
            elif kind=='resize':
                Require(user.SetWindowPos(hwnd,0,0,0,action['width'],action['height'],0x0040),'Native resize failed')
                time.sleep(.7)
            elif kind=='stroke':
                output['input_layer']='OS absolute mouse + actual asynchronous button/key state; strict owned foreground guard'
                os_input_used=True
                current_thread=ctypes.windll.kernel32.GetCurrentThreadId()
                foreground_thread=user.GetWindowThreadProcessId(user.GetForegroundWindow(),None)
                target_thread=user.GetWindowThreadProcessId(hwnd,None)
                attached=[]
                try:
                    for thread in {foreground_thread,target_thread}:
                        if thread and thread!=current_thread and user.AttachThreadInput(current_thread,thread,True):attached.append(thread)
                    user.ShowWindow(hwnd,9);user.BringWindowToTop(hwnd);user.SetForegroundWindow(hwnd)
                finally:
                    for thread in attached:user.AttachThreadInput(current_thread,thread,False)
                time.sleep(.3);EnsureOsTarget()
                points=action['points'];Require(points,'Stroke needs native client points')
                OsMove(*points[0]);user.mouse_event(0x0002,0,0,0,0);os_left_down=True
                if action.get('quick_release'):
                    time.sleep(.002);user.mouse_event(0x0004,0,0,0,0);os_left_down=False
                    output['quick_release_before_any_rpc']=True
                time.sleep(action.get('hold',.8));EnsureOsTarget()
                output['preview_status']=rpc.Call('render.terrain_status')
                preview_geometry=Geometry();Write(args.run/(action.get('label','stroke')+'-preview-geometry.json'),preview_geometry)
                private=any('Private stroke' in e.get('text','') for w in preview_geometry['widgets'] for e in w['elements'] if e['name']=='Terrain.Status')
                output['private_session_observed']=private
                Require(private or action.get('allow_miss',False),'OS stroke did not establish a private Terrain session')
                for x,y in points[1:]:
                    OsMove(x,y);time.sleep(action.get('step',.2))
                if action.get('during_rpc'):
                    call=action['during_rpc'];arguments=dict(call.get('arguments',{}))
                    if call.get('inspect_revision'):
                        inspection=rpc.Call('asset.inspect',{'asset_guid':arguments['asset_guid']})
                        output['external_asset_inspection']=inspection
                        arguments['expected_revision']=inspection['revision']
                    output['during_rpc_result']=rpc.Call(call['method'],arguments)
                    time.sleep(.4)
                    output['after_interrupt_status']=rpc.Call('render.terrain_status')
                    Write(args.run/(action.get('label','stroke')+'-interrupted-geometry.json'),Geometry())
                    for x,y in action.get('after_rpc_points',[]):OsMove(x,y);time.sleep(action.get('step',.2))
                    if action.get('after_rpc_points'):
                        Write(args.run/(action.get('label','stroke')+'-after-interrupt-move-geometry.json'),Geometry())
                if action.get('cancel'):
                    OsKey(0x0100,27);time.sleep(.15);OsKey(0x0101,27)
                EnsureOsTarget()
                if os_left_down:user.mouse_event(0x0004,0,0,0,0);os_left_down=False
                time.sleep(.4)
                output['after_status']=rpc.Call('render.terrain_status')
            elif kind=='capture_engine':
                directory=args.run/'captures'/action['label']
                rpc.Call('render.capture_window',{'output_directory':str(directory)})
                deadline=time.monotonic()+30
                while time.monotonic()<deadline:
                    status=rpc.Call('render.capture_status')
                    if status.get('state') in ('completed','failed','cancelled'):
                        Require(status.get('state')=='completed','Window capture failed: '+str(status))
                        output['capture']=m2.CaptureEvidence(directory,1);break
                    time.sleep(.1)
                Require('capture' in output,'Window capture timeout')
                output['visual_acceptance']='requires independent image review'
            elif kind=='capture':
                EnsureOsTarget()
                from PIL import ImageGrab
                rect=wintypes.RECT();user.GetWindowRect(hwnd,ctypes.byref(rect));ctypes.windll.dwmapi.DwmFlush()
                path=args.run/'captures'/(action['label']+'.png');path.parent.mkdir(parents=True,exist_ok=True)
                ImageGrab.grab(bbox=(rect.left,rect.top,rect.right,rect.bottom),include_layered_windows=True).save(path)
                output['presented_image']=m2.ImageMetadata(path)
                output['visual_acceptance']='requires_independent_image_review'
                Write(path.with_suffix('.json'),{'window':[rect.left,rect.top,rect.right,rect.bottom],'dpi':user.GetDpiForWindow(hwnd),'pid':record['pid']})
            elif kind=='close': output['close']=m2.OwnedWindowClose(record['pid'])
            else: raise RuntimeError('Unknown native action '+kind)
            results.append(output)
            label=args.run/f'actions-{time.time_ns()}.json'
            Write(label,results)
        print(json.dumps(results,ensure_ascii=False))
    finally:
        if os_left_down:user.mouse_event(0x0004,0,0,0,0)
        for key in os_pressed_keys:user.keybd_event(key,0,2,0)
        user.SetCursorPos(original_cursor.x,original_cursor.y)
        if original_foreground and original_foreground!=hwnd: user.SetForegroundWindow(original_foreground)

def WatchExit():
    pid=int(sys.argv[2]);output=Path(sys.argv[3])
    kernel=ctypes.WinDLL('kernel32',use_last_error=True)
    kernel.OpenProcess.argtypes=[wintypes.DWORD,wintypes.BOOL,wintypes.DWORD];kernel.OpenProcess.restype=wintypes.HANDLE
    kernel.WaitForSingleObject.argtypes=[wintypes.HANDLE,wintypes.DWORD]
    kernel.GetExitCodeProcess.argtypes=[wintypes.HANDLE,ctypes.POINTER(wintypes.DWORD)]
    kernel.CloseHandle.argtypes=[wintypes.HANDLE]
    handle=kernel.OpenProcess(0x00100000|0x1000,False,pid)
    Require(handle,'Could not retain owned process exit handle')
    try:
        wait=kernel.WaitForSingleObject(handle,0xffffffff)
        code=wintypes.DWORD();Require(wait==0 and kernel.GetExitCodeProcess(handle,ctypes.byref(code)),'Owned exit wait failed')
        Write(output,{'pid':pid,'exit_code':code.value,'wait_completed':True})
    finally:kernel.CloseHandle(handle)

if __name__=='__main__':
    if len(sys.argv)>1 and sys.argv[1]=='--watch-exit':WatchExit()
    else:Main()
