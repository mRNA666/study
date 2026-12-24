import bpy, math, json
from pathlib import Path
from mathutils import Vector, Matrix, Quaternion
BASE=Path(r'E:\UEProjects\study\ArtSource\Pickaxes');SRC=BASE/'References';OUT=BASE/'PlayerMining'
lib=(OUT/'author_player_mining.py').read_text('utf-8-sig');exec(compile(lib[:lib.rfind('main()')],'mining_helpers.py','exec'),globals())
OUT=BASE/'PlayerMining'/'OneHandV2'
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
def qa_render(name,rig,mesh,frame,sockets,camera=None):
 scene=bpy.context.scene;scene.frame_set(frame)
 old=set(bpy.data.objects)
 bpy.ops.import_scene.fbx(filepath=str(BASE/'Optimized'/'SM_Pickaxe_T1_Iron'/'SM_Pickaxe_T1_Iron.fbx'),use_anim=False,use_image_search=False)
 objs=[o for o in set(bpy.data.objects)-old if o.type=='MESH'];assert objs
 grip,q=local_grip_pose(rig,'r',sockets['r'])
 for o in objs:
  o.matrix_world=Matrix.Translation(grip)@q.to_matrix().to_4x4()@Matrix.Scale(.72,4)@o.matrix_world
 scene.render.engine='BLENDER_WORKBENCH';scene.world=bpy.data.worlds.new('QAStudio');scene.world.color=(.22,.23,.24)
 sh=scene.display.shading;sh.color_type='MATERIAL';sh.light='STUDIO';sh.background_type='WORLD';sh.show_shadows=True;sh.show_cavity=True;sh.cavity_type='WORLD';sh.show_specular_highlight=False
 camd=bpy.data.cameras.new('QA camera');cam=bpy.data.objects.new('QA camera',camd);scene.collection.objects.link(cam);scene.camera=cam
 if '_FP_' in name:
  cam.location=V(*(camera or (-.12,0,1.43)));cam.rotation_euler=F.to_track_quat('-Z','Y').to_euler();camd.type='PERSP';camd.sensor_width=32;camd.lens=22.85;camd.clip_start=.015
  scene.render.resolution_x=800;scene.render.resolution_y=450
 else:
  cam.location=V(3.1,2.7,1.75);cam.rotation_euler=(Vector((0,0,.97))-cam.location).to_track_quat('-Z','Y').to_euler();camd.type='ORTHO';camd.ortho_scale=2.28
  scene.render.resolution_x=560;scene.render.resolution_y=620
 scene.render.resolution_percentage=100;scene.render.image_settings.file_format='PNG';scene.render.filepath=str(OUT/(name+f'_QA{frame}.png'))
 bpy.ops.render.render(write_still=True)
 for o in set(bpy.data.objects)-old:bpy.data.objects.remove(o,do_unlink=True)
 # if camera removed, scene.camera resets
def verify_onehand():
 orig_rig=read(SRC/'SKM_Manny_Simple.fbx',False);all_pose_reset(orig_rig);orig=ref_data(orig_rig);sockets=source_socket_ref(orig_rig)
 out=[]
 for name in ['SK_PlayerMiningArms','AN_Pickaxe_TP_Idle','AN_Pickaxe_TP_Swing','AN_Pickaxe_FP_Idle','AN_Pickaxe_FP_Swing']:
  anim=name.startswith('AN_');rig=read(OUT/(name+'.fbx'),anim)
  dp,da=validate_rest(orig,rig);mesh=mesh_present(rig)
  bnd=mesh_bounds(mesh)
  if '_FP_' in name or name=='SK_PlayerMiningArms':
   assert bnd[1][0]>.0,(name,bnd)
   assert len(mesh.data.vertices)==7542,(name,len(mesh.data.vertices))
  info=dict(file=name,bones=len(rig.data.bones),root=rig.name,vertices=len(mesh.data.vertices),rest_head_delta_m=dp,rest_angle_delta_deg=da,bounds_m=bnd)
  if anim:
   act=rig.animation_data.action;assert act
   start,end=[round(v)for v in act.frame_range];duration=(end-start)/30.
   assert abs(duration-(.4 if name.endswith('Swing') else 2.))<.005,(name,duration)
   data=[]
   for f in range(start,end+1):
    bpy.context.scene.frame_set(f)
    rp,rq=local_grip_pose(rig,'r',sockets['r']);lp,lq=local_grip_pose(rig,'l',sockets['l'])
    shaft=rq@Vector((0,0,1));head=rp+shaft*(.539*.72)
    projection=(lp-rp).dot(shaft)
    closest=rp+shaft*min(max(projection,-.133*.72),.583*.72)
    distance=(lp-closest).length
    data.append((f,rp,rq,head.dot(F),distance,lp))
   opening,closing=data[0],data[-1]
   endDelta=(closing[1]-opening[1]).length;endAngle=qangle(closing[2],opening[2]);closest=min(a[4]for a in data)
   leftmotion=max((a[5]-opening[5]).length for a in data)
   assert endDelta<.001 and endAngle<.2,(name,endDelta,endAngle)
   # Left hand remains well clear of the shaft at every frame.
   assert closest>.10,(name,closest)
   forward=[round(a[3],5) for a in data]
   peaks=[i for i in range(1,len(forward)-1) if forward[i]>forward[i-1]+.001 and forward[i]>forward[i+1]+.001]
   excursions=max(forward)-min(forward)
   if name.endswith('Swing'):
    assert len(peaks)==1 and excursions>.12,(name,peaks,forward)
   info.update(duration_sec=duration,grip_end_delta_m=endDelta,grip_end_angle_deg=endAngle,left_hand_min_distance_m=closest,left_hand_motion_m=leftmotion,head_forward_projection_m=forward,single_forward_peak_indices=peaks)
   if '_TP_' in name:
    for f in ([start,start+2,start+5,start+7] if name.endswith('Swing')else [start]):qa_render(name,rig,mesh,f,sockets)
   elif name.endswith('Swing'):
    for tag,cam in [('A',(-.12,0,1.43)),('B',(-.16,-.025,1.42)),('C',(-.095,-.015,1.40))]:
     for f in [start,start+2,start+5,start+7]:qa_render(name+'_Cam'+tag,rig,mesh,f,sockets,cam)
  print('ONE_HAND_VERIFIED',json.dumps(info),flush=True);out.append(info)
 (OUT/'OneHandVerification.json').write_text(json.dumps(out,indent=2),encoding='utf-8')
verify_onehand()
