"""Import only the six crouch clips, retaining existing mannequin skeleton and content."""
from pathlib import Path
import unreal,json
root=Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()))
out=root/'ArtSource/Pickaxes/PlayerMining/Crouch'
dest='/Game/Pickaxe/Animations/OneHand'
a=unreal.AssetToolsHelpers.get_asset_tools();lib=unreal.EditorAssetLibrary
sk=lib.load_asset('/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple').get_editor_property('skeleton')
assert sk and sk.get_name()=='SK_Mannequin'
result={}
for tag,L in [('Idle',2.),('Swing',.4),('WalkFwd',.8),('WalkBack',.8),('WalkLeft',.6),('WalkRight',.6)]:
 name='AN_Pickaxe_TP_Crouch'+tag;path=dest+'/'+name
 if True: # request an explicit reimport of only these six known project-generated assets
  ui=unreal.FbxImportUI();typ=unreal.FBXImportType.FBXIT_ANIMATION
  for k,v in dict(automated_import_should_detect_type=False,mesh_type_to_import=typ,original_import_type=typ,import_as_skeletal=True,import_mesh=False,import_animations=True,import_materials=False,import_textures=False,create_physics_asset=False,skeleton=sk).items():ui.set_editor_property(k,v)
  d=ui.get_editor_property('anim_sequence_import_data')
  for k,v in dict(convert_scene=True,convert_scene_unit=True,force_front_x_axis=True,import_uniform_scale=1.,use_default_sample_rate=True,import_bone_tracks=True).items():d.set_editor_property(k,v)
  imp=unreal.AssetImportTask()
  for k,v in dict(filename=str(out/(name+'.fbx')),destination_path=dest,destination_name=name,automated=True,replace_existing=True,replace_existing_settings=True,save=True,options=ui,factory=unreal.FbxFactory()).items():imp.set_editor_property(k,v)
  a.import_asset_tasks([imp]);unreal.log('CROUCH_IMPORTED '+str(imp.get_editor_property('imported_object_paths')))
 seq=lib.load_asset(path)
 assert seq and isinstance(seq,unreal.AnimSequence) and seq.get_editor_property('skeleton')==sk,name
 length=seq.get_play_length(); tracks=unreal.AnimationLibrary.get_animation_track_names(seq)
 assert abs(length-L)<.01 and len(tracks)==89,(name,length,len(tracks))
 poses=[];rz=[]
 for f in range(round(length*30)+1):
  po=unreal.AnimPoseExtensions.get_anim_pose_at_frame(seq,f,unreal.AnimPoseEvaluationOptions())
  def p(b):
   t=unreal.AnimPoseExtensions.get_bone_pose(po,b,unreal.AnimPoseSpaces.WORLD).translation
   return [round(t.x,2),round(t.y,2),round(t.z,2)]
  poses.append([f,p('pelvis'),p('head'),p('foot_l'),p('foot_r'),p('hand_r'),p('calf_r'),p('calf_l')])
  rz.append(p('root'))
 assert max(abs(v) for point in rz for v in point)<.01,'Root motion'
 # These are joint centers, not skin bounds: real helmet/sole measured in Blender.
 assert all(44 < row[1][2] < 52 and 90 < row[2][2] < 116 for row in poses),(name,poses[0])
 if tag in ('Idle','Swing'):
  assert all(6.3 < row[6][2] < 6.7 and row[7][2] > 30 and 19.5 < row[4][2] < 19.9 and 8.1 < row[3][2] < 8.4 for row in poses),(name,poses[0])
 result[name]=dict(seconds=length,native_tracks=len(tracks),skeleton=sk.get_path_name(),frame_positions_cm=poses)
 unreal.log('CROUCH_SEQUENCE '+name+' tracks='+str(len(tracks))+' duration='+str(length)+' head='+str(poses[0][2])+' pelvis='+str(poses[0][1]))
(root/'Saved/CrouchVoice_20261227/CrouchUEAssets.json').write_text(json.dumps(result,indent=1),encoding='utf8')
unreal.log('CROUCH_SIX_ASSETS_READY')


