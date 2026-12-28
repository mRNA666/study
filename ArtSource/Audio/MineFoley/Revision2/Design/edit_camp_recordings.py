"""MineFoley Camp Revision 2 -- edit real CC0 recordings only, no synthesizer.

Offline, deterministic. RecordedSources/Camp contains the published source
audio and a license/author/page/media URL/SHA256 JSON for each item.
BigSoundBank recordings are original WAVs; Freesound recordings are the
official public HQ MP3 encodings of real recordings (not the login-gated WAV).
See CAMP_SOURCE_CREDITS.md and CAMP_EDIT_DECISIONS.json for traceability.
"""
from pathlib import Path
import subprocess
import functools
import hashlib
import json
import wave
import numpy as np
import imageio_ffmpeg

RATE=48000
DESIGN=Path(__file__).resolve().parent
BASE=DESIGN.parent.parent
SOURCE=BASE/'RecordedSources'/'Camp'
OUT=DESIGN.parent/'Waves'
FFMPEG=imageio_ffmpeg.get_ffmpeg_exe()

# Source, in, out, insertion, peak dBFS, HP, LP, onset fade, tail fade.
# One brief naturally performed clothing motion is the basic response.
# Very quiet secondary sounds (paper, table/gear) never imply a purchase.
def L(src,a,b,delay=0,peak=-15.2,hp=90,lp=7000,fi=.006,fo=.024):
    return dict(source=src,start=a,end=b,insert=delay,target_peak_dbfs=peak,
                highpass_hz=hp,lowpass_hz=lp,fade_in=fi,fade_out=fo)

# Exact time selections reviewed against original envelope and material.
# Dialogue opens with a restrained one-shot; bed has a natural release.
recipes={
'NpcForeman_01': [
 L('FS_870604_cotton',20.470,20.747,peak=-15.2,lp=6500),
 L('BSB_2805_map',.329,.603,delay=.003,peak=-25.0,hp=180,lp=5900,fi=.016,fo=.043)],
'NpcForeman_02': [
 L('FS_870604_cotton',9.461,9.754,peak=-15.4,lp=6600),
 L('BSB_0785_paper',12.257,12.455,delay=.065,peak=-26.8,hp=180,lp=5800)],
'NpcSmith_01': [
 L('FS_555307_jacket',1.917,2.227,peak=-15.3,hp=90,lp=6600),
 L('BSB_0575_belt',2.713,2.963,delay=.035,peak=-26.7,hp=180,lp=4600)],
'NpcSmith_02': [
 L('FS_870604_cotton',50.84,51.14,peak=-15.0,hp=90,lp=6500),
 L('BSB_0575_belt',1.109,1.413,delay=0,peak=-26.5,hp=150,lp=4950)],
'NpcAppraiser_01': [
 L('FS_555307_jacket',13.304,13.610,peak=-15.8,lp=6500),
 L('BSB_1190_plate',.344,.547,delay=.045,peak=-28.0,hp=120,lp=3900)],
'NpcAppraiser_02': [
 L('FS_870604_cotton',24.18,24.48,peak=-15.5,lp=6400),
 L('BSB_1190_plate',17.399,17.702,delay=0,peak=-27.5,hp=120,lp=4000)],
'NpcBuyer_01': [
 L('FS_870604_cotton',63.40,63.70,peak=-16.0,lp=6700),
 L('BSB_0785_paper',1.285,1.554,delay=.015,peak=-24.5,hp=135,lp=6200)],
'NpcBuyer_02': [
 L('FS_555307_jacket',16.122,16.442,peak=-15.5,lp=6800),
 L('BSB_0785_paper',9.218,9.503,delay=.015,peak=-26.0,hp=180,lp=6000)],
'NpcBroker_01': [
 L('FS_870604_cotton',49.04,49.34,peak=-14.9,lp=6400)],
'NpcBroker_02': [
 L('FS_555307_jacket',15.826,16.114,peak=-15.3,hp=90,lp=6800),
 L('BSB_0575_belt',2.001,2.283,delay=.006,peak=-26.5,hp=160,lp=4100)],
'NpcBank_01': [
 L('FS_555307_jacket',.316,.582,peak=-16.1,hp=110,lp=6600),
 L('BSB_0785_paper',8.204,8.455,delay=.023,peak=-24.6,hp=165,lp=6000)],
'NpcBank_02': [
 L('FS_870604_cotton',32.736,33.005,peak=-15.6,hp=95,lp=6600),
 L('BSB_0785_paper',4.55,4.832,delay=.007,peak=-25.4,hp=160,lp=6200)],
'NpcEnforcer_01': [
 L('FS_870604_cotton',48.430,48.692,peak=-15.0,hp=80,lp=5300),
 L('BSB_0576_canvas',.020,.221,delay=.046,peak=-27.4,hp=80,lp=3200)],
'NpcEnforcer_02': [
 L('FS_870604_cotton',29.04,29.34,peak=-15.0,hp=80,lp=5400),
 L('BSB_0576_canvas',4.157,4.435,delay=.018,peak=-27.2,hp=80,lp=3150)],
'NpcGeneric_01': [
 L('FS_555307_jacket',14.90,15.20,peak=-15.1,hp=95,lp=6300,fi=.010,fo=.032)],
'NpcGeneric_02': [
 L('BSB_1104_coat',3.48,3.78,peak=-15.4,hp=120,lp=5500,fi=.008,fo=.026)],
'BedSettle_01': [
 L('FS_150445_bed',16.890,18.046,peak=-12.2,hp=48,lp=7600,fi=.014,fo=.080)],
'BedSettle_02': [
 L('FS_150445_bed',.092,1.212,peak=-13.0,hp=55,lp=7800,fi=.012,fo=.075),
 L('BSB_3060_wood',.037,.466,delay=.200,peak=-25.4,hp=110,lp=3950,fi=.018,fo=.050)],
'BedSettle_03': [
 L('FS_150445_bed',35.300,36.570,peak=-13.0,hp=50,lp=7800,fi=.010,fo=.070),
 L('BSB_0576_canvas',5.022,5.282,delay=.115,peak=-25.2,hp=68,lp=2450,fi=.008,fo=.030)],
'BedSettle_04': [
 L('FS_856380_bed',77.059,78.292,peak=-14.2,hp=52,lp=7500,fi=.015,fo=.090),
 L('BSB_3056_wood',.180,.865,delay=.193,peak=-27.0,hp=140,lp=4200,fi=.020,fo=.050)],
}

@functools.lru_cache(None)
def raw(source):
    meta=json.loads((SOURCE/(source+'.json')).read_text(encoding='utf-8-sig'))
    p=SOURCE/meta['file']
    assert hashlib.sha256(p.read_bytes()).hexdigest().lower()==meta['sha256'].lower(),p
    assert meta['license']=='CC0 1.0'
    return np.frombuffer(subprocess.check_output(
       [FFMPEG,'-v','error','-i',str(p),'-ac','1','-ar',str(RATE),'-f','f32le','pipe:1']),
       dtype='<f4').copy()

def curve(n):
    return np.sin(np.linspace(0,np.pi/2,n))**2

def edit(d):
    src=raw(d['source'])
    a,b=round(d['start']*RATE),round(d['end']*RATE)
    assert 0<=a<b<=len(src),d
    # EQ only on the recording. Avoid adding any oscillator, fake noise,
    # artificial reverb, pitch shift or aggressive gating.
    pad=round(.025*RATE)
    left=max(a-pad,0)
    s=np.asarray(src[left:min(b+pad,len(src))],dtype='<f4')
    chain=f"highpass=f={d['highpass_hz']}:p=2,lowpass=f={d['lowpass_hz']}:p=2"
    filt=np.frombuffer(subprocess.check_output([
       FFMPEG,'-v','error','-f','f32le','-ar',str(RATE),'-ac','1','-i','pipe:0',
       '-af',chain,'-f','f32le','pipe:1'],input=s.tobytes()),dtype='<f4')
    t=filt[a-left:b-left].copy().astype(np.float64)
    t-=np.mean(t)
    ni=min(len(t)//3,max(2,round(d['fade_in']*RATE)))
    no=min(len(t)//3,max(2,round(d['fade_out']*RATE)))
    t[:ni]*=curve(ni)
    t[-no:]*=curve(no)[::-1]
    srcpk=max(np.max(np.abs(t)),1e-9)
    gain=min(10**(d['target_peak_dbfs']/20)/srcpk,10**(13/20))
    t*=gain
    return t, float(20*np.log10(gain))

def db(x):
    return float(20*np.log10(max(x,1e-12)))

def metrics(x):
    return dict(duration_s=round(len(x)/RATE,4),peak_dbfs=round(db(np.max(np.abs(x))),2),
        rms_dbfs=round(db(np.sqrt(np.mean(x*x))),2),dc=round(float(np.mean(x)),8))

def main():
    OUT.mkdir(parents=True,exist_ok=True)
    all_edits={}
    used=set()
    for name,layers in recipes.items():
        bed=name.startswith('BedSettle')
        # Small quiet cushion, no recorded chatter or unrelated rooms.
        lead=round((.010 if bed else .006)*RATE)
        end=max(round((d['insert']+d['end']-d['start'])*RATE) for d in layers)
        out=np.zeros(lead+end+round(.014*RATE),dtype=np.float64)
        desc=[]
        for d in layers:
            t,gain=edit(d)
            q=lead+round(d['insert']*RATE)
            out[q:q+len(t)]+=t
            desc.append(dict(d,applied_gain_db=round(gain,3)))
            used.add(d['source'])
        # Preserve relative dynamics; only trim headroom if layered transient adds.
        maxpeak=10**((-11.2 if bed else -13.5)/20)
        gain=min(1,maxpeak/max(np.max(np.abs(out)),1e-9))
        out *= gain
        q=np.rint(np.clip(out, -1,1)*32767).astype('<i2')
        assert q[0]==q[-1]==0
        assert np.max(np.abs(q.astype(np.int32)))<32000
        assert len(q)<=(1.30 if bed else .42)*RATE
        p=OUT/f'SW_MF_{name}.wav'
        with wave.open(str(p),'wb') as w:
            w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
            w.writeframes(q.tobytes())
        m=metrics(q.astype(float)/32767)
        all_edits[p.name]=dict(layers=desc,master_gain_db=round(db(gain),3),
                               sha256=hashlib.sha256(p.read_bytes()).hexdigest(),**m)
        print(f'{p.name} {m["duration_s"]:.3f}s {m["peak_dbfs"]:.1f} peak {m["rms_dbfs"]:.1f} RMS')
    used_meta={s:json.loads((SOURCE/(s+'.json')).read_text(encoding='utf-8-sig')) for s in sorted(used)}
    (DESIGN/'CAMP_EDIT_DECISIONS.json').write_text(
       json.dumps(dict(sources=used_meta,edits=all_edits),indent=2,ensure_ascii=False),encoding='utf-8')
    lines=['# 脏金・拟音二版：营地交互与睡觉',
           '',
           '所有输出基于真实实录，不含生成器振荡器、程序噪声、游戏原版音频、音乐或人声。',
           '只做素材截取、单声道、轻度高低通 EQ、短淡变和音量调整；没有人工混响或改变速度/音高。',
           'NPC 对话无实际交易动作，音效缩短为衣袖、衣料、地图纸张及微弱物件/台面接触；床为真实身体床面运动、被褥、木框承重等。',
           '游戏参考：《The Outer Worlds》声音设计团队访谈（[A Sound Effect](https://www.asoundeffect.com/the-outer-worlds-sound/)），只借鉴短时、柔和、基于真实道具的拟音思路，未下载成品游戏音效。',
           '',
           '## 已核验的源录音（CC0 1.0）',
           '创作者明确授权商业使用、修改和再分发；致谢为可选但仍记录。BigSoundBank 使用网页公开的原始 WAV；Freesound 使用公开 HQ MP3（并非登录后下载的无损原文件）。',
           '每个源文件对应同名 JSON 含原网页、实际媒体 URL、作者、许可、日期和 SHA-256；原录音/公开预览编码均留在 RecordedSources/Camp。',
           '']
    for key,meta in used_meta.items():
        lines.append(f'- {key} — [{meta["description"]}]({meta["page_url"]}) · {meta["author"]} · [CC0 1.0]({meta["license_url"]}) · {meta["source_format"]}')
    lines+=['','## 成品与实际剪辑段落','','| SoundWave | 总时长 | 源（实际秒段 → 输出位置） | 峰值 dBFS | RMS dBFS |','|---|---:|---|---:|---:|']
    for name,m in all_edits.items():
        sources='; '.join(f'{l["source"]} {l["start"]:.3f}–{l["end"]:.3f}s → {l["insert"]:.3f}s' for l in m['layers'])
        lines.append(f'| {name} | {m["duration_s"]:.3f}s | {sources} | {m["peak_dbfs"]:.1f} | {m["rms_dbfs"]:.1f} |')
    lines+=['','完整每层 EQ、淡变、增益及文件哈希见 CAMP_EDIT_DECISIONS.json。','输出均 48kHz/16bit PCM/mono。']
    (DESIGN/'CAMP_SOURCE_CREDITS.md').write_text('\n'.join(lines)+'\n',encoding='utf-8')

if __name__=='__main__':
    main()


