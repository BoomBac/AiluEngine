"""Run under hidden qrenderdoc --python with AILU_FSR_RDC and AILU_FSR_RDC_REPORT."""
import json
import os
import traceback
from pathlib import Path

import renderdoc as rd

report_path = Path(os.environ['AILU_FSR_RDC_REPORT'])
capture_path = Path(os.environ['AILU_FSR_RDC'])
result = {'capture': str(capture_path), 'progress': 'starting', 'state_inspection_passed': False}
controller = None
capture = None


def Describe(value, depth=0):
    if isinstance(value, (str, int, float, bool)) or value is None:
        return value
    if isinstance(value, rd.ResourceId):
        return str(value)
    if depth > 3:
        return str(value)
    if hasattr(value, '__iter__') or (hasattr(value, '__len__') and hasattr(value, '__getitem__')):
        return [Describe(item, depth + 1) for item in value]
    fields = {}
    for name in dir(value):
        if name.startswith('_') or name in ['this', 'thisown']:
            continue
        field = getattr(value, name)
        if not callable(field):
            fields[name] = Describe(field, depth + 1)
    return fields or str(value)


def Walk(actions):
    for action in actions:
        yield action
        yield from Walk(action.children)


try:
    capture = rd.OpenCaptureFile()
    status = capture.OpenFile(str(capture_path), '', None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError('OpenFile: ' + str(status))
    status, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError('OpenCapture: ' + str(status))
    result['replay_opened'] = True
    resources = {str(resource.resourceId): resource.name for resource in controller.GetResources()}
    textures = list(controller.GetTextures())
    result['textures'] = [Describe(texture) for texture in textures]
    candidates = {key: name for key, name in resources.items() if any(token in name.lower() for token in
                  ['superresolution', 'motionvector', 'cameradepth', 'cameracolor', 'copydepth'])}
    camera = json.loads((report_path.parent / 'active_camera.json').read_text())
    for texture in textures:
        if texture.width == camera['render_width'] and texture.height == camera['render_height']:
            key = str(texture.resourceId)
            candidates[key] = resources.get(key, key)
    result['candidate_resources'] = candidates
    output_ids = {key for key, name in candidates.items() if 'superresolutionvendoroutput' in name.lower()}
    events = []
    for action in Walk(controller.GetRootActions()):
        dispatch = bool(action.flags & rd.ActionFlags.Dispatch)
        draw = bool(action.flags & rd.ActionFlags.Drawcall)
        if not dispatch and not draw:
            continue
        controller.SetFrameEvent(action.eventId, True)
        pipeline = controller.GetPipelineState()
        stage = rd.ShaderStage.Compute if dispatch else rd.ShaderStage.Pixel
        read_bindings = list(pipeline.GetReadOnlyResources(stage))
        reads = [str(binding.descriptor.resource) for binding in read_bindings]
        writes = [str(binding.descriptor.resource) for binding in pipeline.GetReadWriteResources(stage)]
        if not (set(reads + writes) & set(candidates)):
            continue
        states = {}
        for state in controller.GetD3D12PipelineState().resourceStates:
            key = str(state.resourceId)
            if key in candidates:
                states[key] = Describe(state.states)
        event = {'event': action.eventId, 'name': action.customName, 'dispatch': dispatch,
                 'reads': [key for key in reads if key in candidates],
                 'writes': [key for key in writes if key in candidates], 'states': states}
        reflection = pipeline.GetShaderReflection(stage)
        event['shader_reads'] = []
        if reflection is not None:
            for binding in read_bindings:
                index = binding.access.index
                if index < len(reflection.readOnlyResources):
                    event['shader_reads'].append({'variable': reflection.readOnlyResources[index].name,
                                                  'resource': str(binding.descriptor.resource)})
        events.append(event)
        if set(writes) & output_ids:
            result['last_sdk_output_event'] = event
        elif set(reads) & output_ids and 'last_sdk_output_event' in result and 'engine_output_read_event' not in result:
            result['engine_output_read_event'] = event
    result['events'] = events
    external_inputs = {}
    for event in events:
        if not event['dispatch']:
            continue
        for binding in event['shader_reads']:
            variable = binding['variable'].lower()
            if 'r_input_color' in variable:
                external_inputs['color'] = binding['resource']
            elif 'r_input_depth' in variable:
                external_inputs['depth'] = binding['resource']
            elif 'r_input_motion_vector' in variable:
                external_inputs['motion'] = binding['resource']
    result['external_inputs'] = external_inputs
    if 'last_sdk_output_event' in result and 'engine_output_read_event' in result:
        sdk = result['last_sdk_output_event']
        engine = result['engine_output_read_event']
        output = next(iter(set(sdk['writes']) & output_ids))
        result['boundary_states'] = {key: {'resource': resource, 'name': resources.get(resource, resource),
                                          'sdk': sdk['states'].get(resource), 'engine_read': engine['states'].get(resource)}
                                     for key, resource in dict(external_inputs, output=output).items()}
        def IsState(states, expected):
            return bool(states) and all(state.get('name') == expected for state in states)
        result['state_gates'] = {
            'three_inputs_found': len(external_inputs) == 3,
            'sdk_inputs_all_shader_read': all(IsState(sdk['states'].get(resource), 'D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE')
                                               for resource in external_inputs.values()),
            'rg_retires_inputs_to_common': all(IsState(engine['states'].get(resource), 'D3D12_RESOURCE_STATE_COMMON')
                                                 for resource in external_inputs.values()),
            'sdk_output_uav': IsState(sdk['states'].get(output), 'D3D12_RESOURCE_STATE_UNORDERED_ACCESS'),
            'engine_output_srv': IsState(engine['states'].get(output), 'D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE')}
        result['state_inspection_passed'] = all(result['state_gates'].values())
    result['replay_debug_messages'] = [Describe(message) for message in controller.GetDebugMessages()]
    result['debug_evidence_limit'] = 'Replay messages are not an independent native InfoQueue/GBV zero-error claim.'
    result['progress'] = 'completed'
except Exception:
    result['progress'] = 'failed'
    result['error'] = traceback.format_exc()
finally:
    if controller is not None:
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    report_path.write_text(json.dumps(result, indent=2), encoding='utf-8')
    os._exit(0 if result['progress'] == 'completed' and result['state_inspection_passed'] else 1)
