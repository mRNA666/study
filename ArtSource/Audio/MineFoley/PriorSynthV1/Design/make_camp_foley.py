"""Original Dirty Gold camp Foley, deterministic procedural renderer (Python 3, NumPy).
No samples, microphone, music, recorded voices or network used.
Run from any directory. Only this bank's 20 named mono WAVs are written/updated.
"""
import hashlib
import math
from pathlib import Path
import wave
import numpy as np

SR = 48000
DEST = Path(__file__).resolve().parents[1] / "Waves"
TAU = math.tau

def seed_for(key, n):
    return int.from_bytes(hashlib.sha256(("DirtyGold/CampFoley/3/%s/%d"%(key,n)).encode()).digest()[:8],"little")

def curve(t, points):
    return np.interp(t,*zip(*points))

def norm(x):
    return x / max(1e-9, float(np.mean(x*x))**0.5)

def shaped(rng, duration, bands):
    """New random-phase noise per layer, gently varying material spectral colour."""
    n=max(4,round(duration*SR)); N=1<<(n+1200-1).bit_length()
    hz=np.fft.rfftfreq(N, 1/SR)
    env=np.interp(hz,[0]+[f for f,db in bands]+[SR/2],
                    [-100]+[db for f,db in bands]+[-100])
    white=rng.standard_normal(N)
    ir=np.fft.irfft(np.fft.rfft(white)*np.power(10.,env/20.),n=N)
    return norm(ir[480:480+n])

TEXTURE={
    'linen': [(50,-48),(230,-23),(520,-9),(780,-12),(1270,-2),(2400,0),(3900,-6),(7500,-19),(11000,-40)],
    'wool': [(70,-40),(200,-10),(430,-3),(740,0),(1180,-3),(2500,-9),(4300,-22),(6300,-42)],
    'paper': [(100,-50),(470,-23),(1030,-13),(1800,-8),(2600,-2),(4300,0),(6500,-3),(10000,-20),(14500,-42)],
    'hide': [(40,-46),(110,-18),(280,-2),(520,0),(870,-4),(1490,-12),(2900,-19),(4800,-35)],
    'wood': [(40,-41),(165,-6),(330,-1),(600,-3),(730,-5),(1290,-10),(2250,-16),(3900,-33)],
    'rubber': [(35,-39),(98,-1),(160,0),(290,-5),(430,-10),(670,-17),(1050,-31),(1900,-52)],
    'tin': [(120,-41),(900,-12),(2000,-5),(3200,-3),(5600,0),(9000,-13),(14000,-38)],
    'felt': [(35,-48),(220,-13),(410,-9),(670,0),(1200,-3),(1900,-8),(3130,-16),(5400,-39)]
}
def timeaxis(n): return np.arange(n, dtype=float)/SR
def gesture(rng, material, d, stutter=0.42):
    """Aperiodic hand pressure plus two independent scales of fabric grain."""
    x=shaped(rng,d,TEXTURE[material]); t=timeaxis(len(x)); u=t/max(d,1/SR)
    apex=rng.uniform(.15,.48)
    p=curve(u,[(0,0),(.035,.09),(apex,.95),(min(.78,apex+.18),.65),(.89,.19),(1,0)])
    slow=rng.uniform(.23,1.45,max(6,int(d*54)))
    fast=rng.uniform(.25,1.5,max(8,int(d*rng.uniform(89,137))))
    m=np.interp(u,np.linspace(0,1,len(slow)),slow)*np.interp(u,np.linspace(0,1,len(fast)),fast)
    return x*np.sin(np.pi*np.clip(u,0.,1.))**.30*p*((1-stutter)+stutter*m)
def strike_noise(rng,mat,d,decay,attack=.001):
    x=shaped(rng,d,TEXTURE[mat]); t=timeaxis(len(x))
    return x*(-np.expm1(-t/max(.0002,attack)))*np.exp(-t/decay)

# Frequencies: object modes in Hz (not a scale); time constants in seconds.
# Thin plate: sparse high partials, weighted toward the point of contact.
# Wood, leather and coins are shorter, more lossy. Independent beat detuning.
MODES={
  'board': [(127,.051,.80),(211,.054,.64),(361,.038,.82),(579,.025,.34),(921,.021,.24),(1513,.012,.14)],
  'drawer':[(192,.033,.56),(278,.043,.86),(456,.026,.77),(717,.031,.31),(1267,.015,.30),(2228,.010,.12)],
  'lid': [(230,.026,.85),(396,.033,.79),(621,.027,.57),(963,.017,.43),(1418,.015,.25),(2305,.012,.14)],
  'plank':[(86,.096,.89),(142,.080,.61),(223,.055,.72),(379,.041,.42),(538,.027,.23),(1121,.021,.13)],
  'iron': [(316,.084,.65),(792,.087,.88),(1491,.069,.62),(2397,.054,.44),(3373,.039,.30),(4973,.025,.19),(6670,.015,.10)],
  'ceramic': [(738,.078,.66),(1637,.087,.69),(2529,.047,.34),(3913,.045,.37),(5720,.026,.15),(8167,.014,.08)],
  'pan': [(339,.083,.71),(802,.073,.80),(1473,.077,.48),(2670,.044,.37),(3984,.031,.27),(6021,.016,.15)],
  'brass': [(619,.047,.51),(1251,.051,.65),(2063,.043,.72),(3518,.028,.48),(4781,.018,.20),(7109,.014,.11)],
  'weight':[(365,.041,.91),(680,.036,.59),(1437,.037,.63),(2284,.023,.29),(4330,.015,.13)],
  'stamp': [(103,.038,.72),(198,.033,.71),(342,.029,.88),(530,.016,.36),(916,.011,.15)],
  'buckle': [(1071,.028,.70),(1861,.023,.82),(3219,.019,.39),(4591,.013,.28),(6471,.012,.19)]
}
def object_contact(rng, name, scale=1., damping=1., edge=.20):
    # Soft raised onset protects against discontinuities; strike stiffness changes attack.
    modes=MODES[name]; d=.008+max(m[1] for m in modes)*damping*5
    t=timeaxis(round(d*SR)); x=np.zeros_like(t); broad=rng.uniform(.97,1.03)*scale
    for k,(f,tau0,a) in enumerate(modes):
        freq=f*broad*rng.uniform(.981,1.019); decay=tau0*damping*rng.uniform(.83,1.12)
        ph=rng.uniform(-.26,.26); gain=a*rng.uniform(.73,1.22)
        x+=gain*np.sin(TAU*freq*t+ph)*np.exp(-t/decay)
        if name in ('iron','pan','ceramic') and k in (1,2,4):
            x+=gain*rng.uniform(.12,.22)*np.sin(TAU*freq*rng.uniform(.986,1.016)*t+1.2)*np.exp(-t/(decay*.8))
    x*=(-np.expm1(-t/rng.uniform(.00045,.0019)))
    stiff=name in ('iron','pan','ceramic','weight','buckle','brass')
    mat='tin' if stiff else ('rubber' if name=='stamp' else 'wood')
    x+=edge*strike_noise(rng,mat,d,max(.002,.008/damping))
    return x

class Scene:
    def __init__(self,rng,seconds):
        self.r=rng
        self.x=np.zeros(round(seconds*SR),dtype=float)
    def put(self,at,x,amp):
        i=max(0,round(at*SR)); end=min(len(self.x),i+len(x))
        if end>i:self.x[i:end]+=x[:end-i]*amp
    def rub(self,at,mat,d,g):
        self.put(at,gesture(self.r,mat,d,self.r.uniform(.39,.68)),g)
    def tap(self,at,obj,g,scale=1.,damp=1.,edge=.22):
        self.put(at,object_contact(self.r,obj,scale,damp,edge),g)
    def grain(self,at,d,mat,g,number,coarse=False):
        # Independent short fibres, folded paper pops, or sanded wood surface catches.
        times=np.sort(self.r.beta(1.55,2.15,number)*d)
        for s in times:
            width=self.r.uniform(.002,.007) * (2 if coarse else 1)
            self.put(at+s,strike_noise(self.r,mat,width*6,width,self.r.uniform(.00035,.0012)),g*self.r.uniform(.12,1.))
    def paper(self,at,d,g,firm=False):
        self.rub(at,'paper',d,g*(.66 if firm else .47))
        self.rub(at+.03,'linen',d*.86,g*.30)
        self.grain(at,d,'paper',g*(.95 if firm else .70),int(25+24*d),firm)
        if firm:self.tap(at+d*.74,'lid',g*.19,2.7,.25)
    def cloth(self,at,d,g,fine=False):
        self.rub(at,'linen' if fine else 'wool',d,g*.71)
        self.rub(at+.009,'wool' if fine else 'linen',d*.91,g*(.39 if fine else .21))
        self.grain(at+.015,d*.77,'linen',g*.33,13)
    def creak(self,at,d,g):
        # Irregular stick-slip pulses, each filtered by a short timber contact.
        self.rub(at,'wood',d,g*.12)
        a=.007
        while a<d:
            u=a/d; env=(math.sin(u*math.pi)**.9)
            gap=self.r.uniform(.004,.009)*(1.6+.65*math.cos(4*u))
            self.tap(at+a,'lid',g*self.r.uniform(.09,.23)*env,self.r.uniform(.88,1.15),.21,.12)
            a+=gap
    def finish(self,rng,ceiling,target_rms):
        x=self.x
        # Short, quiet physical reflections; dominated by direct sound. Avoid adding a
        # long mine reverb to indoor/close interactions. Preserve mono spatialisation.
        indirect=np.zeros_like(x)
        for ms,k in [(8,.038),(14,-.025),(22,.033),(32,.021),(45,-.015),(61,.009)]:
            delay=round((ms+rng.uniform(-1.,1.))*SR/1000); indirect[delay:]+=x[:-delay]*k
        x=x+indirect
        # Remove DC, rumble and ultrasound with a long padded zero-phase HP/LP.
        N=1<<(len(x)+SR//8-1).bit_length(); hz=np.fft.rfftfreq(N,1/SR)
        hip=hz**2/np.sqrt(hz**4+42.**4); lop=1/np.sqrt(1+(hz/13200.)**10)
        x=np.fft.irfft(np.fft.rfft(x,N)*hip*lop,N)[:len(x)]
        eps=1e-12; pk=np.max(np.abs(x)); t=timeaxis(len(x))
        # Activity-gated mean square calibrates families, while individual realisations
        # keep a little level variation. Peak constraint protects rapid repeated FX.
        nframe=round(SR*.025); a=x[:len(x)//nframe*nframe].reshape(-1,nframe)
        powers=np.mean(a*a,axis=1); active=powers[powers>max(powers)*10**(-32/10)]
        gr=math.sqrt(np.mean(active))
        gain=min(10**(ceiling/20)/max(eps,pk),10**(target_rms/20)/max(eps,gr))
        x*=gain
        # Retain quiet tails without a long silent slot. Ease both edit boundaries.
        useful=np.flatnonzero(np.abs(x)>.00040)
        if len(useful):x=x[:min(len(x), useful[-1]+round(.030*SR))]
        ne=min(len(x),round(.016*SR));x[-ne:]*=.5+.5*np.cos(np.linspace(0,np.pi,ne))
        nb=min(len(x),round(.0018*SR));x[:nb]*=.5-.5*np.cos(np.linspace(0,np.pi,nb))
        return x

def design(key,variation):
    rng=np.random.default_rng(seed_for(key,variation)); alt=variation%2==0
    bed=(key=='BedSettle')
    s=Scene(rng,2.60 if bed else 1.38)
    # NPCs acknowledge a conversation once using their station's material signature.
    if key=='NpcForeman':
        # Leather map wallet is drawn forward; folded survey sheet opens and settles.
        s.rub(.004,'hide',.16,.27)
        s.tap(.060,'lid',.10,.82,.68)
        s.paper(.12 if not alt else .095,.27 if not alt else .31,.32,True)
        s.paper(.279 if not alt else .338,.148,.22)
        s.tap(.404 if not alt else .462,'board',.13,1.2,.48)
    elif key=='NpcSmith':
        # Tool heel + jaw find separate points on the bench, followed by iron rasp.
        s.rub(.004,'hide',.108,.10)
        t=.031 if not alt else .055
        s.tap(t,'board',.28,.87,.75);s.tap(t+.002,'iron',.61,.89 if not alt else 1.05,.80)
        s.rub(t+.042,'wood',.145,.14);s.grain(t+.053,.12,'tin',.13,9)
        s.tap(t+(.16 if alt else .112),'iron',.23,1.02,.66)
        s.tap(t+(.17 if alt else .118),'drawer',.13,.86,.55)
    elif key=='NpcAppraiser':
        # Cloth/wrapping precedes delicate ceramic foot against the inspection tray.
        s.cloth(.004,.20,.17,True)
        t=.128 if not alt else .172
        s.tap(t,'ceramic',.46,1.04 if not alt else .92,.84,.16)
        s.tap(t+.004,'drawer',.18,1.23,.53)
        s.rub(t+.019,'felt',.116,.13)
        s.tap(t+(.108 if alt else .070),'ceramic',.115,1.06,.49,.12)
    elif key=='NpcBuyer':
        # Invoice turned over, then a heavy, decidedly non-bell-like calibration weight.
        s.paper(.004,.216 if not alt else .183,.27)
        t=.191 if not alt else .156
        s.tap(t,'board',.29,.94,.72);s.tap(t+.001,'weight',.33,.92 if alt else 1.09,.64,.26)
        s.rub(t+.029,'wood',.092,.11)
        s.grain(t+.018,.042,'tin',.14,6)
        s.paper(t+.10,.118,.09)
    elif key=='NpcBroker':
        # Asymmetric short pour of fine metal pieces hitting an already loaded scale pan.
        s.rub(.004,'hide',.116,.17)
        t=.074 if not alt else .096
        s.tap(t,'pan',.24,.94,.72)
        n=int(rng.integers(11,17)); u=np.sort(rng.beta(1.45,2.4,n))
        for i,ut in enumerate(u):
            ti=t+.010+ut*(.208 if not alt else .278)
            amp=rng.uniform(.071,.205)*(1.-ut*.38)
            s.tap(ti,'brass',amp,rng.uniform(.95,1.58),rng.uniform(.22,.43),.29)
            if i%4==0:s.tap(ti+.001,'pan',amp*.49,1.,.53,.18)
        s.rub(t+.28,'felt',.09,.09)
    elif key=='NpcBank':
        # Short paper slide; dry, dead rubber stamp, then quieter release & paper shift.
        s.paper(.004,.174 if not alt else .219,.21)
        t=.174 if not alt else .219
        s.tap(t,'stamp',.59,.99,.73,.34);s.tap(t+.003,'board',.24,.90,.60)
        s.put(t,strike_noise(rng,'rubber',.12,.012,.0008),.30)
        s.rub(t+.115,'hide',.062,.091)
        s.paper(t+.143,.113,.13)
    elif key=='NpcEnforcer':
        # Weighty wallet on the desk, two-stage dull contact; broad hide dragged to rest.
        t=.036 if not alt else .063
        s.cloth(.004,.087,.12)
        s.tap(t,'plank',.62,.90,.69,.37)
        s.put(t+.002,strike_noise(rng,'hide',.146,.025,.0017),.40)
        s.tap(t+.018,'drawer',.23,.84,.42)
        s.rub(t+.045,'hide',.23 if not alt else .19,.36)
        s.tap(t+.13,'buckle',.079,.87,.46,.17)
    elif key=='NpcGeneric':
        # A work sleeve brushes a wooden ledge; two fingers come to rest on the counter.
        s.cloth(.004,.199,.25,True)
        t=.114 if not alt else .100
        s.tap(t,'board',.30,1.26,.51,.26)
        s.tap(t+(.057 if alt else .039),'drawer',.11,1.15,.45)
        s.rub(t+.055,'wood',.098,.09)
    elif bed:
        # One continuous lowering gesture, not a looping sleep track: clothes lead,
        # a canvas mattress takes weight, boards slip under load, then a blanket rests.
        v=variation-1
        press=[.152,.170,.138,.165][v]; spread=[.95,.89,1.08,.98][v]
        s.cloth(.004,.32+.029*v,.29)
        s.rub(.082,'linen',.325,.20)
        s.tap(press,'plank',.45,rng.uniform(.76,.96),1.04,.16)
        s.put(press-.009,strike_noise(rng,'wool',.22,.063,.021),.44)
        s.tap(press+.080,'board',.23,rng.uniform(.78,.99),.88)
        s.creak(press+.084,.205+.014*v,.37)
        s.rub(press+.135,'linen',.215,.30)
        s.cloth(press+.225,.228,.28,True)
        s.creak(press+.352,.129,.20)
        s.cloth(press+.390,.37*spread,.28)
        s.rub(press+.49,'wool',.32*spread,.16)
        s.cloth(press+.655,.267*spread,.16)
        s.rub(press+.797,'wool',.207+.011*v,.105)
        s.creak(press+.89,.082,.091)
    else: raise KeyError(key)
    ceilings={'NpcSmith':-8.5,'NpcBroker':-9.7,'NpcAppraiser':-10.8,'BedSettle':-8.6}
    levels={'NpcSmith':-24.1,'NpcBroker':-24.6,'NpcAppraiser':-25.1,'BedSettle':-24.7}
    return s.finish(rng,ceilings.get(key,-10.0)+rng.uniform(-.65,.1),
                        levels.get(key,-24.5)+rng.uniform(-.6,.4))

BANK = {'NpcForeman':2,'NpcSmith':2,'NpcAppraiser':2,'NpcBuyer':2,'NpcBroker':2,'NpcBank':2,
        'NpcEnforcer':2,'NpcGeneric':2,'BedSettle':4}

def main():
    DEST.mkdir(parents=True,exist_ok=True)
    for key,count in BANK.items():
        for n in range(1,count+1):
            x=design(key,n)
            path=DEST/("SW_MF_%s_%02d.wav"%(key,n))
            # PCM range is intentionally well below full scale. No brickwall limiter.
            pcm=np.rint(np.clip(x,-.9999,.9999)*32767.).astype('<i2')
            with wave.open(str(path),'wb') as w:
                w.setparams((1,2,SR,0,'NONE','not compressed'))
                w.writeframes(pcm.tobytes())
            db=lambda mag:20*math.log10(max(1.e-12,mag))
            print("%s  %.3fs  peak %.1f dBFS  rms %.1f dBFS"%(
                path.name,len(x)/SR,db(np.max(np.abs(x))),db(np.sqrt(np.mean(x*x)))))
if __name__=='__main__':main()
