"""Editorial inspection of final skinned surface in the immutable miner source."""
import bpy,math,json,numpy as np
from pathlib import Path
from mathutils import Vector
from array import array
root=Path(bpy.data.filepath).resolve().parents[2];out=root/'Saved/CrouchVoice_20261227';scale=.942576
src=root/'ArtSource/Pickaxes/PlayerMining/Crouch/PlayerMining_TP_Crouch.blend'
s=bpy.data.scenes['04   |   UE skin'];bpy.context.window.scene=s;rig=bpy.data.objects['root'];mesh=bpy.data.objects['SK_PlayerMiner']
with bpy.data.libraries.load(str(src)) as (a,b):b.actions=[x for x in a.actions if x.startswith('AN_Pickaxe_TP_Crouch')]
s.render.engine='BLENDER_WORKBENCH';s.display.shading.color_type='VERTEX';s.display.shading.light='STUDIO';s.display.shading.background_type='WORLD';s.display.shading.show_cavity=False;s.display.shading.show_shadows=True;s.view_settings.view_transform='Standard'
s.render.resolution_x=576;s.render.resolution_y=512;s.render.resolution_percentage=100;s.render.image_settings.file_format='PNG'
for o in s.objects:
 if o.type=='MESH' and o!=mesh:o.hide_render=True
c=s.camera;c.data.type='ORTHO';c.data.ortho_scale=1.58
rig.animation_data_create()
basis=np.array(mesh.matrix_world,dtype=np.float32)
ftidx={}
for sd in ['l','r']:
 groups={g.index for g in mesh.vertex_groups if g.name in ['foot_'+sd,'ball_'+sd]}
 ftidx[sd]=np.array([v.index for v in mesh.data.vertices if sum(g.weight for g in v.groups if g.group in groups)>.75])
renders={'Idle':[(1,(-3.4,2.2,1.14),'idle'),(1,(0.,-4.,.88),'side')],'WalkFwd':[(19,(-3.4,-2.,1.1),'walk')],'Swing':[(6,(-2.8,-2.4,1.3),'strike')]}
summary={}
for ac in list(bpy.data.actions):
 if not ac.name.startswith('AN_Pickaxe_TP_Crouch'):continue
 tag=ac.name.split('Crouch')[-1];rig.animation_data.action=ac
 vals=[];stance=[]
 for f in range(1,round(ac.frame_range[1])+1):
  s.frame_set(f);bpy.context.view_layer.update()
  deps=bpy.context.evaluated_depsgraph_get();me=mesh.evaluated_get(deps).data;coords=np.empty(len(me.vertices)*3,dtype=np.float32);me.vertices.foreach_get('co',coords);coords=coords.reshape((-1,3))
  zz=(coords@basis[2,:3]+basis[2,3])*100*scale
  feet=[float(zz[ids].min()) for ids in (ftidx['l'],ftidx['r'])]
  vals.append([f,round(float(zz.min()),3),round(float(zz.max()),3),*[round(i,3)for i in feet]])
  stance.append(min(feet))
 for f,cam,which in renders.get(tag,[]):
  s.frame_set(f);bpy.context.view_layer.update();c.location=cam;c.rotation_euler=(Vector((0.,0.,.60))-c.location).to_track_quat('-Z','Y').to_euler();s.render.filepath=str(out/('Crouch-'+which+'.png'));bpy.ops.render.render(write_still=True)
 summary[tag]={'frames':len(vals),'lowest_skin_cm':min(row[1] for row in vals),'highest_skin_cm':max(row[2] for row in vals),'max_higher_of_standing_sole_minima_cm':max(stance),'samples_frame_min_max_leftsole_rightsole_cm':vals}
 print('CROUCH_SKINNED',tag,min(row[1] for row in vals),max(row[2] for row in vals),max(stance),flush=True)
(out/'CrouchMinerSkinSurface.json').write_text(json.dumps(summary,indent=1),encoding='utf8')


