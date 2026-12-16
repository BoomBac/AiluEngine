"""Main-thread mutation phase for the controlled native validation fixture only."""
import copy
import json
import os
import shutil
import time
import bpy
from ailu_live_link import diagnostics,material_bake,object_sync


def WriteAtomic(path,value):
    temporary=path.with_suffix(path.suffix+".writing")
    temporary.write_text(json.dumps(value,indent=2),encoding="utf-8")
    temporary.replace(path)


def RunLatencySteps(link,stage,wire,ordinary):
    """Six observed transitions: mutate and restore each property independently on bpy's owner thread."""
    report={"schema_version":1,"status":"INCOMPLETE","steps":[],"entity_guid":ordinary["ailu_live_link_guid"],
        "clock":"Blender perf_counter for trigger/drain/ack; Node monotonic clock is never subtracted",
        "engine_phase_timings":None,"gpu_completion":None,"observer_poll_period_ms":50,
        "limitations":["Observer ack includes RPC, filesystem, scheduling and polling latency; it is an observed upper bound.",
            "Incremental updates have no FullSync Begin/End. Ack proves inspected CPU state, not GPU completion or persistence.",
            "Sender diagnostics Export scope includes local drain; link batch generation_ms ends before drain.",
            "Independent source expectations and diagnostic recording add collection overhead; this is not steady-state throughput."]}
    original_location=ordinary.location.copy()
    original_material=ordinary.material_slots[0].material
    original_vertex=ordinary.data.vertices[0].co.copy()
    old_mode=os.environ.get("AILU_BLENDER_DIAGNOSTICS_MODE")

    def Expected():
        position=ordinary.matrix_world.translation
        graph=bpy.context.evaluated_depsgraph_get()
        evaluated=ordinary.evaluated_get(graph)
        mesh=evaluated.to_mesh(preserve_all_data_layers=True,depsgraph=graph)
        try:
            mesh.calc_loop_triangles()
            used=sorted({triangle.material_index for triangle in mesh.loop_triangles})
            # Independent fixed fixture basis: Blender (x,y,z) -> Engine (x,z,-y).
            vertices=[]
            for loop in mesh.loops:
                co=mesh.vertices[loop.vertex_index].co
                vertices.append([float(co.x),float(co.z),float(-co.y)])
            return {"entity_guid":ordinary["ailu_live_link_guid"],"position":[float(position.x),float(position.z),float(-position.y)],
                "material_source_guids":[mesh.materials[slot].original["ailu_live_link_guid"] for slot in used],"vertices":vertices,
                "tolerance":0.0001}
        finally:
            evaluated.to_mesh_clear()

    def Publish(kind,phase,mutation,geometry,materials):
        token=f"{kind}_{phase}"
        item={"kind":kind,"phase":phase,"token":token,"status":"INCOMPLETE"}
        report["steps"].append(item)
        started=None
        try:
            os.environ["AILU_BLENDER_DIAGNOSTICS_MODE"]="incremental"
            with diagnostics.Export(bpy.context.scene["ailu_live_link_session_guid"],bpy.data.filepath) as run:
                item["run_id"]=run.run_id
                batch=link.begin_diagnostic_batch("incremental_"+token)
                generation_start=time.perf_counter()
                cpu_start=time.thread_time()
                try:
                    with diagnostics.Measure("incremental_emit",ordinary.name_full):
                        started=time.perf_counter()
                        mutation()
                        bpy.context.view_layer.update()
                        expected=Expected()
                        object_sync.sync_object(bpy.context,ordinary,link,set(),geometry,materials,False)
                finally:
                    generation_ms=(time.perf_counter()-generation_start)*1000
                    item["generation_thread_cpu_us"]=(time.thread_time()-cpu_start)*1e6
                    link.end_diagnostic_batch(batch,generation_ms,{"incremental_emit":generation_ms},{"objects":1})
                deadline=time.monotonic()+30
                while link.queued_bytes or link._wire_packet:
                    if time.monotonic()>deadline:
                        raise TimeoutError("Incremental sender drain timed out: "+token)
                    link.poll()
                    time.sleep(.001)
                if link.last_error or not link.connected:
                    raise ConnectionError("Incremental transport failed: "+link.last_error)
                item["trigger_to_drain_us"]=(time.perf_counter()-started)*1e6
            wire.flush()
            command={"schema_version":1,"token":token,"run_id":item["run_id"],"kind":kind,"phase":phase,"expected":expected}
            WriteAtomic(stage/"incremental_step_command.json",command)
            deadline=time.monotonic()+60
            ack_path=stage/("incremental_step_ack_"+token+".json")
            while True:
                if time.monotonic()>deadline:
                    raise TimeoutError("Engine observer ack timed out: "+token)
                try:
                    ack=json.loads(ack_path.read_text(encoding="utf-8"))
                    break
                except (FileNotFoundError, PermissionError):
                    # Windows can expose a just-published file before a short-lived writer/scanner releases it.
                    # Keep the original deadline and validate the exact token/run/status after reading succeeds.
                    pass
                link.poll()
                if link.last_error:
                    raise ConnectionError(link.last_error)
                time.sleep(.01)
            item["trigger_to_observer_ack_us"]=(time.perf_counter()-started)*1e6
            item["observer"]=ack
            if ack.get("token")!=token or ack.get("run_id")!=item["run_id"] or ack.get("status")!="PASS":
                raise RuntimeError("Engine observer rejected incremental state: "+json.dumps(ack))
            item["status"]="PASS"
        except Exception as error:
            item.update(status="FAIL",error=f"{type(error).__name__}: {error}")
            raise
        finally:
            WriteAtomic(stage/"incremental_latency.json",report)

    def SetLocation(value):
        ordinary.location=value
    def SetMaterial(value):
        ordinary.material_slots[0].material=value
    def SetVertex(value):
        ordinary.data.vertices[0].co=value
        ordinary.data.update()
    cases=(("transform",lambda:SetLocation(original_location+type(original_location)((.125,0,0))),lambda:SetLocation(original_location),False,False),
           ("material_rebind",lambda:SetMaterial(bpy.data.materials["MarkerBlue"]),lambda:SetMaterial(original_material),False,True),
           ("mesh_vertex",lambda:SetVertex(original_vertex+type(original_vertex)((.0625,0,0))),lambda:SetVertex(original_vertex),True,False))
    try:
        for kind,mutate,restore,geometry,materials in cases:
            error=None
            try:
                Publish(kind,"changed",mutate,geometry,materials)
            except Exception as failure:
                error=failure
            try:
                Publish(kind,"restored",restore,geometry,materials)
            except Exception as failure:
                raise RuntimeError(f"Incremental {kind} restoration failed: {failure}; original failure: {error}") from failure
            if error:
                raise error
        report["status"]="PASS"
        return report
    except Exception as error:
        report.update(status="FAIL",error=f"{type(error).__name__}: {error}")
        WriteAtomic(stage/"incremental_latency_failed.json",report)
        raise
    finally:
        SetLocation(original_location)
        SetMaterial(original_material)
        SetVertex(original_vertex)
        bpy.context.view_layer.update()
        if old_mode is None:
            os.environ.pop("AILU_BLENDER_DIAGNOSTICS_MODE",None)
        else:
            os.environ["AILU_BLENDER_DIAGNOSTICS_MODE"]=old_mode
        report["source_restored"]=(ordinary.location==original_location and ordinary.material_slots[0].material==original_material
                                  and ordinary.data.vertices[0].co==original_vertex)
        WriteAtomic(stage/"incremental_latency.json",report)

def Run(link,output,wire):
    stage=output.parent
    reference=json.loads((stage/"material_reference.json").read_text())
    if not reference["synthetic"]:
        return {"status":"SKIPPED","reason":"Incremental mutation is restricted to the generated fixture"}
    wire.flush()
    shutil.copy2(output/"packets.bin",output/"packets_baseline.bin")
    deadline=time.monotonic()+90
    while not (stage/"material_baseline_ready").exists():
        if time.monotonic()>deadline:
            raise TimeoutError("Material baseline oracle did not finish")
        link.poll()
        time.sleep(.05)
    ordinary=bpy.data.objects["OrdinaryMulti"]
    latency=RunLatencySteps(link,stage,wire,ordinary)
    sparse=bpy.data.objects["SparseSlots"]
    generated=bpy.data.objects["NodeReplacement"]
    originals=(ordinary.material_slots[0].material,sparse.material_slots[1].material,sparse.data.polygons[0].material_index)
    setter=next(node for node in generated.modifiers["EvaluatedMaterial"].node_group.nodes if node.type=="SET_MATERIAL")
    original_node_material=setter.inputs["Material"].default_value
    try:
        ordinary.material_slots[0].material=bpy.data.materials["MarkerBlue"]
        sparse.material_slots[1].material=bpy.data.materials["MarkerGreen"]
        sparse.data.polygons[0].material_index=1
        sparse.data.update()
        setter.inputs["Material"].default_value=bpy.data.materials["MarkerGreen"]
        bpy.context.view_layer.update()
        material_bake.invalidate()
        for obj,geometry in ((ordinary,False),(sparse,True),(generated,True)):
            object_sync.sync_object(bpy.context,obj,link,set(),geometry,True,False)
        graph=bpy.context.evaluated_depsgraph_get()
        updated=copy.deepcopy(reference)
        for item in updated["objects"]:
            if item["name"] not in {ordinary.name,sparse.name,generated.name}:
                continue
            obj=bpy.data.objects[item["name"]]
            evaluated=obj.evaluated_get(graph)
            mesh=evaluated.to_mesh(preserve_all_data_layers=True,depsgraph=graph)
            try:
                mesh.calc_loop_triangles()
                item["geometry"]={"loop_vertices":len(mesh.loops),"triangles":len(mesh.loop_triangles),
                    "materials":[{"name":material.original.name_full,"guid":material.original["ailu_live_link_guid"]}
                                 if material else None for material in mesh.materials],
                    "used_slots":sorted({triangle.material_index for triangle in mesh.loop_triangles})}
            finally:
                evaluated.to_mesh_clear()
        for marker in updated["markers"]:
            if marker["name"]=="OrdinaryMulti.left":
                marker["color"]=[0,0,1]
            elif marker["name"] in {"SparseSlots","NodeReplacement"}:
                marker["color"]=[0,1,0]
        (stage/"material_mutation_reference.json").write_text(json.dumps(updated,indent=2),encoding="utf-8")
        deadline=time.monotonic()+30
        while link.queued_bytes or link._wire_packet:
            if time.monotonic()>deadline:
                raise TimeoutError("Incremental material transport did not drain")
            link.poll()
            time.sleep(.001)
        wire.flush()
        (stage/"material_mutation_sent.json").write_text(json.dumps({"objects":[ordinary.name,sparse.name,generated.name]}),encoding="utf-8")
        deadline=time.monotonic()+30
        while not (stage/"material_mutation_checked").exists():
            if time.monotonic()>deadline:
                raise TimeoutError("Engine did not confirm material mutation assertions")
            link.poll()
            time.sleep(.05)
        return {"status":"PASS","incremental_latency":latency,
                "mutations":["object_material_rebind","sparse_slot_reorder","geometry_nodes_material_replacement"]}
    finally:
        ordinary.material_slots[0].material=originals[0]
        sparse.material_slots[1].material=originals[1]
        sparse.data.polygons[0].material_index=originals[2]
        setter.inputs["Material"].default_value=original_node_material
