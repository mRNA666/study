import bpy, bmesh, math, json, sys
from pathlib import Path
from mathutils import Vector, Matrix, Quaternion
from math import radians
BASE=Path(r'E:\UEProjects\study\ArtSource\Pickaxes')
REF=BASE/'References';OUT=BASE/'PlayerMining'
OUT.mkdir(exist_ok=True)
FPS=30
F=Vector((-1,0,0));R=Vector((0,1,0));U=Vector((0,0,1))
def V(f,r,z):return F*f+R*r+U*z
def update():bpy.context.view_layer.update()
def get_rig():return next(o for o in bpy.context.scene.objects if o.type=='ARMATURE')
def import_ref(name,anim=False):
 bpy.ops.wm.read_factory_settings(use_empty=True)
 bpy.context.scene.render.fps=FPS
 assert bpy.ops.import_scene.fbx(filepath=str(REF/name),use_anim=anim,use_image_search=False)=={'FINISHED'}
 rig=get_rig()
 assert rig.name=='root' and len(rig.data.bones)==88,(rig.name,len(rig.data.bones))
 return rig
def bw(rig,name):return rig.matrix_world@rig.pose.bones[name].head
def bmat(rig,name):return rig.matrix_world@rig.pose.bones[name].matrix
def world_quat(rig,name):return bmat(rig,name).to_quaternion().normalized()
def framebasis(x,z):
 z=z.normalized();x=(x-z*x.dot(z)).normalized()
 y=z.cross(x).normalized();return Matrix((x,y,z)).transposed()
def set_world_rotation(rig,name,target):
 p=rig.pose.bones[name];old=world_quat(rig,name);d=old.inverted()@target
 p.rotation_quaternion=(p.rotation_quaternion @ d).normalized();update()
def rotate_axis(rig,name,axis,deg):
 p=rig.pose.bones[name];q=Quaternion(axis.normalized(),radians(deg));old=world_quat(rig,name)
 set_world_rotation(rig,name,(q@old).normalized())
def aim_joint(rig,parent,child,target):
 p=rig.pose.bones[parent];start=(bw(rig,child)-bw(rig,parent)).normalized();dest=target.normalized()
 delta=start.rotation_difference(dest)
 set_world_rotation(rig,parent,delta@world_quat(rig,parent))
def all_pose_reset(rig,base=None):
 for p in rig.pose.bones:
  p.rotation_mode='QUATERNION'
  if base and p.name in base:p.matrix_basis=base[p.name]
  else:
   p.location=(0,0,0);p.rotation_quaternion=(1,0,0,0);p.scale=(1,1,1)
  # UE ref scale remains 1 everywhere, even with idle retarget
  p.scale=(1,1,1)
 update()
def check_dirs(rig):
 assert (bw(rig,'ball_r')-bw(rig,'foot_r')).normalized().dot(F)>.7
 assert (bw(rig,'hand_r')-bw(rig,'hand_l')).normalized().dot(R)>.9
 assert (bw(rig,'head')-bw(rig,'pelvis')).normalized().dot(U)>.9
def socket_anatomy(rig,side):
 hx=f'hand_{side}';w=bw(rig,hx);k=bw(rig,f'middle_01_{side}')
 i=bw(rig,f'index_01_{side}');p=bw(rig,f'pinky_01_{side}')
 axes=framebasis(k-w,i-p)
 # Palm normal on the inward bending side is inferred from the native finger curvature.
 x,y,z=(axes.col[i].copy() for i in range(3))
 curv=[]
 for d in ('index','middle','ring','pinky'):
  a=bw(rig,f'{d}_01_{side}');b=bw(rig,f'{d}_02_{side}');c=bw(rig,f'{d}_03_{side}')
  curv.append(((c-b).normalized()-(b-a).normalized()).dot(y))
 inn=1 if sum(curv)>0 else -1
 # Handle lies across middle of palm just proximal to knuckles, toward curled digits.
 center=w+(k-w)*.68+y*(inn*.022)
 q=axes.to_quaternion().normalized(); handq=world_quat(rig,hx)
 offlocal=handq.inverted()@(center-w);qlocal=(handq.inverted()@q).normalized()
 return {'off':offlocal,'q':qlocal,'center':center,'axes':axes,'inward':inn,'wrist':w}
def source_socket_ref(rig):
 all_pose_reset(rig);check_dirs(rig)
 data={s:socket_anatomy(rig,s) for s in ('r','l')}
 return data
def ue_grip_contract(rig,sockets):
 g=sockets['r'];toUE=Matrix(((0,-1,0),(-1,0,0),(0,0,1)))
 # Independent UE CDO/ref-skeleton component transform, provided by UE integration subagent.
 hposUE=Vector((-47.768319,15.698805,104.466434))
 hrotUE=Quaternion((.608875,-.598460,-.009649,-.520600)).normalized()
 check=(toUE @ (g['wrist']*100.)-hposUE).length
 assert check<.006,('UE/Blender source conversion mismatch cm',check)
 targetpos=toUE@(g['center']*100.)
 gx=(toUE@g['axes'].col[0]).normalized()
 gz=(toUE@g['axes'].col[2]).normalized()
 # Tool head has symmetric +/-X; choose +X mapped palm-long and use right-handed rotator.
 desired=framebasis(gx,gz).to_quaternion()
 loc=hrotUE.inverted()@(targetpos-hposUE);q=(hrotUE.inverted()@desired).normalized()
 out={'parent_bone':'hand_r','location_cm':[float(v)for v in loc],'rotation_quat_xyzw':[q.x,q.y,q.z,q.w],
 'reference_wrist_component_cm':list(hposUE),'reference_grip_component_cm':list(targetpos),'right_palm_inward_sign':g['inward'],
 'socket_frame_in_ue_component':{'head_positive_x':list(gx),'shaft_positive_z':list(gz)},'first_person_camera_relative_cm':[-6.5,0,-162.5751],'first_person_camera_relative_yaw':-90,
 'left_hand_support_shaft_cm':17.0,'pickaxe_local_axes':'shaft +Z, head +/-X (mesh bounding-box verify after UE import)'}
 return out
def mesh_present(rig):
 return next(o for o in bpy.context.scene.objects if o.type=='MESH')
def protect(p):assert not p.exists(),f'Existing source not overwritten: {p}'
def export(rig,mesh,path,anim=False):
 protect(path)
 bpy.ops.object.select_all(action='DESELECT');rig.select_set(True);mesh.select_set(True);bpy.context.view_layer.objects.active=rig
 code=bpy.ops.export_scene.fbx(filepath=str(path),use_selection=True,object_types={'ARMATURE','MESH'},
  apply_unit_scale=True,apply_scale_options='FBX_SCALE_NONE',axis_forward='-X',axis_up='Z',primary_bone_axis='Y',secondary_bone_axis='X',
  add_leaf_bones=False,armature_nodetype='ROOT',use_armature_deform_only=False,use_mesh_modifiers=False,use_custom_props=False,
  bake_anim=anim,bake_anim_use_all_bones=True,bake_anim_use_nla_strips=False,bake_anim_use_all_actions=False,
  bake_anim_force_startend_keying=True,bake_anim_step=1.0,bake_anim_simplify_factor=0.0,path_mode='AUTO')
 assert code=={'FINISHED'} and path.stat().st_size>10000,(path,code)
 print('FBX_READY',path,path.stat().st_size,flush=True)
def get_idle_base(rig):
 refbones={b.name:b.matrix_local.copy() for b in rig.data.bones};old=set(bpy.data.objects)
 try:
  bpy.ops.import_scene.fbx(filepath=str(REF/'MM_Idle.fbx'),use_anim=True,use_image_search=False)
  new=set(bpy.data.objects)-old;ro=next(o for o in new if o.type=='ARMATURE')
  assert set(refbones)==set(x.name for x in ro.data.bones)
  err=max(max(abs(a-b)for ra,rb in zip(m,ro.data.bones[n].matrix_local)for a,b in zip(ra,rb)) for n,m in refbones.items())
  assert err<.02,err
  action=ro.animation_data.action;bpy.context.scene.frame_set(round(sum(action.frame_range)/2))
  base={p.name:p.matrix_basis.copy()for p in ro.pose.bones}
  # arms are authored from actual bind pose; use original lower body/torso idle only
  base={n:m for n,m in base.items() if not any(tok in n for tok in ('upperarm','lowerarm','clavicle','hand','thumb','index','middle','ring','pinky'))}
  for o in list(new):
   if o.name in bpy.data.objects:bpy.data.objects.remove(o,do_unlink=True)
  print('IDLE_SOURCE_REST_DIFF',err,'BASE_TRACKS',len(base),flush=True)
  return base
 except Exception as e:
  for o in list(set(bpy.data.objects)-old):bpy.data.objects.remove(o,do_unlink=True)
  print('IDLE_BASE_FALLBACK',str(e),flush=True);return None
def crop_fp(mesh):
 indices={g.index for g in mesh.vertex_groups if any(x in g.name for x in ('upperarm','lowerarm','clavicle','hand','thumb','index','middle','ring','pinky'))}
 weights={v.index:sum(g.weight for g in v.groups if g.group in indices)for v in mesh.data.vertices}
 bm=bmesh.new();bm.from_mesh(mesh.data);bm.verts.ensure_lookup_table()
 # Actual mesh includes torso/head/legs; cut cleanly along the shoulder skin blend.
 remove=[v for v in bm.verts if weights[v.index]<.29]
 bmesh.ops.delete(bm,geom=remove,context='VERTS')
 loose=[v for v in bm.verts if not v.link_faces]
 if loose:bmesh.ops.delete(bm,geom=loose,context='VERTS')
 bm.normal_update();bm.to_mesh(mesh.data);bm.free();mesh.data.update();mesh.name='SK_PlayerMiningArms'
 assert 5000<len(mesh.data.vertices)<30000,len(mesh.data.vertices)
 print('FP_MESH',len(mesh.data.vertices),'faces',len(mesh.data.polygons),'groups',len(mesh.vertex_groups),flush=True)
def distal_target(sockets,side,grip,axes):
 sock=sockets[side];q=axes.to_quaternion();handq=(q@sock['q'].inverted()).normalized()
 return grip-handq@sock['off'],handq
def local_grip_pose(rig,side,sock):
 q=world_quat(rig,'hand_'+side);return bw(rig,'hand_'+side)+q@sock['off'],(q@sock['q']).normalized()
def reach(rig,side):
 s=bw(rig,'upperarm_'+side);e=bw(rig,'lowerarm_'+side);w=bw(rig,'hand_'+side)
 return s,(e-s).length,(w-e).length
def solve_arm(rig,side,wrist,handq,grip_axis,normal_inward):
 s,a,b=reach(rig,side)
 u=wrist-s;d=u.length;u.normalize()
 assert .05<d<a+b+1e-4,(side,d,a+b)
 d=min(d,a+b-.002);aa=(a*a+d*d-b*b)/(2*d);h=math.sqrt(max(0.,a*a-aa*aa))
 pole=R*(1 if side=='r' else -1)-U*.95-F*.15
 pole=(pole-u*pole.dot(u)).normalized()
 elbow=s+u*aa+pole*h
 aim_joint(rig,'upperarm_'+side,'lowerarm_'+side,elbow-s)
 aim_joint(rig,'lowerarm_'+side,'hand_'+side,wrist-bw(rig,'lowerarm_'+side))
 set_world_rotation(rig,'hand_'+side,handq)
 missed=(bw(rig,'hand_'+side)-wrist).length
 assert missed<.0035,(side,missed)
 # Curl original segmented fingers around the shaft; retain all original twist and IK joints.
 for finger in ('index','middle','ring','pinky'):
  for k,angle in ((1,40),(2,60),(3,32)):
   rotate_axis(rig,f'{finger}_{k:02}_{side}',grip_axis,angle*normal_inward)
 # Thumbs fold slightly toward the side of the curled index; preserve thumb opposition.
 rotate_axis(rig,'thumb_01_'+side,grip_axis,15*normal_inward)
 rotate_axis(rig,'thumb_02_'+side,grip_axis,18*normal_inward)
def set_pose(rig,sockets,key,base=None):
 # grip point, shaft unit direction, head blade direction, upperbody twist degrees and lean
 p,g,blade,twist,lean=key
 all_pose_reset(rig,base)
 if base:
  for i in ('spine_03','spine_04','spine_05'):
   rotate_axis(rig,i,U,twist/3.)
   rotate_axis(rig,i,R,lean/3.)
 # Fixed shared grip frame across all 4 tools; allow a small visible left wrist angle while holding shaft.
 right_axes=framebasis(blade,g)
 left_axes=framebasis(blade,g)
 adjust=Vector((0,0,0))
 for it in range(18):
  changed=False
  for side,shift,axes in [('r',0.,right_axes),('l',.17,left_axes)]:
   wrist,handq=distal_target(sockets,side,p+adjust+g*shift,axes)
   s,a,b=reach(rig,side);v=wrist-s;d=v.length;limit=a+b-.020
   if d>limit:
    adjust-=v.normalized()*(d-limit);changed=True
  if not changed:break
 p=p+adjust
 for side,shift,axes in [('r',0.,right_axes),('l',.17,left_axes)]:
  grip=p+g*shift
  wrist,handq=distal_target(sockets,side,grip,axes)
  solve_arm(rig,side,wrist,handq,g,sockets[side]['inward'])
 # Physical attachment check on authored poses, independently tracing actual bone rotations.
 err=max((local_grip_pose(rig,s,sockets[s])[0]-(p+g*d)).length for s,d in [('r',0.),('l',.17)])
 assert err<.004,err
 return p,g,right_axes,err,adjust.length
def posekey(grip,shaft,blade,twist=0,lean=0):
 return (V(*grip),V(*shaft).normalized(),V(*blade).normalized(),twist,lean)
def pose_sequences(fp):
 if fp:
  ready=posekey((.263,.262,1.13),(.22,-.76,.61),(1.,.12,-.18))
  high=posekey((.12,.295,1.37),(.07,-.35,.93),(.98,.18,-.08))
  impact=posekey((.332,.165,1.21),(.59,-.44,.67),(.96,.06,-.28))
  follow=posekey((.28,.18,1.115),(.70,-.48,.53),(.9,.12,-.46))
  recover=posekey((.205,.235,1.14),(.39,-.71,.59),(.96,.10,-.18))
 else:
  ready=posekey((.245,.238,1.165),(.35,-.69,.64),(.95,.21,-.18))
  high=posekey((.08,.300,1.37),(.04,-.24,.97),(.98,.14,-.05),-7,-2)
  impact=posekey((.33,.145,1.20),(.64,-.42,.64),(.95,.08,-.26),5,2.5)
  follow=posekey((.285,.165,1.10),(.74,-.47,.49),(.95,.04,-.29),3,3)
  recover=posekey((.21,.22,1.13),(.43,-.67,.61),(.97,.13,-.14),-1,0)
 # First frame matches hold; impact at 0.166s, recovery complete at .5s.
 swing=[(1,ready),(4,high),(7,impact),(9,follow),(12,recover),(16,ready)]
 g=ready[1];x=ready[2];p=ready[0]
 mid=(p+V(.006,.005,.007),g,x,1.0 if not fp else 0,0.)
 idle=[(1,ready),(31,mid),(61,ready)]
 return idle,swing
def action_create(rig,sockets,keys,name,base):
 rig.animation_data_create();a=bpy.data.actions.new(name);a.use_fake_user=True;rig.animation_data.action=a
 scene=bpy.context.scene;scene.render.fps=FPS;scene.render.fps_base=1.
 prev={};qa=[]
 for f,k in keys:
  scene.frame_set(f)
  p,g,axes,error,adj=set_pose(rig,sockets,k,base)
  for bone in rig.pose.bones:
   q=bone.rotation_quaternion.copy()
   if bone.name in prev and prev[bone.name].dot(q)<0:q.negate();bone.rotation_quaternion=q
   prev[bone.name]=q.copy()
   bone.keyframe_insert('rotation_quaternion',frame=f,group=bone.name)
   bone.keyframe_insert('location',frame=f,group=bone.name)
   bone.keyframe_insert('scale',frame=f,group=bone.name)
  qa.append({'frame':f,'max_grip_error_mm':error*1000,'reach_adjust_cm':adj*100.,'grip':list(p),'shaft':list(g)})
 start,end=keys[0][0],keys[-1][0]
 a.use_frame_range=True;a.frame_start=start;a.frame_end=end
 for layer in a.layers:
  for strip in layer.strips:
   for bag in strip.channelbags:
    for fc in bag.fcurves:
     for k in fc.keyframe_points:
      k.interpolation='BEZIER';k.handle_left_type='AUTO_CLAMPED';k.handle_right_type='AUTO_CLAMPED'
 # Guarantee dual hands locked through the full swing, not just the authored key poses:
 # re-solve every inbetween based on interpolated handle transform.
 scene.frame_start=start;scene.frame_end=end
 if name.endswith('Swing'):
  # Evaluate handle position and shaft from actual right hand for smooth action.
  # Bake solved wrist/arms at every frame with left hand on the same moving shaft.
  sample=[]
  for f in range(start,end+1):
   scene.frame_set(f)
   rp,rq=local_grip_pose(rig,'r',sockets['r'])
   g=rq@Vector((0,0,1));blade=rq@Vector((1,0,0))
   # recompute IK at sampled interpolated tool location; keep original idle base and small spine rotations interpolated
   prevkey=next((j for j in range(len(keys)-1)if keys[j][0]<=f<=keys[j+1][0]),0)
   f0,k0=keys[prevkey];f1,k1=keys[prevkey+1];t=(f-f0)/max(1,f1-f0);t=t*t*(3.-2*t)
   twist=k0[3]*(1-t)+k1[3]*t;lean=k0[4]*(1-t)+k1[4]*t
   sample.append((f,(rp,g,blade,twist,lean)))
  # Replace sparse action by fully baked dense joint tracks, avoid alteration to previous action.
  baked=bpy.data.actions.new(name+'_Baked');baked.use_fake_user=True
  rig.animation_data.action=baked;prev={}
  for f,k in sample:
   scene.frame_set(f);p,g,axes,error,adj=set_pose(rig,sockets,k,base)
   for bone in rig.pose.bones:
    q=bone.rotation_quaternion.copy()
    if bone.name in prev and prev[bone.name].dot(q)<0:q.negate();bone.rotation_quaternion=q
    prev[bone.name]=q.copy()
    bone.keyframe_insert('rotation_quaternion',frame=f,group=bone.name);bone.keyframe_insert('location',frame=f,group=bone.name);bone.keyframe_insert('scale',frame=f,group=bone.name)
  bpy.data.actions.remove(a);a=baked;a.name=name
  a.use_frame_range=True;a.frame_start=start;a.frame_end=end
 scene.frame_set(start);print('ACTION_QA',name,json.dumps(qa),flush=True)
 return a,qa
def main():
 # Create an independently roundtrippable static reference calculated by the same importer/exporter.
 rig=import_ref('SKM_Manny_Simple.fbx');mesh=mesh_present(rig);sockets=source_socket_ref(rig)
 contract=ue_grip_contract(rig,sockets);p=OUT/'GripContract.json';protect(p);p.write_text(json.dumps(contract,indent=2),encoding='utf-8')
 print('GRIP_CONTRACT',json.dumps(contract),flush=True)
 export(rig,mesh,OUT/'SK_PlayerMiningReference.fbx')
 base=get_idle_base(rig)
 # Preserve base rig hierarchy, original mesh data and references; source remains untouched.
 specs={}
 for fp in (False,True):
  if fp:
   rig=import_ref('SKM_Manny_Simple.fbx');mesh=mesh_present(rig);sockets=source_socket_ref(rig);crop_fp(mesh)
   export(rig,mesh,OUT/'SK_PlayerMiningArms.fbx')
  else:
   all_pose_reset(rig)
  view='FP' if fp else 'TP';base_pose=None if fp else base
  idle,swing=pose_sequences(fp)
  acts=[]
  for suffix,keys in [('Idle',idle),('Swing',swing)]:
   name='AN_Pickaxe_'+view+'_'+suffix
   act,qa=action_create(rig,sockets,keys,name,base_pose)
   export(rig,mesh,OUT/(name+'.fbx'),True)
   specs[name]={'keys':[keys[0][0],keys[-1][0]],'duration_sec':(keys[-1][0]-keys[0][0])/FPS,'fps':FPS,'max_key_grip_error_mm':max(x['max_grip_error_mm']for x in qa),'loop':suffix=='Idle','impact_sec':.2 if suffix=='Swing' else None}
   acts.append(act)
  rig.animation_data.action=acts[0];bpy.context.scene.frame_start=1;bpy.context.scene.frame_end=61;bpy.context.scene.frame_set(1)
  p=OUT/('PlayerMining_'+view+'.blend');protect(p);assert bpy.ops.wm.save_as_mainfile(filepath=str(p),compress=True)=={'FINISHED'}
  print('BLEND_READY',p,flush=True)
 p=OUT/'PlayerMiningManifest.json';protect(p);p.write_text(json.dumps(specs,indent=2),encoding='utf-8')
 print('ALL_ASSETS_READY',str(OUT),flush=True)
main()

