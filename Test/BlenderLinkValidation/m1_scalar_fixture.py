"""Focused scalar-cache contract and native PNG oracle; never starts Blender/Editor itself."""
import argparse
import ast
import hashlib
import importlib.util
import json
import os
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

import numpy as np

ROOT=Path(__file__).resolve().parents[2]


def LoadFunctions(names,namespace):
    tree=ast.parse((ROOT/'Tools/Blender/ailu_live_link/material_sync.py').read_text(encoding='utf-8-sig'))
    functions=[node for node in tree.body if isinstance(node,ast.FunctionDef) and node.name in names]
    for node in functions:
        node.decorator_list=[]
    exec(compile(ast.fix_missing_locations(ast.Module(body=functions,type_ignores=[])),'material_sync.py','exec'),namespace)


def Pure(output):
    """Execute production cache boundaries/conversion against bounded fake RNA and a deterministic byte sink."""
    counters={}
    pixel_outputs={}
    material=SimpleNamespace(as_pointer=lambda:11,node_tree=SimpleNamespace(as_pointer=lambda:21))
    other=SimpleNamespace(as_pointer=lambda:12,node_tree=SimpleNamespace(as_pointer=lambda:22))
    source_pixels=np.array([.125,.25,.5,.875],dtype=np.float32)
    image=SimpleNamespace(as_pointer=lambda:31,size=(1,1),name_full='source',is_float=True,
        colorspace_settings=SimpleNamespace(name='Non-Color'),pixels=SimpleNamespace(foreach_get=lambda target:np.copyto(target,source_pixels)))
    state={'channel':None,'fail_save':False,'direct':True}
    class Measure:
        def __init__(self,*args):
            pass
        def __enter__(self):
            return self
        def __exit__(self,*args):
            return False
    class Packed:
        def __init__(self):
            self.colorspace_settings=SimpleNamespace(name='')
            self.pixels=SimpleNamespace(foreach_set=lambda values:setattr(self,'values',np.array(values)))
        def save(self):
            if state['fail_save']:
                raise RuntimeError('injected save failure')
            Path(self.filepath_raw).write_bytes(self.values.tobytes())
            pixel_outputs[self.filepath_raw]=self.values.copy()
    namespace={'_export_analysis_active':False,'_export_direct_cache':{},'_export_source_materials':set(),
        '_scalar_image_cache':{},'_scalar_cache_revision':0,'kScalarEncodingVersion':'scalar_noncolor_rgba_float_png_v1',
        '_packed_image_cache':{},'_packed_image_proofs':{},'_export_image_proofs':{},'os':os,'np':np,'hashlib':hashlib,'json':json,
        '_temp_dir':lambda:str(output),
        'diagnostics':SimpleNamespace(Count=lambda name,value=1:counters.__setitem__(name,counters.get(name,0)+value),Measure=Measure),
        'bpy':SimpleNamespace(data=SimpleNamespace(materials=[material,other],
            images=SimpleNamespace(new=lambda *args,**kwargs:Packed(),remove=lambda value:None))),
        '_scalar_source':lambda *args:(image,state['channel']), '_can_export_direct_uncached':lambda value,**unused:state['direct']}
    LoadFunctions({'BeginExportAnalysis','EndExportAnalysis','ClearExportAnalysis','invalidate_image_cache',
                   'ExportUvKey','_can_export_direct','_export_scalar_texture'},namespace)
    emit=lambda owner,name:namespace['_export_scalar_texture'](SimpleNamespace(inputs={}),owner,name)
    namespace['BeginExportAnalysis']()
    first=emit(material,'Roughness')
    shared=emit(other,'Metallic')
    assert first==shared and counters['scalar_conversion_count']==1 and counters['scalar_cache_hits']==1
    state['channel']=0
    red=emit(material,'Roughness')
    state['channel']=3
    alpha=emit(material,'Roughness')
    assert len({first,red,alpha})==3
    assert np.allclose(pixel_outputs[first],[.241475,.241475,.241475,1])
    assert np.allclose(pixel_outputs[red],[.125,.125,.125,1]) and np.allclose(pixel_outputs[alpha],[.875,.875,.875,1])
    image.colorspace_settings.name='Linear Rec.709'
    linear=emit(other,'Metallic')
    assert linear!=alpha
    namespace['invalidate_image_cache']()
    source_pixels[:]=[.5,.25,.125,.75]
    edited=emit(other,'Metallic')
    assert edited!=linear and np.allclose(pixel_outputs[edited],[.75,.75,.75,1])
    assert namespace['_can_export_direct'](material) is True
    state['direct']=False
    assert namespace['_can_export_direct'](material) is True
    namespace['ClearExportAnalysis']()
    assert namespace['_can_export_direct'](material) is False
    temporary=SimpleNamespace(as_pointer=lambda:99,node_tree=material.node_tree)
    assert namespace['_can_export_direct'](temporary) is False
    state['direct']=True
    assert namespace['_can_export_direct'](temporary) is True
    namespace['EndExportAnalysis']()
    assert not namespace['_export_direct_cache'] and not namespace['_scalar_image_cache'] and not namespace['_export_source_materials']
    uncached_a,uncached_b=emit(material,'Roughness'),emit(material,'Roughness')
    assert uncached_a!=uncached_b
    namespace['BeginExportAnalysis']()
    state['fail_save']=True
    try:
        emit(material,'Roughness')
        raise AssertionError('Save failure was swallowed')
    except RuntimeError as error:
        assert str(error)=='injected save failure'
    assert not namespace['_scalar_image_cache']
    namespace['EndExportAnalysis']()
    return {'status':'PASS','evidence_level':'pure production-function cache/byte-sink contract; no native PNG or shader evaluation',
        'checks':['consumer-independent sharing','channel separation','colorspace separation','edit invalidation','bool-only direct analysis',
                  'temporary material bypass','scope cleanup','outside-scope no reuse','failed save never cached'],'counters':counters}


def Native(output,reference):
    import bpy
    sys.path.insert(0,str(ROOT/'Tools/Blender'))
    from ailu_live_link import diagnostics,material_bake,material_sync
    previous_temp=bpy.context.preferences.filepaths.temporary_directory
    previous_python_temp=tempfile.tempdir
    previous_png=os.environ.get('AILU_BLENDER_BAKE_PNG_PROCESS')
    previous_diagnostics=os.environ.get('AILU_BLENDER_DIAGNOSTICS_DIR')
    os.environ['AILU_BLENDER_BAKE_PNG_PROCESS']='0'
    os.environ['AILU_BLENDER_DIAGNOSTICS_DIR']=str(output/'diagnostics')
    temporary=output/'temp'
    temporary.mkdir()
    tempfile.tempdir=str(temporary)
    bpy.context.preferences.filepaths.temporary_directory=str(temporary)
    before=(len(bpy.data.images),len(bpy.data.materials))
    created=[]
    image=None
    checks=[]
    old=None
    if reference:
        spec=importlib.util.spec_from_file_location('ailu_live_link.m1_scalar_reference',reference)
        old=importlib.util.module_from_spec(spec)
        spec.loader.exec_module(old)

    def Check(name,condition,details=None):
        checks.append({'name':name,'pass':bool(condition),'details':details})
        if not condition:
            raise AssertionError(name)

    def Pixels(path):
        loaded=bpy.data.images.load(path,check_existing=False)
        try:
            loaded.colorspace_settings.name='Non-Color'
            values=np.empty(len(loaded.pixels),dtype=np.float32)
            loaded.pixels.foreach_get(values)
            return values.reshape(-1,4)
        finally:
            bpy.data.images.remove(loaded)

    def SourcePixels():
        values=np.empty(len(image.pixels),dtype=np.float32)
        image.pixels.foreach_get(values)
        return values.reshape(-1,4)

    def MakeMaterial(name,input_name):
        material=bpy.data.materials.new(name)
        created.append(material)
        material.use_nodes=True
        nodes=material.node_tree.nodes
        principled=next(node for node in nodes if node.type=='BSDF_PRINCIPLED')
        texture=nodes.new('ShaderNodeTexImage')
        texture.image=image
        separate=nodes.new('ShaderNodeSeparateColor')
        separate.mode='RGB'
        material.node_tree.links.new(texture.outputs['Color'],separate.inputs['Color'])
        return material,principled,texture,separate,input_name

    def Connect(entry,channel):
        material,principled,texture,separate,input_name=entry
        target=principled.inputs[input_name]
        for link in list(target.links):
            material.node_tree.links.remove(link)
        source=(texture.outputs['Color'] if channel is None else texture.outputs['Alpha'] if channel==3 else separate.outputs[channel])
        material.node_tree.links.new(source,target)

    def Emit(entry,channel,expected,name):
        Connect(entry,channel)
        material,principled,_,_,input_name=entry
        path=material_sync._export_scalar_texture(principled,material,input_name)
        actual=Pixels(path)
        expected_rgba=np.ones((4,4),dtype=np.float32)
        expected_rgba[:,:3]=np.asarray(expected)[:,None]
        Check(name+'_independent_values',np.allclose(actual,expected_rgba,atol=2/255,rtol=0),{'path':path,'actual':actual.tolist()})
        if old:
            old.invalidate_image_cache()
            prior=Pixels(old._export_scalar_texture(principled,material,input_name))
            Check(name+'_reference_pixels',np.array_equal(actual,prior))
        return path

    report={'schema_version':1,'status':'FAIL','evidence_level':'native Blender scalar PNG conversion and source lifecycle only',
            'blender_version':bpy.app.version_string,'reference':str(reference) if reference else None,'checks':checks}
    try:
        image=bpy.data.images.new('M1ScalarSource',width=2,height=2,alpha=True,float_buffer=True)
        image.colorspace_settings.name='Non-Color'
        values=np.array([[.125,.25,.5,.875],[.75,.5,.25,.625],[.1,.2,.3,.4],[.9,.8,.7,.6]],dtype=np.float32)
        image.pixels.foreach_set(values.ravel())
        first=MakeMaterial('M1ScalarFirst','Roughness')
        second=MakeMaterial('M1ScalarSecond','Metallic')
        with diagnostics.Export('m1-scalar-fixture','generated://m1-scalar-fixture') as run:
            with material_bake.ExportSession():
                Check('real_export_session_active',material_sync._export_analysis_active)
                luminance=[.241475,.5351,.18596,.81404]
                shared_a=Emit(first,None,luminance,'luminance_first')
                shared_b=Emit(second,None,luminance,'luminance_second')
                Check('same_channel_two_consumers_one_conversion',shared_a==shared_b and run.counters.get('scalar_conversion_count')==1)
                red=Emit(first,0,values[:,0],'red')
                alpha=Emit(second,3,values[:,3],'alpha')
                Check('different_channels_distinct_paths',len({shared_a,red,alpha})==3)
                image.colorspace_settings.name='Linear Rec.709'
                # Blender may invalidate/regenerate a generated buffer when its colorspace changes.
                # The conversion contract consumes the current RNA pixels, rather than the array written before that change.
                linear_source=SourcePixels()
                report['linear_source_snapshot']=linear_source.tolist()
                report['generated_buffer_changed_on_colorspace']=not np.array_equal(linear_source,values)
                linear=Emit(second,3,linear_source[:,3],'linear_alpha')
                Check('different_linear_setting_distinct_path',linear!=alpha)
                direct_before=run.counters.get('direct_analysis_evaluations',0)
                material_sync._can_export_direct(first[0])
                material_sync._can_export_direct(first[0])
                Check('direct_graph_analyzed_once',run.counters.get('direct_analysis_evaluations',0)==direct_before+1)
            Check('source_scope_caches_cleared',not material_sync._export_direct_cache and not material_sync._scalar_image_cache
                  and not material_sync._export_source_materials and not material_sync._export_analysis_active)
            values[:]=[[.5,.25,.125,.75]]*4
            image.colorspace_settings.name='Non-Color'
            image.pixels.foreach_set(values.ravel())
            image.update()
            image.pack()
            material_sync.invalidate_image_cache()
            Check('packed_generated_source_edit_retained',np.allclose(SourcePixels(),values,atol=1e-6,rtol=0))
            with material_bake.ExportSession():
                edited=Emit(second,3,values[:,3],'packed_generated_edit')
                Check('new_snapshot_reencoded_after_edit',edited!=alpha)
            report['counters']=dict(run.counters)
        report['status']='PASS'
    except Exception as error:
        report['error']=f'{type(error).__name__}: {error}'
        raise
    finally:
        material_sync.EndExportAnalysis()
        for material in created:
            bpy.data.materials.remove(material)
        if image is not None:
            bpy.data.images.remove(image)
        report['source_datablocks_restored']=before==(len(bpy.data.images),len(bpy.data.materials))
        if not report['source_datablocks_restored']:
            report['status']='FAIL'
        bpy.context.preferences.filepaths.temporary_directory=previous_temp
        tempfile.tempdir=previous_python_temp
        if previous_png is None:
            os.environ.pop('AILU_BLENDER_BAKE_PNG_PROCESS',None)
        else:
            os.environ['AILU_BLENDER_BAKE_PNG_PROCESS']=previous_png
        if previous_diagnostics is None:
            os.environ.pop('AILU_BLENDER_DIAGNOSTICS_DIR',None)
        else:
            os.environ['AILU_BLENDER_DIAGNOSTICS_DIR']=previous_diagnostics
        (output/'native_summary.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    return report


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--reference',type=Path)
    parser.add_argument('--pure',action='store_true')
    arguments=sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else sys.argv[1:]
    args=parser.parse_args(arguments)
    args.output.mkdir(parents=True,exist_ok=False)
    report=Pure(args.output) if args.pure else Native(args.output,args.reference)
    (args.output/'summary.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    print(json.dumps({'status':report['status'],'output':str(args.output),'evidence_level':report['evidence_level']}))
    return 0 if report['status']=='PASS' else 1


if __name__=='__main__':
    sys.exit(main())
