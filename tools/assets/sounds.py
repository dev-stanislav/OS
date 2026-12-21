#!/usr/bin/env python3
"""Synthesise the interface sounds (standard library only): 48 kHz, 16 bit, mono WAV.

One instrument for the whole system: a struck glass bar, made of a few decaying
sine partials, over an optional soft pad.  The notes come from D major pentatonic
so that sounds which overlap still agree.  Rising means "begins, more", falling
means "ends, less"; errors are low and short, never harsh.
"""
import array
import math
import os
import random
import sys
import wave

OUT = os.path.join(os.path.dirname(__file__), "..", "..", "assets", "dist", "Sounds")
RATE = 48000
NOTES = {n: i for i, n in enumerate("C C# D D# E F F# G G# A A# B".split())}


def hz(note):
    return 440 * 2 ** ((NOTES[note[:-1]] + 12 * (int(note[-1]) + 1) - 69) / 12)


class Sound:
    def __init__(self, seconds):
        self.data = [0.0] * int(seconds * RATE)

    def strike(self, note, at, level=1.0, decay=0.5, bright=1.0, attack=0.003):
        """Glass bar: inharmonic partials, the higher the faster they fade."""
        base, start = hz(note), int(at * RATE)
        for ratio, gain, speed in ((1, 1, 1), (2.0, 0.22, 1.6), (2.76, 0.20 * bright, 2.6), (5.4, 0.07 * bright, 5.0)):
            step, tau = 2 * math.pi * base * ratio / RATE, decay / speed * RATE
            if base * ratio > RATE * 0.4:
                continue
            for i in range(start, min(len(self.data), start + int(tau * 7))):
                n = i - start
                rise = 0.5 - 0.5 * math.cos(math.pi * min(1, n / (attack * RATE)))
                self.data[i] += level * gain * rise * math.exp(-n / tau) * math.sin(step * n)
        return self

    def pad(self, note, at, length, level, swell=0.4):
        """Three slightly detuned voices that open and close slowly."""
        base, start, count = hz(note), int(at * RATE), int(length * RATE)
        for detune in (-0.0016, 0, 0.0019):
            step = 2 * math.pi * base * (1 + detune) / RATE
            for n in range(min(count, len(self.data) - start)):
                t = n / count
                env = math.sin(math.pi / 2 * min(1, t / swell)) ** 2 * math.cos(math.pi / 2 * max(0, (t - swell) / (1 - swell))) ** 2
                p = step * n
                self.data[start + n] += level / 3 * env * (math.sin(p) + 0.28 * math.sin(2 * p) + 0.09 * math.sin(3 * p))
        return self

    def noise(self, at, length, level, low, high, shape=2.0, seed=1):
        """Band limited noise that glides from `low` to `high` Hz and fades."""
        rng, start, count = random.Random(seed), int(at * RATE), int(length * RATE)
        a = b = 0.0
        for n in range(min(count, len(self.data) - start)):
            t = n / count
            f = 2 * math.sin(math.pi * min(0.24, low * (high / low) ** t / RATE))
            x = rng.uniform(-1, 1)
            a += f * b                      # state variable filter, band output
            b += f * (x - a - 0.55 * b)
            env = min(1, t / 0.04) * (1 - t) ** shape
            self.data[start + n] += level * env * b
        return self

    def room(self, mix, size=1.0, feedback=0.62):
        """A small, dark room: four damped combs and one all-pass."""
        wet = [0.0] * len(self.data)
        for delay in (1423, 1777, 2039, 2297):
            d, line, last = int(delay * size), None, 0.0
            line = [0.0] * d
            for i, x in enumerate(self.data):
                y = line[i % d]
                last += 0.35 * (y - last)
                line[i % d] = x + feedback * last
                wet[i] += y / 4
        d = 613
        line = [0.0] * d
        for i, x in enumerate(wet):
            y = line[i % d]
            line[i % d] = x + 0.5 * y
            wet[i] = y - 0.5 * line[i % d]
        self.data = [x + mix * w for x, w in zip(self.data, wet)]
        return self

    def save(self, name, peak_db):
        fade = int(0.04 * RATE)
        for i in range(fade):
            self.data[-1 - i] *= i / fade
        scale = 10 ** (peak_db / 20) / max(abs(v) for v in self.data)
        rng = random.Random(7)              # triangular dither keeps tails clean
        samples = array.array("h", (round(v * scale * 32767 + rng.random() - rng.random()) for v in self.data))
        if sys.byteorder == "big":
            samples.byteswap()
        path = os.path.join(OUT, name + ".wav")
        with wave.open(path, "wb") as out:
            out.setnchannels(1)
            out.setsampwidth(2)
            out.setframerate(RATE)
            out.writeframes(samples.tobytes())
        rms = 20 * math.log10(math.sqrt(sum((v * scale) ** 2 for v in self.data) / len(self.data)))
        print("%-13s %.2f s  peak %5.1f dBFS  rms %6.1f dBFS  %3d KB" % (
            name, len(self.data) / RATE, peak_db, rms, os.path.getsize(path) // 1024))


def main():
    os.makedirs(OUT, exist_ok=True)
    # Sunrise: a pad opens while four notes climb, the last one stays in the air.
    (Sound(2.8).pad("D3", 0, 2.7, 0.42).pad("A3", 0.08, 2.6, 0.34).pad("F#4", 0.3, 2.4, 0.16)
     .strike("D4", 0.10, 0.34, 0.60, 0.5, 0.012).strike("A4", 0.34, 0.36, 0.65, 0.5, 0.010)
     .strike("E5", 0.58, 0.32, 0.70, 0.6, 0.008).strike("F#5", 0.86, 0.36, 0.75, 0.6, 0.008)
     .room(0.55, 1.35, 0.72).save("startup", -10))
    Sound(0.9).strike("A5", 0, 0.8, 0.16, 0.8).strike("D6", 0.11, 1, 0.22, 0.7).room(0.4).save("notification", -14)
    Sound(0.55).strike("D4", 0, 1, 0.10, 0.5).strike("A3", 0.10, 1, 0.13, 0.4).room(0.22, 0.8, 0.45).save("error", -13)
    (Sound(0.55).noise(0, 0.30, 1.0, 2600, 500, 1.6, 3).strike("D4", 0.17, 0.30, 0.07, 0.2)
     .strike("A3", 0.21, 0.24, 0.09, 0.2).room(0.2, 0.8, 0.4).save("trash", -16))
    (Sound(0.42).noise(0, 0.045, 1.0, 5200, 3000, 1.2, 5).noise(0.085, 0.07, 0.8, 3000, 1500, 1.6, 6)
     .strike("D6", 0.09, 0.10, 0.06, 0.3).room(0.22, 0.7, 0.4).save("screenshot", -15))
    Sound(0.09).strike("D5", 0, 1, 0.018, 0.6, 0.0015).save("volume", -17)
    Sound(0.6).strike("F#5", 0, 0.8, 0.09, 0.6).strike("A4", 0.09, 1, 0.14, 0.5).room(0.3, 0.9, 0.5).save("lock", -15)
    Sound(0.6).strike("A4", 0, 0.8, 0.09, 0.6).strike("F#5", 0.09, 1, 0.14, 0.5).room(0.3, 0.9, 0.5).save("unlock", -15)


if __name__ == "__main__":
    main()
