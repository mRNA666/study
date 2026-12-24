import bpy,bmesh,math,json
from pathlib import Path
from mathutils import Vector,Matrix,Quaternion
ROOT=Path(r'E:\UEProjects\study\ArtSource\Pickaxes\PlayerMining')
SOURCE=(ROOT/'author_player_mining.py').read_text('utf-8-sig')
# Reuse the exact known-good UE Manny FBX importer/exporter and real hand anatomy contract.
exec(compile(SOURCE[:SOURCE.rfind('main()')],'player_mining_common.py','exec'),globals())
OUT=ROOT/'OneHandV2';OUT.mkdir(exist_ok=True)
PICK_SCALE=.72
# 72% grip diameter: curl the digits slightly tighter without moving the palm attachment.
solve_src=SOURCE[SOURCE.index('def solve_arm('):SOURCE.index('def set_pose(',SOURCE.index('def solve_arm('))]
solve_src=solve_src.replace('((1,40),(2,60),(3,32))','((1,47),(2,71),(3,39))').replace('grip_axis,15*normal_inward','grip_axis,23*normal_inward').replace('grip_axis,18*normal_inward','grip_axis,27*normal_inward')
exec(compile(solve_src,'small_pick_grip.py','exec'),globals())
def set_pose(rig,sockets,key,base=None):
 p,g,blade,twist,lean=key
 all_pose_reset(rig,base)
 if base:
  for i in ('spine_03','spine_04','spine_05'):
   rotate_axis(rig,i,U,twist/3.)
   rotate_axis(rig,i,R,lean/3.)
 # Left arm is never attached, never targets the tool, and remains in a natural low stance.
 aim_joint(rig,'upperarm_l','lowerarm_l',V(.055,-.23,-.971))
 aim_joint(rig,'lowerarm_l','hand_l',V(.10,-.045,-.994))
 aim_joint(rig,'hand_l','middle_01_l',V(.18,-.04,-.983))
 right_axes=framebasis(blade,g)
 adjust=Vector((0,0,0))
 for it in range(6):
  wrist,handq=distal_target(sockets,'r',p+adjust,right_axes);s,a,b=reach(rig,'r')
  v=wrist-s;d=v.length;limit=a+b-.016
  if d<=limit:break
  adjust-=v.normalized()*(d-limit)
 p=p+adjust
 wrist,handq=distal_target(sockets,'r',p,right_axes)
 solve_arm(rig,'r',wrist,handq,g,sockets['r']['inward'])
 rp,rq=local_grip_pose(rig,'r',sockets['r']);err=(rp-p).length
 assert err<.0035,err
 # Right palm stays at pivot; left hand is not constrained to the shaft.
 return p,g,right_axes,err,adjust.length
def pose_sequences(fp):
 if fp:
  ready=posekey((.34,.245,1.245),(.57,.055,.82),(.95,.07,-.20))
  prepare=posekey((.235,.299,1.305),(.29,.18,.94),(.97,.12,-.04))
  strike=posekey((.398,.157,1.270),(.86,-.31,.405),(.96,.13,-.30))
  through=posekey((.342,.190,1.188),(.91,-.17,.37),(.93,.04,-.34))
  recover=posekey((.32,.242,1.228),(.70,.025,.71),(.98,.06,-.19))
 else:
  ready=posekey((.19,.300,1.105),(.47,.06,.88),(.97,.13,-.20))
  prepare=posekey((.085,.340,1.290),(.11,.18,.977),(.97,.10,-.04),-4.,-1.)
  strike=posekey((.393,.234,1.235),(.80,-.23,.55),(.97,.06,-.24),4.0,1.5)
  through=posekey((.32,.25,1.085),(.87,-.10,.485),(.95,.07,-.30),2.0,2.0)
  recover=posekey((.19,.295,1.098),(.60,.045,.799),(.98,.06,-.15),-.5,0.)
 # Single short wrist/forearm flick (15-degree-ish initial pull-back), one strike, one return.
 # 13 samples @30fps = 0.4s including matching grip start/end.
 swing=[(1,ready),(3,prepare),(6,strike),(8,through),(11,recover),(13,ready)]
 p,g,x,_,_=ready
 mid=(p+V(.004,.003,.005),g,x,0.,0.)
 idle=[(1,ready),(31,mid),(61,ready)]
 return idle,swing
def crop_fp(mesh):
 # Only right forearm and hand deform regions; no left arm, clavicle, shoulder shell or torso.
 indices={g.index for g in mesh.vertex_groups if g.name.endswith('_r') and any(t in g.name for t in ('lowerarm','hand','thumb','index','middle','ring','pinky'))}
 weights={v.index:sum(g.weight for g in v.groups if g.group in indices)for v in mesh.data.vertices}
 bm=bmesh.new();bm.from_mesh(mesh.data);bm.verts.ensure_lookup_table()
 remove=[v for v in bm.verts if weights[v.index]<.41]
 bmesh.ops.delete(bm,geom=remove,context='VERTS')
 loose=[v for v in bm.verts if not v.link_faces]
 if loose:bmesh.ops.delete(bm,geom=loose,context='VERTS')
 bm.normal_update();bm.to_mesh(mesh.data);bm.free();mesh.data.update();mesh.name='SK_PlayerMiningArms'
 assert 2000<len(mesh.data.vertices)<12000,len(mesh.data.vertices)
 print('RIGHT_FOREARM_MESH',len(mesh.data.vertices),'faces',len(mesh.data.polygons),'groups',len(mesh.vertex_groups),flush=True)
def main_onehand():
 rig=import_ref('SKM_Manny_Simple.fbx');mesh=mesh_present(rig);sockets=source_socket_ref(rig)
 contract=ue_grip_contract(rig,sockets);contract['first_person_camera_relative_cm']=[16.0,2.5,-142.0]
 contract.pop('left_hand_support_shaft_cm',None)
 contract.update({'right_hand_only':True,'tool_scale':PICK_SCALE,'strike_count_per_clip':1,'swing_duration_sec':.4,'impact_sec':5/30.,'pickaxe_ue_head_axis':'Y, adjust previous quaternion by local Z +90° per actual UE import'})
 p=OUT/'GripContract.json';protect(p);p.write_text(json.dumps(contract,indent=2),encoding='utf-8')
 print('GRIP_CONTRACT',json.dumps(contract),flush=True)
 base=get_idle_base(rig)
 specs={}
 for fp in (False,True):
  if fp:
   rig=import_ref('SKM_Manny_Simple.fbx');mesh=mesh_present(rig);sockets=source_socket_ref(rig);crop_fp(mesh)
   export(rig,mesh,OUT/'SK_PlayerMiningArms.fbx')
  else:all_pose_reset(rig)
  view='FP' if fp else 'TP';base_pose=None if fp else base
  idle,swing=pose_sequences(fp);acts=[]
  for suffix,keys in [('Idle',idle),('Swing',swing)]:
   name='AN_Pickaxe_'+view+'_'+suffix
   act,qa=action_create(rig,sockets,keys,name,base_pose)
   export(rig,mesh,OUT/(name+'.fbx'),True)
   specs[name]={'keys':[keys[0][0],keys[-1][0]],'duration_sec':(keys[-1][0]-keys[0][0])/FPS,'fps':FPS,'max_right_grip_error_mm':max(x['max_grip_error_mm']for x in qa),'loop':suffix=='Idle','impact_sec':5/30. if suffix=='Swing' else None,'strikes':1 if suffix=='Swing' else 0,'hand':'right only'}
   acts.append(act)
  rig.animation_data.action=acts[0];bpy.context.scene.frame_start=1;bpy.context.scene.frame_end=61;bpy.context.scene.frame_set(1)
  p=OUT/('PlayerMining_'+view+'.blend');protect(p);assert bpy.ops.wm.save_as_mainfile(filepath=str(p),compress=True)=={'FINISHED'}
  print('BLEND_READY',p,flush=True)
 p=OUT/'PlayerMiningManifest.json';protect(p);p.write_text(json.dumps(specs,indent=2),encoding='utf-8')
 print('ALL_ONE_HAND_ASSETS_READY',str(OUT),flush=True)
main_onehand()

