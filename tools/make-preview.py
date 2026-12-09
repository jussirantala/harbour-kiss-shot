#!/usr/bin/env python3
"""Mix a 10 s demo of the sounds (same clip choice and volume mapping as src/audio.cpp).
Usage: tools/make-preview.py SOUNDS_DIR OUT.wav"""
import array, math, random, sys, wave

RATE = 44100


def load(path):
    with wave.open(path) as w:
        a = array.array("h")
        a.frombytes(w.readframes(w.getnframes()))
    return [x / 32768 for x in a]


def hardness(c):
    n = int(RATE * 0.03)
    tot = 1e-9 + sum(x * x for x in c[:n])
    return sum((c[i] - c[i - 1]) ** 2 for i in range(1, n)) / tot


def clips(d, stem):
    out = []
    for i in range(1, 9):
        try:
            out.append(load("%s/%s%d.wav" % (d, stem, i)))
        except FileNotFoundError:
            break
    return sorted(out, key=hardness)


def main(d, out):
    rnd = random.Random(7)
    lib = {s: clips(d, s) for s in ("click", "cushion", "pocket", "cue", "break")}
    mix = [0.0] * (RATE * 10)

    def play(kind, t, vol):
        n = len(lib[kind])
        if kind in ("click", "cushion") and n > 1:
            idx = min(max(round(vol * (n - 1)) + rnd.randint(-1, 1), 0), n - 1)
        else:
            idx = rnd.randrange(n)
        step = 0.94 + 0.12 * rnd.random()
        amp = vol ** 0.8 * 0.9
        c = lib[kind][idx]
        pos, i = 0.0, int(t * RATE)
        while pos < len(c) - 1 and i < len(mix):
            k = int(pos)
            mix[i] += (c[k] + (c[k + 1] - c[k]) * (pos - k)) * amp
            pos += step
            i += 1

    play("cue", 0.2, 0.7)
    for j, v in enumerate((0.1, 0.25, 0.45, 0.65, 0.85, 1.0)):
        play("click", 1.0 + 0.45 * j, v)
    for j, v in enumerate((0.2, 0.5, 0.9)):
        play("cushion", 3.8 + 0.5 * j, v)
    play("pocket", 5.6, 0.8)
    play("pocket", 7.0, 0.5)
    play("cue", 8.0, 1.0)
    play("break", 8.05, 1.0)
    peak = max(abs(x) for x in mix)
    g = 0.9 / peak if peak > 0.9 else 1
    with wave.open(out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(array.array("h", (int(max(-1, min(1, x * g)) * 32767) for x in mix)).tobytes())
    print("peak before limiting", round(peak, 2))


main(sys.argv[1], sys.argv[2])
