#!/usr/bin/env python3
"""Synthesise the cushion sounds (sounds/cushion1-4.wav): a ball hitting a cloth-covered rubber rail.

Usage: tools/make-cushion.py OUTPUT_DIR      (python3 standard library only)
Recipe, per variant of hit strength s (0 soft .. 1 hard):
  thump  damped sine, 200+100*s Hz gliding down 25 % (tau 30 ms), decay tau 22+14*s ms
  body   damped sine at 2x the thump pitch (cloth/wood), decay tau 14 ms, 35 % level
  cloth  noise low-passed (2 one-pole stages at 250+900*s Hz), decay tau 12 ms
  bonk   (hard hits) damped sine 95 Hz, tau 40 ms, level 0.5*s: the wooden rail
All of it gets a 2 ms raised-cosine attack and a final low-pass (2 one-pole stages at
500+1000*s Hz) so that nothing is left above ~2 kHz, then a fade-out. Mono 16-bit 44.1 kHz.
src/audio.cpp has the same recipe as its fallback when the files are missing.
"""
import array, math, os, random, sys, wave

RATE = 44100
LENGTH_MS = 150
FADE_MS = 60
ATTACK_MS = 2.0
STRENGTHS = [0.0, 0.33, 0.66, 1.0]


def onepole(x, fc):
    a = 1 - math.exp(-2 * math.pi * fc / RATE)
    y, out = 0.0, []
    for v in x:
        y += (v - y) * a
        out.append(y)
    return out


def variant(s, seed):
    rnd = random.Random(seed)
    n = int(RATE * LENGTH_MS / 1000)
    f0 = 200 + 100 * s
    noise = onepole(onepole([rnd.uniform(-1, 1) for _ in range(n)], 250 + 900 * s), 250 + 900 * s)
    out = []
    phase = body_phase = bonk_phase = 0.0
    for i in range(n):
        t = i / RATE
        att = 0.5 - 0.5 * math.cos(math.pi * min(1.0, t / (ATTACK_MS / 1000)))
        f = f0 * (0.75 + 0.25 * math.exp(-t / 0.03))
        phase += 2 * math.pi * f / RATE
        body_phase += 2 * math.pi * 2 * f / RATE
        bonk_phase += 2 * math.pi * 95 / RATE
        v = (math.sin(phase) * math.exp(-t / (0.022 + 0.014 * s))
             + 0.35 * math.sin(body_phase) * math.exp(-t / 0.014)
             + 2.5 * noise[i] * math.exp(-t / 0.012)
             + 0.5 * s * math.sin(bonk_phase) * math.exp(-t / 0.04))
        out.append(v * att)
    out = onepole(onepole(out, 500 + 1000 * s), 500 + 1000 * s)
    fade = int(RATE * FADE_MS / 1000)
    for i in range(fade):
        k = n - fade + i
        out[k] *= 0.5 + 0.5 * math.cos(math.pi * i / fade)
    return out


def main(outdir):
    os.makedirs(outdir, exist_ok=True)
    for idx, s in enumerate(STRENGTHS, 1):
        x = variant(s, 1000 + idx)
        n40 = int(0.04 * RATE)
        rms = math.sqrt(sum(v * v for v in x[:n40]) / n40)
        gain = min(0.85 / max(abs(v) for v in x), 0.16 / rms)
        a = array.array("h", (max(-32768, min(32767, int(v * gain * 32767))) for v in x))
        with wave.open(os.path.join(outdir, "cushion%d.wav" % idx), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(RATE)
            w.writeframes(a.tobytes())
    print("wrote", len(STRENGTHS), "files to", outdir)


if __name__ == "__main__":
    main(sys.argv[1])
