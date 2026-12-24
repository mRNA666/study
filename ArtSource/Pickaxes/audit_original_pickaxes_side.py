import bpy, json
from pathlib import Path
from mathutils import Vector
r=Path(r'E:\UEProjects\study\ArtSource\Pickaxes')
out=r/'ReferenceAuditSide';out.mkdir(exist_ok=True)
report={}
for path in sorted((r/'References').glob('SM_Pickaxe*.fbx')):
    bpy.ops.wm.read_factory_settings(use_empty=True);s=bpy.context.scene;s.unit_settings.system='METRIC';s.unit_settings.scale_length=1.0
    bpy.ops.import_scene.fbx(filepath=str(path));mesh=[o for o in s.objects if o.type=='MESH'][0]
    vs=[mesh.matrix_world@v.co for v in mesh.data.vertices]
    mn=[min(v[i] for v in vs) for i in range(3)];mx=[max(v[i] for v in vs) for i in range(3)]
    mats=[]
    for m in mesh.data.materials:
        d={'name':m.name}
        if m.use_nodes:
            p=next((q for q in m.node_tree.nodes if q.type=='BSDF_PRINCIPLED'),None)
            if p:d.update(color=list(p.inputs['Base Color'].default_value),metal=p.inputs['Metallic'].default_value,rough=p.inputs['Roughness'].default_value)
        d['diffuse']=list(m.diffuse_color); mats.append(d)
    report[path.stem]={'min':mn,'max':mx,'dimensions':[b-a for a,b in zip(mn,mx)],'mats':mats}
    center=Vector([(a+b)*.5 for a,b in zip(mn,mx)])
    s.render.engine='BLENDER_WORKBENCH';d=s.display.shading;d.light='STUDIO';d.color_type='MATERIAL';d.show_cavity=True;d.cavity_type='WORLD';d.background_type='WORLD'
    if not s.world:s.world=bpy.data.worlds.new('Neutral')
    s.world.color=(.15,.15,.15)
    bpy.ops.object.camera_add(location=center+Vector((4,-.5,.6)));c=bpy.context.object;c.rotation_euler=(center-c.location).to_track_quat('-Z','Y').to_euler();c.data.type='ORTHO';c.data.ortho_scale=max(b-a for a,b in zip(mn,mx))*1.22;s.camera=c
    s.render.resolution_x=500;s.render.resolution_y=500;s.render.resolution_percentage=100
    s.render.filepath=str(out/(path.stem+'.png'));bpy.ops.render.render(write_still=True)
print('REFERENCE '+json.dumps(report),flush=True)
with (out/'reference.json').open('w',encoding='utf-8') as f:json.dump(report,f,indent=2)
