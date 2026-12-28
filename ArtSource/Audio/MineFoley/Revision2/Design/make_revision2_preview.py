"""Offline source verification and A/B comparison for the recorded Foley bank (not game playback)."""
from pathlib import Path
from collections import Counter
from array import array
import sys,math,wave,hashlib,json
# Canonical wave paths are replaced after this staging check; old bank stays untouched in PriorSynthV1.
root=Path(__file__).resolve().parents[2]
v1=root/'PriorSynthV1/Waves'
v2=root/'Revision2/Waves'
out=root/'Revision2/Preview'
out.mkdir(exist_ok=True)
expected=dict(JumpBoot=4,LandSoft=4,LandFirm=4,LandHeavy=4,PickSwing=4,
HitSandstone=5,HitLimestone=5,HitShale=5,HitGranite=5,HitOre=4,HitResist=4,Rubble=4,
NpcForeman=2,NpcSmith=2,NpcAppraiser=2,NpcBuyer=2,NpcBroker=2,NpcBank=2,NpcEnforcer=2,NpcGeneric=2,
BedSettle=4,StepCamp=6,StepMine=6)
names=sorted(f'SW_MF_{key}_{i:02d}' for key,n in expected.items() for i in range(1,n+1))
SR=48000
def data(path):
    with wave.open(str(path),'rb') as w:
        assert (w.getnchannels(),w.getsampwidth(),w.getframerate(),w.getcomptype())==(1,2,SR,'NONE'),str(path)
        a=array('h',w.readframes(w.getnframes()))
        if sys.byteorder!='little': a.byteswap()
    assert a
    return a
def ms(a):
    return len(a)/SR
def db(v):
    return round(20*math.log10(max(v,1e-12)/32768),2)
def sha(a):
    return hashlib.sha256(a.tobytes()).hexdigest()
def summary(a):
    pk=max(abs(x) for x in a)
    rms=math.sqrt(sum(x*x for x in a)/len(a))
    start=next((i for i,x in enumerate(a) if abs(x)>pk*.08),len(a))
    return dict(duration_s=round(ms(a),5), peak_dbfs=db(pk),rms_dbfs=db(rms),start_threshold_ms=round(1000*start/SR,1),sha256_pcm=sha(a))
assert sorted(p.stem for p in v2.glob('SW_MF_*.wav'))==names
assert sorted(p.stem for p in v1.glob('SW_MF_*.wav'))==names
records=[]
old_hashes=set()
new_hashes=set()
for name in names:
    a=data(v1/(name+'.wav'))
    b=data(v2/(name+'.wav'))
    old_stats=summary(a)
    new_stats=summary(b)
    assert new_stats['peak_dbfs'] < -.05 and new_stats['peak_dbfs'] > -36 and .04<=new_stats['duration_s']<=2.5,(name,new_stats)
    assert new_stats['sha256_pcm']!=old_stats['sha256_pcm'],name
    assert new_stats['sha256_pcm'] not in new_hashes,name
    old_hashes.add(old_stats['sha256_pcm']);new_hashes.add(new_stats['sha256_pcm'])
    records.append(dict(asset=name,old=old_stats,new=new_stats))
assert not (old_hashes&new_hashes), 'Old samples unintentionally retained'

# Dry sequence: same exact runtime gain within each pair, no peak normalizing individual hits.
# Sequence avoids placing unrelated FX on top of physical contact, mimicking an easy walking/mining routine.
scene=[
 (.10,'StepCamp',1,.58),(.49,'StepCamp',3,.58),(.84,'JumpBoot',2,.74),(1.39,'LandFirm',2,.8),
 (2.02,'StepMine',1,.62),(2.43,'StepMine',3,.62),
 (3.05,'PickSwing',1,.34),(3.22,'HitSandstone',2,.92),
 (4.13,'PickSwing',2,.34),(4.3,'HitLimestone',1,.90),
 (5.18,'PickSwing',3,.34),(5.35,'HitShale',3,.91),
 (6.24,'PickSwing',4,.34),(6.42,'HitGranite',1,.92),
 (7.43,'HitResist',1,.7),
 (8.18,'PickSwing',2,.34),(8.38,'HitOre',2,.82),(8.59,'Rubble',3,.22),
 (9.45,'NpcForeman',1,.47),(10.15,'NpcSmith',2,.47),(10.86,'NpcAppraiser',1,.47),
 (11.58,'NpcBuyer',1,.47),(12.30,'NpcBroker',1,.47),(13.01,'NpcBank',2,.47),(13.72,'NpcEnforcer',1,.47),
 (14.42,'NpcGeneric',1,.47),(15.13,'BedSettle',2,.74)]
duration=17.0
# Pair sections separately first for easier listening; identical sequence and absolute mix gain.
def mix(path):
    result=[0.] * round(duration*SR)
    for t,key,n,g in scene:
        a=data(path/f'SW_MF_{key}_{n:02d}.wav');offset=round(t*SR)
        if offset+len(a)>len(result): raise RuntimeError('Preview extends beyond section '+key)
        for i,x in enumerate(a): result[offset+i]+=g*x
    return result
a=mix(v1); b=mix(v2)
scale=min(1., 30000/max(max(abs(v) for v in a),max(abs(v) for v in b),1))
def save(samples,path):
    output=array('h',(round(x*scale) for x in samples))
    if sys.byteorder!='little': output.byteswap()
    with wave.open(str(path),'wb') as w:
        w.setparams((1,2,SR,0,'NONE','not compressed'));w.writeframes(output.tobytes())
save(b,out/'MineFoley_Recorded_V2.wav')
save(a+[0.]*SR+b,out/'MineFoley_AB_Old_then_Recorded.wav')
(out/'AB_index.json').write_text(json.dumps(dict(sample_rate=SR,old_start=0,new_start=18.,length_per_bank=duration,applied_gain=scale,scene=scene),indent=2),encoding='utf-8')
(root/'Revision2/Design/verification_manifest.json').write_text(json.dumps(dict(total=len(records),old_pcm_set=len(old_hashes),new_pcm_set=len(new_hashes),groups=expected,records=records),indent=2)+'\n',encoding='utf-8')
print(f'RECORDED_FOLEY_WAV_OK: {len(records)} unique replacements; all PCM16 mono 48k, no clipping, old set disjoint; A/B length {2*duration+1:.1f}s')
