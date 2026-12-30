# Neural feedback / howling suppression

The built-in **DeFeedback** already does zero-latency adaptive notching (PNPR/PHPR
detection, a 24-notch bank). The neural layer is an optional mask on top of it:
per STFT bin, how much of the microphone signal is the dry source (1) versus the
feedback path (0).

## 1. Dataset

`tools/feedback_dataset.py` simulates a mic -> room -> speaker -> mic loop.

```bat
python tools/feedback_dataset.py --out dataset --count 200 --seconds 6
python tools/feedback_dataset.py --out dataset --count 100 --seconds 6 ^
    --vst "C:/Program Files/Common Files/VST3/iZotope/RX 12 De-reverb.vst3"
python tools/feedback_dataset.py --out dataset --count 100 --sources dry_wavs/
```

- `--vst` uses any **pedalboard-loadable** VST3 as the room colour. UAD plugs
  currently fail to scan in pedalboard; iZotope/Waves/others that load work.
  Without a VST it uses a synthetic exponential-noise room IR.
- Each clip gets `mic.wav`, `dry.wav`, `data.npz` (mic, dry, ideal mask) and
  `meta.json` (delay, loop gain, reverb).
- The loop gain ramps during the clip so many examples actually take off.

Real recordings (mic pointed at the speaker) are best used for **validation**:
record the loop IR in several positions/gains and the howl rising, not as the
main training set.

## 2. Training

```bat
python tools/train_feedback_mask.py --data dataset --epochs 20 --out model
```

- Causal 2-layer GRU, 513 bins -> 96 hidden -> 513 mask values, ~180k params.
- Input: log magnitude of the mic STFT (1024/256); target: ideal ratio mask.
- Outputs `feedback_mask.pt`, `feedback_mask.npz` and `report.json`.

## 3. Runtime plan

- The GRU runs per STFT hop on a worker/DSP thread; no allocations in `process()`.
- Mask applied to the mic magnitude, phase kept; the notch bank still runs as
  the safety net. If confidence is low or inference is late, notches only.
- Port the weights with **RTNeural** (header-only) or a small hand-written GRU;
  weights are exported as plain arrays for that.
- Plugin: new `LiveRig NeuralFeedback` or a `Neural` mode on DeFeedback, keeping
  the existing parameters and state tag compatibility.

## 4. What still has to be measured

- Latency (STFT window/hop) vs. howl growth speed.
- False positives on music/voice (mask dulling) — the notch bank already has
  PNPR/PHPR; the mask needs the same conservative gate.
- CPU on the target machines; the GRU is small but 513 bins × 96 hidden is not
  free at 48 kHz with 256-sample hops.
