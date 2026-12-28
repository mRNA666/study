"""Original, sample-free mine foley design. Python >=3.9, standard library only.

Render: python -B make_motion_mining.py
Writes only its own SW_MF_<family>_<variant>.wav files in ../Waves.
Dry, mono PCM16 at 48 kHz. No audio input, speaker output or external dependencies.
Layers are mechanical contact, decaying inharmonic material modes, filtered
microfracture/grain events, sole pressure, fabric drag, and small gear movement.
Seeds and gain staging are repeatable; the variants change the actual event.
"""
import array
import hashlib
import math
import random
import statistics
import struct
import sys
import wave
from pathlib import Path

FS = 48000
TAU = 2.0 * math.pi
OUT = Path(__file__).resolve().parents[1] / "Waves"
COUNTS = {"JumpBoot": 4, "LandSoft": 4, "LandFirm": 4, "LandHeavy": 4,
          "PickSwing": 4, "HitSandstone": 5, "HitLimestone": 5,
          "HitShale": 5, "HitGranite": 5, "HitOre": 4, "HitResist": 4, "Rubble": 4}
# Reference transient dBFS, active-body dBFS. Not every file should be equally loud.
LEVEL = {"JumpBoot": (-11,-28), "LandSoft": (-14,-29), "LandFirm":(-9,-24.8),
         "LandHeavy":(-6,-22.5), "PickSwing":(-14,-28.5), "HitSandstone":(-8,-24),
         "HitLimestone":(-7.5,-24), "HitShale":(-8,-24), "HitGranite":(-7,-23),
         "HitOre":(-7.8,-24.4), "HitResist":(-10.5,-27), "Rubble":(-14,-30)}
def db(x): return 20 * math.log10(max(1e-12,x))
def lin(x): return 10.0 ** (x/20.)
def clamp(x,a,b): return min(b,max(a,x))

class Voice:
    def __init__(self, family, variation):
        seed=hashlib.sha256(f"DirtyGold/MineFoley/2/{family}/{variation}".encode()).digest()
        self.r=random.Random(int.from_bytes(seed[:12],"little"))
        self.b=[0.]*int(FS*1.9)
        self.f=family
        self.speed=self.r.uniform(.90,1.12)
        self.color=self.r.uniform(.88,1.12)
    def add(self,t,x,g=1.):
        i=max(0,round(t*FS))
        for j in range(min(len(x), len(self.b)-i)):
            self.b[i+j]+=g*x[j]
    def u(self,a,b): return self.r.uniform(a,b)
    def noise(self,t,d,amp,low,high,attack=.002,shape="hit",texture=0.,laps=1):
        """Bandlimited stochastic pressure, with aperiodic modulation. The high
        edge is cascaded for smooth crackle instead of a white-noise hiss."""
        n=max(4,round(FS*d)); lp=0.; lp2=0.; hpLP=0.
        low=clamp(low*self.color,20,12000); high=clamp(high*self.color,low*1.05,20000)
        ah=1-math.exp(-TAU*high/FS); al=1-math.exp(-TAU*low/FS)
        sig=[]; mods=[]; rms=0.
        span=self.r.randint(35,240) if texture else n+1; m=1.; dest=self.u(.25,1.45); inc=(dest-m)/span
        for i in range(n):
            z=self.r.uniform(-1,1)
            lp+=ah*(z-lp); lp2+=ah*(lp-lp2); hpLP+=al*(lp2-hpLP); v=lp2-hpLP
            sig.append(v); rms+=v*v
            if texture:
                if i and i%span==0:
                    m=dest; dest=self.u(.18,1.6); inc=(dest-m)/span
                m+=inc
            mods.append((1-texture)+texture*m)
        norm=1/(math.sqrt(rms/n)+1e-9); start=round(FS*t)
        for i in range(min(n,len(self.b)-start)):
            q=i/(n-1)
            if shape=="hit": env=(1-math.exp(-i/(FS*attack)))*math.exp(-6.4*q)*(1-q*q)
            elif shape=="slide": env=math.sin(math.pi*q)**1.35 * (.70+.3*(1-q))
            elif shape=="rise": env=math.sin(math.pi*q)**.8 * (.15+.85*q*q)
            else: env=math.sin(math.pi*q)**1.7
            self.b[start+i]+=amp*norm*sig[i]*env*mods[i]
    def modes(self,t,freq,tau,amp,attack=.00065, spread=.055,warp=.012):
        """Finite contact excites non-harmonic local bending modes. Different
        decays and small startup frequency glide keep resonances nonstationary."""
        for k,(fr,w) in enumerate(freq):
            hz=fr*self.color*self.u(1-spread,1+spread)
            decay=tau*self.u(.78,1.23)/(1+.25*k)
            n=min(round(FS*decay*7),len(self.b)-round(FS*t))
            atk=max(1,attack*FS*self.u(.78,1.25)); start=round(FS*t)
            beta=self.u(.006,.015); ph0=self.u(-.5,.5); drop=hz*beta*warp
            omega=TAU*hz; scale=amp*w*self.u(.85,1.15)
            for i in range(n):
                sec=i/FS
                self.b[start+i]+=scale*math.sin(ph0+omega*sec+TAU*drop*(1-math.exp(-sec/beta)))*math.exp(-sec/decay)*(1-math.exp(-i/atk))
    def grit(self,t,span,amount,amp,fmin=950,fmax=6800,dry=.7):
        """Separate grains knocked free, then fall, rotate, and tick against
        progressively smaller grains. Not a uniform clock or noise tail."""
        for j in range(amount):
            q=self.r.random()**1.42
            p=t+q*span
            size=self.u(.68,1.55); weight=self.u(.28,1.) * math.exp(-2.3*q) * amp
            fr=self.u(fmin,fmax)/size
            self.noise(p,self.u(.006,.023)*size,weight*.65,fr*.36,fr*1.45,.00028,"hit",.3)
            if self.r.random()<dry:
                self.modes(p+.0003,[(fr,1.),(fr*self.u(1.39,2.52),.37)],self.u(.0015,.0048)*size,weight*.44,.00013,.08,.035)
    def straps(self,t,span,g):
        # Coarse textile rubbing over jacket plus one irregular leathery belt wrinkle.
        a=self.u(.00,.01)
        self.noise(t+a,span,g*.36,185,3650,.002,"slide",.86)
        self.noise(t+.21*span,span*.52,g*.49,85,995,.002,"rise",.91)
        k=self.r.randint(5,11); p=t+.32*span
        for j in range(k):
            p+=self.u(.0013,.0045)*(1+j*.08)
            self.noise(p,self.u(.004,.011),g*self.u(.18,.45),380,self.u(1100,2700),.0002)
    def hardware(self,t,g):
        # Small belt buckle and lamp housing; short, heavily damped, no bell tone.
        self.modes(t,[(747,1),(1438,.55),(2271,.32),(3842,.24)],.0075,g,.0007,.14,.03)
        self.noise(t+.0004,.021,g*.52,730,4000,.0003)
        if self.r.random()<.65:
            self.modes(t+self.u(.015,.039),[(841,.77),(1884,.56),(3270,.24)],.005,g*.54,.0004,.19)
    def sole(self,t,amp,depth,fr,slap):
        # Heel/forefoot, sole release and distributed body mass: a low, brief
        # damped mode struck through broad low-frequency contact noise.
        self.noise(t,.063*depth,amp*.77,38,610/depth,.0009 if slap else .0028,"hit",.31)
        self.modes(t+.0007,[(fr,.91),(1.81*fr,.36),(2.73*fr,.19)],.025*depth,amp*.85,.002,.09,.24)
        self.noise(t+.009*depth,.071*depth,amp*.40,72,1300,.0034,"hit",.70)
        if slap:
            self.noise(t+self.u(.0003,.0028),self.u(.008,.019),amp*.73,420,3900,.00027,"hit",.32)
    def movement(self,k):
        s=self.speed
        if k=="JumpBoot":
            # Push-off starts under the ball of one foot; grit is thrown back.
            t=.008; self.noise(t,.079*s,.49,170,2200,.005,"rise",.82)
            p=t+.048*s
            self.sole(p,.61,.70,self.u(118,164),False)
            self.noise(p+.009,.060*s,.52,490,4760,.002,"slide",.78)
            self.grit(p+.016,.097*s,self.r.randint(12,20),.28,1150,5300)
            self.straps(p+.011,.145*s,.42); self.hardware(p+self.u(.074,.115),.14)
        else:
            d,load,fr,count={"LandSoft":(.82,.65,128,9),"LandFirm":(1.,.97,99,18),"LandHeavy":(1.24,1.19,77,26)}[k]
            t=.005; gap=self.u(.022,.051)*d
            self.sole(t,load,d,fr*self.u(.90,1.12),k!="LandSoft")
            self.sole(t+gap,load*self.u(.45,.67),d*.91,fr*1.24,False)
            self.noise(t+.011,.090*d,.30*load,380,4780,.004,"hit",.85)
            self.grit(t+.009,.105*d,count,.31*load,940,5700)
            self.straps(t+.024,.124*d,.40*load); self.hardware(t+gap+self.u(.030,.056),.17*load)
            if k=="LandHeavy":
                self.noise(t+.042,.145,.28,49,335,.012,"slide",.58)
                self.grit(t+.072,.13,9,.17,450,1730,.76)
    def swing(self):
        # Sleeve/shaft leave the shoulder, quiet turbulence near the head of
        # the pick; overlapping band ranges simulate a moving air wake.
        p=.004; d=self.u(.130,.178)
        self.straps(p,.098*self.speed,.33)
        self.noise(p+.012,d,.57,58,560,.01,"rise",.33)
        self.noise(p+.042,d*.72,.54,220,1770,.01,"slide",.46)
        self.noise(p+.063,d*.56,.19,1070,3450,.01,"slide",.46)
        self.straps(p+d*.83,.062*self.speed,.31)
    def strike(self,k):
        # Each face has a different energy split (mineral contact, iron head,
        # structural modes, fracture, loose material). Hz are modal centres,
        # not tuned note pitches. The same worn iron transient unifies the tool.
        p=self.u(.0021,.0039); size=self.u(.87,1.13)
        rock={
          "HitSandstone": ([(172,1),(409,.62),(771,.29),(1354,.18)],.014,.79,.22,.72),
          "HitLimestone": ([(265,1),(682,.71),(1324,.39),(2191,.23)],.019,.82,.33,.83),
          "HitShale":     ([(331,.79),(923,.83),(1927,.64),(3613,.36)],.013,.73,.21,.67),
          "HitGranite":   ([(191,1),(514,.86),(1257,.59),(2468,.37),(4197,.14)],.028,1.,.57,1.),
          "HitOre":       ([(246,.85),(751,.83),(1613,.58),(2947,.41),(4707,.16)],.022,.94,.73,.95),
          "HitResist":    ([(392,.78),(1133,.46),(1940,.29)],.014,.38,1.04,.58),
        }[k]
        modes,decay,body,steel,hit=rock
        self.noise(p,.017*size,hit*.96,250,6700,.00024,"hit",.28)
        self.modes(p+.0005,modes,decay*size,body,.00058,.073,.025)
        self.noise(p+.0018,.049*size,body*.64,75,1140,.001,"hit",.39)
        self.modes(p+.00025,[(863,.91),(1841,.76),(2999,.41),(4826,.22)],.024*size,steel,.00033,.065,.010)
        self.noise(p+.002,.026*size,steel*.52,1210,7160,.00045,"hit",.29)
        # Mitt/shaft coupling, absorbs iron late rather than a sine ping.
        self.modes(p+.0015,[(216,.46),(643,.28),(1043,.16)],.013,.32,.00055,.11)
        if k=="HitSandstone":
            self.noise(p+.004,.160*size,.69,230,3550,.0026,"hit",.84)
            self.grit(p+.010,.155*size,40,.46,970,5490,.42)
            self.noise(p+.022,.097*size,.25,460,2410,.006,"slide",.92)
        elif k=="HitLimestone":
            for j in range(3):
                q=p+self.u(.007,.056)
                self.noise(q,self.u(.013,.039),self.u(.23,.48),650,5300,.00038,"hit",.79)
            self.noise(p+.011,.104*size,.47,380,2210,.002,"hit",.72)
            self.grit(p+.010,.190*size,18,.35,1180,4540,.67)
        elif k=="HitShale":
            tt=p+.002
            for j in range(self.r.randint(5,8)):
                tt+=self.u(.002,.009)*(1+j*.12); a=.60*math.exp(-j*.19); h=self.u(1390,3100)
                self.noise(tt,.014*size,a,560,6750,.00016,"hit",.75)
                self.modes(tt+.00022,[(h,.72),(h*1.92,.61),(h*2.67,.23)],.007*size,a,.00013,.083)
            self.noise(tt,.053*size,.24,410,4400,.0025,"slide",.83)
            self.grit(tt+.003,.116*size,13,.28,1200,6560,.90)
        elif k=="HitGranite":
            self.noise(p+.004,.075*size,.60,87,1550,.0009,"hit",.54)
            self.modes(p+.006,[(197,.53),(405,.29),(1479,.28)],.018*size,.46,.0007,.11)
            self.grit(p+.015,.165*size,12,.31,920,4760,.94)
        elif k=="HitOre":
            self.noise(p+.004,.081*size,.43,230,2300,.0009,"hit",.57)
            # Loose inclusions: irregular short dull clinks, not pitched rewards.
            for j in range(self.r.randint(2,4)):
                q=p+self.u(.015,.106); a=self.u(.15,.30)*math.exp(-q*5)
                self.modes(q,[(1363,1),(2712,.62),(4722,.39)],.012*size,a,.0004,.19,.008)
                self.noise(q,.015,a*.65,1200,5100,.0003)
            self.grit(p+.010,.145*size,16,.28,1170,5020,.68)
        else:
            self.noise(p+.005,.059*size,.48,490,5240,.002,"slide",.69)
            self.modes(p+self.u(.025,.045),[(936,.85),(2119,.52),(3411,.34)],.017*size,.33,.00035,.12)
            self.grit(p+.017,.064,3,.14,1000,3900)
    def rubble(self):
        n=self.r.randint(4,7); t=.005
        # Torque releases a few heavier lumps plus a settling sand skitter.
        for j in range(n):
            t+=self.u(.008,.033)*(1+j*.24)
            f=self.u(230,640)*(1+j*.12); a=.92*math.exp(-.27*j)
            self.noise(t,self.u(.023,.058),a*.80,95,3160,.0008,"hit",.76)
            self.modes(t+.001,[(f,.84),(f*1.97,.52),(f*3.09,.31)],self.u(.007,.018),a*.76,.0006,.11,.03)
            self.grit(t+.004,self.u(.027,.072),self.r.randint(3,7),a*.31,950,4560,.74)
        self.grit(.012,.28*self.speed,21,.25,650,3940,.54)
        self.noise(.023,.206*self.speed,.25,220,3030,.005,"slide",.93)
    def finish(self):
        b=self.b
        # Mild, very early scattering on the rock events only: no long baked room
        # reverb. In-engine attenuation should locate the event, not the tail.
        if self.f.startswith("Hit") or self.f=="Rubble":
            src=b[:]
            for ms,g in [(self.u(.009,.015),.052),(self.u(.021,.032),.030)]:
                d=round(ms*FS)
                for i in range(len(b)-d): b[i+d]+=src[i]*g
        # DC rejection below useful content; softened upper edge with >8k present.
        low=0.; hi=0.; ah=1-math.exp(-TAU*13500/FS); al=1-math.exp(-TAU*33/FS)
        for i,v in enumerate(b):
            hi+=ah*(v-hi); low+=al*(hi-low); b[i]=hi-low
        pk=max(abs(v) for v in b)
        last=max(i for i,v in enumerate(b) if abs(v)>pk*.00050)
        b=b[:min(len(b),last+round(.012*FS))]
        n=len(b); fadein=round(.001*FS); fadeout=round(.010*FS)
        for i in range(fadein): b[i]*=.5-.5*math.cos(math.pi*i/fadein)
        for i in range(fadeout): b[n-1-i]*=.5-.5*math.cos(math.pi*i/fadeout)
        # 20ms gated block RMS, not silence-padded full-file RMS. A soft peak
        # ceiling protects coincident sharp layers while preserving crest factor.
        blk=FS//50; eng=[sum(v*v for v in b[i:i+blk])/len(b[i:i+blk]) for i in range(0,n,blk)]
        floor=max(eng)*.014; active=[e for e in eng if e>=floor]
        act=math.sqrt(sum(active)/len(active)); pkdb,bodydb=LEVEL[self.f]
        scale=min(lin(bodydb+self.u(-.65,.65))/(act+1e-9),lin(pkdb+self.u(-.65,.65))/(pk+1e-9))
        x=[v*scale for v in b]; x[0]=x[-1]=0.0
        return x

def generate():
    OUT.mkdir(parents=True,exist_ok=True)
    for fam,count in COUNTS.items():
        stats=[]
        for variation in range(1,count+1):
            v=Voice(fam,variation)
            if fam.startswith("Land") or fam=="JumpBoot": v.movement(fam)
            elif fam=="PickSwing": v.swing()
            elif fam=="Rubble": v.rubble()
            else: v.strike(fam)
            sig=v.finish()
            path=OUT/f"SW_MF_{fam}_{variation:02}.wav"
            samples=array.array("h",(round(x*32767) for x in sig))
            if sys.byteorder!="little": samples.byteswap()
            with wave.open(str(path),"wb") as wf:
                wf.setnchannels(1); wf.setsampwidth(2); wf.setframerate(FS); wf.writeframes(samples.tobytes())
            stats.append((len(sig)/FS,db(max(abs(x) for x in sig)),db(math.sqrt(sum(x*x for x in sig)/len(sig)))))
        print(f"{fam:14} {count:2d}  {min(x[0] for x in stats):.3f}..{max(x[0] for x in stats):.3f}s  peak {min(x[1] for x in stats):.1f}..{max(x[1] for x in stats):.1f} dBFS  rms {min(x[2] for x in stats):.1f}..{max(x[2] for x in stats):.1f}")
if __name__=="__main__": generate()
