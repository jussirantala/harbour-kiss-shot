#!/usr/bin/env python3
"""Cut the game's sound effects out of the downloaded source recordings.

Usage: tools/make-sounds.py DOWNLOAD_DIR OUTPUT_DIR
DOWNLOAD_DIR holds one sub-directory per source (see SOURCES; the files are not in the
repository, see sounds/CREDITS.txt for where to get them). Needs ffmpeg. Output: mono
16-bit 44100 Hz WAV files.
"""
import array, os, subprocess, sys, tempfile, wave

RATE = 44100

# name -> file under DOWNLOAD_DIR
SOURCES = {
    "cymeon": "cymeon-hits/p.mp3",
    "za": "za-clack/p.mp3",
    "amber": "amber-hit/p.mp3",
    "lukas": "lukas-bill/p.mp3",
    "kelsey2": "kelsey-hit2/p.mp3",
    "kelsey3": "kelsey-hit3/p.mp3",
    "kvvcue": "kvv-cue/p.mp3",
    "kvvpocket": "kvv-pocket/p.mp3",
    "yarm": "yarm-fall/p.mp3",
    "lewis": "lewis-break/p.mp3",
    "reg": "reg-break/p.mp3",
}

# output name: group, source, onset (s, found exactly by find_onset), length (ms),
# fade-out (ms), ffmpeg filter or "".
DARK = "highpass=f=60,lowpass=f=1400"
CUTS = {
    "click1": ("click", "cymeon", 10.147, 130, 90, ""),
    "click2": ("click", "cymeon", 21.288, 130, 90, ""),
    "click3": ("click", "za", 0.0, 150, 100, ""),
    "click4": ("click", "amber", 5.067, 150, 100, ""),
    "click5": ("click", "kelsey2", 0.874, 150, 100, ""),
    "click6": ("click", "kelsey3", 0.744, 150, 100, ""),
    "click7": ("click", "lukas", 1.547, 130, 90, ""),
    "cushion1": ("cushion", "cymeon", 36.679, 170, 110, "highpass=f=50"),
    "cushion2": ("cushion", "kelsey3", 0.744, 160, 110, DARK),
    "cushion3": ("cushion", "amber", 5.067, 170, 120, DARK),
    "cue1": ("cue", "kvvcue", 0.41, 60, 30, "highpass=f=60"),
    "cue2": ("cue", "kvvcue", 2.41, 60, 30, "highpass=f=60"),
    "cue3": ("cue", "kvvcue", 4.37, 60, 30, "highpass=f=60"),
    "cue4": ("cue", "kvvcue", 6.80, 60, 30, "highpass=f=60"),
    "pocket1": ("pocket", "kvvpocket", 0.15, 950, 450, "highpass=f=60"),
    "pocket2": ("pocket", "kvvpocket", 1.67, 950, 450, "highpass=f=60"),
    "pocket3": ("pocket", "kvvpocket", 3.17, 950, 450, "highpass=f=60"),
    "pocket4": ("pocket", "kvvpocket", 4.68, 950, 450, "highpass=f=60"),
    "pocket5": ("pocket", "yarm", 0.0, 700, 350, "highpass=f=60"),
    "break1": ("break", "lewis", 0.35, 1400, 700, "highpass=f=40"),
    "break2": ("break", "reg", 0.82, 1400, 700, "highpass=f=40"),
}
# Per group: (peak target, loudness target) as fractions of full scale. A clip's gain is the
# smaller of what puts its peak at the peak target and what puts its RMS over the first 40 ms
# at the loudness target, so that a 1 ms spike is not left far quieter than a clack with a body.
TARGET = {"click": (0.85, 0.14), "cushion": (0.85, 0.16), "cue": (0.85, 0.2),
          "pocket": (0.85, 0.12), "break": (0.9, 0.2)}


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-v", "error", "-y", *args], check=True, stdin=subprocess.DEVNULL)


def read_wav(path):
    with wave.open(path) as w:
        assert w.getnchannels() == 1 and w.getframerate() == RATE and w.getsampwidth() == 2
        a = array.array("h")
        a.frombytes(w.readframes(w.getnframes()))
    return a


def write_wav(path, a):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(a.tobytes())


def find_onset(a, t0):
    lo = max(0, int((t0 - 0.03) * RATE))
    hi = min(len(a), int((t0 + 0.06) * RATE))
    peak = max(abs(x) for x in a[lo:hi])
    for i in range(lo, hi):
        if abs(a[i]) > 0.2 * peak:
            return max(0, i - int(0.002 * RATE))
    return lo


def main(dl, out):
    os.makedirs(out, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="ks-sounds-")
    decoded = {}
    for key, rel in SOURCES.items():
        p = os.path.join(tmp, key + ".wav")
        ffmpeg("-i", os.path.join(dl, rel), "-ac", "1", "-ar", str(RATE), "-c:a", "pcm_s16le", p)
        decoded[key] = read_wav(p)
    cut = {}
    for name, (group, src, t0, ms, fade, flt) in CUTS.items():
        a = decoded[src]
        start = find_onset(a, t0)
        raw = os.path.join(tmp, name + "-raw.wav")
        write_wav(raw, a[start:start + int(RATE * (ms + 50) / 1000)])
        chain = [flt] if flt else []
        chain.append("afade=t=in:d=0.001")
        chain.append("atrim=end=%f" % (ms / 1000))
        chain.append("afade=t=out:st=%f:d=%f:curve=qsin" % ((ms - fade) / 1000, fade / 1000))
        done = os.path.join(tmp, name + ".wav")
        ffmpeg("-i", raw, "-af", ",".join(chain), "-c:a", "pcm_s16le", done)
        cut[name] = (group, read_wav(done))
    for name, (group, a) in cut.items():
        peak_target, loud_target = TARGET[group]
        n = int(0.04 * RATE)
        rms = (sum(x * x for x in a[:n]) / n) ** 0.5
        gain = min(peak_target * 32767 / max(abs(x) for x in a), loud_target * 32767 / rms)
        write_wav(os.path.join(out, name + ".wav"),
                  array.array("h", (max(-32768, min(32767, int(x * gain))) for x in a)))
    print("wrote", len(CUTS), "files to", out)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
