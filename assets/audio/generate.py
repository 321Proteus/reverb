#!/usr/bin/env python3
"""Makes the minihost's test samples in this directory.

48 kHz, mono, 16-bit WAV files, each peaking at -1 dBFS, for
`signal [main|side] assets/audio/NAME.wav`. Standard library only:

    python3 assets/audio/generate.py
"""
import math
import os
import random
import struct

RATE = 48000
PEAK = 10 ** (-1 / 20)  # -1 dBFS
HERE = os.path.dirname(os.path.abspath(__file__))


def write(name, samples):
    """Normalizes @p samples to PEAK and writes them as NAME.wav"""
    top = max(abs(s) for s in samples) or 1.0
    data = b"".join(
        struct.pack("<h", int(round(s / top * PEAK * 32767))) for s in samples
    )
    fmt = struct.pack("<HHIIHH", 1, 1, RATE, RATE * 2, 2, 16)
    body = (b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt +
            b"data" + struct.pack("<I", len(data)) + data)
    with open(os.path.join(HERE, name + ".wav"), "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)
    print(f"{name}.wav: {len(samples) / RATE:.2f} s")


def fade(samples, ms=5):
    """Short fades in and out, so that clips start and end on zero"""
    n = min(int(RATE * ms / 1000), len(samples) // 2)
    for i in range(n):
        g = i / n
        samples[i] *= g
        samples[-1 - i] *= g
    return samples


def pop():
    """A 40 ms click: a noise transient into a fast-decaying 1.2 kHz tone"""
    rnd = random.Random(1)
    out = []
    for i in range(int(RATE * 0.04)):
        t = i / RATE
        tone = math.sin(2 * math.pi * 1200 * t) * math.exp(-t * 150)
        noise = rnd.uniform(-1, 1) * math.exp(-t * 900)
        out.append(0.7 * tone + 0.5 * noise)
    return fade(out, 1)


def slide(f0, f1, seconds=0.5):
    """An exponential sweep from f0 to f1 Hz"""
    n = int(RATE * seconds)
    k = math.log(f1 / f0) / seconds
    # phase of f0 * e^(k t), integrated
    return fade([
        math.sin(2 * math.pi * f0 * (math.exp(k * i / RATE) - 1) / k)
        for i in range(n)
    ], 10)


def piano_note(key, seconds):
    """A piano-like tone: decaying, slightly stretched harmonics"""
    f = 440 * 2 ** ((key - 69) / 12)
    out = []
    for i in range(int(RATE * seconds)):
        t = i / RATE
        v = 0.0
        for h in range(1, 9):
            fh = f * h * math.sqrt(1 + 0.0004 * h * h)  # string stiffness
            if fh > RATE / 2:
                break
            v += math.sin(2 * math.pi * fh * t) * math.exp(-t * (1.5 + h)) / h
        attack = min(1.0, t / 0.003)
        out.append(v * attack)
    return out


def piano_major_octave():
    """C4 to C5, the C major scale, 0.4 s a note with a little overlap"""
    keys = [60, 62, 64, 65, 67, 69, 71, 72]
    step, ring = int(RATE * 0.4), 0.6
    out = [0.0] * (step * (len(keys) - 1) + int(RATE * (0.4 + ring)))
    for n, key in enumerate(keys):
        note = piano_note(key, 0.4 + ring)
        for i, v in enumerate(note):
            out[n * step + i] += v
    return fade(out, 20)


def kick_808():
    """A plain 808-style kick: a sine falling from 160 to 50 Hz, a long
    decay, a little saturation and a click on top"""
    out, phase = [], 0.0
    for i in range(int(RATE * 0.9)):
        t = i / RATE
        f = 50 + 110 * math.exp(-t * 30)
        phase += 2 * math.pi * f / RATE
        body = math.sin(phase) * math.exp(-t * 4.5)
        click = math.exp(-t * 2000) * 0.3
        out.append(math.tanh(1.5 * (body + click)))
    return fade(out, 1)


if __name__ == "__main__":
    write("pop", pop())
    write("woop", slide(100, 2000))
    write("major_octave", piano_major_octave())
    write("kick_808", kick_808())
