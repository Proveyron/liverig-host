#!/usr/bin/env python3
"""Feedback / howling dataset generator for the LiveRig neural suppressor.

Simulates a mic -> room -> speaker -> mic loop, optionally colouring the room
return with an installed VST3 reverb (pedalboard).  Writes, per clip:

    mic.wav     the microphone signal (source + feedback)
    dry.wav     the source without feedback
    data.npz    mic, dry and the ideal ratio mask (freq x time)
    meta.json   delay, gain, reverb and the point where the loop took off

The mask is the fraction of each STFT bin that belongs to the dry source:
attenuating the mic by it removes the feedback while keeping the source.

Examples
--------
    python tools/feedback_dataset.py --out dataset --count 200 --seconds 6
    python tools/feedback_dataset.py --out dataset --count 50 \
        --vst "C:/Program Files/Common Files/VST3/uaudio_capitol_chambers.vst3"
    python tools/feedback_dataset.py --sources dry/ --out dataset --count 100

Requires: numpy, scipy, soundfile; pedalboard only when --vst is used.
"""
from __future__ import annotations

import argparse
import json
import math
import random
import sys
from pathlib import Path

import numpy as np

try:
    import soundfile as sf
except Exception:  # scipy fallback below
    sf = None

try:
    from scipy.io import wavfile
    from scipy.signal import stft
except Exception:
    wavfile = None
    stft = None


def read_wav(path: Path, rate: int) -> np.ndarray:
    if sf is not None:
        x, sr = sf.read(str(path), always_2d=False)
    else:
        sr, x = wavfile.read(str(path))
        x = x.astype(np.float32) / (32768.0 if x.dtype == np.int16 else 1.0)
    x = np.asarray(x, dtype=np.float32)
    if x.ndim > 1:
        x = x.mean(axis=1)
    if sr != rate:
        # simple linear resample; the dataset is synthetic anyway
        n = int(round(len(x) * rate / sr))
        x = np.interp(np.linspace(0, len(x) - 1, n), np.arange(len(x)), x).astype(np.float32)
    return x


def write_wav(path: Path, x: np.ndarray, rate: int) -> None:
    x = np.clip(x, -1.0, 1.0).astype(np.float32)
    if sf is not None:
        sf.write(str(path), x, rate)
    else:
        wavfile.write(str(path), rate, (x * 32767.0).astype(np.int16))


def formant_voice(rng: np.random.Generator, seconds: float, rate: int) -> np.ndarray:
    """Speech-like source: glottal-ish pulse train through moving formants."""
    n = int(seconds * rate)
    f0 = rng.uniform(90, 220)
    t = np.arange(n) / rate
    f0 = f0 * (1.0 + 0.02 * np.sin(2 * np.pi * rng.uniform(0.2, 1.2) * t))
    phase = 2 * np.pi * np.cumsum(f0) / rate
    src = (np.sin(phase) + 0.45 * np.sin(2 * phase) + 0.25 * np.sin(3 * phase)).astype(np.float32)
    # crude formants: three resonators whose centres wander
    out = np.zeros_like(src)
    for f, q, g in ((rng.uniform(400, 900), 6.0, 1.0), (rng.uniform(1000, 2200), 8.0, 0.6), (rng.uniform(2300, 3400), 10.0, 0.35)):
        w = 2 * math.pi * f / rate
        a1 = 2 * math.exp(-math.pi * f / (q * rate)) * math.cos(w)
        a2 = -math.exp(-2 * math.pi * f / (q * rate))
        y = np.zeros(n, dtype=np.float32)
        y1 = y2 = 0.0
        for i in range(n):
            v = src[i] + a1 * y1 + a2 * y2
            y2, y1 = y1, v
            y[i] = v
        out += g * y
    # syllables: amplitude envelope with pauses
    env = np.ones(n, dtype=np.float32)
    pos = 0
    while pos < n:
        length = int(rng.uniform(0.12, 0.35) * rate)
        gap = int(rng.uniform(0.02, 0.12) * rate)
        seg = env[pos:pos + length]
        seg[:] = np.hanning(max(2, len(seg))).astype(np.float32)
        pos += length + gap
    out *= env
    out /= max(1e-6, np.max(np.abs(out)))
    return (0.35 * out).astype(np.float32)


def music_source(rng: np.random.Generator, seconds: float, rate: int) -> np.ndarray:
    n = int(seconds * rate)
    t = np.arange(n) / rate
    out = np.zeros(n, dtype=np.float32)
    root = rng.uniform(110, 220)
    for k in range(1, 8):
        f = root * k * (1.0 + rng.uniform(-0.001, 0.001))
        out += (1.0 / k) * np.sin(2 * np.pi * f * t + rng.uniform(0, 6.28)).astype(np.float32)
    beat = 0.5 + 0.5 * np.sin(2 * np.pi * rng.uniform(1.2, 2.4) * t)
    out *= beat.astype(np.float32)
    out /= max(1e-6, np.max(np.abs(out)))
    return (0.35 * out).astype(np.float32)


def noise_source(rng: np.random.Generator, seconds: float, rate: int) -> np.ndarray:
    n = int(seconds * rate)
    x = rng.standard_normal(n).astype(np.float32)
    # colour it a little
    b = 0.98
    for i in range(1, n):
        x[i] = b * x[i - 1] + (1 - b) * x[i]
    x /= max(1e-6, np.max(np.abs(x)))
    return (0.25 * x).astype(np.float32)


def make_source(rng, kind, seconds, rate) -> np.ndarray:
    if kind == "voice":
        return formant_voice(rng, seconds, rate)
    if kind == "music":
        return music_source(rng, seconds, rate)
    return noise_source(rng, seconds, rate)


class Reverb:
    def __init__(self, path: str | None, rate: int):
        self.plugin = None
        if not path:
            return
        try:
            from pedalboard import load_plugin
        except Exception as e:
            print(f"  ! pedalboard unavailable ({e}); using a synthetic room", file=sys.stderr)
            return
        try:
            self.plugin = load_plugin(path)
            self.plugin.reset()
        except Exception as e:
            print(f"  ! could not load {path}: {e}; using a synthetic room", file=sys.stderr)
            self.plugin = None

    def process(self, x: np.ndarray, rate: int) -> np.ndarray:
        if self.plugin is None:
            return self.synthetic(x, rate)
        try:
            y = self.plugin(x, rate, reset=False)
            y = np.asarray(y, dtype=np.float32)
            if y.ndim > 1:
                y = y.mean(axis=0)
            return y
        except Exception as e:
            print(f"  ! reverb failed ({e}); using a synthetic room", file=sys.stderr)
            self.plugin = None
            return self.synthetic(x, rate)

    @staticmethod
    def synthetic(x: np.ndarray, rate: int) -> np.ndarray:
        """Small exponential-noise room IR convolver, block-friendly via overlap."""
        n_ir = int(0.35 * rate)
        rng = np.random.default_rng(1234)
        ir = rng.standard_normal(n_ir).astype(np.float32)
        ir *= np.exp(-np.linspace(0, 6, n_ir)).astype(np.float32)
        ir[: int(0.002 * rate)] = 0
        ir /= max(1e-6, np.sqrt(np.sum(ir * ir)))
        # FFT convolution in one go is fine offline
        n = len(x) + n_ir - 1
        nfft = 1 << (n - 1).bit_length()
        y = np.fft.irfft(np.fft.rfft(x, nfft) * np.fft.rfft(ir, nfft), nfft)[: len(x)]
        return y.astype(np.float32)


def simulate_feedback(source: np.ndarray, rng: np.random.Generator, rate: int,
                      reverb: Reverb, block: int = 256):
    n = len(source)
    delay_ms = rng.uniform(3.0, 25.0)
    delay = max(1, int(delay_ms * rate / 1000.0))
    g0 = rng.uniform(0.35, 0.8)
    g1 = rng.uniform(0.95, 1.35)   # the loop takes off during the clip
    line = np.zeros(n + delay + block, dtype=np.float32)
    mic = np.zeros(n, dtype=np.float32)
    fb_prev = np.zeros(block, dtype=np.float32)
    for i in range(0, n, block):
        m = min(block, n - i)
        g = g0 + (g1 - g0) * (i / max(1, n - 1))
        fb = line[i:i + m].copy()
        if len(fb) < m:
            fb = np.pad(fb, (0, m - len(fb)))
        wet = reverb.process(fb.astype(np.float32), rate)
        wet = np.pad(wet, (0, max(0, m - len(wet))))[:m]
        y = source[i:i + m] + g * wet
        # a soft ceiling, like a real console/amp
        y = np.tanh(1.2 * y) / 1.2
        mic[i:i + m] = y
        # speaker -> room: write the post-amp signal, delayed by the acoustic path
        line[i + delay:i + delay + m] = y
    return mic, delay_ms, g1, g0


def ideal_mask(mic: np.ndarray, dry: np.ndarray, rate: int, nfft=1024, hop=256):
    if stft is None:
        return None
    _, _, S = stft(dry, fs=rate, nperseg=nfft, noverlap=nfft - hop, boundary=None, padded=False)
    _, _, M = stft(mic, fs=rate, nperseg=nfft, noverlap=nfft - hop, boundary=None, padded=False)
    a = np.abs(S)
    b = np.abs(M) + 1e-8
    mask = np.clip(a / b, 0.0, 1.0).astype(np.float32)
    return mask


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--count", type=int, default=100)
    ap.add_argument("--seconds", type=float, default=6.0)
    ap.add_argument("--rate", type=int, default=48000)
    ap.add_argument("--vst", default="", help="VST3 reverb path; empty = synthetic room")
    ap.add_argument("--sources", default="", help="folder of dry WAVs to draw from")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--no-wav", action="store_true")
    args = ap.parse_args()

    rng = np.random.default_rng(args.seed)
    py_rng = random.Random(args.seed)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    reverb = Reverb(args.vst or None, args.rate)

    source_files = []
    if args.sources:
        source_files = sorted(Path(args.sources).glob("*.wav")) + sorted(Path(args.sources).glob("*.flac"))
        if not source_files:
            print(f"no WAV/FLAC in {args.sources}; generating sources", file=sys.stderr)

    kinds = ["voice", "music", "noise"]
    for i in range(args.count):
        folder = out / f"clip_{i:05d}"
        folder.mkdir(exist_ok=True)
        if source_files:
            src = read_wav(py_rng.choice(source_files), args.rate)
            if len(src) < int(args.seconds * args.rate):
                src = np.pad(src, (0, int(args.seconds * args.rate) - len(src)))
            src = src[: int(args.seconds * args.rate)]
            src = 0.35 * src / max(1e-6, np.max(np.abs(src)))
        else:
            src = make_source(rng, py_rng.choice(kinds), args.seconds, args.rate)
        mic, delay_ms, g1, g0 = simulate_feedback(src, rng, args.rate, reverb)
        mask = ideal_mask(mic, src, args.rate)
        np.savez_compressed(folder / "data.npz", mic=mic, dry=src, mask=mask, rate=args.rate)
        if not args.no_wav:
            write_wav(folder / "mic.wav", mic, args.rate)
            write_wav(folder / "dry.wav", src, args.rate)
        meta = {
            "source": "file" if source_files else "synthetic",
            "delay_ms": round(delay_ms, 2),
            "gain_start": round(g0, 3),
            "gain_end": round(g1, 3),
            "vst": Path(args.vst).name if args.vst else ("synthetic" if not args.vst else ""),
            "rate": args.rate,
            "seconds": args.seconds,
        }
        (folder / "meta.json").write_text(json.dumps(meta, indent=1), encoding="utf-8")
        if (i + 1) % 10 == 0 or i + 1 == args.count:
            print(f"{i + 1}/{args.count} clips", flush=True)
    print(f"dataset in {out.resolve()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
