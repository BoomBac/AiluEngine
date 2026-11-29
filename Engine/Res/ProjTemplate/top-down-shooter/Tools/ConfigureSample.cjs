// Rebuild serialized authoring assets without relying on Editor session state.
const fs=require('fs'),path=require('path'),crypto=require('crypto');
const root=path.resolve(__dirname,'..'),space=false;
const Read=p=>JSON.parse(fs.readFileSync(path.join(root,p),'utf8'));
const Write=(p,v)=>{fs.mkdirSync(path.dirname(path.join(root,p)),{recursive:true});fs.writeFileSync(path.join(root,p),JSON.stringify(v,null,2)+'\n');};
const Guid=n=>{const s=crypto.createHash('sha256').update((space?'ion-drift:':'reactor:')+n).digest('hex');return s.slice(0,8)+'-'+s.slice(8,12)+'-5'+s.slice(13,16)+'-a'+s.slice(17,20)+'-'+s.slice(20,32);};
const db=Read('Config/TemplateAssetDatabase.json');
function Register(p,type,guid){db.assets=db.assets.filter(a=>a.path!==p);db.assets.push({guid,path:p,type});}
function Header(n,t,g=Guid(n),deps=[]){return {_format_version:1,_guid:g,_asset_type:t,_asset_name:n,_dependencies:deps.map(g=>({_guid:g,_type:'kSoft'}))};}
const texture=Read('Assets/Textures/M6/player.alasset');
const new_sprites=space?{Boss:[5.8,3.6],Explosion:[2.4,2.4],Hostile:[.65,.65],Star:[.14,.3],Ring:[3,3]}:
    {SpawnRing:[3,3],Cover:[2.4,2.04],Explosion:[2.4,2.4],Hostile:[.65,.65],Ring:[3,3]};
for(const [n,size] of Object.entries(new_sprites)){
    const file=n.toLowerCase(),tg=Guid(file+'-texture'),sg=Guid(file+'-sprite');
    const t=structuredClone(texture);t._header=Header(file,'Ailu::Render::Texture2D',tg);t._file=file+'.png';Write('Assets/Textures/M6/'+file+'.alasset',t);
    Write('Assets/Sprites/M6'+n+'.alasset',{_header:Header('M6'+n,'Ailu::Render::Sprite',sg,[tg]),_texture:tg,_uv_rect:[0,0,1,1],_pivot:[.5,.5],_size:size,_border:[0,0,0,0]});
    Register('project://Textures/M6/'+file+'.alasset','Ailu::Render::Texture2D',tg);Register('project://Sprites/M6'+n+'.alasset','Ailu::Render::Sprite',sg);
}
for(const [n,size] of Object.entries({Background:[24,13.5],Player:space?[1.65,1.65]:[1.32,1.32],EnemyA:[1.6,1.6],EnemyB:[1.8,1.8],Projectile:[.22,.6]})){
    const p='Assets/Sprites/M6'+n+'.alasset',s=Read(p);s._size=size;Write(p,s);
}
for(const n of ['Pulse','Impact','Bomb','Wave']){
    const guid=Guid('audio-'+n);Write('Assets/Audio/'+n+'.alasset',{_header:Header(n,'Ailu::AudioClip',guid),_source_file:n+'.wav',_load_mode:'kMemory',_channel_mode:'kAuto',_force_mono:false});
    Register('project://Audio/'+n+'.alasset','Ailu::AudioClip',guid);
}
const scene=Read('Assets/Scenes/Main.almap');scene._entities=scene._entities.filter(e=>!['Enemy A','Enemy B','ScoreIcon','ScoreBarFill','ScoreBarBack'].includes(e._tag_component._name));
const player=scene._entities.find(e=>e._tag_component._name==='Player');player._transform_component._position=[0,-4.6,0];
player._rigidbody_2d_component={_type:'kDynamic',_gravity_scale:0,_linear_damping:0,_angular_damping:0,_fixed_rotation:true,_continuous:true,_allow_sleep:false};
player._collider_2d_component={_preset:'kPlayer',_collision_profile:{_object_type:'kPlayer',_responses:Array(7).fill('kIgnore')},_shapes:[{_type:'kBox',_center:[0,0],_rotation:0,_size:[.7,.7],_radius:.5,_height:1,_is_trigger:true,_density:1,_friction:0,_restitution:0,_layer:0}]};
const bg=scene._entities.find(e=>e._tag_component._name.includes('Background'));if(bg)bg._transform_component._position=[0,0,5];
function Marker(name,x,y,sx=1,sy=1,sprite=''){
    if(scene._entities.some(e=>e._tag_component._name===name))return;
    const e={_entity_guid:Guid('entity-'+name),_tag_component:{_name:name,_tag:'sample-authoring',_layer_mask:1,_source_scene_guid:'',_source_object_guid:'',_prefab_entity:''},
        _disabled_components:[],_transform_component:{_position:[x,y,0],_rotation:[0,0,0,1],_scale:[sx,sy,1]},
        _hierarchy_component:{_parent_guid:'',_sibling_index:scene._entities.length,_inv_matrix_attach:'0,0,0,0;0,0,0,0;0,0,0,0;0,0,0,0',_enabled:true}};
    if(sprite)e._sprite_renderer_component={_sprite_guid:Guid(sprite+'-sprite'),_material_guid:'',_color:[1,1,1,1],_sorting_layer:2,_order_in_layer:2,_blend_mode:0,_flip_x:false,_flip_y:false,_visible:true};
    scene._entities.push(e);
}
if(space){for(let i=1;i<=9;i++)Marker('Formation Slot '+i,-8+((i-1)%5)*4,4.4-Math.floor((i-1)/5)*1.6);Marker('Dreadnought Route',0,3.7,6,1);}
else {for(const [i,x,y] of [[1,-4.425,2.175],[2,4.425,2.175],[3,-4.425,-2.4],[4,4.425,-2.4]])Marker('Coolant Stack '+i,x,y,1,1,'cover');
    for(const [i,x,y] of [[1,-10.3,0],[2,10.3,0],[3,0,4.7],[4,0,-4.7]])Marker('Spawn Gate '+i,x,y);}
// HUD is a normal persistent WidgetAsset; inherited scene ownership supplies teardown/restart safety.
const hud=Read('Assets/UI/SampleHUD.alasset');
const text=structuredClone(hud._root._children.find(c=>c._type_name==='Ailu::UI::Text'));hud._root._children=[];
const accent=space?[.38,.83,.95,1]:[.95,.67,.24,1],ink=[.88,.94,.96,1],muted=[.43,.57,.63,1];
function Element(n,type,x,y,w,h){const t=structuredClone(text);t._type_name='Ailu::UI::'+type;t._guid=Guid('ui-'+n);t._name=n;t._children=[];t._slot_obj._position=[x,y];t._slot_obj._size=[w,h];t._slot_obj._name=n+'Slot';t._is_hit_test_visible=false;delete t._style_override;return t;}
function Label(n,value,x,y,w,h,size,color){const t=Element(n,'Text',x,y,w,h);t._text=value;t._font_size=size;t._color=color;
 t._style_override={_override_mask:260,_content_color:color,_font_size:size};hud._root._children.push(t);return t;}
function Panel(n,x,y,w,h,color,border=accent){const t=Element(n,'Border',x,y,w,h);delete t._text;
 t._style_override={_override_mask:57,_background:{_type:'kColor',_tint:color},_border_color:border,_border_width:[0,0,0,1],_corner_radius:[0,0,0,0]};hud._root._children.push(t);}
function Bar(n,x,y,w,h,fill){const t=Element(n,'ProgressBar',x,y,w,h);delete t._text;t._value=1;t._direction='kLeftToRight';t._background={_type:'kColor',_tint:[.12,.2,.24,1]};t._fill={_type:'kColor',_tint:fill};hud._root._children.push(t);}
Panel('Mast',20,14,1240,57,[.015,.035,.052,.92]);
Panel('HintPanel',306,661,718,29,[.015,.035,.052,.94],[.12,.2,.25,1]);
Panel('HullPanel',20,632,250,61,[.015,.035,.052,.9]);Panel('ReservePanel',1040,632,220,61,[.015,.035,.052,.9]);
Label('TitleText',space?'ION DRIFT':'REACTOR LOCKDOWN',36,22,365,28,23,ink);
Label('SectorLabel',space?'DEEP SPACE / SECTOR 07':'CONTAINMENT / SECTOR C',37,49,360,14,10,muted);
Label('ScoreLabel','SCORE',478,22,100,16,10,muted);Label('StatusText','000000',478,38,160,28,25,ink);
Label('ChainText','CHAIN x1',658,39,155,23,15,accent);
Label('WaveText','',948,23,300,23,17,accent);Label('TargetText','',948,48,300,15,11,muted);
Label('HullLabel',space?'HULL INTEGRITY':'SUIT INTEGRITY',36,641,210,16,10,muted);Label('HealthText','05 / 05',36,659,90,25,20,ink);
Bar('HealthBar',136,665,116,7,accent);
Label('ReserveLabel',space?'NOVA CHARGES [X]':'BOMB RESERVE [X]',1056,641,185,16,10,muted);Label('ResourceText','03',1056,658,70,25,22,accent);
Label('HintText',space?'WASD  MOVE    SPACE  FIRE    SHIFT  FOCUS    R  RESTART':'WASD  MOVE    ARROWS / LMB  AIM + FIRE    R  RESTART',326,664,710,24,11,muted);
const center=Label('CenterText','',280,300,720,100,30,ink);center._horizontal_align='kCenter';
if(space)Bar('BossBar',440,85,400,5,[.97,.25,.31,1]);
Write('Assets/UI/SampleHUD.alasset',hud);scene._game_ui_asset_guid=hud._header._guid;Register('project://UI/SampleHUD.alasset','Ailu::WidgetAsset',hud._header._guid);
Write('Assets/Scenes/Main.almap',scene);
const ip='Assets/Input/'+(space?'M6InputActions':'SampleInput')+'.alasset',input=Read(ip),actions=input._action_maps[0]._actions;
function Binding(p){return {_name:'Binding',_control_path:p,_groups:'',_processors:[],_interactions:[],_is_composite:false,_is_part_of_composite:false,_composite_part_name:''};}
function Axis(n,p,m){const a=structuredClone(actions.find(a=>a._name==='MoveX'));a._name=n;a._id=actions.length+1;a._composite_bindings=[Binding('<Keyboard>/'+p),Binding('<Keyboard>/'+m)];actions.push(a);}
function Button(n,key){if(actions.some(a=>a._name===n))return;const a=structuredClone(actions.find(a=>a._name==='Fire'));a._name=n;a._id=actions.length+1;a._bindings=[Binding('<Keyboard>/'+key)];actions.push(a);}
if(!actions.some(a=>a._name==='MoveY'))Axis('MoveY','w','s');
if(!actions.some(a=>a._name==='AimX'))Axis('AimX','right','left');
if(!actions.some(a=>a._name==='AimY'))Axis('AimY','up','down');
Button('Bomb','x');Button('Focus','left_shift');Button('Restart','r');
if(!actions.some(a=>a._name==='MousePosition'))actions.push({_name:'MousePosition',_id:actions.length+1,_action_type:1,_value_type:2,_merge_strategy:0,
    _bindings:[Binding('<Mouse>/position')],_composite_type:'',_composite_params:[0,0,0,0],_composite_bindings:[]});
if(!actions.some(a=>a._name==='MouseAim'))actions.push({_name:'MouseAim',_id:actions.length+1,_action_type:0,_value_type:0,_merge_strategy:0,
    _bindings:[Binding('<Mouse>/left_button')],_composite_type:'',_composite_params:[0,0,0,0],_composite_bindings:[]});
for(const [name,control] of [['MoveX','left_stick_x'],['MoveY','left_stick_y'],['AimX','right_stick_x'],['AimY','right_stick_y']]){
    const action=actions.find(a=>a._name===name);const p='<Gamepad>/'+control;if(!action._bindings.some(b=>b._control_path===p))action._bindings.push(Binding(p));
}
Write(ip,input);
Write('Config/TemplateAssetDatabase.json',db);
const profiles=Read('Config/BuildProfiles.json');for(const p of Object.values(profiles.profiles)){p.additionalAssets=[...new Set([...p.additionalAssets,...db.assets.filter(a=>a.type!=='Ailu::SceneManagement::Scene').map(a=>a.path)])];p.additionalAssets=p.additionalAssets.filter(a=>!p.scenes.includes(a));p.dynamicReferencePolicy='strict';p.shaderPolicy='strict';}Write('Config/BuildProfiles.json',profiles);
console.log('Configured',root);
