"""Dirty Gold revision 2: field-recorded footsteps only.
All sample content derives from original, CC0 BigSoundBank recordings.
Processing: excerpt and channel choice, anti-aliased resampling, gentle EQ,
aligned real heel layer, click-free edges, active-interval loudness matching.
No oscillator, generated noise, procedural audio source, or external package.
Run with Python 3.13 from any directory; paths resolve from this file.
"""
from __future__ import annotations

import array
import hashlib
import math
from functools import lru_cache
from pathlib import Path
import sys
import wave
import json

SR = 48000
DESIGN = Path(__file__).resolve().parent
REVISION = DESIGN.parent
ORIGINAL = REVISION.parent / 'RecordedSources' / 'Footsteps'
OUTPUT = REVISION / 'Waves'
LICENSE = 'CC0 1.0 Universal / public-domain equivalent; source author permits editing, commercial use and redistribution.'
LICENSE_PAGE = 'https://bigsoundbank.com/licenses.html'
SOURCES = {
    '0085': ('BSB_0085_gravel_Pierre.wav', 'Step on gravels', 'Pierre',
             'https://bigsoundbank.com/step-on-gravel-s0085.html'),
    '0510': ('BSB_0510_gravel_JosephSardin.wav', 'Footsteps on gravels #1', 'Joseph SARDIN',
             'https://bigsoundbank.com/steps-on-gravels-s0510.html'),
    '3216': ('BSB_3216_mountain_path_Sardin_AxelineT.wav', 'Footsteps on Gravels #4',
             'Joseph SARDIN & Axeline T.',
             'https://bigsoundbank.com/footsteps-on-gravels-4-s3216.html'),
    '0606': ('BSB_0606_stone_stairs_JosephSardin.wav', 'Step, Shoe on Stone Staircase',
             'Joseph SARDIN', 'https://bigsoundbank.com/step-shoe-on-stone-staircase-s0606.html')
}
# source ID, start & end seconds, recorded mono/left/right channel,
# optional real shoe-on-stone heel excerpt start/end seconds, relative weight
# Choose quiet boundaries and an individual sole plant, not arbitrary slicing.
# Mono channel selection on ORTF source avoids interchannel phase cancellations.
CAMP = [
    ('3216', 4.382, 4.743, 1, (1.476,1.805), .48),
    ('3216', 6.485, 6.835, 0, (2.256,2.610), .46),
    ('3216', 7.192, 7.602, 1, (3.037,3.356), .43),
    ('3216', 8.556, 8.931, 1, (7.514,7.853), .57),
    ('3216',12.725,13.105, 1, (8.252,8.599), .49),
    ('3216',22.389,22.754, 1, (20.076,20.420), .49),
]
MINE = [
    ('0085', .570, .835, 0, None, 0),
    ('0510', 1.145, 1.468, 0, None, 0),
    ('0085', 2.835, 3.215, 0, None, 0),
    ('0510', 6.643, 6.984, 0, None, 0),
    ('0085', 5.577, 5.938, 0, None, 0),
    ('0510', 9.326, 9.765, 0, None, 0),
]


def rms(x):
    return math.sqrt(sum(v*v for v in x)/max(1,len(x)))


def sinc(x):
    return 1.0 if abs(x)<1e-12 else math.sin(math.pi*x)/(math.pi*x)


def resample(x, source_rate):
    if source_rate == SR:
        return x
    # 40-tap windowed sinc around each output sample. Avoid nonlinear time-stretch.
    ratio = source_rate / SR
    radius = 20
    cutoff = min(1,SR/source_rate)*.92
    out=[]
    for k in range(round(len(x)/ratio)):
        at=k*ratio
        base=int(at)
        samples=norm=0.0
        for i in range(max(0,base-radius+1),min(len(x),base+radius+1)):
            dist=at-i
            window=.42+.5*math.cos(math.pi*dist/radius)+.08*math.cos(2*math.pi*dist/radius)
            weight=cutoff*sinc(cutoff*dist)*window
            samples+=x[i]*weight
            norm+=weight
        out.append(samples/norm)
    return out


def read_excerpt(source, start, finish, channel):
    with wave.open(str(ORIGINAL / SOURCES[source][0]), 'rb') as w:
        fs, width, channels = w.getframerate(),w.getsampwidth(),w.getnchannels()
        assert 0<=channel<channels and width in (2,3)
        w.setpos(round(start*fs))
        raw=w.readframes(round(finish*fs)-round(start*fs))
    data=[int.from_bytes(raw[i+channel*width:i+(channel+1)*width], 'little', signed=True)
          / (1<<(8*width-1)) for i in range(0,len(raw),channels*width)]
    return resample(data,fs)


def butter(x, hz, high_pass=False):
    # A recording EQ only. Filter state is driven exclusively by sample data.
    omega=2*math.pi*hz/SR; c=math.cos(omega)
    alpha=math.sin(omega)/math.sqrt(2)
    a0=1+alpha; a1=-2*c/a0; a2=(1-alpha)/a0
    b0=((1+c) if high_pass else (1-c)) / (2*a0)
    b1=(-2 if high_pass else 2)*b0; b2=b0
    y=[]; x1=x2=y1=y2=0.0
    for v in x:
        out=b0*v + b1*x1 + b2*x2 - a1*y1 - a2*y2
        y.append(out);x2,x1,y2,y1=x1,v,y1,out
    return y


def onset(x):
    hop=96 # 2ms
    env=[rms(x[i:i+hop]) for i in range(0,min(len(x),int(.19*SR)),hop)]
    p=max(range(len(env)),key=env.__getitem__)
    body=env[p]
    # Find the FIRST sustained contact rise, not the loudest later toe crunch.
    # This preserves the genuine initial heel on a multi-peak footstep.
    start=p
    for i in range(p+1):
        if env[i]>=.25*body and sum(v>=.18*body for v in env[i:i+7])>=3:
            start=i
            break
    while start>0 and env[start-1]>.12*body:
        start-=1
    return start*hop


def fade(x, in_ms, out_ms):
    for i in range(min(len(x),round(in_ms*SR/1000))):
        a=(1-math.cos(math.pi*i/max(1,round(in_ms*SR/1000)-1)))*.5
        x[i]*=a
    for i in range(min(len(x),round(out_ms*SR/1000))):
        a=(1-math.cos(math.pi*i/max(1,round(out_ms*SR/1000)-1)))*.5
        x[-i-1]*=a
    return x


def active_rms(x, window_ms=80):
    size=max(1,min(len(x),int(window_ms*SR/1000)))
    return max(rms(x[i:i+size]) for i in range(0,len(x)-size+1,240))


def prepare(source, start, finish, channel, *, camp):
    x=read_excerpt(source,start,finish,channel)
    x=butter(x,45,True)
    x=butter(x,8500 if camp else 12300)
    # Camp earth has less airborne sharp grit. No transient flattening or exciter.
    if camp:
        dark=butter(x,1300)
        x=[.68*v+.32*u for v,u in zip(x,dark)]
    initial=onset(x)
    # Leave the natural pre-contact rustle, but remove excessive initial dead time.
    trim=min(round(.045*SR),max(0,initial-round(.024*SR)))
    x=x[trim:]
    return fade(x,5,52),initial-trim,trim


def add_heel(x, anchor, pair, ratio):
    # Align real sole-on-stone contact with existing gravel contact. Use only its
    # bass/body component so it cannot introduce a distinct second click.
    heel=read_excerpt('0606',pair[0],pair[1],0)
    heel=butter(heel,65,True)
    heel=butter(heel,460)
    heel=fade(heel,4,55)
    k=onset(heel)
    shift=anchor-k
    y=[0.0]*len(x)
    for j,v in enumerate(heel):
        if 0 <= j+shift < len(y):
            y[j+shift]=v
    gain=active_rms(x)*ratio / max(1e-8,active_rms(y))
    return [u+v*gain for u,v in zip(x,y)], shift, gain


def db(val):
    return 20*math.log10(max(1e-12,val))


def render(group,i,row):
    source,start,finish,channel,heel,weight=row
    camp=group=='StepCamp'
    x,anchor,trim=prepare(source,start,finish,channel,camp=camp)
    shift=gain_heel=0.0
    if heel:
        x,shift,gain_heel=add_heel(x,anchor,heel,weight)
    # Keep natural between-step dynamics without wildly different source mic distances.
    target_db=([-20.0,-21.1,-20.5,-20.7,-19.9,-21.0] if camp else
               [-19.8,-20.6,-19.9,-20.7,-19.7,-20.2])[i]
    gain=min(10**(target_db/20)/active_rms(x), 10**(-4.7/20)/max(abs(v) for v in x))
    x=fade([v*gain for v in x],2,12)
    pcm=array.array('h',[round(32767*max(-.999,min(.999,v))) for v in x])
    if sys.byteorder!='little': pcm.byteswap()
    name=f'SW_MF_{group}_{i+1:02d}.wav'
    f=OUTPUT/name
    with wave.open(str(f),'wb') as w:
        w.setparams((1,2,SR,0,'NONE','not compressed'))
        w.writeframes(pcm.tobytes())
    # Reopen actual delivered bytes. Verify zero boundary, PCM type, no clippings.
    with wave.open(str(f),'rb') as w:
        assert (w.getnchannels(),w.getsampwidth(),w.getframerate())==(1,2,SR)
        quant=array.array('h',w.readframes(w.getnframes()))
    assert quant[0]==quant[-1]==0 and max(abs(v) for v in quant)<32767
    yy=[v/32768 for v in quant]
    out={
      'name':name, 'source':source,'source_time_start_seconds':round(start+trim/SR,6),
      'source_time_end_seconds':finish,'channel':channel,'main_gain':round(gain,6),
      'heel_source':('0606' if heel else None),'heel_source_requested_seconds':heel,
      'heel_start_offset_seconds':round(shift/SR,6),'heel_gain_before_loudness_scale':round(gain_heel,6),
      'duration_ms':round(len(yy)*1000/SR,1),'peak_dBFS':round(db(max(abs(v) for v in yy)),2),
      'rms_dBFS':round(db(rms(yy)),2),'active_80ms_dBFS':round(db(active_rms(yy)),2),
      'dc_lsb':round(sum(quant)/len(quant),4),'sha256':hashlib.sha256(f.read_bytes()).hexdigest(),
    }
    print(name, f"{out['duration_ms']}ms  peak {out['peak_dBFS']} dBFS  active {out['active_80ms_dBFS']}dBFS")
    return out


def run():
    OUTPUT.mkdir(parents=True,exist_ok=True)
    rows=[render(g,i,row) for g,t in [('StepCamp',CAMP),('StepMine',MINE)] for i,row in enumerate(t)]
    assert len(set(d['sha256'] for d in rows))==12
    provenance=['# Revision 2 Footstep recordings — sources and cue edit list', '',
      'All audible content comes from CC0 real human footsteps; no game audio extraction, '
      'program-generated noise/oscillation, added music, microphone capture or reverb. '
      'Exact raw source originals (BWF WAV) are retained in RecordedSources/Footsteps.', '',
      'License: '+LICENSE+' ' + LICENSE_PAGE, '',
      '|Source ID|Title & author|Original source page|SHA-256 of downloaded WAV|',
      '|---|---|---|---|']
    for source,(filename,title,author,page) in SOURCES.items():
        provenance.append(f'|{source}|{title} — {author}|[{page}]({page})|{hashlib.sha256((ORIGINAL/filename).read_bytes()).hexdigest()}|')
    provenance += ['', 'Raw WAV download URIs published in the source-page AudioObject metadata:'] + [
        f'- [#{s}](https://bigsoundbank.com/UPLOAD/bwf-en/{s}.wav)' for s in SOURCES
    ] + ['','## Exact cuts and layers','',
         '|Cue|Main source|Time interval in source (seconds)|Channel (0=L/mono, 1=R)|Real heel (source #0606, seconds; placement relative to output start)|Duration|Peak dBFS|',
         '|---|---|---|---|---|---|---|']
    for d in rows:
        heel = (f"{d['heel_source_requested_seconds'][0]:.3f}–{d['heel_source_requested_seconds'][1]:.3f}; offset {d['heel_start_offset_seconds']:.6f}s"
                if d['heel_source'] else '—')
        provenance.append(f"|{d['name']}|#{d['source']}|{d['source_time_start_seconds']:.6f}–{d['source_time_end_seconds']:.6f}|{d['channel']}|{heel}|{d['duration_ms']}ms|{d['peak_dBFS']}|")
    provenance+=['','Camplike sound is the authentic mountain-path contact with the low body of a separate real shoe/stone recording aligned under the transient. The mine sounds use complete single gravel steps, switching source recordings for roughness diversity, not pitch-shifting duplicates. Edits include only channel selection, excerpt, gentle filters, level and edge fades. The low heel-layer offset can be negative: only its portion overlapping the main cue is included. See the script and JSON for exact gain and sample metadata.']
    (DESIGN/'footsteps_sources.md').write_text('\n'.join(provenance)+'\n',encoding='utf-8')
    (DESIGN/'footsteps_readback.json').write_text(json.dumps(rows,indent=2)+'\n',encoding='utf-8')


if __name__=='__main__':
    run()

