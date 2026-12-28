"""Create an offline dry audition of original one-shots. No devices, game, or external libraries."""
from array import array
from pathlib import Path
import hashlib,json,math,sys,wave
from collections import Counter
base=Path(__file__).resolve().parents[1]
src=base/'Waves'; out=base/'Preview'; out.mkdir(exist_ok=True)
rate=48000
def data(p):
    with wave.open(str(p),'rb') as w:
        assert (w.getnchannels(),w.getframerate(),w.getsampwidth())==(1,rate,2),p
        a=array('h',w.readframes(w.getnframes()))
        if sys.byteorder!='little': a.byteswap()
        return a
raw=sorted(src.glob('SW_MF_*.wav'))
assert len(raw)==84,len(raw)
digests=set(); groups=Counter(); stats=[]
for f in raw:
    a=data(f); peak=max(abs(x) for x in a)
    sha=hashlib.sha256(a.tobytes()).hexdigest()
    assert sha not in digests and peak<32767 and peak>1000,(f,peak)
    assert abs(a[0])<8 and abs(a[-1])<8,f
    digests.add(sha);groups[f.stem[6:].rsplit('_',1)[0]]+=1
    stats.append(dict(asset=f.stem,duration=round(len(a)/rate,4),peak_dbfs=round(20*math.log10(peak/32768),2)))
sequence=[
 (0.08,'StepCamp',1,1),(.43,'StepCamp',2,1),(.84,'JumpBoot',2,1),(1.48,'LandFirm',2,1),
 (2.15,'StepMine',1,1),(2.54,'StepMine',2,1),
 (3.03,'PickSwing',1,.80),(3.16,'HitSandstone',2,1),
 (3.96,'PickSwing',2,.80),(4.10,'HitLimestone',1,1),
 (4.94,'PickSwing',3,.80),(5.07,'HitShale',3,1),
 (5.92,'PickSwing',4,.8),(6.06,'HitGranite',1,1),
 (6.92,'HitResist',1,1),(7.65,'PickSwing',2,.8),(7.82,'HitOre',2,1),(7.95,'Rubble',3,.65),
 (8.75,'NpcForeman',1,1),(9.58,'NpcSmith',2,1),(10.40,'NpcAppraiser',1,1),
 (11.2,'NpcBuyer',1,1),(12.0,'NpcBroker',1,1),(12.8,'NpcBank',2,1),(13.62,'NpcEnforcer',1,1),
 (14.48,'BedSettle',2,1)]
mix=array('i',[0])*int(15.90*rate)
for t,key,take,gain in sequence:
    a=data(src/f'SW_MF_{key}_{take:02d}.wav'); k=round(t*rate)
    for j,v in enumerate(a): mix[k+j]+=round(v*gain)
peak=max(abs(x) for x in mix); scale=min(1,28800/max(1,peak))
pcm=array('h',(round(x*scale) for x in mix))
if sys.byteorder!='little': pcm.byteswap()
with wave.open(str(out/'MineFoley_Audition.wav'),'wb') as w:
    w.setparams((1,2,rate,0,'NONE','not compressed'));w.writeframes(pcm.tobytes())
(base/'Design'/'audio_index.json').write_text(json.dumps(dict(format='48000 Hz mono PCM16',total=len(raw),variants=dict(groups),files=stats),indent=2)+'\n',encoding='utf-8')
print(f'AUDITION_OK {len(raw)} waves; {len(groups)} categories; sample={len(mix)/rate:.2f}s; max raw sample peak={max(s["peak_dbfs"] for s in stats)} dBFS')
