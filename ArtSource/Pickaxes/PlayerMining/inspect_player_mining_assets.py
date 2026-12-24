import bpy, math, json
from pathlib import Path
from mathutils import Vector, Matrix, Quaternion
BASE=Path(r'E:\UEProjects\study\ArtSource\Pickaxes');SRC=BASE/'References';OUT=BASE/'PlayerMining'
lib=(OUT/'author_player_mining.py').read_text('utf-8-sig');exec(compile(lib[:lib.rfind('main()')],'mining_helpers.py','exec'),globals())
scene=bpy.context.scene
def bone_world(rig,b):return rig.matrix_world@rig.data.bones[b].matrix_local
def ref_data(rig):return {b.name:(b.parent.name if b.parent else None,bone_world(rig,b.name).copy()) for b in rig.data.bones}
def read(path,anim):
 bpy.ops.wm.read_factory_settings(use_empty=True);bpy.context.scene.render.fps=30
 bpy.ops.import_scene.fbx(filepath=str(path),use_anim=anim,use_image_search=False)
 return get_rig()
def qangle(a,b):return math.degrees(2*math.acos(min(1.,max(0.,abs(a.dot(b))))))
def mesh_bounds(mesh):
 xyz=[mesh.matrix_world@v.co for v in mesh.data.vertices]
 return [[min(v[i]for v in xyz),max(v[i]for v in xyz)]for i in range(3)]
def validate_rest(orig,rig):
 r=ref_data(rig);assert set(orig)==set(r)
 maxp=max((m.translation-r[n][1].translation).length for n,(_,m)in orig.items())
 maxa=max(qangle(m.to_quaternion().normalized(),r[n][1].to_quaternion().normalized()) for n,(_,m)in orig.items())
 assert all(par==r[n][0]for n,(par,m)in orig.items())
 assert maxp<.001 and maxa<.3,(maxp,maxa)
 return maxp,maxa
def qa_render(name,rig,mesh,frame,sockets):
 scene=bpy.context.scene;scene.frame_set(frame)
 old=set(bpy.data.objects)
 bpy.ops.import_scene.fbx(filepath=str(BASE/'Optimized'/'SM_Pickaxe_T1_Iron'/'SM_Pickaxe_T1_Iron.fbx'),use_anim=False,use_image_search=False)
 objs=[o for o in set(bpy.data.objects)-old if o.type=='MESH'];assert objs
 grip,q=local_grip_pose(rig,'r',sockets['r'])
 for o in objs:
  o.matrix_world=Matrix.Translation(grip)@q.to_matrix().to_4x4()@o.matrix_world
 scene.render.engine='BLENDER_WORKBENCH';scene.world=bpy.data.worlds.new('QAStudio');scene.world.color=(.22,.23,.24)
 sh=scene.display.shading;sh.color_type='MATERIAL';sh.light='STUDIO';sh.background_type='WORLD';sh.show_shadows=True;sh.show_cavity=True;sh.cavity_type='WORLD';sh.show_specular_highlight=False
 camd=bpy.data.cameras.new('QA camera');cam=bpy.data.objects.new('QA camera',camd);scene.collection.objects.link(cam);scene.camera=cam
 if '_FP_' in name:
  cam.location=V(.065,0,1.62575);cam.rotation_euler=F.to_track_quat('-Z','Y').to_euler();camd.type='PERSP';camd.sensor_width=32;camd.lens=22.85;camd.clip_start=.015
  scene.render.resolution_x=800;scene.render.resolution_y=450
 else:
  cam.location=V(3.1,2.7,1.75);cam.rotation_euler=(Vector((0,0,.97))-cam.location).to_track_quat('-Z','Y').to_euler();camd.type='ORTHO';camd.ortho_scale=2.28
  scene.render.resolution_x=560;scene.render.resolution_y=620
 scene.render.resolution_percentage=100;scene.render.image_settings.file_format='PNG';scene.render.filepath=str(OUT/(name+f'_QA{frame}.png'))
 bpy.ops.render.render(write_still=True)
 for o in set(bpy.data.objects)-old:bpy.data.objects.remove(o,do_unlink=True)
 # if camera removed, scene.camera resets
def verify():
 orig_rig=read(SRC/'SKM_Manny_Simple.fbx',False);all_pose_reset(orig_rig);orig=ref_data(orig_rig);sockets=source_socket_ref(orig_rig)
 out=[]
 for name in ['SK_PlayerMiningReference','SK_PlayerMiningArms','AN_Pickaxe_TP_Idle','AN_Pickaxe_TP_Swing','AN_Pickaxe_FP_Idle','AN_Pickaxe_FP_Swing']:
  anim=name.startswith('AN_');rig=read(OUT/(name+'.fbx'),anim)
  maxp,maxa=validate_rest(orig,rig)
  mesh=mesh_present(rig);bounds=mesh_bounds(mesh);data=dict(file=name,bones=len(rig.data.bones),rig_name=rig.name,vertices=len(mesh.data.vertices),bounds_m=bounds,rest_head_max_delta_m=maxp,rest_angle_max_delta_deg=maxa)
  if anim:
   act=rig.animation_data.action;assert act
   start,end=[round(v)for v in act.frame_range]
   duration=(end-start)/FPS;assert abs(duration-(.5 if name.endswith('Swing')else 2.))<.04,(name,duration)
   def sample(f):
    bpy.context.scene.frame_set(f)
    r,q=local_grip_pose(rig,'r',sockets['r']);l,_=local_grip_pose(rig,'l',sockets['l'])
    err=(l-r-(q@Vector((0,0,.17)))).length
    return r,q,err
   poses=[sample(f)for f in range(start,end+1)]
   worst=max(x[2]for x in poses);first,last=poses[0],poses[-1]
   dist=max((x[0]-first[0]).length for x in poses)
   endErr=(last[0]-first[0]).length
   assert worst<.004 and endErr<.001,(name,worst,endErr)
   assert dist>(.1 if name.endswith('Swing')else .004),(name,dist)
   data.update(duration_sec=duration,actual_grip_error_m=worst,grip_loop_delta_m=endErr,swing_excursion_m=dist)
   for f in ([start,start+3,start+6] if name.endswith('Swing') else [start]):
    qa_render(name,rig,mesh,f,sockets)
  print('PLAYER_ASSET_VERIFIED',json.dumps(data),flush=True);out.append(data)
 (OUT/'PlayerMiningVerification.json').write_text(json.dumps(out,indent=2),encoding='utf-8')
verify()
