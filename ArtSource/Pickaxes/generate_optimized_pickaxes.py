import bpy, math, json, sys, random
from pathlib import Path
from mathutils import Vector
from math import sin,cos,pi
root=Path(r'E:\UEProjects\study\ArtSource\Pickaxes')
asset_cases=['T1_Iron','T2_Steel','T3_Alloy','T4_Diamond']
def parse(t):
    if isinstance(t,str):return tuple(((int(t[i:i+2],16)/255+.055)/1.055)**2.4 if int(t[i:i+2],16)>10 else int(t[i:i+2],16)/255/12.92 for i in (0,2,4))
config=[
    {'metal':('42484a',.82,.51),'edge':('949c9d',.92,.36),'wood':('775135',0,.74),'grain':('503722',0,.78),'grip':('4b382b',0,.70),'accent':('af8540',.63,.52),'bolt':('746a54',.83,.45)},
    {'metal':('7c8d9a',.84,.37),'edge':('c3c7c7',.92,.30),'wood':('624630',0,.65),'grain':('3b2c25',0,.77),'grip':('443f3a',0,.68),'accent':('c39b48',.60,.43),'bolt':('929ba1',.86,.38)},
    {'metal':('4b575e',.88,.32),'edge':('a6b1b9',.92,.31),'wood':('4d5757',.35,.53),'grain':('2e383a',.31,.70),'grip':('33383a',0,.69),'accent':('d3ae48',.65,.38),'bolt':('808c9a',.87,.32)},
    {'metal':('445d69',.88,.31),'edge':('b3d1d5',.92,.26),'wood':('42504e',.30,.57),'grain':('28383c',.43,.68),'grip':('304246',0,.68),'accent':('a78943',.68,.42),'bolt':('839da4',.83,.31),'crystal':('69d4e2',.52,.24),'crystal_dark':('3d8798',.61,.35),'crystal_lite':('b6edf1',.42,.26)}
]
def generate(level,dimensions):
    name='SM_Pickaxe_'+asset_cases[level]
    directory=root/'Optimized'/name
    if directory.exists():raise RuntimeError('Already exists, preserving existing file: '+str(directory))
    directory.mkdir(parents=True,exist_ok=False)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene=bpy.context.scene;scene.unit_settings.system='METRIC';scene.unit_settings.scale_length=1.0
    parts=[]; mats={};mt=[]
    for role,(color,metal,rough) in config[level].items():
        m=bpy.data.materials.new('M_Pickaxe_'+asset_cases[level]+'_'+role)
        rgb=parse(color);m.diffuse_color=(*rgb,1)
        m.use_nodes=True;p=m.node_tree.nodes.get('Principled BSDF')
        p.inputs['Base Color'].default_value=(*rgb,1);p.inputs['Metallic'].default_value=metal;p.inputs['Roughness'].default_value=rough
        mats[role]=m;mt.append({'name':m.name,'base_color_hex':color,'base_color_linear':list(rgb),'metallic':metal,'roughness':rough})
    # All geometry is authored in a common grip-centric coordinate system, transformed to the chosen shared scale only at export.
    def keep(o,n,k,smooth=False):
        o.name=n;o.data.materials.append(mats[k])
        if o.type=='MESH' and smooth:
            for p in o.data.polygons:p.use_smooth=True
        parts.append(o);return o
    def mesh_obj(n,v,f,k,smooth=False):
        m=bpy.data.meshes.new(n);m.from_pydata(v,[],f);m.update()
        o=bpy.data.objects.new(n,m);scene.collection.objects.link(o)
        return keep(o,n,k,smooth)
    def bevel(o,width,seg=2):
        if width<=0:return o
        m=o.modifiers.new('Machined rounded edges','BEVEL');m.width=width;m.segments=seg;m.affect='EDGES'
        m=o.modifiers.new('Weighted surface normals','WEIGHTED_NORMAL')
        return o
    def bx(n,p,size,k,rad=.0015,rot=(0,0,0)):
        bpy.ops.mesh.primitive_cube_add(size=1,location=p);o=bpy.context.object;o.dimensions=size
        bpy.ops.object.transform_apply(location=False,rotation=False,scale=True);o.rotation_euler=rot
        keep(o,n,k);bevel(o,rad);return o
    def ring_loft(n,rings,k,N=16,sharp=False,offset=.0):
        # ring shape uses elliptical section with rounded octagonal corners.
        verts=[]
        for z,cx,cy,rx,ry in rings:
            for i in range(N):
                a=(i+offset)*2*pi/N
                verts.append((cx+rx*cos(a),cy+ry*sin(a),z))
        faces=[tuple(reversed(range(N)))]
        for j in range(len(rings)-1):
            faces.extend((j*N+i,j*N+(i+1)%N,(j+1)*N+(i+1)%N,(j+1)*N+i) for i in range(N))
        faces.append(tuple(range((len(rings)-1)*N,len(rings)*N)))
        o=mesh_obj(n,verts,faces,k,not sharp)
        return o
    def ribbon(n,pts,radius,k,diam=None,N=8):
        # swept taper/conformal seam: triangulation-safe tubes
        vs=[]
        for j,pt in enumerate(pts):
            p=Vector(pt);d=(Vector(pts[min(j+1,len(pts)-1)])-Vector(pts[max(0,j-1)])).normalized()
            b=d.cross(Vector((0,0,1)))
            if b.length<.001:b=d.cross(Vector((1,0,0)))
            b.normalize();c=d.cross(b).normalized()
            r=radius if diam is None else diam[j]
            for i in range(N):
                a=i*2*pi/N;vs.append(tuple(p+r*(b*cos(a)+c*sin(a))))
        faces=[tuple(reversed(range(N)))]
        faces.extend((j*N+i,j*N+(i+1)%N,(j+1)*N+(i+1)%N,(j+1)*N+i) for j in range(len(pts)-1) for i in range(N))
        faces.append(tuple(range((len(pts)-1)*N,len(pts)*N)))
        return mesh_obj(n,vs,faces,k,True)
    def rod(n,a,b,r,rb,k,N=12):
        a,b=Vector(a),Vector(b);d=b-a
        bpy.ops.mesh.primitive_cone_add(vertices=N,radius1=r,radius2=rb,depth=d.length,location=(a+b)*.5)
        o=bpy.context.object;o.rotation_euler=d.to_track_quat('Z','Y').to_euler();keep(o,n,k,N>8)
        bevel(o,min(.0011,r*.2),2);return o
    def shaft_profile(z):
        # A modest curved waist rather than a perfect straight cylindrical handle.
        return .007*math.sin(2*pi*(z+.12)/.69)*sin(pi*max(0,min(1,(z+.12)/.69)))
    shaft_rings=[
        (-.141,0,0,.018,.017),(-.138,0,0,.024,.020),(-.122,shaft_profile(-.122),0,.026,.021),(-.09,shaft_profile(-.09),0,.021,.018),
        (-.03,shaft_profile(-.03),0,.019,.016),(.055,shaft_profile(.055),0,.018,.015),(.10,shaft_profile(.10),0,.018,.015),
        (.19,shaft_profile(.19),0,.018,.015),(.30,shaft_profile(.30),0,.021,.017),(.41,shaft_profile(.41),0,.022,.018),(.49,shaft_profile(.49),0,.019,.017),
        (.545,shaft_profile(.545),0,.021,.017),(.586,0,0,.020,.018),(.597,0,0,.018,.015)]
    # Grip and hardware are common to every tier, preserving skin-contact volume.
    ring_loft('Shaped tapered shaft',shaft_rings,'wood')
    gripz=[-.101,-.094,-.077,-.060,-.043,-.026,-.009,.008,.025,.042,.059,.076,.092,.103]
    grip=[]
    for zz in gripz:
        rx=.0255+(.0012*math.cos(zz*48))
        ry=.0212+(.0009*math.cos(zz*47))
        grip.append((zz,shaft_profile(zz),0,rx,ry))
    ring_loft('Dense layered leather hand grip',grip,'grip',N=24)
    for j in range(11):
        z0=-.088+j*.0165;pts=[]
        for i in range(45):
            t=2*pi*i/44
            zz=z0+(t/2/pi)*.0165
            pts.append((shaft_profile(zz)+.0258*cos(t),.0217*sin(t),zz))
        ribbon('Wrapped leather grip edge %02d'%j,pts,.0016,'grain',N=6)
    for z0 in (-.115,.11):
        rings=[(z0-.007,shaft_profile(z0),0,.023,.020),(z0-.006,shaft_profile(z0),0,.027,.023),(z0+.006,shaft_profile(z0),0,.027,.023),(z0+.008,shaft_profile(z0),0,.023,.020)]
        ring_loft('Grip steel retainer',rings,'accent' if level>=1 else 'metal',N=20,sharp=False)
    # Shaft finish: sparse recessed longitudinal sanding traces. Tiny tubes highlight surface grain without texture-size cost.
    if level<2:
        rng=random.Random(47+level)
        for j in range(12):
            a=rng.uniform(0,2*pi);zz=rng.uniform(.14,.40);ln=rng.uniform(.035,.105)
            if zz+ln>.49:ln=.49-zz
            pst=[(shaft_profile(zz+ln*i/8)+(.0205+.0018*sin(zz*19))*cos(a+.035*sin(i*1.2)),(.0167+.001*cos(i*.4))*sin(a+.035*sin(i*1.2)),zz+ln*i/8) for i in range(9)]
            ribbon('Fine worn timber grain',pst,.00065,'grain',N=5)
    else:
        # Reinforced tool steel shaft has three longitudinal low ribs and a secondary choke band.
        for a in range(3):
            theta=2*pi*a/3
            p0=(shaft_profile(.155)+.018*cos(theta),.014*sin(theta),.155)
            p1=(shaft_profile(.470)+.020*cos(theta),.016*sin(theta),.47)
            ribbon('Forged longitudinal reinforcing rib',[p0,p1],.0023,'metal',N=8)
        for zz in (.155,.455):
            ring_loft('Secondary machined shaft collar',[(zz-.009,shaft_profile(zz),0,.023,.019),(zz-.007,shaft_profile(zz),0,.028,.024),(zz+.007,shaft_profile(zz),0,.028,.024),(zz+.009,shaft_profile(zz),0,.023,.019)],'accent',N=16)
    # Thick forged ferrule, seat and lugs surrounding the head eye.
    zhead=.571
    collar=ring_loft('Forged flared head socket',[(.498,0,0,.024,.020),(.507,0,0,.030,.025),(.536,0,0,.037,.030),(.551,0,0,.043,.038),(.584,0,0,.042,.033),(.603,0,0,.031,.026),(.611,0,0,.029,.026)],'metal',N=12)
    if level>=1:
        ring_loft('Contrasting brass ferrule band',[(.516,0,0,.032,.028),(.518,0,0,.039,.031),(.530,0,0,.041,.031),(.532,0,0,.036,.030)],'accent',N=12,sharp=True)
    ring_loft('Exposed wedge retaining collar',[(.603,0,0,.032,.025),(.605,0,0,.037,.029),(.614,0,0,.035,.027),(.617,0,0,.029,.024)],'edge',N=12,sharp=True)
    # Sharp asymmetric forged pick and chisel wings. Both taper downward at their ends.
    def wing(n,sections,k,matindices=None,tier=level):
        # section=(x,zmid,half_depth,half_height), faceted rounded rectangle in YZ plane
        verts=[];N=8
        for x,z,dy,dz in sections:
            b=.68 if tier>=2 else .78
            yz=[(-dy*b,dz),(dy*b,dz),(dy,dz*b),(dy,-dz*b),(dy*b,-dz),(-dy*b,-dz),(-dy,-dz*b),(-dy,dz*b)]
            verts.extend((x,y,z+d) for y,d in yz)
        faces=[tuple(reversed(range(N)))]
        for j in range(len(sections)-1):
            faces.extend((j*N+i,j*N+(i+1)%N,(j+1)*N+(i+1)%N,(j+1)*N+i) for i in range(N))
        faces.append(tuple(range((len(sections)-1)*N,len(sections)*N)))
        # Orient outward independent of left/right; normal recalculated below.
        o=mesh_obj(n,verts,faces,k,False)
        bpy.ops.object.select_all(action='DESELECT');o.select_set(True);bpy.context.view_layer.objects.active=o
        bpy.ops.object.mode_set(mode='EDIT');bpy.ops.mesh.select_all(action='SELECT');bpy.ops.mesh.normals_make_consistent(inside=False);bpy.ops.object.mode_set(mode='OBJECT')
        if matindices:
            for mk in matindices:
                if mats[mk].name not in [q.name for q in o.data.materials]:o.data.materials.append(mats[mk])
            for k0,ixs in matindices.items():
                slot=[m.name for m in o.data.materials].index(mats[k0].name)
                for ix in ixs:
                    if ix<len(o.data.polygons):o.data.polygons[ix].material_index=slot
        bevel(o,.0007 if tier>=2 else .0013,2)
        return o
    # The shape (0.495m span) is stable across tiers. High-tier heads develop chamfered reinforced collars and tighter, sharper tips.
    sx=.253 if level<2 else .265
    sz=.55 if level<2 else .557
    pick=[(-.008,zhead,.040,.035),(-.055,zhead+.005,.038,.032),(-.109,zhead+.007,.031,.026),(-.158,zhead,.024,.019),(-.202,zhead-.014,.018,.014),(-.233,zhead-.031,.012,.010),(-sx,zhead-.046,.0036,.0032)]
    chisel=[(.008,zhead,.040,.035),(.067,zhead+.002,.042,.032),(.116,zhead-.005,.037,.027),(.160,zhead-.014,.029,.020),(.194,zhead-.024,.021,.014),(.229,zhead-.039,.013,.008),(.246,zhead-.046,.0036,.0035)]
    if level==3:
        # A high-tier tool has structural metal yokes gripping replaceable faceted diamond bits, not a fragile full crystal tool.
        left_core=pick[:4]+[(-.181,zhead-.009,.018,.016)]
        right_core=chisel[:4]+[(.180,zhead-.024,.027,.013)]
        wing('Left forged crystal yoke',left_core,'metal',{'edge':[1+3*8+k for k in range(8)]})
        wing('Right forged crystal yoke',right_core,'metal',{'edge':[1+3*8+k for k in range(8)]})
        # chunky discrete facets, visible aqua bluish insert with bright lit ridges
        facetmaps={'crystal_dark':[3,6,9,12,16,19,23],'crystal_lite':[1,2,8,14,17,24]}
        wing('Faceted diamond pick bit',[(-.156,zhead-.004,.022,.018),(-.195,zhead-.019,.026,.023),(-.234,zhead-.039,.017,.012),(-.265,zhead-.058,.0026,.0021)],'crystal',facetmaps)
        wing('Faceted diamond chisel bit',[(.157,zhead-.018,.035,.020),(.197,zhead-.028,.032,.022),(.235,zhead-.042,.017,.011),(.252,zhead-.056,.0029,.0032)],'crystal',{'crystal_dark':[4,6,12,15,22],'crystal_lite':[1,3,9,17,18]})
    else:
        idx=[i for i in range(1+4*8,1+6*8+1)]
        wing('Single-piece heat forged sharpened pick',pick,'metal',{'edge':idx})
        wing('Broad chisel blade',chisel,'metal',{'edge':[i for i in range(1+5*8,1+6*8+1)]})
    # Industrial shoulder pads/locking plates vary visually by tier without changing pivot.
    for s in (-1,1):
        for yy in (-1,1):
            sy=.042*yy;x=s*.073
            plateheight=.053 if level<2 else .062
            bx('Forged eye-cheek plate',(x,sy,zhead),(.104,.008,plateheight),'metal',.004,rot=(0,-s*.05,0))
            # Two bolt heads or one keeper on older tools. Reflective rim on edge.
            xs=(x,) if level==0 else (x-s*.024,x+s*.024)
            for xx in xs:
                rod('Hex locking pin',(xx,yy*.044,zhead),(xx,yy*.051,zhead),.010 if level>=2 else .008,.009 if level>=2 else .007,'bolt',6)
                if level>=2:
                    rod('Machined locking pin center',(xx,yy*.051,zhead),(xx,yy*.053,zhead),.004,.004,'metal',8)
            if level>=2:
                bx('Ochre locking wedge inset',(s*.126,yy*.032,zhead-.003),(.030,.009,.027),'accent',.002,rot=(0,-s*.11,0))
        if level==3:
            # steel prong securing both crystal end segments
            yy=.022 if s==-1 else .045
            for ysg in (-1,1):
                p1=(s*.146,ysg*yy,zhead-.008);p2=(s*.186,ysg*yy*.90,zhead-.016)
                rod('Diamond retention fastener',p1,p2,.006,.005,'accent',8)
    # Tier badges are modeled head stamps instead of text on a moving tool.
    # One through four short indent-like plates/stripes, readable when held.
    for j in range(level+1):
        x=(j-(level)/2)*.012
        bx('Tier indicator inlay '+str(j+1),(x,-.048,zhead+.006),(.006,.0035,.021),'accent' if level>0 else 'edge',.001)
    # Tiny hammering edge nicks with light old-steel facets, rather than noisy black pixels.
    if level<3:
        for i,(x,z,y) in enumerate([(-.172,zhead-.000,-.024),(-.210,zhead-.025,.014),(.174,zhead-.023,-.044),(.215,zhead-.041,.055)]):
            pts=[(x-.007,y,z+.002),(x+.003,y,z+.003),(x+.007,y,z-.001),(x-.006,y,z-.002)]
            # Omit detached painted scratches to keep geometry closed; actual surface wear is handled through edge/chamfer material.
    # Recenter source origin; evaluate final asset geometry and build one coherent UV layout for game export.
    # Uniform fit dictated by the selected common old-model shaft/width convention, in metres.
    targets=dimensions
    length0=.758; width0=.517 if level==3 else (.511 if level==2 else .499)
    Z=targets['height']/length0; X=targets['width']/width0; Y=targets.get('depth_multiplier',1.0)
    # Keep grip size world-consistent; shaft length & head width may adjust to preserve old visual scale.
    for obj in parts:
        if obj.type=='MESH':
            # source transforms applied globally via parent scale; pivot itself remains (0,0,0)
            pass
    grp=bpy.data.collections.new('Editable Pickaxe | '+asset_cases[level]);scene.collection.children.link(grp)
    for obj in parts:
        if obj.name not in grp.objects:grp.objects.link(obj)
        for c in list(obj.users_collection):
            if c!=grp:c.objects.unlink(obj)
    scene['shared_grip_origin']=[0.,0.,0.]
    scene['shaft_axis']='+Z'
    scene['head_axis']='+X/-X'
    scene['units']='metres'
    scene['tier']=level+1
    bpy.context.view_layer.update()
    from mathutils import Matrix
    scaling=Matrix.Diagonal((X,Y,Z,1.))
    # All objects retain editable primitive/part geometry while normalized to the chosen common overall size.
    for obj in parts:
        # The grip shaft dimensions are identical for all upgrades; scale only the head span and thickness.
        corners=[obj.matrix_world@Vector(v) for v in obj.bound_box]
        is_head=max(v.z for v in corners)>.50 and max(abs(v.x) for v in corners)>.054
        part_scale=scaling if is_head else Matrix.Diagonal((1.,1.,Z,1.))
        obj.matrix_world=part_scale@obj.matrix_world
    bpy.context.view_layer.update()
    for screen in bpy.data.screens:
        for a in screen.areas:
            if a.type=='VIEW_3D':
                sp=a.spaces.active;sp.region_3d.view_location=(0,0,.22*Z);sp.region_3d.view_rotation=Vector((-2.8,4.8,-1.5)).to_track_quat('-Z','Y')
                sp.region_3d.view_distance=1.45;sp.region_3d.view_perspective='ORTHO';sp.shading.type='SOLID';sp.shading.color_type='MATERIAL';sp.shading.show_cavity=True
    bpy.ops.object.select_all(action='DESELECT');bpy.context.view_layer.objects.active=parts[0]
    bpy.context.preferences.filepaths.save_version=0
    blend=directory/(name+'.blend');bpy.ops.wm.save_as_mainfile(filepath=str(blend))
    deps=bpy.context.evaluated_depsgraph_get();copies=[]
    for o in parts:
        d=bpy.data.meshes.new_from_object(o.evaluated_get(deps),preserve_all_data_layers=True,depsgraph=deps)
        d.transform(o.matrix_world);d.update()
        ob=bpy.data.objects.new('Game.'+o.name,d);scene.collection.objects.link(ob);copies.append(ob)
    bpy.ops.object.select_all(action='DESELECT')
    for ob in copies:ob.select_set(True)
    bpy.context.view_layer.objects.active=copies[0];bpy.ops.object.join();obj=bpy.context.object;obj.name=name;obj.data.name=name+'_Mesh'
    scene.cursor.location=(0,0,0);bpy.ops.object.origin_set(type='ORIGIN_CURSOR')
    bpy.ops.object.mode_set(mode='EDIT');bpy.ops.mesh.select_all(action='SELECT');bpy.ops.mesh.normals_make_consistent(inside=False);bpy.ops.uv.smart_project(angle_limit=1.22,island_margin=.015,correct_aspect=True,scale_to_bounds=True);bpy.ops.object.mode_set(mode='OBJECT')
    while len(obj.data.uv_layers)>1:
        uv=obj.data.uv_layers[0]
        if uv==obj.data.uv_layers.active:uv=obj.data.uv_layers[-1]
        obj.data.uv_layers.remove(uv)
    obj.data.uv_layers[0].name='UVMap'
    assert len(obj.data.vertices)>500
    p=directory/(name+'.fbx')
    # Match the successful UE skeletal/collision export convention: Z-up, meters declared, no scale baked into object transform.
    bpy.ops.export_scene.fbx(filepath=str(p),use_selection=True,object_types={'MESH'},axis_forward='-Y',axis_up='Z',apply_unit_scale=True,apply_scale_options='FBX_SCALE_UNITS',use_mesh_modifiers=True,mesh_smooth_type='FACE',use_triangles=True,bake_anim=False,path_mode='AUTO')
    with (directory/'materials.json').open('w',encoding='utf-8') as f:json.dump(mt,f,indent=2)
    bpy.ops.wm.read_factory_settings(use_empty=True);scene=bpy.context.scene;scene.unit_settings.system='METRIC';scene.unit_settings.scale_length=1
    bpy.ops.import_scene.fbx(filepath=str(p))
    meshes=[o for o in scene.objects if o.type=='MESH'];assert len(meshes)==1
    m=meshes[0];assert m.data.uv_layers and len(m.data.materials)>=5
    vv=[m.matrix_world@v.co for v in m.data.vertices]
    minimum=[min(v[i] for v in vv) for i in range(3)];maximum=[max(v[i] for v in vv) for i in range(3)]
    dimensions=[maximum[i]-minimum[i] for i in range(3)]
    assert abs(m.location.length)<1e-4
    assert abs(dimensions[2]-targets['height'])<.08 and abs(dimensions[0]-targets['width'])<.08
    from io_scene_fbx import parse_fbx
    raw,_=parse_fbx.parse(str(p))
    gs=next(x for x in raw.elems if x.id==b'GlobalSettings')
    pg=next(x for x in gs.elems if x.id==b'Properties70')
    meta={x.props[0]:x.props[-1] for x in pg.elems}
    assert meta[b'UpAxis']==2 and meta[b'UnitScaleFactor']==100
    report={'asset':name,'grip_origin_m':[0,0,0],'shaft_axis':'+Z','head_span_axis':'X','target':targets,'bounds_m':{'min':minimum,'max':maximum,'dimensions':dimensions},'vertices':len(m.data.vertices),'triangles':len(m.data.polygons),'materials':[x.name for x in m.data.materials],'uv_count':len(m.data.uv_layers),'fbx_units':meta[b'UnitScaleFactor'],'fbx_up_axis':meta[b'UpAxis'],'roundtrip':True,'source_parts':len(parts)}
    with (directory/'verification.json').open('w',encoding='utf-8') as f:json.dump(report,f,indent=2)
    # This render is internal visual QA only, no GUI.
    scene.render.engine='BLENDER_WORKBENCH';disp=scene.display.shading;disp.light='STUDIO';disp.color_type='MATERIAL';disp.show_shadows=True;disp.show_cavity=True;disp.cavity_type='WORLD';disp.background_type='WORLD'
    if not scene.world:scene.world=bpy.data.worlds.new('Neutral')
    scene.world.color=(.155,.157,.160)
    center=Vector((0,0,.22*Z))
    bpy.ops.object.camera_add(location=center+Vector((1.4,-3.,1.15)))
    cam=bpy.context.object;cam.rotation_euler=(center-cam.location).to_track_quat('-Z','Y').to_euler();cam.data.type='ORTHO';cam.data.ortho_scale=max(targets['height'],targets['width'])*1.15;scene.camera=cam
    scene.render.resolution_x=700;scene.render.resolution_y=700;scene.render.resolution_percentage=100
    scene.render.filepath=str(directory/'Preview.png');bpy.ops.render.render(write_still=True)
    print('PICKAXE_VERIFIED '+json.dumps(report),flush=True)
if __name__=='__main__':
    # measurements.json may be prepared from current project models before invocation.
    p=root/'measurements.json'
    dimensions=json.load(p.open('r',encoding='utf-8')) if p.exists() else {'height':.716,'width':.515,'depth_multiplier':1.0}
    levels=[int(a)-1 for a in sys.argv[sys.argv.index('--')+1:]] if '--' in sys.argv else list(range(4))
    for level in levels:
        dt=dict(dimensions);dt['width']=[.458,.485,.512,.539][level];dt['height']=.716;generate(level,dt)
