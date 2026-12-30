"""Generate the two BGM loops the demo map references (``town_peace`` / ``battle_epic``).

The map's ``bgm_zones`` point at ``town_peace`` and ``battle_epic`` but the art pack shipped no audio,
so ``AudioEngine`` silently fell back to its built-in pad. These are fully procedural, deterministic
44.1 kHz mono WAVs (16-bit PCM) written to ``assets/audio/bgm/``:

  town_peace   ~40 s  84 BPM, D major lute arpeggio + warm pad + sparse flute melody
  battle_epic  ~32 s  104 BPM, D minor string ostinato + taiko-ish drums + brass stabs

Both are loop-safe (tail folded back onto the head so the end matches the start).

Usage:
  python tools/artgen/audio_bgm.py
"""
from __future__ import annotations

import math
import struct
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "assets" / "audio" / "bgm"
SR = 44100

# Equal-temperament helper: midi note -> Hz
def hz(note: float) -> float:
    return 440.0 * (2.0 ** ((note - 69.0) / 12.0))


def adsr(n: int, a: float, d: float, s: float, r: float, sr: int = SR) -> np.ndarray:
    """Simple ADSR envelope over n samples (a/d/r in seconds, s = sustain level 0..1)."""
    env = np.ones(n, np.float32) * s
    ia = min(n, int(a * sr))
    if ia > 0:
        env[:ia] = np.linspace(0.0, 1.0, ia, endpoint=False, dtype=np.float32)
    id_ = min(n - ia, int(d * sr))
    if id_ > 0:
        env[ia:ia + id_] = np.linspace(1.0, s, id_, endpoint=False, dtype=np.float32)
    ir = min(n, int(r * sr))
    if ir > 0:
        env[n - ir:] *= np.linspace(1.0, 0.0, ir, endpoint=False, dtype=np.float32)
    return env


def pluck(freq: float, dur: float, bright: float = 0.5, sr: int = SR) -> np.ndarray:
    """Karplus-Strong plucked string with a soft lowpass on the noise burst."""
    n = int(dur * sr)
    if freq <= 0 or n <= 4:
        return np.zeros(max(n, 1), np.float32)
    period = max(2, int(sr / freq))
    rng = np.random.default_rng(int(freq * 13) & 0xFFFF)
    buf = rng.uniform(-1.0, 1.0, period).astype(np.float32)
    # lowpass the excitation: brighter => less smoothing
    k = 0.55 + 0.4 * bright
    for i in range(1, period):
        buf[i] = buf[i] * k + buf[i - 1] * (1.0 - k)
    out = np.zeros(n, np.float32)
    idx = 0
    prev = 0.0
    for i in range(n):
        v = buf[idx]
        out[i] = v
        prev = 0.5 * (v + prev)
        buf[idx] = prev * 0.996
        idx = (idx + 1) % period
    return out * adsr(n, 0.002, 0.05, 0.9, min(0.25, dur * 0.4))


def pad(freqs, dur: float, sr: int = SR, detune: float = 0.004, attack: float = 0.8) -> np.ndarray:
    """Warm multi-partial pad (two slightly detuned saws per note, low-passed)."""
    n = int(dur * sr)
    t = np.arange(n, dtype=np.float32) / sr
    out = np.zeros(n, np.float32)
    for f in freqs:
        for off in (-detune, 0.0, detune):
            ff = f * (1.0 + off)
            for h, amp in ((1, 0.5), (2, 0.22), (3, 0.12), (4, 0.06), (5, 0.03)):
                if ff * h > sr * 0.45:
                    continue
                out += amp * np.sin(2 * np.pi * ff * h * t).astype(np.float32)
    out /= max(1.0, len(freqs) * 3.0)
    return out * adsr(n, attack, 0.3, 0.75, min(0.9, dur * 0.3))


def flute(freq: float, dur: float, sr: int = SR) -> np.ndarray:
    n = int(dur * sr)
    t = np.arange(n, dtype=np.float32) / sr
    vib = 1.0 + 0.006 * np.sin(2 * np.pi * 5.2 * t)
    out = (np.sin(2 * np.pi * freq * t * vib) * 0.75
           + np.sin(2 * np.pi * freq * 2 * t * vib) * 0.12
           + np.sin(2 * np.pi * freq * 3 * t * vib) * 0.05).astype(np.float32)
    breath = np.random.default_rng(int(freq) & 1023).normal(0, 0.02, n).astype(np.float32)
    return (out + breath) * adsr(n, 0.12, 0.1, 0.7, min(0.5, dur * 0.5))


def kick(sr: int = SR) -> np.ndarray:
    n = int(0.28 * sr)
    t = np.arange(n, dtype=np.float32) / sr
    f = 118.0 * np.exp(-16.0 * t) + 46.0
    out = np.sin(2 * np.pi * np.cumsum(f) / sr).astype(np.float32)
    return out * adsr(n, 0.001, 0.12, 0.2, 0.1)


def snare(sr: int = SR) -> np.ndarray:
    n = int(0.2 * sr)
    rng = np.random.default_rng(7)
    noise = rng.normal(0, 1, n).astype(np.float32)
    noise = np.convolve(noise, np.array([0.25, 0.5, 0.25], np.float32), mode="same")
    t = np.arange(n, dtype=np.float32) / sr
    body = np.sin(2 * np.pi * 186.0 * t).astype(np.float32) * 0.5
    return (noise * 0.7 + body) * adsr(n, 0.001, 0.09, 0.15, 0.08)


def tom(f0: float, sr: int = SR) -> np.ndarray:
    n = int(0.34 * sr)
    t = np.arange(n, dtype=np.float32) / sr
    f = f0 * np.exp(-9.0 * t) + f0 * 0.6
    return np.sin(2 * np.pi * np.cumsum(f) / sr).astype(np.float32) * adsr(n, 0.002, 0.2, 0.15, 0.12)


def cymbal(sr: int = SR) -> np.ndarray:
    n = int(0.7 * sr)
    rng = np.random.default_rng(11)
    noise = rng.normal(0, 1, n).astype(np.float32)
    # crude high-pass by differencing
    hp = np.diff(noise, prepend=0.0)
    return hp * adsr(n, 0.002, 0.4, 0.1, 0.3) * 0.5


def brass(freq: float, dur: float, sr: int = SR) -> np.ndarray:
    n = int(dur * sr)
    t = np.arange(n, dtype=np.float32) / sr
    out = np.zeros(n, np.float32)
    for h, amp in ((1, 0.55), (2, 0.3), (3, 0.22), (4, 0.14), (5, 0.09), (6, 0.05)):
        out += amp * np.sin(2 * np.pi * freq * h * t).astype(np.float32)
    out += 0.05 * np.sin(2 * np.pi * freq * 1.005 * t).astype(np.float32)
    return out * adsr(n, 0.04, 0.12, 0.6, min(0.4, dur * 0.5))


def strings(freq: float, dur: float, sr: int = SR) -> np.ndarray:
    n = int(dur * sr)
    t = np.arange(n, dtype=np.float32) / sr
    out = np.zeros(n, np.float32)
    for off in (-0.006, 0.0, 0.006):
        f = freq * (1 + off)
        for h, amp in ((1, 0.5), (2, 0.26), (3, 0.16), (4, 0.1), (5, 0.06), (6, 0.04)):
            out += amp * np.sin(2 * np.pi * f * h * t).astype(np.float32)
    out /= 3.0
    # slow bow tremolo
    out *= (0.85 + 0.15 * np.sin(2 * np.pi * 4.5 * t)).astype(np.float32)
    return out * adsr(n, 0.15, 0.2, 0.8, min(0.4, dur * 0.4))


def add_at(buf: np.ndarray, clip: np.ndarray, at_sec: float, gain: float = 1.0, sr: int = SR, wrap: bool = True):
    """Mix clip into buf at a time offset; wraps around the loop when wrap=True."""
    start = int(at_sec * sr)
    n = len(buf)
    if not wrap:
        end = min(n, start + len(clip))
        buf[start:end] += clip[:end - start] * gain
        return
    i = 0
    while i < len(clip):
        pos = (start + i) % n
        take = min(len(clip) - i, n - pos)
        buf[pos:pos + take] += clip[i:i + take] * gain
        i += take


def reverb(buf: np.ndarray, taps=((0.031, 0.34), (0.067, 0.22), (0.113, 0.14), (0.191, 0.08),
                                  (0.283, 0.05)), sr: int = SR) -> np.ndarray:
    out = buf.copy()
    for delay, gain in taps:
        d = int(delay * sr)
        out[d:] += buf[:-d] * gain
        out[:d] += buf[-d:] * gain  # wrap the tail so the loop is seamless
    return out


def soft_clip(x: np.ndarray, drive: float = 1.0) -> np.ndarray:
    return np.tanh(x * drive) / math.tanh(drive) if drive > 0 else x


def normalize(x: np.ndarray, peak: float = 0.85) -> np.ndarray:
    m = float(np.max(np.abs(x))) or 1.0
    return (x / m * peak).astype(np.float32)


def write_wav(path: Path, mono: np.ndarray, sr: int = SR):
    path.parent.mkdir(parents=True, exist_ok=True)
    pcm = np.clip(mono, -1.0, 1.0)
    pcm16 = (pcm * 32767.0).astype("<i2")
    data = pcm16.tobytes()
    header = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt "
    header += struct.pack("<IHHIIHH", 16, 1, 1, sr, sr * 2, 2, 16)
    header += b"data" + struct.pack("<I", len(data))
    path.write_bytes(header + data)


# ---------------------------------------------------------------------------
# town_peace
# ---------------------------------------------------------------------------


def render_town_peace() -> np.ndarray:
    bpm = 84.0
    beat = 60.0 / bpm
    bars = 14  # 14 * 4 beats at 84 BPM ≈ 40 s
    dur = bars * 4 * beat
    n = int(dur * SR)
    buf = np.zeros(n, np.float32)

    # Chord bed: D - A/C# - Bm - G, two bars each (a gentle mediaeval cadence)
    chords = [
        (50, 57, 62, 66),   # D  (D3 A3 D4 F#4)
        (49, 57, 61, 64),   # A/C#
        (47, 54, 59, 62),   # Bm
        (43, 55, 59, 62),   # G
    ]
    bar_dur = 4 * beat
    for ci in range(bars // 2):
        root, *rest = chords[ci % len(chords)]
        freqs = [hz(root), hz(root - 12)] + [hz(m) for m in rest]
        seg = pad(freqs, bar_dur * 2 * 0.98, attack=0.7)
        add_at(buf, seg, ci * 2 * bar_dur, gain=0.5)

    # Lute arpeggio: eighth notes walking the chord tones with an occasional octave leap
    rng = np.random.default_rng(4242)
    pattern = [0, 1, 2, 3, 2, 1, 2, 1]
    step = beat * 0.5
    for b in range(bars):
        root, *rest = chords[(b // 2) % len(chords)]
        tones = [root + 12, root + 19, root + 24] + [m + 12 for m in rest]
        for i in range(8):
            note = tones[pattern[i] % len(tones)] + (12 if rng.random() < 0.12 else 0)
            add_at(buf, pluck(hz(note), beat * 1.9, bright=0.6), b * bar_dur + i * step, gain=0.3)

    # Sparse flute melody, two phrases
    phrase_a = [(62, 2), (64, 1), (66, 1), (69, 2), (66, 2)]
    phrase_b = [(64, 2), (62, 1), (59, 1), (57, 2), (62, 2)]
    for pi, phrase in enumerate((phrase_a, phrase_b, phrase_a)):
        t0 = (2 + pi * 4) * bar_dur
        tt = t0
        for note, beats in phrase:
            add_at(buf, flute(hz(note), beats * beat * 0.95), tt, gain=0.22)
            tt += beats * beat
    # Low drone
    add_at(buf, pad([hz(38), hz(50)], dur, attack=2.0), 0.0, gain=0.35)

    out = reverb(buf)
    out = soft_clip(normalize(out, 0.9), 1.05)
    return normalize(out, 0.82)


# ---------------------------------------------------------------------------
# battle_epic
# ---------------------------------------------------------------------------


def render_battle_epic() -> np.ndarray:
    bpm = 104.0
    beat = 60.0 / bpm
    bars = 14
    dur = bars * 4 * beat
    n = int(dur * SR)
    buf = np.zeros(n, np.float32)

    # D minor ostinato: D - D - F - G (driving eighth-note strings)
    ostinato = [(38, 0), (38, 0), (41, 0), (43, 0)]
    step = beat * 0.5
    for b in range(bars):
        root = ostinato[b % 4][0]
        for i in range(8):
            note = root + (12 if i in (3, 7) else 0)
            add_at(buf, strings(hz(note), step * 1.6), b * 4 * beat + i * step, gain=0.24)

    # Drums: kick 1 & 3, snare 2 & 4, tom fill every 4th bar
    k, s = kick(), snare()
    for b in range(bars):
        base = b * 4 * beat
        for bi, g in ((0, 0.9), (2, 0.75)):
            add_at(buf, k, base + bi * beat, gain=g)
        for bi in (1, 3):
            add_at(buf, s, base + bi * beat, gain=0.55)
        if b % 2 == 1:
            add_at(buf, s, base + 3.5 * beat, gain=0.3)
        if b % 4 == 3:
            for i, f0 in enumerate((150, 120, 96)):
                add_at(buf, tom(f0), base + (2 + i * 0.5) * beat, gain=0.5)
        add_at(buf, cymbal(), base, gain=0.22)

    # Brass stabs on chord changes (every 2 bars), plus a heroic answer phrase
    stabs = [50, 53, 50, 48]
    for i in range(bars // 2):
        root = stabs[i % 4]
        base = i * 8 * beat
        for m in (root, root + 7, root + 12):
            add_at(buf, brass(hz(m), beat * 0.9), base, gain=0.2)
    answer = [(62, 1), (65, 1), (69, 2), (67, 2), (62, 2)]
    t0 = 6 * 4 * beat
    tt = t0
    for note, beats in answer:
        add_at(buf, brass(hz(note), beats * beat * 0.9), tt, gain=0.22)
        tt += beats * beat

    out = reverb(buf, taps=((0.023, 0.26), (0.049, 0.18), (0.087, 0.12), (0.151, 0.07)))
    out = soft_clip(normalize(out, 0.95), 1.2)
    return normalize(out, 0.86)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    tracks = {"town_peace": render_town_peace(), "battle_epic": render_battle_epic()}
    for name, data in tracks.items():
        path = OUT / f"{name}.wav"
        write_wav(path, data)
        peak = float(np.max(np.abs(data)))
        rms = float(np.sqrt(np.mean(data ** 2)))
        print(f"[BGM] {name:12s} {len(data)/SR:5.1f}s  peak={peak:.2f} rms={rms:.3f} "
              f"{path.stat().st_size/1024:.0f} KiB", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())