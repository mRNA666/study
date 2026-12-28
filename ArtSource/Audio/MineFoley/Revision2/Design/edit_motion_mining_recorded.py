#!/usr/bin/env python3
"""Revision 2: cutter and editorial mixer for licensed *recorded* Foley only.
No oscillators, generated noise, synthetic impulses, music, or remote services.
Input files are public CC0 WAV downloads and public high-quality CC0 preview MP3
copies from author pages. Source time ranges/processing recorded per rendered WAV.
Uses Windows UE's bundled libsndfile to read PCM and MP3 (no installations).
"""
from pathlib import Path
import ctypes as C, os, math, csv, hashlib, wave
from array import array

HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[1]
SOURCES=ROOT/'RecordedSources'/'Mining'
WAVES=HERE.parent/'Waves'
WAVES.mkdir(parents=True, exist_ok=True)
SR=48000
libdir=os.environ.get('MINEFOLEY_SNDFILE_DIR',r'D:\UE5\UE_5.9\Engine\Binaries\ThirdParty\libsndfile\Win64')
os.add_dll_directory(libdir)
d=C.CDLL(str(Path(libdir)/'libsndfile-1.dll'))
class Info(C.Structure):
    _fields_=[('frames',C.c_longlong),('rate',C.c_int),('channels',C.c_int),('fmt',C.c_int),('sections',C.c_int),('seekable',C.c_int)]
d.sf_open.argtypes=[C.c_char_p,C.c_int,C.POINTER(Info)]; d.sf_open.restype=C.c_void_p
d.sf_seek.argtypes=[C.c_void_p,C.c_longlong,C.c_int]; d.sf_seek.restype=C.c_longlong
d.sf_readf_float.argtypes=[C.c_void_p,C.POINTER(C.c_float),C.c_longlong]; d.sf_readf_float.restype=C.c_longlong
d.sf_close.argtypes=[C.c_void_p]
BSB_LICENSE='https://bigsoundbank.com/licenses.html'
CC0='https://creativecommons.org/publicdomain/zero/1.0/'
META={}
def bsb(k, fn, slug, title, author='Joseph SARDIN'):
    ident=fn.split('_')[1]
    META[k]=(fn,title,author,f'https://bigsoundbank.com/{slug}-s{ident}.html',f'https://bigsoundbank.com/UPLOAD/bwf-en/{ident}.wav',BSB_LICENSE,'original publisher WAV')
def fs(k,fn,slug,id,uid,title):
    META[k]=(fn,title,slug,f'https://freesound.org/people/{slug}/sounds/{id}/',f'https://cdn.freesound.org/previews/{id//1000}/{id}_{uid}-hq.mp3',CC0,'public player high-quality MP3 (not login-only master)')
bsb('gravel','BSB_0085_gravel-step.wav','step-on-gravel','Step on gravels','Pierre')
bsb('steps','BSB_0510_gravel-steps.wav','steps-on-gravels','Footsteps on gravels #1')
bsb('iron','BSB_0234_iron-fall.wav','iron-bar-falling-1','Iron bar falling #1','DenisChardonnet')
bsb('scrape1','BSB_0327_blade-scrape1.wav','knife-blade-scraped-on-a-stone-1','Knife blade scraped on a stone #1','DavidGreck')
bsb('scrape2','BSB_0328_blade-scrape2.wav','knife-blade-scraped-on-a-stone-2','Knife blade scraped on a stone #2','DavidGreck')
bsb('swish1','BSB_0572_whoosh1.wav','whoosh-1','Whoosh #1')
bsb('swish2','BSB_0573_whoosh2.wav','whoosh-2','Whoosh #2')
bsb('stones','BSB_1022_stone-fall.wav','fall-of-stone','Fall of Stone')
bsb('shovelhit','BSB_1084_shovel-hit.wav','shot-shovel','Shot of shovel')
bsb('dirt','BSB_1305_dirt-shovel.wav','dig-with-a-shovel','Dig With a Shovel')
bsb('lime','BSB_1635_limestone-shovel.wav','wheelbarrow-of-limestone-filling','Wheelbarrow of limestone, filling')
bsb('stick','BSB_1797_wood-swing.wav','whoosh-5','Whoosh #5 (long wooden stick)')
bsb('con1','BSB_1835_jump-concrete1.wav','jumping-on-concrete-1','Jumping on concrete #1')
bsb('con2','BSB_1836_jump-concrete2.wav','jumping-on-concrete-2','Jumping on concrete #2')
bsb('dirtjump1','BSB_1837_jump-dirt1.wav','jumping-on-dirt-road-1','Jumping on dirt road #1')
bsb('dirtjump2','BSB_1838_jump-dirt2.wav','jumping-on-dirt-road-2','Jumping on dirt road #2')
bsb('anvil','BSB_3589_anvil.wav','anvil-1','Anvil #1','Pablo BERGEL')
fs('pick','FS_855629_Pickaxe_Sadiquecat_hq.mp3','Sadiquecat',855629,5287430,'Garden pickaxe hitting rock')
fs('hatchet','FS_431019_StoneHit_CamoMano_hq.mp3','CamoMano',431019,5635287,'Stone hit (hatchet on stone)')
fs('rockpick','FS_760565_RockPick_NoiseRedFox_hq.mp3','NoisyRedFox',760565,14357801,'Pickaxe1')
fs('crystal','FS_760566_CrystalPick_NoiseRedFox_hq.mp3','NoisyRedFox',760566,14357801,'Pickaxe2')
fs('metalpick','FS_760567_MetalPick_NoiseRedFox_hq.mp3','NoisyRedFox',760567,14357801,'Pickaxe3')
fs('boots','FS_558477_Boots_Nox_Sound_hq.mp3','Nox_Sound',558477,9250976,'Footsteps_Mountain_Boots_Rock_Jump_Sequence_Mono.wav')
fs('jacket','FS_495390_Jacket_Nox_Sound_hq.mp3','Nox_Sound',495390,9250976,'Foley_Clothes_Jacket_Whoosh_Sequence_Stereo.wav')
fs('rubble','FS_569510_Rubble_Sheyvan_hq.mp3','Sheyvan',569510,3248005,'Stone Impact Rubble Debris 14')
def clamp(x,lo,hi): return min(max(x,lo),hi)
def decode(key,start,end):
    f=SOURCES/META[key][0]; info=Info(); h=d.sf_open(str(f).encode('utf-8'),0x10,C.byref(info))
    if not h: raise OSError(f'Cannot decode {f}')
    try:
        p0=max(0,round(start*info.rate)); p1=min(info.frames,round(end*info.rate))
        count=p1-p0
        if count<8: raise ValueError((key,start,end,p0,p1))
        assert d.sf_seek(h,p0,0)==p0
        buf=(C.c_float*(count*info.channels))(); got=d.sf_readf_float(h,buf,count)
        assert got==count,(key,got,count)
        # Sadiquecat took two microphone positions, L body / R impact.
        if info.channels==2:
            l,r=(.30,.70) if key=='pick' else (.5,.5)
            a=[l*buf[i]+r*buf[i+1] for i in range(0,got*2,2)]
        elif info.channels==1:a=list(buf)
        else:raise ValueError(info.channels)
        return a,info.rate,p0/info.rate,p1/info.rate
    finally:d.sf_close(h)
def resample(x,r,speed):
    rate=r*speed/SR
    n=max(1,int(len(x)/rate))
    if r==SR and speed==1:return x
    y=[]
    # local cubic interpolation for small pitch/length changes; no added oscillators
    for k in range(n):
        v=k*rate; j=min(int(v),len(x)-1); f=v-j
        y0=x[max(0,j-1)]; y1=x[j]; y2=x[min(j+1,len(x)-1)]; y3=x[min(j+2,len(x)-1)]
        y.append(y1+.5*f*(y2-y0+f*(2*y0-5*y1+4*y2-y3+f*(3*(y1-y2)+y3-y0))))
    return y
def biquad(x,freq,high=False):
    if freq<=0 or freq>=.49*SR:return x
    w=2*math.pi*freq/SR; c=math.cos(w); s=math.sin(w); a=s/(2*math.sqrt(.5))
    if high: b0,b1,b2=(1+c)/2,-(1+c),(1+c)/2
    else: b0,b1,b2=(1-c)/2,1-c,(1-c)/2
    d0=1+a; A1=-2*c/d0; A2=(1-a)/d0; B0,B1,B2=b0/d0,b1/d0,b2/d0
    p=q=u=v=0.; out=[]
    for t in x:
        y=B0*t+B1*p+B2*q-A1*u-A2*v
        out.append(y); q,p=p,t; v,u=u,y
    return out
def fade(a,begin=.004,end=.05):
    n=len(a); k=min(n//3,round(begin*SR)); m=min(n//2,round(end*SR))
    for i in range(k): a[i]*=.5-.5*math.cos(math.pi*i/max(1,k))
    for i in range(m): a[n-i-1]*=.5-.5*math.cos(math.pi*i/max(1,m))
    return a
def gain_for_peak(a,g):
    peak=max(map(abs,a))
    if peak<1e-5:raise ValueError('silent layer')
    return [x*g/peak for x in a]
def layer(key,begin,end,at=0,peak=1.,low=55,high=15000,speed=1.,outfade=.05,role=''):
    return dict(key=key,begin=begin,end=end,at=at,peak=peak,low=low,high=high,speed=speed,outfade=outfade,role=role)
def hit(key,t,after=.23,at=0,peak=1.,low=60,high=14000,speed=1.,role='',before=.034,fade=.05):
    return layer(key,max(0,t-before),t+after,at,peak,low,high,speed,fade,role)
RENDER=[]
def write(family,ix,parts,targetdb,rmsmax=-17,minimum=.15):
    name=f'SW_MF_{family}_{ix:02d}.wav'; layers=[]; outn=round(minimum*SR)
    for p in parts:
        x,r,s,e=decode(p['key'],p['begin'],p['end'])
        x=resample(x,r,p['speed']); x=biquad(x,p['low'],True); x=biquad(x,p['high'])
        x=fade(x,.004,p['outfade']); x=gain_for_peak(x,p['peak'])
        offset=round(p['at']*SR);outn=max(outn,offset+len(x)+round(.009*SR))
        layers.append((x,offset,s,e,p))
    a=[0.]*outn
    for x,off,s,e,p in layers:
        for i,val in enumerate(x):a[off+i]+=val
        RENDER.append([name,p['role'],META[p['key']][0],f'{s:.5f}',f'{e:.5f}',f'{p["at"]:.5f}',p['peak'],p['low'],p['high'],p['speed'],p['outfade'],targetdb])
    a=fade(biquad(a,35,True),.003,.025)
    # retain microdynamics; family mix targets differ, not peak-to-0 dB
    peak=max(map(abs,a)); rms=math.sqrt(sum(x*x for x in a)/len(a))
    scale=min(10**(targetdb/20)/peak,10**(rmsmax/20)/rms)
    pcm=array('h',(round(clamp(v*scale,-.999,.999)*32767) for v in a))
    pcm[0]=pcm[-1]=0
    with wave.open(str(WAVES/name),'wb') as w:
        w.setparams((1,2,SR,0,'NONE','not compressed'));w.writeframes(pcm.tobytes())
    print(name, f'{len(pcm)/SR:.3f}s', f'{20*math.log10(max(map(abs,pcm))/32767):.1f}dB')
# Lift-off: boot release *before* the landing, with quiet jacket movement.
jacket=[(.08,.34),(1.47,1.88),(2.91,3.28),(6.22,6.62)]
takeoffs=[('boots',.065,.245),('boots',1.57,1.765),('dirtjump1',.148,.248),('boots',6.12,6.325)]
for i,(key,a,b) in enumerate(takeoffs):
    ja,jb=jacket[i]
    write('JumpBoot',i+1,[layer(key,a,b,0,1,75,10000,1,.06,'actual foot push before landing'),
                            layer('jacket',ja,jb,.015,.20,110,9000,1.08,.075,'clothing on ascent')],
                             [-15.8,-16.3,-15.4,-15.9][i],-25)
# Distinct landing actions. Real cushioned boots and soil, firmer hard-floor impacts,
# heavy two-foot contacts with tightly aligned supplemental debris and restrained gear.
soft=[('boots',3.435,.040),('dirtjump1',.54,.026),('dirtjump2',.87,.036),('steps',6.72,.040)]
firm=[('boots',.515,.066),('boots',4.96,.034),('con1',.99,.034),('boots',6.525,.034)]
heavy=[('boots',2.0,.025),('boots',7.885,.034),('con2',.42,.043),('boots',.515,.067)]
grains=[.66,2.98,3.45,7.31]
for i in range(4):
    ja,jb=jacket[i]
    key,t,pre=soft[i]
    write('LandSoft',i+1,[hit(key,t,.23,0,1,55,8000,1,'soft landing',pre,.07),
                           hit('gravel',grains[i],.115,.04,.20,180,8500,1,'light stone dust',.02,.055),
                           layer('jacket',ja,jb,.012,.13,130,7500,1.14,.08,'settling clothing')],
                           [-13.9,-14.4,-13.7,-14.8][i],-24)
    key,t,pre=firm[i]
    write('LandFirm',i+1,[hit(key,t,.25,0,1,48,13000,1,'firm landing',pre,.065),
                           hit('steps',[1.21,3.32,4.03,8.48][i],.115,.036,.16,150,8500,1,'surface gravel',.016,.065),
                           layer('jacket',ja,jb,.042,.12,120,8500,1.04,.075,'gear movement')],
                           [-11.5,-11,-12,-11.4][i],-22)
    key,t,pre=heavy[i]
    write('LandHeavy',i+1,[hit(key,t,.28,0,1,38,10500,.985,'heavy rock/concrete contact',pre,.075),
                            hit('dirtjump1' if i%2 else 'dirtjump2',.54 if i%2 else .87,.16,.032,.34,42,3800,.97,'second foot / boot sole body',.022,.07),
                            hit('gravel',grains[3-i],.13,.058,.22,125,8500,1,'loose stone under boot',.022,.07),
                            layer('jacket',ja,jb,.025,.17,130,8500,1.02,.07,'settling vest and gear'),
                            hit('iron',.10,.105,.078,.04,200,6200,1,'faint gear clink',.014,.06)],
                            [-7.4,-8.2,-7.5,-8.3][i],-19)
# Real stick/sword Foley recordings plus cloth, trimmed to individual sweeps.
sweeps=[('stick',.035,.47),('swish1',2.18,2.58),('swish2',4.55,5.06),('swish1',7.40,7.85)]
for i,(k,a,b) in enumerate(sweeps):
    ja,jb=jacket[i]
    write('PickSwing',i+1,[layer(k,a,b,0,1,90,9000,[1.13,1.13,1.30,1.20][i],.065,'real swung object through air'),
                            layer('jacket',ja,jb,.005,.20,120,8800,1.14,.065,'moving jacket')],
                            [-15.8,-15.6,-16.2,-16.0][i],-25)
# Actual pickaxe strikes. Every variant uses its own natural take where possible.
# The supplementary record layers represent the rock response, not multiple swings.
sand=[(6.16,20.06,2.98),(18.165,24.46,3.45),(20.12,35.94,6.79),(34.725,1.27,5.18),(46.65,34.37,2.35)]
for i,(p,t,g) in enumerate(sand):
    # Keep the chosen independent real pickaxe take.
    write('HitSandstone',i+1,[hit('pick',p,.185,0,1,70,5400,1,'damped steel digging into sandy rock',.038,.09),
                               hit('dirt',t,.18,.027,.42,105,6500,1,'broken granular dirt',.025,.07),
                               hit('gravel',g,.13,.048,.24,170,8200,1,'dry loose grains',.025,.06)],
                               [-8.8,-9.5,-8.9,-9.2,-9.7][i],-21)
limestone=[(2.315,5.01),(8.305,8.09),(13.59,17.08),(23.81,22.54),(31.925,34.70)]
for i,(p,t) in enumerate(limestone):
    write('HitLimestone',i+1,[hit('pick',p,.205,0,1,60,10500,1,'natural pick contact',.035,.075),
                               hit('lime',t,.19,.019,.52,95,10000,1,'actual limestone fragment spill',.027,.085),
                               hit('hatchet',.04,.12,.003,.18,150,8500,1.,'hard chalky edge reinforcement',.025,.055)],
                               [-8.2,-8.7,-7.8,-8.9,-8.4][i],-20)
shale=[(4.265,3.11,0.41),(22.25,6.24,2.27),(33.365,8.33,3.07),(40.5,20.05,5.0),(62.47,21.98,7.65)]
for i,(p,s,g) in enumerate(shale):
    write('HitShale',i+1,[hit('pick',p,.18,0,1,75,14500,1,'thin hard fractured stone impact',.032,.065),
                           hit('stones',s,.13,.018,.31,155,12800,1.04,'small sharp stone chip',.02,.07),
                           hit('steps',g,.125,.061,.22,280,13300,1.035,'scattered sharp grit',.025,.065),
                           layer('rockpick',0,.135,.006,.13,210,11000,1,.045,'short hard stone edge')],
                           [-7.5,-8.3,-7.6,-7.9,-8.1][i],-20)
granite=[(15.305,4.67),(26.32,6.24),(42.25,.20),(60.84,8.33),(68.2,20.05)]
for i,(p,s) in enumerate(granite):
    write('HitGranite',i+1,[hit('pick',p,.226,0,1,45,14500,1,'heavy natural pick impact and head resonance',.039,.065),
                             hit('stones',s,.09,.008,.40,48,3700,.98,'heavy dense stone body',.017,.046),
                             layer('rockpick',0,.14,.006,.21,130,12000,1,.055,'sharp hard-mineral edge')],
                             [-6.7,-7.5,-6.8,-7.3,-6.9][i],-18.5)
# Metallic ore: a brief metal contact layered under a stone-body attack; no tonal cue.
ore=[(10.32,.13),(24.94,2.42),(36.515,6.01),(64.08,9.19)]
for i,(p,m) in enumerate(ore):
    write('HitOre',i+1,[hit('pick',p,.22,0,1,55,13000,1,'pick striking mineral matrix',.035,.07),
                          hit('anvil',m,.17,.012,.27,250,10000,1,'short metallic ring from actual forge',.022,.09),
                          layer('crystal' if i%2==0 else 'metalpick',0,.145,.005,.23,120,12500,1,.065,'bright mineral impact edge')],
                          [-7.4,-7.9,-7.3,-8.1][i],-20)
# Resistant rock: tool glances, ring and metal-on-stone scrape; no rubble reward.
resist=[(16.72,'scrape1',.09),(27.57,'scrape2',.11),(56.05,'scrape1',.30),(69.7,'scrape2',.28)]
for i,(p,k,t) in enumerate(resist):
    write('HitResist',i+1,[hit('pick',p,.20,0,1,110,14000,1,'real lighter unyielding pick strike',.037,.075),
                             hit(k,t,.105,.018,.29,280,11500,1,'short scraping glance',.042,.056),
                             hit('shovelhit',[.18,3.23,6.93,10.39][i],.09,.006,.13,250,9000,1,'subtle tool rebound metal transient',.015,.045)],
                             [-12,-12.6,-11.5,-12.1][i],-23)
# Additional rubble-only feedback from real stone-fall sources.
for i,t in enumerate([3.11,6.24,20.05,21.98]):
    write('Rubble',i+1,[hit('stones',t,[.34,.37,.38,.34][i],0,1,120,10000,1,'real stones falling on a stone pile',.035,.095),
                          layer('rubble',.04+.02*i,.28+.02*i,.06,.30,180,9000,1.02,.105,'real tail of loose rubble')],
                          [-13.2,-13.4,-13.7,-13.3][i],-24)
with (HERE/'Mining_Edit_Timeline.csv').open('w',newline='',encoding='utf-8-sig') as f:
    w=csv.writer(f);w.writerow(['output','role','source_file','source_start_s','source_end_s','output_offset_s','relative_layer_peak','highpass_Hz','lowpass_Hz','speed_factor','tail_fade_s','family_peak_target_dBFS']);w.writerows(RENDER)
used=set(row[2] for row in RENDER)
with (HERE/'Mining_Source_Credits.csv').open('w',newline='',encoding='utf-8-sig') as f:
    w=csv.writer(f);w.writerow(['file','title','author','source_page','public_file_URL','license','license_reference','media','sha256','used'])
    for fn,title,author,src,media,lic,kind in sorted(META.values()):
        w.writerow([fn,title,author,src,media,'CC0 1.0 / public domain',lic,kind,hashlib.sha256((SOURCES/fn).read_bytes()).hexdigest(),fn in used])
assert sum(1 for p in WAVES.glob('SW_MF_*.wav') if p.stem.split('_')[2] in ['JumpBoot','LandSoft','LandFirm','LandHeavy','PickSwing','HitSandstone','HitLimestone','HitShale','HitGranite','HitOre','HitResist','Rubble'])==52
print('52 recording-based Foley WAVs rendered; used sources:',len(used))


