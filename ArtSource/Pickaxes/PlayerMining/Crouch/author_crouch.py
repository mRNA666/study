"""Author six root-locked crouched actions on the existing Manny hand-held mining rig.
Run in background with OneHandV2/PlayerMining_TP.blend open. Only writes new sources here."""
import bpy,math,json,sys
from pathlib import Path
from mathutils import Matrix,Vector,Quaternion
from math import pi,cos,sin,sqrt
proj=Path(bpy.data.filepath).resolve().parents[4]
base=proj/'ArtSource/Pickaxes/PlayerMining'
out=base/'Crouch'
OUTDIR=out
prior=(base/'author_player_mining.py').read_text(encoding='utf8')
exec(compile(prior[:prior.rfind('main()')],str(base/'author_player_mining.py'),'exec'))
s=bpy.context.scene
rig=get_rig()
s.render.fps=30
rig.animation_data_create()
bones=list(rig.pose.bones)
idle=bpy.data.actions['AN_Pickaxe_TP_Idle'];swing=bpy.data.actions['AN_Pickaxe_TP_Swing']
idle.use_fake_user=True;swing.use_fake_user=True
specs=[('Idle',60,None,0.),('Swing',12,None,0.),('WalkFwd',24,F,.213),('WalkBack',24,-F,.180),('WalkLeft',18,-R,.140),('WalkRight',18,R,.140)]
names=[]
summary={}
def key_frames(tag,N):
 return list(range(1,N+2,1 if tag=='Swing' else (1 if tag.startswith('Walk') else 5)))
def sample_src(ac,fr):
 rig.animation_data.action=ac;s.frame_set(fr);update()
 return {p.name:p.matrix_basis.copy() for p in bones}
def step(phase):
 phase=phase%1.
 if phase<.5:return 1.-4.*phase,0.
 t=(phase-.5)*2.
 # smooth toe-off / heelstrike transition; x velocity continuous at stance transition.
 return -1.+2.*t-sin(2*pi*t)*2/pi,sin(pi*t)**2
def solve_leg(sd,goal,q,a,b):
 hip=bw(rig,'thigh_'+sd);u=goal-hip;d=u.length;u.normalize()
 if not (0.02 < d < a+b): raise RuntimeError(('unreachable',sd,d,a+b))
 outward=1. if sd=='r' else -1.
 pole=F+R*(outward*.30)
 pole=(pole-u*pole.dot(u)).normalized()
 x=(a*a+d*d-b*b)/(2*d)
 k=hip+u*x+pole*sqrt(max(0.,a*a-x*x))
 aim_joint(rig,'thigh_'+sd,'calf_'+sd,k-hip)
 aim_joint(rig,'calf_'+sd,'foot_'+sd,goal-bw(rig,'calf_'+sd))
 set_world_rotation(rig,'foot_'+sd,q)
 return (bw(rig,'foot_'+sd)-goal).length
def lift_clear_hand(sd,offset):
 # Retain the exact existing palm orientation/finger curl but clear the moving knee.
 # Solve in 3d at the shoulder/elbow; the empty hand balances the body independently.
 sh=bw(rig,'upperarm_'+sd);el=bw(rig,'lowerarm_'+sd);wr=bw(rig,'hand_'+sd)
 q=world_quat(rig,'hand_'+sd);goal=wr+offset;a=(sh-el).length;b=(el-wr).length
 u=(goal-sh).normalized();d=min((goal-sh).length,a+b-.01);goal=sh+u*d
 outward=1. if sd=='r' else -1.
 prev=el-sh;prev-=u*prev.dot(u)
 prefer=R*outward-F*.35-U*.15;prefer-=u*prefer.dot(u)
 pole=(prev.normalized()*.48+prefer.normalized()*.52).normalized()
 x=(a*a+d*d-b*b)/(2*d)
 bend=sh+u*x+pole*sqrt(max(0.,a*a-x*x))
 aim_joint(rig,'upperarm_'+sd,'lowerarm_'+sd,bend-sh)
 aim_joint(rig,'lowerarm_'+sd,'hand_'+sd,goal-bw(rig,'lowerarm_'+sd))
 set_world_rotation(rig,'hand_'+sd,q)
def posekey(rec,previous,frame):
 for p in bones:
  loc,rot,sc=rec[p.name]
  if p.name in previous and previous[p.name].dot(rot)<0:rot.negate()
  previous[p.name]=rot.copy()
  p.rotation_mode='QUATERNION';p.location=loc;p.rotation_quaternion=rot;p.scale=sc
  p.keyframe_insert(data_path='location',frame=frame,group=p.name)
  p.keyframe_insert(data_path='rotation_quaternion',frame=frame,group=p.name)
  p.keyframe_insert(data_path='scale',frame=frame,group=p.name)
s.frame_set(1)
sourcecache={}
for tag,N,dir,extent in specs:
 # control-to-control mining swing retained exactly; common first/last crouch posture.
 fs=key_frames(tag,N)
 bases={f:sample_src(swing if tag=='Swing' else idle, f if tag=='Swing' else (1 if dir is not None else f)) for f in fs}
 rig.animation_data.action=None
 records={};errs=[];measure=[]
 for f in fs:
  t=(f-1)/N; aphase=2*pi*t
  s.frame_set(f);all_pose_reset(rig,bases[f])
  legs={}
  for sd in ('l','r'):
   h=bw(rig,'thigh_'+sd);k=bw(rig,'calf_'+sd);e=bw(rig,'foot_'+sd)
   legs[sd]=(e.copy(),world_quat(rig,'foot_'+sd),(h-k).length,(k-e).length)
  delta=-F*(.245 if dir is not None else .220)-U*(.558+(.010*(1-cos(2*aphase)) if dir is not None else 0.))
  if dir is not None:delta+=R*(.023*sin(aphase))
  p=rig.pose.bones['pelvis']
  relative=rig.matrix_world.inverted_safe().to_3x3()@delta
  pm=p.matrix.copy();pm.translation+=relative;p.matrix=pm;update()
  rotate_axis(rig,'spine_01',R,-15.)
  rotate_axis(rig,'spine_03',R,-4.)
  rotate_axis(rig,'neck_01',R,7.)
  if dir is not None:rotate_axis(rig,'spine_03',U,3.*sin(aphase))
  for sd in ('l','r'):
   outward=1. if sd=='r' else -1.
   e,q,a,b=legs[sd]
   goal=e+R*(outward*(.104 if tag in ('WalkLeft','WalkRight') else .040))
   if dir is not None:
    offset,lift=step(t+(0.5 if sd=='r' else 0.))
    # Flat boots on contact; swing foot is raised only while unloaded.
    goal+=dir*(extent*offset)+U*(.057*lift)
   errs.append(solve_leg(sd,goal,q,a,b))
  lift_clear_hand('r',F*.100+R*.085+U*.20)
  lift_clear_hand('l',F*.11-R*.09+U*.225)
  measure.append([f,*[round(bw(rig,n).z,4) for n in ('head','pelvis','foot_l','foot_r')]])
  records[f]={p.name:tuple(v.copy() for v in p.matrix_basis.decompose()) for p in bones}
 name='AN_Pickaxe_TP_Crouch'+tag;names.append(name)
 ac=bpy.data.actions.new(name);ac.use_fake_user=True;rig.animation_data.action=ac
 prev={}
 for fr,rec in records.items():posekey(rec,prev,fr)
 # Use linear samples, no Bezier overshoot through the ground.
 for layer in ac.layers:
  for strip in layer.strips:
   bag=strip.channelbag(rig.animation_data.action_slot)
   if bag:
    for fc in bag.fcurves:
     for k in fc.keyframe_points:k.interpolation='LINEAR'
 s.frame_start=1;s.frame_end=N+1;s.frame_set(1);update()
 # Export armature only: importer is pointed at the existing Unreal SK_Mannequin.
 path=out/(name+'.fbx')
 if path.exists() and '--replace-generated' not in sys.argv: raise RuntimeError('Existing asset not overwritten: '+str(path))
 bpy.ops.object.select_all(action='DESELECT');rig.select_set(True);bpy.context.view_layer.objects.active=rig
 rs=bpy.ops.export_scene.fbx(filepath=str(path),use_selection=True,object_types={'ARMATURE'},
   apply_unit_scale=True,apply_scale_options='FBX_SCALE_NONE',axis_forward='-X',axis_up='Z',primary_bone_axis='Y',secondary_bone_axis='X',add_leaf_bones=False,armature_nodetype='ROOT',use_armature_deform_only=False,use_mesh_modifiers=False,use_custom_props=False,bake_anim=True,bake_anim_use_all_bones=True,bake_anim_use_nla_strips=False,bake_anim_use_all_actions=False,bake_anim_force_startend_keying=True,bake_anim_step=1.0,bake_anim_simplify_factor=0.,path_mode='AUTO')
 assert rs=={'FINISHED'} and max(errs)<.003 and path.stat().st_size>10000,(rs,max(errs))
 summary[name]={'seconds':N/30,'max_contact_constraint_err_m':max(errs),'head_pelvis_ankles_m':measure,'neutral_ground_speed_cm_s': round(4*extent*.942576*100/(N/30),1) if dir is not None else 0}
 print('AUTHORED',name,summary[name]['max_contact_constraint_err_m'],path.stat().st_size,flush=True)
rig.animation_data.action=bpy.data.actions[names[0]];s.frame_start=1;s.frame_end=61;s.frame_set(1);update()
save=out/'PlayerMining_TP_Crouch.blend'
assert not save.exists() or '--replace-generated' in sys.argv
bpy.context.preferences.filepaths.save_version=0
bpy.ops.wm.save_as_mainfile(filepath=str(save),compress=True)
(out/'CrouchAuthoring.json').write_text(json.dumps(summary,indent=1),encoding='utf8')
print('CROUCH_CONSTRUCTION_DONE',len(names),flush=True)


