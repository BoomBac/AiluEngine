"""Read PDB field offsets and already captured memory; no target execution or modification."""
from pathlib import Path
source=Path(__file__).with_name('debug_editor.py').read_text(encoding='utf8')
exec(source.split('process = subprocess.Popen')[0])
kernel.GetCurrentProcess.restype=c.c_void_p
handle=kernel.GetCurrentProcess()
dbg.SymInitializeW(handle,str(exe.parent),False)
dbg.SymLoadModuleExW.argtypes=[c.c_void_p,c.c_void_p,w.LPCWSTR,w.LPCWSTR,c.c_ulonglong,w.DWORD,c.c_void_p,w.DWORD]
dbg.SymLoadModuleExW.restype=c.c_ulonglong
base=dbg.SymLoadModuleExW(handle,None,str(exe.parent/'Engine_d.dll'),None,0,0,None,0)
dbg.SymGetTypeFromName.argtypes=[c.c_void_p,c.c_ulonglong,c.c_char_p,c.c_void_p]
dbg.SymGetTypeInfo.argtypes=[c.c_void_p,c.c_ulonglong,w.ULONG,c.c_int,c.c_void_p]
kernel.LocalFree.argtypes=[c.c_void_p]
def members(name):
    symbol=c.create_string_buffer(1024);c.c_uint32.from_buffer(symbol,0).value=88;c.c_uint32.from_buffer(symbol,80).value=900
    if not dbg.SymGetTypeFromName(handle,base,name.encode(),symbol): raise RuntimeError(name+' type unavailable')
    index=c.c_uint32.from_buffer(symbol,4).value
    count=w.DWORD();dbg.SymGetTypeInfo(handle,base,index,13,c.byref(count))
    children=(w.DWORD*(count.value+2))();children[0]=count.value
    dbg.SymGetTypeInfo(handle,base,index,7,children)
    result={}
    for child in children[2:]:
        ptr=c.c_void_p();offset=w.DWORD()
        if dbg.SymGetTypeInfo(handle,base,child,1,c.byref(ptr)) and ptr.value:
            field=c.wstring_at(ptr);kernel.LocalFree(ptr)
            if dbg.SymGetTypeInfo(handle,base,child,10,c.byref(offset)): result[field]=offset.value
    return result
component=members('Ailu::ECS::StaticMeshComponent');mesh=members('Ailu::Render::Mesh')
rows=[json.loads(line) for line in (root/'debug_events.jsonl').read_text(encoding='utf8').splitlines()]
locals_row=[x for x in rows if x['kind']=='frame_locals'][-1]
variables={x['name']:x for x in locals_row['variables']}
def count_vector(data,offset,item_size):
    begin=int.from_bytes(data[offset+8:offset+16],'little');end=int.from_bytes(data[offset+16:offset+24],'little')
    return dict(begin=hex(begin),end=hex(end),count=(end-begin)//item_size)
component_data=bytes.fromhex(variables['renderable']['pointee_bytes'])
mesh_data=bytes.fromhex(variables['mesh']['pointee_bytes'])
result=dict(component_fields=component,mesh_fields=mesh,submesh_index=int.from_bytes(bytes.fromhex(variables['submesh_index']['bytes'])[:2],'little'),
    entity_index=int.from_bytes(bytes.fromhex(variables['entity_index']['bytes'])[:4],'little'),
    transformed_aabbs=count_vector(component_data,component['_transformed_aabbs'],24),mesh_bounds=count_vector(mesh_data,mesh['_bounds'],24),
    submesh_count=count_vector(mesh_data,mesh['_submeshes'],56))
print(json.dumps(result,indent=2))
(root/'crash_analysis.json').write_text(json.dumps(result,indent=2),encoding='utf8')
