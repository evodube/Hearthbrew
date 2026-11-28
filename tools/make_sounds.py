#!/usr/bin/env python3
"""The lab's sounds, synthesized and baked to WAV for the SKSE plugin (Data/SKSE/Plugins/Hearthbrew/Sounds).

    python3 tools/make_sounds.py

All mono, 16-bit, 48 kHz, made here from noise and sine waves. done.wav and the menu sounds (ui_*) come from
Hearthcooking; the RECORDED ones below are credited in assets/download/README.txt.
  grind_N     the pestle grinding in the stone mortar              pour_N    powder poured from a dish
  plop_N      powder landing in the water                          drip_N    a drop off the spout
  clink_N     glass or stone set down                              knob_N    the brazier's pawl clicking up its post
  bellows_N   a pump of the bellows                                coal_N    a lump of charcoal dropped in the pan
  ignite      the coals catching                                   chop_N    the knife through something onto the board
  cork        the vial stoppered                                   fizzle    a Failed brew
  squish_N    berries squeezed
  loop_flame / loop_simmer   seamless loops the DLL fades in and out
"""
import math
import os
import wave

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets", "game_sounds")
SR = 48000
rng = np.random.default_rng(23)


# recorded, not made here (BigSoundBank.com, CC0): left as they are
RECORDED = ("loop_flame", "loop_simmer", "loop_boil", "chop_", "clink_", "grind_", "bellows_", "squish_", "light_", "ignite", "drip_", "coal_", "cork", "stopper_", "pourliq_", "mash_", "egg_")


def write(name, x):
    if name.startswith(RECORDED):
        return
    x = np.clip(np.asarray(x, dtype=np.float64), -1.0, 1.0)
    with wave.open(os.path.join(OUT, name + ".wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes((x * 32767.0).astype("<i2").tobytes())


def noise(sec):
    return rng.standard_normal(int(sec * SR))


def biquad(x, kind, f0, q=0.7071, gain_db=0.0):
    A = 10 ** (gain_db / 40.0)
    w0 = 2 * math.pi * f0 / SR
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2 * q)
    if kind == "lowpass":
        b = [(1 - cw) / 2, 1 - cw, (1 - cw) / 2]; a = [1 + alpha, -2 * cw, 1 - alpha]
    elif kind == "highpass":
        b = [(1 + cw) / 2, -(1 + cw), (1 + cw) / 2]; a = [1 + alpha, -2 * cw, 1 - alpha]
    elif kind == "bandpass":
        b = [alpha, 0, -alpha]; a = [1 + alpha, -2 * cw, 1 - alpha]
    else:  # peaking
        b = [1 + alpha * A, -2 * cw, 1 - alpha * A]; a = [1 + alpha / A, -2 * cw, 1 - alpha / A]
    b = [v / a[0] for v in b]
    a = [v / a[0] for v in a]
    y = np.zeros_like(x)
    x1 = x2 = y1 = y2 = 0.0
    for i, xi in enumerate(x):
        yi = b[0] * xi + b[1] * x1 + b[2] * x2 - a[1] * y1 - a[2] * y2
        y[i] = yi
        x2, x1, y2, y1 = x1, xi, y1, yi
    return y


def env(n, attack, decay):
    t = np.arange(n) / SR
    return np.minimum(1.0, t / max(attack, 1e-4)) * np.exp(-t / decay)


def norm(x, peak):
    m = np.max(np.abs(x)) or 1.0
    return x / m * peak


def tone(f, sec, decay, phase=0.0):
    t = np.arange(int(sec * SR)) / SR
    return np.sin(2 * np.pi * f * t + phase) * np.exp(-t / decay)


def chirp(f0, f1, sec, decay):
    n = int(sec * SR)
    t = np.arange(n) / SR
    f = f0 * (f1 / f0) ** (t / sec)
    return np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / decay)


def pad(x, sec):
    return np.concatenate([x, np.zeros(int(sec * SR))])


def mixat(out, x, at):
    a = int(at * SR)
    b = min(len(out), a + len(x))
    if a < len(out):
        out[a:b] += x[: b - a]


def loopify(y, sec, xf=0.25):
    n, k = int(sec * SR), int(xf * SR)
    loop = y[:n].copy()
    loop[:k] = loop[:k] * np.linspace(0, 1, k) + y[n:n + k] * np.linspace(1, 0, k)
    return loop



def grinds():
    for i in range(6):
        sec = 0.28 + 0.06 * rng.random()
        n = int(sec * SR)
        grit = noise(sec) * (rng.random(n) < 0.06) * 3.0  # granules cracking under the pestle
        scrape = biquad(noise(sec), "bandpass", 900 + 500 * rng.random(), 1.2)
        x = biquad(scrape + biquad(grit, "highpass", 1800), "lowpass", 5200)
        shape = np.sin(np.linspace(0, math.pi, n)) ** 0.8
        write(f"grind_{i}", norm(x * shape, 0.55))


def pours():
    for i in range(3):
        sec = 0.4
        n = int(sec * SR)
        flutter = 0.6 + 0.4 * np.sin(np.linspace(0, 2 * math.pi * (9 + 4 * rng.random()), n)) * rng.random()
        x = biquad(noise(sec), "highpass", 2200) * flutter * np.sin(np.linspace(0, math.pi, n))
        write(f"pour_{i}", norm(x, 0.35))


def drops():
    for i in range(6):
        f0, f1 = 900 + 400 * rng.random(), 1700 + 900 * rng.random()
        x = chirp(f0, f1, 0.09, 0.025)
        write(f"drip_{i}", norm(pad(x, 0.12), 0.5))
    for i in range(3):
        x = chirp(700 + 200 * rng.random(), 420, 0.12, 0.04) + 0.4 * biquad(noise(0.12), "bandpass", 1500, 2.0) * env(int(0.12 * SR), 0.001, 0.02)
        write(f"plop_{i}", norm(x, 0.4))


def clinks():
    for i in range(4):
        sec = 0.45
        out = np.zeros(int(sec * SR))
        base = 2300 + 600 * rng.random()
        for k, (r, a) in enumerate(((1.0, 1.0), (1.73, 0.55), (2.61, 0.35), (3.9, 0.2))):
            out += a * tone(base * r * (1 + 0.01 * rng.random()), sec, 0.09 / (1 + k * 0.5), rng.random() * 6)
        thud = biquad(noise(sec), "lowpass", 600) * env(int(sec * SR), 0.0005, 0.012)
        write(f"clink_{i}", norm(out * 0.6 + thud, 0.4))


def knobs():
    for i in range(3):
        out = np.zeros(int(0.22 * SR))
        for c in range(3 + i):
            click = biquad(noise(0.01), "bandpass", 3200 + 400 * rng.random(), 3.0) * env(int(0.01 * SR), 0.0002, 0.0015)
            mixat(out, click, 0.02 + c * 0.045)
        write(f"knob_{i}", norm(out, 0.45))


def squishes():
    for i in range(4):
        sec = 0.32
        n = int(sec * SR)
        body = biquad(noise(sec), "lowpass", 700 + 300 * rng.random()) * env(n, 0.02, 0.09)
        out = body * 0.8
        for c in range(4 + i):
            pop = chirp(900 + 900 * rng.random(), 300 + 200 * rng.random(), 0.03, 0.008)
            mixat(out, pop * (0.3 + 0.4 * rng.random()), 0.02 + rng.random() * 0.2)
        write(f"squish_{i}", norm(out, 0.5))


def corks():
    sec = 0.25
    n = int(sec * SR)
    thump = chirp(260, 120, sec, 0.03)
    squeak = biquad(noise(sec), "bandpass", 1300, 4.0) * env(n, 0.01, 0.04)
    write("cork", norm(thump + 0.5 * squeak, 0.6))
    sec = 1.2
    n = int(sec * SR)
    hiss = biquad(noise(sec), "highpass", 2500) * env(n, 0.02, 0.35)
    sag = chirp(520, 180, sec, 0.4)
    write("fizzle", norm(hiss * 0.6 + sag * 0.5, 0.45))


def brazier():
    for i in range(3):
        # the bellows: a breath of air (a wash rising and falling), and the creak of the boards
        sec = 0.6
        n = int(sec * SR)
        t = np.linspace(0, 1, n)
        shape = np.sin(np.pi * np.clip(t * 1.4, 0, 1)) ** 1.5
        air = biquad(noise(sec), "bandpass", 500 + 120 * i, 0.6) * shape
        creak = chirp(220 + 30 * i, 160, 0.12, 0.05)
        out = air
        mixat(out, creak * 0.25, 0.0)
        write(f"bellows_{i}", norm(out, 0.45))
    for i in range(3):
        # a lump of charcoal dropped in the iron pan: a dull knock and a rattle of crumbs
        sec = 0.3
        out = np.zeros(int(sec * SR))
        knock = biquad(noise(0.08), "bandpass", 700 + 150 * i, 1.5) * env(int(0.08 * SR), 0.001, 0.02)
        mixat(out, knock, 0.0)
        ring = tone(1900 + 200 * rng.random(), 0.25, 0.06) * 0.15
        mixat(out, ring, 0.0)
        for c in range(5):
            tick = biquad(noise(0.01), "highpass", 2500) * env(int(0.01 * SR), 0.0005, 0.003)
            mixat(out, tick * 0.3, 0.03 + rng.random() * 0.2)
        write(f"coal_{i}", norm(out, 0.5))
    # the coals catching: a soft whump and a crackle
    sec = 1.4
    n = int(sec * SR)
    whump = biquad(noise(sec), "lowpass", 260) * env(n, 0.05, 0.3)
    out = whump
    for c in range(30):
        tick = biquad(noise(0.012), "bandpass", 1500 + 2500 * rng.random(), 2.0) * env(int(0.012 * SR), 0.0005, 0.003)
        mixat(out, tick * (0.2 + 0.4 * rng.random()), 0.1 + rng.random() * 1.2)
    write("ignite", norm(out, 0.5))


def chops():
    for i in range(4):
        # the knife through something soft and onto the board: a short wet cut and a wooden knock
        sec = 0.22
        n = int(sec * SR)
        knock = biquad(noise(sec), "bandpass", 420 + 60 * i, 2.0) * env(n, 0.001, 0.025)
        cut = biquad(noise(sec), "bandpass", 2600 + 300 * i, 1.0) * env(n, 0.002, 0.012) * 0.5
        write(f"chop_{i}", norm(knock + cut, 0.5))


def loops():
    sec = 4.0
    n = int((sec + 0.5) * SR)
    # the coals' fire: a soft roar with a slow flicker
    flick = 0.75 + 0.25 * norm(biquad(rng.standard_normal(n), "lowpass", 3), 1.0)
    x = biquad(noise(sec + 0.5), "lowpass", 420) * flick + 0.15 * biquad(noise(sec + 0.5), "bandpass", 1200, 0.8)
    write("loop_flame", norm(loopify(x, sec), 0.45))
    # a simmer: small bubbles popping now and then over a low wash
    out = 0.08 * biquad(noise(sec + 0.5), "lowpass", 800)
    for k in range(int(sec * 9)):
        at = rng.random() * sec
        b = chirp(500 + 700 * rng.random(), 900 + 900 * rng.random(), 0.05, 0.012)
        mixat(out, b * (0.3 + 0.7 * rng.random()), at)
    write("loop_simmer", norm(loopify(out, sec), 0.5))


def main():
    os.makedirs(OUT, exist_ok=True)
    grinds()
    pours()
    drops()
    clinks()
    knobs()
    squishes()
    brazier()
    corks()
    loops()


if __name__ == "__main__":
    main()
