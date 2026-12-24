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
def qa_render(name,rig,mesh,frame,sockets,camera=None):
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
  cam.location=V(*camera);cam.rotation_euler=F.to_track_quat('-Z','Y').to_euler();camd.type='PERSP';camd.sensor_width=32;camd.lens=22.85;camd.clip_start=.015
  scene.render.resolution_x=800;scene.render.resolution_y=450
 else:
  cam.location=V(3.1,2.7,1.75);cam.rotation_euler=(Vector((0,0,.97))-cam.location).to_track_quat('-Z','Y').to_euler();camd.type='ORTHO';camd.ortho_scale=2.28
  scene.render.resolution_x=560;scene.render.resolution_y=620
 scene.render.resolution_percentage=100;scene.render.image_settings.file_format='PNG';scene.render.filepath=str(OUT/(name+f'_QA{frame}.png'))
 bpy.ops.render.render(write_still=True)
 for o in set(bpy.data.objects)-old:bpy.data.objects.remove(o,do_unlink=True)
 # if camera removed, scene.camera resets
def calibrate():
 rig=read(SRC/'SKM_Manny_Simple.fbx',False);all_pose_reset(rig);sockets=source_socket_ref(rig)
 rig=read(OUT/'AN_Pickaxe_FP_Swing.fbx',True);mesh=mesh_present(rig)
 first=round(rig.animation_data.action.frame_range[0])
 for tag,cam in [('A',(-.35,-.06,1.38)),('B',(-.40,-.08,1.42)),('C',(-.45,-.05,1.46)),('D',(-.42,-.13,1.43)),('E',(-.55,-.10,1.45))]:
  for f in (first,first+3,first+6):
   qa_render('AN_Pickaxe_FP_Calib'+tag,rig,mesh,f,sockets,cam)
calibrate()
