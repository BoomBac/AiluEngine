import {Call,Set} from './common.mjs';
const state=await Call('editor.get_state');
if(state.scene_guid!=='1f0b3088-8d4d-4055-b73e-d7b42c71e387') throw Error('Unexpected active scene');
const query=await Call('scene.query_entities',{limit:256});
const by_name=new Map(query.items.map(x=>[x.name,x.entity_guid]));
async function MoveX(name,delta) {
    const guid=by_name.get(name);
    const entity=await Call('scene.inspect_entity',{entity_guid:guid,include_components:true,include_properties:true});
    const position=entity.components.find(c=>c.type==='Ailu.ECS.TransformComponent').properties['_local_transform._position'];
    position[0]+=delta;
    await Set(guid,'TransformComponent','_local_transform._position',position);
}
const console_bounds=await Call('scene.get_bounds',{entity_guid:by_name.get('04 | Oak record console')});
const console_delta=2.58-console_bounds.center[0];
for(const name of ['04 | Oak record console','Record console | radio','Record console | succulent','Console gallery frame',
    'Console gallery mount','Console gallery landscape','Console gallery ochre strip']) await MoveX(name,console_delta);
const chair_bounds=await Call('scene.get_bounds',{entity_guid:by_name.get('Conversation armchair')});
await MoveX('Conversation armchair',1.30-chair_bounds.center[0]);
await Call('scene.save');
console.log('Final cabinet separation and chair clearance saved');
