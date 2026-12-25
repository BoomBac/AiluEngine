// Owned-run diagnostic only: one changed factor per capture, with undo/feature restoration and no scene save.
export async function RunShadingVariants({Rpc, Write, Capture, Delay, queried, editor_pid}) {
  if (!Number.isInteger(editor_pid) || editor_pid <= 0 || editor_pid !== Number(process.env.AILU_BLENDER_CAPTURE_EDITOR_PID)) {
    throw Error('Shading variants require the runner-owned Editor');
  }
  const state = await Rpc('editor.get_state');
  const initial_camera = await Rpc('editor.get_scene_camera');
  const initial_features = await Rpc('render.list_features');
  const environment_type = 'Ailu.ECS.EnvironmentComponent';
  const light_type = 'Ailu.ECS.LightComponent';
  const volume_type = 'Ailu.ECS.PostprocessVolumeComponent';
  const environments = queried.filter(item => item.component_types.includes(environment_type));
  const lights = queried.filter(item => item.component_types.includes(light_type));
  if (environments.length !== 1 || !lights.some(item => item.name === 'Sun')) {
    throw Error('Unexpected source environment/light membership');
  }
  const inspected = [];
  for (const item of [...environments, ...lights, ...queried.filter(item => item.component_types.includes(volume_type))]) {
    inspected.push(await Rpc('scene.inspect_entity', {entity_guid: item.entity_guid, include_components: true, include_properties: true}));
  }
  Write('shading_initial.json', {editor_pid, state, camera: initial_camera, features: initial_features, entities: inspected});
  const environment = environments[0];
  const fog_feature = initial_features.features.find(item => item.name === 'VolumetricFog');
  const stages = [];
  let undo_count = 0;
  let fog_changed = false;
  let failure = null;
  async function SetProperty(entity, component_type, property_path, value) {
    const before = await Rpc('scene.inspect_entity', {entity_guid: entity.entity_guid, include_components: true, include_properties: true});
    const component = before.components.find(item => item.type === component_type);
    if (!component || !Object.hasOwn(component.properties ?? {}, property_path)) {
      throw Error('Diagnostic property is not inspectable: ' + component_type + '.' + property_path);
    }
    if (JSON.stringify(component.properties[property_path]) === JSON.stringify(value)) {
      return;
    }
    await Rpc('scene.set_property', {target: {kind: 'component', scene_guid: state.scene_guid,
      entity_guid: entity.entity_guid, component_type}, property_path, value});
    ++undo_count;
  }
  async function RollbackTo(count) {
    while (undo_count > count) {
      await Rpc('editor.undo');
      --undo_count;
    }
  }
  async function Frame(name, factor) {
    await Delay(1300);
    const camera = await Rpc('editor.get_scene_camera');
    if (JSON.stringify(camera.vp_stable) !== JSON.stringify(initial_camera.vp_stable)) {
      throw Error('Shading control changed the camera projection');
    }
    await Capture('shading_' + name, 'FinalBlit', 3,
      {access_index: 0, capture_output: true, camera_ordinal: 0, output_format: 'png'});
    stages.push({name, factor, camera, features: await Rpc('render.list_features')});
    Write('shading_stages.json', stages);
  }
  try {
    const name = '__Owned_Shading_Diagnostic_' + editor_pid;
    await Rpc('scene.create_entity', {name});
    ++undo_count;
    const matches = await Rpc('scene.query_entities', {name, name_match: 'exact'});
    if (matches.items.length !== 1) {
      throw Error('Diagnostic volume identity is ambiguous');
    }
    const volume = matches.items[0];
    await Rpc('scene.add_component', {entity_guid: volume.entity_guid, component_type: volume_type});
    ++undo_count;
    for (const [property, value] of [['_is_global', true], ['_priority', 100000], ['_settings._bloom._enabled', false],
      ['_settings._tone_mapping._exposure', 1], ['_settings._tone_mapping._gamma', 1], ['_settings._color_grading._enabled', false]]) {
      await SetProperty(volume, volume_type, property, value);
    }
    const modes = [['none', 'kNone'], ['aces', 'kAces'], ['agx', 'kAgx']];
    if (process.env.AILU_BLENDER_SHADING_INCLUDE_FILMIC === '1') {
      modes.push(['filmic', 'kFilmic']);
    }
    for (const [name, mode] of modes) {
      const count = undo_count;
      await SetProperty(volume, volume_type, '_settings._tone_mapping._mode', mode);
      await Frame('display_' + name, {only: 'display transform', mode, exposure: 1, gamma: 1});
      await RollbackTo(count);
    }
    // Keep one fixed display response across all lighting controls so clipping cannot hide their contribution.
    const lighting_mode = process.env.AILU_BLENDER_SHADING_INCLUDE_FILMIC === '1' ? 'kFilmic' : 'kAgx';
    await SetProperty(volume, volume_type, '_settings._tone_mapping._mode', lighting_mode);
    await Frame('lighting_all', {only: 'lighting baseline', mode: lighting_mode});
    let count = undo_count;
    const sun = lights.find(item => item.name === 'Sun');
    await SetProperty(sun, light_type, '_light._intensity', 0);
    await Frame('sun_off', {only: 'source Sun intensity', value: 0});
    await RollbackTo(count);
    count = undo_count;
    await SetProperty(environment, environment_type, '_enable_ibl', false);
    await Frame('ibl_off', {only: 'environment IBL', value: false, camera_background_preserved: true});
    await RollbackTo(count);
    count = undo_count;
    for (const light of lights) {
      await SetProperty(light, light_type, '_light._intensity', 0);
    }
    await Frame('all_lights_off', {only: 'analytic lights', value: 0, environment_preserved: true});
    await RollbackTo(count);
    if (fog_feature) {
      await Rpc('render.set_feature_active', {name: 'VolumetricFog', active: false});
      fog_changed = true;
      await Frame('fog_off', {only: 'VolumetricFog feature', value: false});
      await Rpc('render.set_feature_active', typeof fog_feature.override === 'boolean'
        ? {name: 'VolumetricFog', active: fog_feature.override} : {name: 'VolumetricFog', use_default: true});
      fog_changed = false;
    }
  } catch (error) {
    failure = String(error);
    throw error;
  } finally {
    if (fog_changed) {
      await Rpc('render.set_feature_active', typeof fog_feature.override === 'boolean'
        ? {name: 'VolumetricFog', active: fog_feature.override} : {name: 'VolumetricFog', use_default: true});
    }
    await RollbackTo(0);
    const after = [];
    for (const item of inspected) {
      after.push(await Rpc('scene.inspect_entity', {entity_guid: item.entity_guid, include_components: true, include_properties: true}));
    }
    const remaining = await Rpc('scene.query_entities', {name: '__Owned_Shading_Diagnostic_' + editor_pid, name_match: 'exact'});
    const features = await Rpc('render.list_features');
    const restored = remaining.items.length === 0 && after.length === inspected.length &&
      JSON.stringify(after.map(item => item.components)) === JSON.stringify(inspected.map(item => item.components)) &&
      JSON.stringify(features.features.map(item => [item.name, item.override, item.requested])) ===
      JSON.stringify(initial_features.features.map(item => [item.name, item.override, item.requested]));
    Write('shading_result.json', {status: failure || !restored ? 'FAIL' : 'CAPTURED', failure, restored,
      stages, restored_entities: after, features, scope: 'Independent controlled GPU captures; pixel/visual attribution evaluated separately.'});
    if (!restored) {
      throw Error('Shading controls did not restore owned runtime state');
    }
  }
}
