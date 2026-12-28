"""Render the shipped miner in third-person crouch poses with the real handheld T1 pickaxe."""
import bpy
from pathlib import Path
from mathutils import Matrix,Vector
proj=Path(bpy.data.filepath).resolve().parents[2]
src=proj/'ArtSource/Pickaxes/PlayerMining';dest=proj/'Saved/CrouchVoice_20261227'
lib=(src/'author_player_mining.py').read_text('utf-8-sig');exec(compile(lib[:lib.rfind('main()')],'mining_source_helpers','exec'),globals())
sc=bpy.data.scenes['04   |   UE skin'];bpy.context.window.scene=sc
rig=bpy.data.objects['root'];m=bpy.data.objects['SK_PlayerMiner']
for o in sc.objects:
 if o.type=='MESH' and o!=m:o.hide_render=True
ref=source_socket_ref(rig)
with bpy.data.libraries.load(str(src/'Crouch/PlayerMining_TP_Crouch.blend')) as (a,b):b.actions=[x for x in a.actions if x.startswith('AN_Pickaxe_TP_Crouch')]
old=set(bpy.data.objects)
bpy.ops.import_scene.fbx(filepath=str(proj/'ArtSource/Pickaxes/Optimized/SM_Pickaxe_T1_Iron/SM_Pickaxe_T1_Iron.fbx'),use_anim=False,use_image_search=False)
pick=[o for o in set(bpy.data.objects)-old if o.type=='MESH'];assert pick
trans={o:o.matrix_world.copy() for o in pick}
for o in pick:
 d=o.data;attr=d.color_attributes.active_color or d.color_attributes.new(name='StudioMaterial',type='BYTE_COLOR',domain='CORNER')
 if attr.name=='StudioMaterial':
  for pol in d.polygons:
   material=d.materials[pol.material_index] if d.materials else None
   color=material.diffuse_color[:] if material else (.24,.22,.17,1)
   for i in pol.loop_indices:attr.data[i].color=color
 d.color_attributes.active_color=attr
sc.render.engine='BLENDER_WORKBENCH';sh=sc.display.shading;sh.color_type='VERTEX';sh.light='STUDIO';sh.background_type='WORLD';sh.show_shadows=True;sh.show_cavity=False;sc.view_settings.view_transform='Standard'
sc.world=bpy.data.worlds.new('Miner editorial background');sc.world.color=(.13,.14,.155)
c=sc.camera;c.data.type='ORTHO';c.data.ortho_scale=1.68
sc.render.resolution_x=720;sc.render.resolution_y=640;sc.render.resolution_percentage=100;sc.render.image_settings.file_format='PNG'
rig.animation_data_create()
for mode,f,angle,name in [('Idle',1,(-3.0,2.8,1.25),'kneel-front'),('Idle',1,(.18,4.,1.06),'kneel-side'),('WalkFwd',19,(-3.0,2.8,1.25),'walk-front'),('WalkFwd',9,(.18,4.,1.06),'walk-side'),('WalkRight',15,(-4.,1.0,1.20),'strafe'),('Swing',6,(-2.8,3.5,1.4),'mine')]:
 rig.animation_data.action=bpy.data.actions['AN_Pickaxe_TP_Crouch'+mode];sc.frame_set(f);bpy.context.view_layer.update()
 grip,q=local_grip_pose(rig,'r',ref['r'])
 for o in pick:o.matrix_world=Matrix.Translation(grip)@q.to_matrix().to_4x4()@Matrix.Scale(.72,4)@trans[o]
 c.location=angle;c.rotation_euler=(Vector((0.,0.,.59))-c.location).to_track_quat('-Z','Y').to_euler()
 bpy.context.view_layer.update();sc.render.filepath=str(dest/('MinerCrouch-'+name+'.png'));bpy.ops.render.render(write_still=True)




