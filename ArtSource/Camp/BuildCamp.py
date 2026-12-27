import bpy,bmesh,random,math,sys,json
from mathutils import Vector as V, Matrix as M, Euler
from math import sin,cos,pi,radians,sqrt,atan2
from pathlib import Path
bpy.ops.wm.read_factory_settings(use_empty=True)
sc=bpy.context.scene
root=Path('E:/UEProjects/study')
out=root/'ArtSource/Camp'
work=root/'Saved/VisualPolish_20261227/CampFBX'
for path in (out,work):path.mkdir(exist_ok=True)
random.seed(82)
R=random.uniform
pick=random.choice
wood=['935334','AC6941','A05E3B','9C5533','935636','A46646']
oak=['C18250','B57748','CB8654','AE6A41']
timber='75402C'
dark='492C29'
edge='D99957'
pine='295354'
slate='395D63'
red='B04332'
steel='434049'
iron='272A32'
gold='E9A02F'
brass='C98B49'
white='F9E6BC'
fire='FF9723'
glass='FFCF70'
copper='A05032'
coal='2A2022'
black='291F1F'
green='286956'
font=bpy.data.fonts.load('C:/Windows/Fonts/simhei.ttf')
origin=V((0,0,0))
rot=M.Identity(3)
lightpos=[]
batches={}
assets={}
camp={}
def group(name,x=0,y=0,a=0):
    global origin,rot,part
    origin=V((x,y,0))
    rot=M.Rotation(radians(a),3,'Z')
    part=name
    batches.setdefault(name,{})
def world(pt):return rot@V(pt)+origin
def tag(key,pt,angle=0):
    d=rot@V((sin(radians(angle)),-cos(radians(angle)),0))
    camp[key]=[list(world(pt)),list(d)]
def linear(s):
    return tuple(((int(s[i:i+2],16)/255+.055)/1.055)**2.4 for i in (0,2,4))
def material(color):
    if color in assets:return assets[color]
    m=bpy.data.materials.new('Ore | '+color)
    m.diffuse_color=(*linear(color),1)
    m.use_nodes=True
    n=next(n for n in m.node_tree.nodes if n.type=='BSDF_PRINCIPLED')
    n.inputs['Base Color'].default_value=m.diffuse_color
    n.inputs['Roughness'].default_value=.78
    if color in (glass,fire,'FFF080'):
        n.inputs['Emission Color'].default_value=m.diffuse_color
        n.inputs['Emission Strength'].default_value=.55 if color==glass else .78
    if color in (brass,steel,gold,iron):
        n.inputs['Metallic'].default_value=.44
        n.inputs['Roughness'].default_value=.39
    assets[color]=m
    return m
def geo(points,faces,color,b=0):
    pts,polys,colors=batches[part].setdefault(b,([],[],[]))
    off=len(pts)
    pts.extend(world(p) for p in points)
    polys.extend([off+i for i in f] for f in faces)
    colors.extend([color]*len(faces) if isinstance(color,str) else color)
def orient(d):
    return V(d).to_track_quat('Z','Y').to_matrix()
def box(p,size,c,b=.012,ang=(0,0,0)):
    m=ang if isinstance(ang,M) else Euler(tuple(radians(a) for a in ang)).to_matrix()
    a,d,h=[v/2 for v in size]
    geo([V(p)+m@V((u,v,w)) for w in (-h,h) for u,v in [(-a,-d),(a,-d),(a,d),(-a,d)]],
        [(3,2,1,0),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)],c,min(b,min(size)*.33))
def beam(p,q,w,c,b=.012,t=None):
    a,d=V(p),V(q)
    box((a+d)/2,(w,t or w,(a-d).length),c,b,orient(d-a))
def loft(rows,c,n=16,b=0):
    pts=[]
    for z,rx,ry,x,y in rows:
        pts+= [(x+rx*cos(i*2*pi/n),y+ry*sin(i*2*pi/n),z) for i in range(n)]
    geo(pts,[list(reversed(range(n)))]+[(j*n+i,j*n+(i+1)%n,(j+1)*n+(i+1)%n,(j+1)*n+i)for j in range(len(rows)-1)for i in range(n)]+[list(range(len(pts)-n,len(pts)))],c,b)
def rod(a,d,r,c,n=12,r2=None,b=0):
    a,d=V(a),V(d)
    ax=orient(d-a)
    pts=[p+ax@V((s*cos(i*2*pi/n),s*sin(i*2*pi/n),0)) for p,s in [(a,r),(d,r if r2==None else r2)] for i in range(n)]
    geo(pts,[list(reversed(range(n))),list(range(n,n*2))]+[(i,(i+1)%n,(i+1)%n+n,i+n)for i in range(n)],c,b)
def cyl(x,y,z,r,h,c,n=16,b=.005):
    rod((x,y,z-h/2),(x,y,z+h/2),r,c,n,b=b)
def ball(p,sz,c,n=12):
    x,y,z=p
    a,d,h=sz
    loft([(z+h*sin(t),a*cos(t),d*cos(t),x,y)for t in [-1.49,-1.12,-.69,-.32,0,.32,.69,1.12,1.49]],c,n)
def hoop(p,r,thick,c,axis='y',n=24):
    x,y,z=p
    pts=[]
    for i in range(n):
        a=i*2*pi/n
        for j in range(6):
            b=j*pi/3
            u,v,w=(r+thick*cos(b))*cos(a),(r+thick*cos(b))*sin(a),thick*sin(b)
            pts.append((x+u,y+w,z+v) if axis=='y' else (x+u,y+v,z+w))
    geo(pts,[(6*i+j,6*i+(j+1)%6,6*((i+1)%n)+(j+1)%6,6*((i+1)%n)+j) for i in range(n)for j in range(6)],c)
def text3(text,x,y,z,w,h,c):
    curve=bpy.data.curves.new(text,'FONT')
    curve.body=text
    curve.font=font
    curve.extrude=.012
    curve.resolution_u=4
    ob=bpy.data.objects.new(text,curve)
    sc.collection.objects.link(ob)
    bpy.context.view_layer.update()
    md=bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    a,d=[v.co.x for v in md.vertices],[v.co.y for v in md.vertices]
    cx=(max(a)+min(a))/2
    cy=(max(d)+min(d))/2
    geo([(x+(v.co.x-cx)*w/(max(a)-min(a)),y-v.co.z,z+(v.co.y-cy)*h/(max(d)-min(d)))for v in md.vertices],[list(f.vertices)for f in md.polygons],c)
    bpy.data.objects.remove(ob,do_unlink=True)
    bpy.data.meshes.remove(md)
    bpy.data.curves.remove(curve)
def sign(s,x,y,z,w):
    box((x,y,z),(w+.12,.16,.81),dark,.04)
    box((x,y-.082,z),(w,.09,.70),'E6A754',.03)
    text3(s,x,y-.138,z,w-.42,.46,'321E17')
    for dx in (-1,1):
        for dz in (-.23,.23):rod((x+dx*(w/2-.093),y-.128,z+dz),(x+dx*(w/2-.093),y-.16,z+dz),.035,steel,8)
def lantern(x,y,z):
    cyl(x,y,z,.123,.32,glass,10)
    for dz in [-.16,.16]:cyl(x,y,z+dz,.151,.06,iron,12)
    for i in range(4):
        a=pi*i/2+.6
        cyl(x+.125*cos(a),y+.125*sin(a),z,.013,.32,steel,6,0)
    rod((x,y,z+.18),(x,y,z+.29),.175,steel,12,.065)
    hoop((x,y,z+.34),.075,.013,brass,n=10)
    lightpos.append(list(world((x,y-.17,z))))
def post(x,y,h):
    box((x,y,h/2),(.255,.255,h),pick(wood),.023)
    for z in (.23,h-.32):
        box((x,y,z),(.29,.29,.29),steel,.018)
        for dh in (-.08,.08):rod((x,y-.14,z+dh),(x,y-.16,z+dh),.027,brass,8)
def crate(x,y,z,a=.77):
    box((x,y,z+a/2),(a,a,a),pick(wood),.02)
    for dx in [-.43,.43]:
        box((x+dx*a,y-.505*a,z+a/2),(.11*a,.065,a),edge)
        box((x,y-.507*a,z+(.5+dx)*a),(a,.07,.11*a),pick(oak))
        box((x+dx*a,y,z+a),(a*.09,a,.05),pick(oak))
    beam((x-.38*a,y-.51*a,z+.13*a),(x+.38*a,y-.51*a,z+.87*a),.09,edge,.008)
def barrel(x,y,z,r=.38):
    loft([(z+k*r,v*r,v*r,x,y) for k,v in [(0,.84),(.3,.93),(1.2,1.02),(2.1,.93),(2.4,.84)]],pick(wood),14)
    for k,v in [(.28,.95),(1.18,1.045),(2.12,.95)]:cyl(x,y,z+k*r,v*r,r*.22,steel,14)
    cyl(x,y,z+r*2.4,r*.8,.03,pick(oak))
def shack(w,title,roof,depth=4.2,front=-1.45):
    half=w/2
    back=depth+front-.65
    for i in range(round(w/.30)):
        n=round(w/.30)
        box((-half+(i+.5)*w/n,front+depth*.5-.65,.105),(w/n-.006,depth,.20),pick(oak))
    for j in range(2):box((0,front-.7-j*.21,.077-j*.037),(w*.7,.27,.15-.07*j),pick(oak))
    for side in (-1,1):
        for y in [front,back]:post(side*(half-.16),y,3.38)
        box((side*(half-.16),(front+back)/2,1.06),(.155,back-front,.15),timber)
        for i in range(4):
            box((side*(half-.16),(front+back)/2,.305+.19*i),(.10,back-front,.18),pick(wood))
        beam((side*(half-.16),front,2.32),(side*(half-1.07),front,3.15),.155,timber)
        beam((side*(half-.16),front,2.36),(side*(half-.16),front+.92,3.18),.15,timber)
        lantern(side*(half-.44),front-.14,2.42)
    for i in range(round(w/.295)):
        n=round(w/.295)
        box((-half+(i+.5)*w/n,back,1.9),(w/n-.007,.155,3.52),pick(wood))
    for z in [.37,2.55,3.48]:box((0,back-.11,z),(w,.15,.16),timber)
    box((0,front,3.155),(w,.265,.27),timber,.018)
    # A pitched sheet roof and raised standing seams
    peak=(back+front)/2
    reach=(back-front)/2+.37
    for side in (-1,1):
        ym=peak+side*reach*.5
        box((0,ym,3.675),(w+.48,reach*1.075,.135),roof,.022,(-side*20,0,0))
        count=round(w/.335)
        for j in range(count+1):
            box((-.2-half+j*(w+.40)/count,ym,3.769),(.06,reach*1.08,.066),roof,.014,(-side*20,0,0))
        for x in (-half-.2,half+.2):
            box((x,ym,3.643),(.125,reach*1.10,.21),timber,.012,(-side*20,0,0))
    box((0,peak,4.05),(w+.59,.20,.18),steel,.035)
    if title:sign(title,0,front-.34,3.19,1.67 if len(title)==2 else len(title)*.55+.45)
def counter(x=0,y=-.84,w=3):
    box((x,y,.65),(w,.59,.88),timber,.035)
    for j in range(round(w/.245)):
        n=round(w/.245)
        box((x-w*.5+w/n*(j+.5),y-.305,.654),(w/n-.008,.06,.795),pick(wood))
    for z in [.29,1.055]:box((x,y-.35,z),(w+.05,.08,.096),edge)
    box((x,y,1.157),(w+.16,.82,.15),pick(oak),.025)
def awning(x,y,w,c,alt):
    n=round(w/.36)
    for i in range(n):
        a=x-w/2+(i+.5)*w/n
        clr=c if i%2 else alt
        box((a,y,2.69),(w/n+.002,1.00,.073),clr,.01,(17,0,0))
        box((a,y-.482,2.465),(w/n-.003,.068,.204),clr,.022)
def goldbars(x,y,z):
    for k in range(3):
        for i in range(3-k):
            for j in range(2):
                box((x+(i-(2-k)*.5)*.225,y+(j-.5)*.28,z+.054+k*.105),(.218,.275,.105),pick([gold,'F7BD47','FBD363']),.02)
def scales(x,y,z,scale=.72):
    # Tabletop scales, not a standing machine: keep the NPC face and aim lane clear.
    def P(dx,dy,h):return (x+dx*scale,y+dy*scale,z+h*scale)
    cyl(*P(0,0,.044),.17*scale,.08*scale,brass)
    cyl(*P(0,0,.38),.029*scale,.68*scale,gold)
    ball(P(0,0,.74),(.07*scale,)*3,gold)
    rod(P(-.42,0,.69),P(.42,0,.69),.023*scale,brass)
    for s in (-1,1):
        u=s*.36
        rod(P(u,0,.23),P(u,0,.306),.065*scale,gold,16,.185*scale)
        for i in range(3):
            a=2*pi*i/3
            rod(P(u,0,.7),P(u+.177*cos(a),.177*sin(a),.302),.008*scale,brass,6)
def book(x,y,z):
    for s in (-1,1):
        box((x+.136*s,y,z+.012),(.276,.4,.02),dark)
        box((x+.13*s,y,z+.038),(.251,.37,.039),white,.006)
        for j in range(6):
            box((x+.13*s,y-.117+j*.044,z+.059),(.168,.011,.004),timber,0)
def vase(x,y,z):
    sections=[(0,.11),(.06,.114),(.19,.17),(.32,.155),(.4,.079),(.46,.078),(.49,.11)]
    loft([(z+h,r,r,x,y)for h,r in sections],'F4EDDD',16)
    for h,r in [(.045,.118),(.19,.173),(.33,.151),(.485,.114)]:cyl(x,y,z+h,r,.027,'375E94')
    cyl(x,y,z+.497,.076,.008,dark)
def coinbag(x,y,z):
    loft([(z+h,r,r,x,y) for h,r in [(0,.13),(.05,.19),(.19,.18),(.31,.08),(.33,.056),(.41,.125)]],'DBAB6C')
    cyl(x,y,z+.318,.089,.054,dark)
    rod((x,y-.154,z+.174),(x,y-.20,z+.174),.082,gold)

group('AssayOffice',-8.85,8.85,45)
shack(6.45,'正规商家',slate)
awning(0,-1.57,5.46,'3B679B',white)
counter(w=4.26)
tag('LegitBuyer',(0,-.08,.21))
goldbars(-1.36,-.84,1.234)
scales(1.34,-.84,1.235)
book(0,-.82,1.235)
for x in [-2.5,2.5]:
    for h in [.21,1.]:
        crate(x,1.36,h,.76)
for name,y,title in [('Appraisal',2.55,'鉴宝'),('Market',-2.55,'黑市')]:
    market=y<0
    group(name,-11.72,y,90)
    shack(4.94,title,slate if not market else pine)
    awning(0,-1.43,3.96,red if market else '41817E','E8C499' if market else '316565')
    counter(w=3.49)
    tag('SellGold' if market else 'Appraiser',(0,-.08,.21))
    for i in range(3):
        box((0,1.63,.59+i*.69),(4,.5,.09),timber)
        for j in (-1,1):
            vase(j*R(.7,1.4),1.56,.638+i*.69)
            coinbag(j*1.77,1.53,.637+i*.69)
    for x in [-2,2]:box((x,1.58,1.25),(.12,.49,2.08),dark)
    if market:
        goldbars(-1,-.87,1.234)
        scales(1.12,-.87,1.234)
        # A shallow assay tray does not obscure the broker's face or interaction box.
        box((.38,-.76,1.259),(.48,.30,.045),dark,.012)
        for j in range(3):cyl(.24+j*.12,-.76,1.298,.044,.034,gold,10)
    else:
        book(0,-.85,1.234)
        vase(1.1,-.85,1.234)
        box((-1,-.85,1.29),(.56,.34,.105),dark)
        hoop((-1,-.92,1.61),.21,.03,brass)
        beam((-1.15,-.92,1.45),(-1.37,-.92,1.25),.062,timber)
group('Finance',11.72,0,-90)
shack(10.02,'',pine)
box((0,.36,1.66),(.2,3.68,2.97),timber)
post(0,-1.45,3.28)
for x in [-2.46,2.46]:
    sign('银行' if x<0 else '放贷处',x,-1.79,3.2,1.94 if x<0 else 2.32)
    lantern(x+1.74,-1.62,2.52)
    counter(x,w=3.71)
    tag('BankManager' if x<0 else 'Banker',(x,-.08,.21))
    book(x,-.91,1.234)
    if x<0:
        for dx in (-1.66,-1.41,-1.16,-.91,.91,1.16,1.41,1.66):
            cyl(x+dx,-.95,1.936,.035,1.39,brass,10)
        for z in [1.285,2.51,2.66]:
            box((x,-.95,z),(3.59,.08,.082),gold)
        sign('借还款·转账',x,-1.29,.691,2.93)
        box((x+1.14,1.26,1.16),(1.48,1.16,1.88),steel,.09)
        box((x+1.14,.625,1.16),(1.30,.16,1.68),iron,.06)
        hoop((x+1.14,.48,1.38),.335,.04,brass)
        for i in range(6):
            a=i*pi/3
            rod((x+1.14,.48,1.38),(x+1.14+.33*cos(a),.48,1.38+.33*sin(a)),.021,brass)
        goldbars(x-1.32,-.67,1.234)
    else:
        for dx in (-1.34,1.26):
            coinbag(x+dx,-.79,1.234)
            for i in range(3):
                cyl(x+dx+.26,-.95+.108*i,1.248+.025*i,.067,.04+.05*i,gold)
        for t in range(3):
            for i in range(6):
                box((x-1.625+i*.65,1.45,.55+.615*t),(.627,.85,.592),pick(wood))
                box((x-1.625+i*.65,.99,.55+.615*t),(.158,.064,.078),brass)
group('Forge',8.85,8.85,-45)
shack(6.45,'铁匠铺',red)
tag('Blacksmith',(1.07,-.05,.21))
for i in range(6):
    for x in (-2.26,-.46):
        box((x,1.05,.39+i*.36),(.46,1.36,.35),pick(['856359','815953','674E48']),.035)
for i in range(3):
    box((-1.36,1,.337+i*.27),(1.72,1.43,.26),steel,.03)
box((-1.36,1.69,1.53),(1.53,.17,1.9),coal)
for i in range(8):
    a=(i+.5)*pi/8
    box((-1.36+.92*cos(a),1.003,1.8+.86*sin(a)),(.495,1.35,.36),pick(['8B6153','79584E','71504A']),.036,(0,-i*22.5-11,0))
box((-1.36,1.05,3.13),(1.18,1.08,1.01),steel,.034)
for i in range(8):box((-1.36,1.05,3.66+i*.30),(.86,.83,.286),pick(['815953','674E48']),.025)
box((-1.36,1.05,5.97),(1.02,.96,.22),steel,.02)
cyl(-1.36,1.05,6.09,.36,.06,coal)
for i in range(40):
    x,y=-1.36+R(-.56,.56),R(.41,1.32)
    h=R(.22,.85)
    rod((x,y,1.01),(x+R(-.14,.15),y,1+h),.128,pick([fire,fire,'FFF080','F35C20']),7,.009)
lightpos.append(list(world((-1.36,.07,1.6))))
cyl(.12,-1.285,.61,.40,.82,timber,12)
for z in [.32,.912]:cyl(.12,-1.285,z,.412,.071,iron)
box((.12,-1.285,1.21),(.4,.365,.46),steel,.047)
box((.12,-1.285,1.437),(.875,.398,.15),iron,.032)
rod((-.29,-1.285,1.45),(-.69,-1.285,1.45),.149,steel,8,.035)
for i in range(3):
    x=1+i*.58
    rod((x,1.53,1.14),(x,1.53,2.32),.046,edge)
    for side in (-1,1):
        rod((x,1.53,2.23),(x+.276*side,1.53,2.11),.09,iron,6,.026)
barrel(2.41,-.77,.21)
group('Bunkhouse',8.85,-8.85,-135)
shack(6.64,'宿舍',slate,5.12,-1.86)
for i,x in enumerate([-2.15,-.73,.73,2.15]):
    tag('Bed'+str(i),(x,.61,.21))
    box((x,1.73,1.185),(.882,.13,.52),timber)
    box((x,1.644,1.20),(.30,.08,.13),brass)
    if i<3:
        box((x+.71,.98,.472),(.32,.46,.52),pick(wood))
        lantern(x+.71,.98,.925)
for s in [-1,1]:
    for i in range(4):
        rod((s*(2.51+i*.12),-1.79,2.97),(s*(2.84+i*.046),-1.84,1.55),.15,pick(['D2A358','DDB46D']),10,.083)
        rod((s*(2.84+i*.046),-1.84,1.55),(s*(2.66+i*.12),-1.84,.27),.076,'D2A358',10,.121)
    cyl(s*2.91,-1.84,1.52,.218,.13,dark)
group('Casino',-8.85,-8.85,135)
shack(6.48,'轮盘','792F3A',4.74,-1.7)
awning(0,-1.58,5.67,'862939','9E3441')
tag('Roulette',(0,-.38,1.03))
for x in [-1.27,1.27]:
    for y in [-1.22,.5]:box((x,y,.56),(.19,.19,.77),timber)
    barrel(x*1.9,.66,.21)
box((0,-.38,.88),(2.98,2.17,.26),'782B35',.064)
box((0,-.38,1.014),(2.91,2.12,.055),green,.022)
for s in (-1,1):
    box((0,-.38+s*1.06,.982),(2.965,.05,.085),brass)
    for i in range(3):
        cyl(s*1.216,-.54+.18*i,1.07+.025*i,.082,.071+.05*i,pick([red,white,iron]))
group('Headframe',0,11.92,0)
tag('BuyMineRight',(2.64,-2.39,.012))
box((0,1.56,1.87),(3.64,.32,3.74),coal,.02)
box((0,-.245,.131),(4.52,3.61,.26),steel)
box((0,-2.163,.07),(3.47,.36,.14),timber)
for side in (-1,1):
    for y in (-1.51,1.57):
        beam((side*2.1,y,0),(side*1.35,y+.22,6.43),.45,timber,.044)
        for z in [.47,3.33,5.98]:
            x=side*(2.1-.75*z/6.43)
            box((x,y+.2*z/6.43,z),(.535,.548,.53),steel,.022)
            for i in (-.157,.157):
                rod((x+i,y-.258+.2*z/6.43,z),(x+i,y-.31+.2*z/6.43,z),.053,brass,8)
    for z in [3.76,6.17]:
        box((0,side*1.49,z),(4.65,.37,.417),pick(wood),.024)
    beam((side*1.69,-1.45,3.90),(-side*1.35,-1.4,6.06),.244,oak[1],.02)
    beam((side*1.49,-1.45,6.36),(side*.79,-1.45,7.59),.255,timber,.02)
    beam((side*2.0,1.56,1),(side*1.5,-1.38,5.45),.26,wood[0])
    lantern(side*1.72,-1.93,2.84)
    # The cage is the existing mine elevator. The frame supplies the sides and floor stops.
    box((side*1.175,-.15,1.58),(.105,2.35,2.74),iron)
    for k in range(3):
        box((side*1.49,-.13,.57+.82*k),(.15,2.7,.16),timber)
    beam((side*1.47,-1.44,.35),(side*1.47,1.22,2.87),.20,wood[1])
    lantern(side*1.48,-1.65,3.18)
sign('矿井',0,-1.94,3.99,2.38)
box((0,-1.42,7.51),(1.84,.47,.34),timber)
for r,c in [(1.01,iron),(.854,gold)]:hoop((0,-1.7,7.08),r,.107,c)
for j in range(8):
    a=j*pi/4
    beam((0,-1.70,7.08),(.85*cos(a),-1.70,7.08+.85*sin(a)),.128,gold)
rod((0,-2,7.08),(0,-1,7.08),.219,steel,16)
rod((1,-1.8,7.08),(1,-1.8,3),.041,iron)
for x in [3.1,4.64]:box((x,-2.13,1.03),(.12,.14,2.12),wood[0])
box((3.87,-2.13,1.54),(1.821,.141,1.281),timber)
for i in range(3):
    box((3.36+i*.53,-2.23,1.6),(.421,.028,.69),white,.005,(0,R(-7,7),0))
    for j in range(4):box((3.36+i*.53,-2.25,1.73-j*.091),(.234,.015,.016),dark,0)
box((3.87,-2.13,2.24),(2,.31,.146),edge)
crate(-3.1,-1,0)
barrel(-3.87,-.44,0)

def rock(x,y,z,w,d,h,palette):
    n=random.randint(6,9)
    a=R(0,pi*2)
    pts=[]
    for scale,bottom in [(1,0),(.955,.48),(.65,.91),(.33,1)]:
        for i in range(n):
            t=a+i*2*pi/n+R(-.13,.13)
            r=scale*R(.83,1.13)
            pts.append((x+r*w*cos(t),y+r*d*sin(t),z+(bottom+R(-.088,.072))*h))
    faces=[list(range(n))[::-1]]
    for k in range(3):
        for i in range(n):
            u=k*n+i
            v=k*n+(i+1)%n
            faces.extend([(u,v,v+n),(v+n,u+n,u)])
    faces.append(list(range(n*3,n*4)))
    c=pick(palette)
    geo(pts,faces,[c if random.random()>.15 else pick(palette)for _ in faces])
granite=['815F56','976F5A','916858','9C7862','855F52']
tan=['CD9567','D49D73','BE895F','CF9265']
def tree(x,y,z,h):
    cyl(x,y,z+h*.23,h*.044,h*.47,timber,9)
    for k,c in enumerate(['28483C','305B49','486C43','618445']):
        zz=z+h*(.16+k*.167)
        rad=h*(.231-k*.032)
        loft([(zz,rad*.27,rad*.27,x,y),(zz+.078,rad,rad,x,y),(zz+h*.144,rad*.63,rad*.63,x,y),(zz+h*.35,.01,.01,x,y)],c,9)
def tuft(x,y,z):
    for i in range(8):
        a=i*2*pi/8
        h=R(.16,.42)
        x1=x+.081*cos(a)
        y1=y+.081*sin(a)
        geo([(x1-.042*sin(a),y1+.042*cos(a),z),(x1+.042*sin(a),y1-.042*cos(a),z),(x1+.22*cos(a),y1+.22*sin(a),z+h),(x1+.09*cos(a),y1+.09*sin(a),z+h*.66)],[(0,1,2),(1,0,3),(0,2,3),(2,1,3)],pick(['89813D','9B9C4A','B99D47','6A7439']))
group('Quarry')
for i in range(74):
    t=2*pi*i/74
    r=R(18.95,20.15)
    h=R(3.4,7.9) if sin(t)<.89 else R(5.8,8.5)
    rock(r*cos(t),r*sin(t),-.72,R(1.98,3.01),R(1.98,2.85),h,granite)
    if i%3==0:tree(r*cos(t),r*sin(t),h*.69,R(3.3,5.6))
for i in range(44):
    t=i*pi/22+.15
    r=R(24,29)
    rock(r*cos(t),r*sin(t),-2,R(4,7),R(4,7),R(7,13),['695456','705853','715956','815F54'])
for a in [0,22,46,71,96,111,135,158,180,202,225,244,273,291,315,337]:
    t=radians(a)
    tree(17.5*cos(t),17.5*sin(t),2.1,R(5.6,9.32))
for x in [-4.53,4.53]:
    rock(x,15.20,-.05,1.23,1.64,4.64,granite)
    rock(x*.79,15.62,-.42,1.24,1.43,4.76,granite)
for s in (-1,1):
    for i in range(11):
        x=s*R(3.15,4.96)
        y=R(14.95,16.05)
        rock(x,y,-.13,.68,.61,R(.57,1.73),granite)
    for k in (1,-1):
        for i in range(6):
            rock(s*R(13.66,14.11),k*R(5.52,5.92),-.16,.48,.44,R(.85,2.82),granite)
    for i in range(6):
        rock(s*R(1,6),R(-15.5,-14.23),-.17,1.3,1.3,R(1.45,3.1),granite)
group('Festoon')
for s in (-1,1):
    for (start,stop,n) in [((1.49*s,10.57,5.34),(8.05*s,5.44,4.46),9),((8.05*s,5.44,4.46),(8.02*s,-5.35,4.39),11),((8.02*s,-5.35,4.39),(2.8*s,-11.9,3.5),8)]:
        if abs(stop[0])>8:
            x,y,h=stop
            # Real ground-supported posts use the solid fence mesh; only overhead cables are pass-through.
            group('Fence')
            cyl(x,y,h/2,.069,h+.2,timber)
            cyl(x,y,h,.092,.17,brass)
            group('Festoon')
        prev=V(start)
        for i in range(1,n+1):
            t=i/n
            p=V(start).lerp(V(stop),t)-V((0,0,1.75*t*(1-t)))
            rod(prev,p,.017,iron,6)
            if i<n:
                cyl(p.x,p.y,p.z-.045,.035,.114,steel,8)
                ball((p.x,p.y,p.z-.151),(.069,.069,.084),glass,8)
            prev=p
group('Fence')
for y in [-13.1]:
    for i in range(-5,6):
        x=i*1.55
        post(x,y,1.52)
        if i<5:
            for z in [.44,1.04]:box((x+.77,y,z),(1.58,.145,.22),pick(oak),.023)
            if i%2==0:beam((x,y,.42),(x+1.5,y,1.09),.125,wood[0])
for x in [-2.8,2.8]:
    post(x,-11.9,3.5)
    lantern(x,-11.88,3.69)
    crate(x*1.44,-11.21,.02)
    barrel(x*1.76,-11.04,0)
beam((-3.28,-11.9,3.25),(3.28,-11.9,3.25),.25,timber)
box((0,-11.88,3.32),(3.6,.2,.81),dark)
box((0,-11.75,3.32),(3.5,.1,.72),edge)
# Three-dimensional lettering on the inside of the gate.
group('Fence',0,-11.9,180)
sign('脏金矿场',0,-.34,3.32,3.55)
group('Trail')
for p in range(41):
    t=p*pi/20
    x,y=9.35*cos(t),9.35*sin(t)
    if abs(x)<3.5 or abs(y)<1 or x<0 and y>5 or p%3:continue
    for k in range(5):tuft(x+R(-.45,.45),y+R(-.41,.41),0)
    rock(x,y,-.06,.43,.376,.36,granite)
for i in range(127):
    a=R(0,pi*2)
    r=R(2.7,9.19)
    w=R(.038,.229)
    rock(cos(a)*r,sin(a)*r,-.012,w,w*.68,w*.25+.018,pick([tan,tan,granite]))
for i in range(310):
    x,y=R(-10,10),R(-10,10)
    if x*x+y*y>100:continue
    w=R(.019,.092)
    cyl(x,y,.002,w,.009,pick(tan),6,0)
for i in range(28):
    x,y=R(-8,8),R(-13.2,-12.3)
    rock(x,y,-.073,R(.48,1.08),R(.45,.75),R(.57,1.43),granite)
    tuft(x,y+.56,0)
for i in range(7):
    tree(pick([-1,1])*R(3.5,7.2),R(-14.6,-13.1),-.34,R(2.71,4.58))
group('Ground')
# Muted facets, wheel ruts and scattered aggregate over the entire yard
n=86
verts=[]
for j in range(n+1):
    for i in range(n+1):
        verts.append((-16+i*32/n+R(-.137,.137),-16+j*32/n+R(-.137,.137),-.005))
fs=[]
cols=[]
for j in range(n):
    for i in range(n):
        u=j*(n+1)+i
        x,y,_=verts[u]
        a=sin(x*1.153+y*.35)*.6+sin(x*.42-y*.83)*.83+cos(y*2.95+x*2.4)*.16+R(-.35,.35)
        v=round(4+a+.24*min(0,8-math.hypot(x,y)))
        clr=['986344','A56C48','AF7652','B37B57','B77F59','BC865D','C18A62','CA9165'][max(0,min(v,7))]
        fs.extend([(u,u+1,u+n+2),(u,u+n+2,u+n+1)])
        cols.extend([clr,clr])
geo(verts,fs,cols)
group('RailCart')
def track(t):
    return V((-1.61-5.87*t*t,10.11-3.85*t+.43*sin(pi*t),.071))
for k in range(21):
    a=track(k/21)
    b=track((k+1)/21)
    side=V((b.y-a.y,a.x-b.x,0)).normalized()
    beam(a-side*.57,a+side*.57,.074,pick(wood),.007,.143)
    for s in (-1,1):
        offset=side*(s*.386)+V((0,0,.058))
        beam(a+offset-.033*(b-a).normalized(),b+offset+.035*(b-a).normalized(),.057,steel,.006)
p=track(.747)
group('RailCart',p.x,p.y,atan2(-8.77,4.779)*180/pi)
box((0,0,.422),(1.007,1.46,.143),steel)
for s in (-1,1):
    box((s*.533,0,.815),(.073,1.455,.806),iron,.017,(0,10*s,0))
    box((0,s*.717,.815),(1.10,.071,.806),steel)
    box((s*.61,0,1.211),(.11,1.58,.107),brass)
    box((0,s*.757,1.212),(1.25,.107,.11),brass)
    for d in (-1,1):
        rod((s*.32,d*.48,.297),(s*.486,d*.48,.297),.193,iron)
        rod((s*.485,d*.48,.297),(s*.506,d*.48,.297),.094,brass)
for i in range(35):
    rock(R(-.361,.361),R(-.507,.507),1.016,.179,.225,R(.23,.409),pick([[gold,'EEB746','F0A632'],granite]))
# Banker sculpt. Matching proportions, uniform, pocket watch and wire frames.
group('Manager')
jacket='253752'
trim='354F6D'
skin='E7A778'
hair='36282A'
for s in [-1,1]:
    box((s*.125,-.03,.079),(.208,.335,.153),dark,.051)
    box((s*.125,-.039,.029),(.213,.34,.052),iron,.013)
    loft([(.126,.086,.099,s*.125,0),(.444,.106,.109,s*.124,0),(.832,.123,.137,s*.116,0),(.878,.106,.116,s*.11,0)],iron,16)
loft([(.763,.224,.151,0,0),(.824,.253,.174,0,0),(.935,.226,.164,0,0),(1.16,.265,.175,0,0),(1.31,.288,.155,0,0),(1.39,.186,.132,0,0)],jacket,20)
cyl(0,0,1.391,.078,.151,skin)
for s in [-1,1]:
    beam((s*.235,0,1.265),(s*.333,0,1.038),.157,jacket,.048)
    ball((s*.244,0,1.272),(.109,.101,.094),jacket)
    beam((s*.333,0,1.03),(s*.249,-.114,.939),.154,trim,.036)
    rod((s*.27,-.084,.962),(s*.225,-.147,.916),.08,white)
    ball((s*.207,-.166,.885),(.082,.066,.089),skin)
    beam((s*.138,-.148,1.339),(s*.021,-.189,1.077),.072,trim,.007,.04)
    for y in [-.108,.054]:
        box((s*.268,y,1.345),(.103,.083,.033),brass)
    box((s*.032,-.172,1.258),(.068,.026,.256),white,.006,(0,s*12,0))
box((0,-.194,1.22),(.05,.023,.229),'932F29',.009)
for h in [.887,.959,1.034]:
    ball((0,-.177,h),(.015,.015,.015),gold)
box((.169,-.156,1.188),(.092,.02,.034),brass,.004)
loft([(1.397,.061,.08,0,-.034),(1.422,.11,.118,0,-.019),(1.489,.142,.144,0,0),(1.646,.145,.153,0,0),(1.713,.105,.12,0,0),(1.74,.061,.079,0,0)],skin,24)
ball((0,.026,1.669),(.157,.151,.112),hair,20)
ball((-.039,-.087,1.684),(.117,.078,.063),hair,18)
ball((.087,-.082,1.678),(.074,.066,.049),hair,16)
for s in [-1,1]:
    ball((.14*s,.002,1.528),(.032,.026,.048),skin)
    ball((.14*s,.001,1.607),(.016,.063,.067),hair)
    ball((s*.064,-.145,1.563),(.033,.017,.019),white)
    ball((s*.065,-.158,1.563),(.013,.008,.016),black)
    ball((s*.065-.004,-.166,1.568),(.004,.003,.004),glass,8)
    beam((s*.036,-.156,1.607),(s*.094,-.141,1.615),.014,hair,.003)
    hoop((s*.068,-.173,1.561),.054,.0057,brass)
    rod((s*.121,-.17,1.561),(s*.147,.01,1.571),.0055,brass,8)
    ball((s*.032,-.152,1.485),(.044,.014,.016),hair,12)
rod((-.015,-.174,1.563),(.015,-.174,1.563),.005,brass)
ball((0,-.154,1.517),(.023,.032,.027),skin)
rod((-.032,-.14,1.459),(.032,-.14,1.459),.005,dark,8)

# Produce one vertex-painted static mesh per module; bevel only architectural edges.
modules={}
for name,bins in batches.items():
    chunks=[]
    for index,(radius,(vertices,faces,colors)) in enumerate(bins.items()):
        md=bpy.data.meshes.new(name+' Geometry')
        md.from_pydata(vertices,[],faces)
        keys=list(dict.fromkeys(colors))
        for key in keys:md.materials.append(material(key))
        lookup={key:i for i,key in enumerate(keys)}
        md.polygons.foreach_set('material_index',[lookup[key]for key in colors])
        md.update()
        ob=bpy.data.objects.new(name+' Part',md)
        sc.collection.objects.link(ob)
        if radius:
            mod=ob.modifiers.new('Chamfer','BEVEL')
            mod.width=radius
            mod.segments=1
            mod.angle_limit=radians(36)
            mod.harden_normals=True
        chunks.append(ob)
    bpy.context.view_layer.update()
    dg=bpy.context.evaluated_depsgraph_get()
    verts=[]
    faces=[]
    ids=[]
    materials=[]
    for ob in chunks:
        md=ob.evaluated_get(dg).data
        offset=len(verts)
        verts.extend(v.co.copy() for v in md.vertices)
        indices=[]
        for mat in ob.data.materials:
            if mat not in materials:materials.append(mat)
            indices.append(materials.index(mat))
        for f in md.polygons:
            faces.append(tuple(v+offset for v in f.vertices))
            ids.append(indices[f.material_index])
    for ob in chunks:bpy.data.objects.remove(ob,do_unlink=True)
    md=bpy.data.meshes.new('SM_Camp_'+name)
    md.from_pydata(verts,[],faces)
    for m in materials:md.materials.append(m)
    md.polygons.foreach_set('material_index',ids)
    md.update()
    ob=bpy.data.objects.new(md.name,md)
    sc.collection.objects.link(ob)
    modules[name]=ob
    print('Module',name,len(md.loop_triangles),flush=True)
def export():
    m=material('EEEEEE')
    m.name='M_CampPalette'
    for name,ob in modules.items():
        md=ob.data.copy()
        copy=bpy.data.objects.new('UE_'+name,md)
        sc.collection.objects.link(copy)
        color=md.color_attributes.new(name='Paint',type='FLOAT_COLOR',domain='CORNER')
        channel=[]
        for f in md.polygons:
            mat=md.materials[f.material_index]
            glow=1 if mat.name.split(' | ')[-1] in (fire,glass,'FFF080') else 0
            channel+=list((*mat.diffuse_color[:3],glow))*len(f.vertices)
        color.data.foreach_set('color',channel)
        md.materials.clear()
        md.materials.append(m)
        tex=md.uv_layers.new(name='UV0')
        coords=[]
        for f in md.polygons:
            n=max(range(3),key=lambda k:abs(f.normal[k]))
            for k in f.vertices:
                pt=md.vertices[k].co
                coords.extend((pt[(n+1)%3],pt[(n+2)%3]))
        tex.data.foreach_set('uv',coords)
        md.update()
        bpy.ops.object.select_all(action='DESELECT')
        copy.select_set(True)
        bpy.context.view_layer.objects.active=copy
        bpy.ops.export_scene.fbx(filepath=str(work/(ob.name+'.fbx')),use_selection=True,object_types={'MESH'},apply_unit_scale=True,axis_forward='-Y',axis_up='Z',bake_anim=False,mesh_smooth_type='FACE',colors_type='LINEAR',use_custom_props=False)
        bpy.data.objects.remove(copy,do_unlink=True)
    (work/'layout.json').write_text(json.dumps(dict(placements=camp,lights=lightpos,meshes=list(modules)),indent=2))
if 'export' in sys.argv:export()
bpy.ops.import_scene.fbx(filepath=str(root/'Saved/Agent/Elevator_Clean.fbx'),use_image_search=False,use_anim=False)
cage=bpy.data.objects['SM_MineElevator']
cage.location=(0,11.77,0)
for im in bpy.data.images:
    path=root/'Saved/Agent/Elevator_Clean.fbm'/im.name
    if path.is_file():
        im.filepath=str(path)
        im.reload()
        im.pack()
mgr=modules['Manager']
p,d=camp['BankManager']
mgr.location=p
mgr.rotation_euler.z=-pi/2
def light(name,kind,pos,power,color,target=None):
    data=bpy.data.lights.new(name,kind)
    data.energy=power
    data.color=color
    ob=bpy.data.objects.new(name,data)
    sc.collection.objects.link(ob)
    ob.location=pos
    if target:ob.rotation_euler=(V(target)-V(pos)).to_track_quat('-Z','Y').to_euler()
    return data
light('Sun','SUN',(-12,-9,18),2.85,(1,.84,.70),(0,0,0)).angle=.14
for p in lightpos:light('Lantern','POINT',p,18,(1,.68,.41)).shadow_soft_size=.34
for x,y in [(10.03,-2.43),(10.03,2.43),(-10,-2.44),(-10,2.44),(-7.6,7.6),(7.6,7.6),(-7.7,-7.7),(7.7,-7.7)]:
    light('Shop window','POINT',(x,y,2.1),27,(1,.84,.70)).shadow_soft_size=.95
light('Forge','POINT',(8.2,9,1.65),52,(1,.42,.12)).shadow_soft_size=.45
sc.world=bpy.data.worlds.new('Alpine sky')
sc.world.use_nodes=True
bg=next(n for n in sc.world.node_tree.nodes if n.type=='BACKGROUND')
bg.inputs[0].default_value=(.54,.69,.93,1)
bg.inputs[1].default_value=.63
sky=sc.world.node_tree.nodes.new('ShaderNodeBackground')
sky.inputs[0].default_value=(.28,.56,.91,1)
sky.inputs[1].default_value=1.16
path=sc.world.node_tree.nodes.new('ShaderNodeLightPath')
mix=sc.world.node_tree.nodes.new('ShaderNodeMixShader')
sc.world.node_tree.links.new(path.outputs[0],mix.inputs[0])
sc.world.node_tree.links.new(bg.outputs[0],mix.inputs[1])
sc.world.node_tree.links.new(sky.outputs[0],mix.inputs[2])
sc.world.node_tree.links.new(mix.outputs[0],next(n for n in sc.world.node_tree.nodes if n.type=='OUTPUT_WORLD').inputs[0])
sc.render.engine='CYCLES'
pref=bpy.context.preferences.addons['cycles'].preferences
pref.compute_device_type='OPTIX'
for d in pref.get_devices_for_type('OPTIX'):d.use=d.type=='OPTIX'
sc.cycles.device='GPU'
sc.cycles.samples=20 if 'final' in sys.argv else 4
sc.cycles.use_denoising=True
sc.cycles.max_bounces=4
sc.view_settings.view_transform='AgX'
sc.view_settings.look='AgX - Medium High Contrast'
def camera(name,pos,target,f=0):
    md=bpy.data.cameras.new(name)
    ob=bpy.data.objects.new(name,md)
    sc.collection.objects.link(ob)
    ob.location=pos
    ob.rotation_euler=(V(target)-V(pos)).to_track_quat('-Z','Y').to_euler()
    if f:md.lens=f
    else:
        md.type='ORTHO'
        md.ortho_scale=33.7
    return ob
aerial=camera('Quarry | aerial',(0,-20,43),(0,.28,.5))
entry=camera('Arrival',(0,-10.25,1.64),(0,9.8,3.15),19)
bankview=camera('Bank facade',(4.4,.89,1.73),(11.5,0,1.87),21)
sc.camera=aerial
sc.render.resolution_x=sc.render.resolution_y=1850
sc.render.resolution_percentage=100
sc.render.filepath='//Camp_Aerial.png'
for screen in bpy.data.screens:
    for ar in screen.areas:
        if ar.type=='VIEW_3D':
            v=ar.spaces.active
            v.region_3d.view_distance=45
            v.region_3d.view_location=(0,0,1)
            v.region_3d.view_rotation=Euler((.59,0,0)).to_quaternion()
            v.shading.color_type='MATERIAL'
            v.overlay.show_overlays=False
            v.shading.show_cavity=True
            v.shading.cavity_type='WORLD'
if 'draft' not in sys.argv:
    bpy.context.preferences.filepaths.save_version=0
    bpy.data.orphans_purge(do_recursive=True)
    bpy.ops.wm.save_as_mainfile(filepath=str(out/'DirtyGold_Camp.blend'),compress=True)
for cam,n,x,y in [(aerial,'Camp_Aerial',1850,1850),(entry,'Camp_Entrance',2160,1215),(bankview,'Camp_Bank',1750,1050)]:
    sc.camera=cam
    sc.render.resolution_x=x
    sc.render.resolution_y=y
    sc.render.resolution_percentage=100 if 'final' in sys.argv else 58
    sc.render.filepath=str((out if 'final' in sys.argv else work)/(n+'.png'))
    bpy.ops.render.render(write_still=True)

