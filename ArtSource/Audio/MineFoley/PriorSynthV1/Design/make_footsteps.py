"""Render 12 deterministic original utility-boot surface contacts, without samples.
Python 3 standard library, 48 kHz / 16-bit mono. No device, libraries or input audio.
A heel cushions a fast pressure pulse; the sole bends/rolls and releases several
short broadband contact clusters. Dirt and chipped rock carry different spectra.
"""
from __future__ import annotations
from pathlib import Path
import array
import math
import random
import sys
import wave

SR = 48000
WAVES = Path(__file__).resolve().parent.parent / "Waves"
TAU = 2 * math.pi


def band(x, hz, q=0.72):
    """Broad bandpass, peak gain unity. Damped grains, never played as notes."""
    w = TAU * hz / SR
    alpha = math.sin(w) / (2 * q)
    b = alpha / (1 + alpha)
    a1, a2 = -2 * math.cos(w) / (1 + alpha), (1 - alpha) / (1 + alpha)
    y = []
    x1 = x2 = y1 = y2 = 0.0
    for v in x:
        new = b*(v-x2) - a1*y1 - a2*y2
        y.append(new)
        x2, x1, y2, y1 = x1, v, y1, new
    rms = math.sqrt(sum(v*v for v in y)/max(1,len(y)))
    # Noise excitation is broad and not perfectly even; avoid quiet-band outliers.
    return [v/(rms+0.008) for v in y]


def grain(out, rng, when, duration, attack, decay, strength, bands, rough=0):
    n = min(len(out) - int(when*SR), int(duration*SR))
    if n <= 0:
        return
    j = int(when*SR)
    raw = [rng.uniform(-1, 1) for _ in range(n)]
    components = [(band(raw, freq, q), weight) for freq, q, weight in bands]
    rate = rng.uniform(17,41)
    phase = rng.uniform(-math.pi, math.pi)
    norm = 1 / sum(abs(weight) for _, weight in components)
    for k in range(n):
        t = k / SR
        e = (-math.expm1(-t/attack)) * math.exp(-t/decay)
        e *= min(1.0, (n-k)/max(1,int(.005*SR)))
        irregular = 1.0 - rough + rough*(0.5+0.5*math.sin(TAU*rate*t+phase))
        out[j+k] += norm * strength * e * irregular * sum(row[k]*weight for row,weight in components)


def pressure(out, rng, at, amp, fq, tail):
    # Broadband heel impulse into two highly damped soles/ground bodies.
    # Time-varying contact width, no oscillator continues past the short impact.
    j = int(at*SR)
    for ratio, fraction, phase in [(1,.76,0), (1.72,.24,.23)]:
        f0 = fq * ratio * rng.uniform(.95,1.05)
        for k in range(min(len(out)-j, int(6*tail*SR))):
            t = k/SR
            fphase = TAU*f0*(.72*t+.28*.011*(-math.expm1(-t/.011)))
            env = -math.expm1(-t/.003) * math.exp(-t/tail)
            out[j+k] += amp*fraction*env*math.sin(fphase + phase)


def render(mine, i):
    rng = random.Random((0xD191 if mine else 0x7091) + i*197)
    # Alternate pressure and roll character; interleave soft, firm and dragging plants.
    weigh = [1, .94, 1.08, .99, .93, 1.05][i]
    heel = .0025 + rng.uniform(0,.0015)
    toe = heel + [0.049,.041,.061,.046,.053,.036][i] * rng.uniform(.91,1.10)
    dur = (.345 if mine else .305) + .007*(i%3)
    out = [0.0]*int(dur*SR)
    pressure(out,rng,heel,.66*weigh, rng.uniform(72,91) if mine else rng.uniform(62,80), .018 if mine else .022)
    pressure(out,rng,toe,.23/weigh,rng.uniform(88,117),.014)
    # Heel rubber, ball/toe rubber: lower body and noisy bark, distinct from grit.
    grain(out,rng,heel,.135,.0019 if mine else .0047,.024,.44*weigh,
          [(175,.66,.64),(450,.62,.30),(980,.72,.08)])
    grain(out,rng,toe,.13,.004,.028,.32,[(198,.63,.56),(590,.7,.32),(1190,.72,.12)],.17)
    # Boot upper shifting under the miner's weight.
    grain(out,rng,heel+.018,.14,.014,.037,.14,[(410,.65,.38),(760,.63,.40),(1830,.7,.22)],.36)
    if not mine:
        # Packed earth under rubber: diffuse dispersing scuff with dull isolated grains.
        grain(out,rng,heel+.006,.135,.007,.034,.30,
              [(460,.63,.34),(1020,.68,.45),(2120,.67,.21)],.20)
        grain(out,rng,toe+.005,.178,.014,.04,.17,
              [(560,.74,.23),(1200,.65,.53),(2530,.6,.24)],.27)
        spots = sorted(rng.uniform(.007,.117) for _ in range(5+i%3))
        for at in spots:
            fc=rng.uniform(690,2050)
            grain(out,rng,at,.027,.0015,.006,rng.uniform(.026,.073),
                  [(fc,.78,.68),(fc*1.58,.74,.32)])
    else:
        # Crisper sole hitting firm stone. Several loose chips settle independently.
        grain(out,rng,heel,.039,.0009,.008,.42,
              [(780,.72,.40),(1720,.74,.38),(2900,.70,.22)])
        grain(out,rng,toe+.005,.110,.007,.024,.22,
              [(720,.65,.34),(1550,.8,.37),(2540,.74,.29)],.27)
        spots=[(.005,.23),(.012,.18),(.032,.13),(toe+.016,.15),(toe+.047,.105),
               (toe+.087,.074),(toe+.132,.050)]
        for j,(at,level) in enumerate(spots):
            fc=rng.uniform(1050,2480)
            at *= rng.uniform(.87,1.16)
            grain(out,rng,at,.036,.0006 if j<3 else .001,.0045 if j<3 else .008,
                  level*rng.uniform(.83,1.17),[(fc,.9,.62),(min(4000,fc*1.62),1,.38)])
        # Dust arriving last, without a baked tunnel reverb (UE spatialises the source).
        grain(out,rng,toe+.075,.154,.013,.036,.045,
              [(940,.71,.28),(1940,.69,.44),(2820,.8,.28)],.42)
    # DC and very low sub energy off. A tiny cosine taper ensures click-free boundaries.
    last_x = last_y = 0.0
    a = math.exp(-TAU*38/SR)
    for k,v in enumerate(out):
        y = a*(last_y+v-last_x)
        out[k]=y
        last_y,last_x=y,v
    peak = max(abs(v) for v in out)
    target = (0.51 if not mine else 0.55)*weigh
    eof = int(.010*SR)
    for k in range(eof):
        f=(1-math.cos(math.pi*k/(eof-1)))*.5
        out[-1-k] *= f
    pcm = array.array("h", [int(round(v*target*32767/peak)) for v in out])
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm


if __name__ == "__main__":
    WAVES.mkdir(exist_ok=True, parents=True)
    for mine, group in [(False,"StepCamp"),(True,"StepMine")]:
        for i in range(6):
            pcm = render(mine,i)
            f=WAVES / f"SW_MF_{group}_{i+1:02d}.wav"
            with wave.open(str(f),"wb") as wav:
                wav.setparams((1,2,SR,0,"NONE","not compressed"))
                wav.writeframes(pcm.tobytes())
            print(f.name, len(pcm), "samples")

