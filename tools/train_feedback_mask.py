#!/usr/bin/env python3
"""Train a small causal spectral-mask model for the LiveRig feedback suppressor.

Reads the clips produced by tools/feedback_dataset.py (data.npz: mic, dry,
mask, rate) and trains a GRU that predicts, per STFT bin, how much of the
microphone signal is dry source (1) versus feedback (0).  The mask is applied
to the mic magnitude; phase is kept.

    python tools/train_feedback_mask.py --data dataset --epochs 20 --out model

Outputs:
    model/feedback_mask.pt      PyTorch checkpoint
    model/feedback_mask.npz     weights as plain arrays (for a C++/RTNeural port)
    model/report.json           loss / mask error per epoch
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
import torch
import torch.nn as nn


def stft_mag(x: np.ndarray, n_fft=1024, hop=256) -> np.ndarray:
    t = torch.from_numpy(x.astype(np.float32))
    w = torch.hann_window(n_fft)
    s = torch.stft(t, n_fft=n_fft, hop_length=hop, win_length=n_fft, window=w,
                   center=True, return_complex=True, pad_mode="reflect")
    return s.abs().numpy()


def load_clips(folder: Path, n_fft: int, hop: int):
    clips = []
    for f in sorted(folder.glob("clip_*/data.npz")):
        z = np.load(f)
        mic, dry, mask = z["mic"], z["dry"], z["mask"]
        if mask is None or mask.size == 0:
            m = stft_mag(mic, n_fft, hop)
            d = stft_mag(dry, n_fft, hop)
            mask = np.clip(d / (m + 1e-8), 0.0, 1.0)
        # the saved mask may have a different frame count; align to the mic STFT
        m = stft_mag(mic, n_fft, hop)
        mask = np.asarray(mask, dtype=np.float32)
        if mask.shape[1] != m.shape[1]:
            idx = np.linspace(0, mask.shape[1] - 1, m.shape[1]).astype(np.int64)
            mask = mask[:, idx]
        clips.append((m.astype(np.float32), mask.astype(np.float32)))
    return clips


class MaskGRU(nn.Module):
    def __init__(self, bins: int, hidden: int = 96, layers: int = 2):
        super().__init__()
        self.gru = nn.GRU(bins, hidden, num_layers=layers, batch_first=True)
        self.out = nn.Linear(hidden, bins)

    def forward(self, x):           # x: (B, T, bins) log magnitudes
        y, _ = self.gru(x)
        return torch.sigmoid(self.out(y))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--out", default="model")
    ap.add_argument("--epochs", type=int, default=20)
    ap.add_argument("--batch", type=int, default=4)
    ap.add_argument("--lr", type=float, default=1e-3)
    ap.add_argument("--hidden", type=int, default=96)
    ap.add_argument("--seconds", type=float, default=4.0)
    ap.add_argument("--n-fft", type=int, default=1024)
    ap.add_argument("--hop", type=int, default=256)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()

    torch.manual_seed(args.seed)
    root = Path(args.data)
    clips = load_clips(root, args.n_fft, args.hop)
    if not clips:
        print(f"no clips in {root}/clip_*/data.npz")
        return 1
    max_frames = int(args.seconds * 48000 / args.hop)
    bins = args.n_fft // 2 + 1
    print(f"{len(clips)} clips, {bins} bins, max {max_frames} frames")

    xs, ys = [], []
    for m, mask in clips:
        if m.shape[0] != bins:
            continue
        t = min(m.shape[1], max_frames)
        x = np.log1p(20.0 * m[:, :t]).T          # (T, bins)
        y = mask[:, :t].T
        xs.append(torch.from_numpy(x.astype(np.float32)))
        ys.append(torch.from_numpy(y.astype(np.float32)))
    if not xs:
        print("no usable clips")
        return 1

    model = MaskGRU(bins, args.hidden)
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=1e-5)
    loss_fn = nn.MSELoss()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    report = []
    steps = 0
    for epoch in range(1, args.epochs + 1):
        model.train()
        total, count = 0.0, 0
        order = torch.randperm(len(xs))
        for i in order:
            x, y = xs[int(i)].unsqueeze(0), ys[int(i)].unsqueeze(0)
            pred = model(x)
            loss = loss_fn(pred, y)
            opt.zero_grad()
            loss.backward()
            nn.utils.clip_grad_norm_(model.parameters(), 1.0)
            opt.step()
            total += float(loss.item())
            count += 1
            steps += 1
            if steps % 20 == 0:
                print(f"  epoch {epoch} step {steps} loss {total / max(1, count):.5f}", flush=True)
        mae = 0.0
        model.eval()
        with torch.no_grad():
            for i in range(len(xs)):
                mae += float(torch.mean(torch.abs(model(xs[i].unsqueeze(0)) - ys[i].unsqueeze(0))).item())
        mae /= max(1, len(xs))
        report.append({"epoch": epoch, "loss": total / max(1, count), "mask_mae": mae})
        print(f"epoch {epoch}: loss {total / max(1, count):.5f}, mask MAE {mae:.4f}", flush=True)

    torch.save({"state_dict": model.state_dict(),
                "bins": bins, "hidden": args.hidden, "n_fft": args.n_fft, "hop": args.hop,
                "seconds": args.seconds}, out / "feedback_mask.pt")
    weights = {k: v.detach().cpu().numpy() for k, v in model.state_dict().items()}
    np.savez_compressed(out / "feedback_mask.npz", **weights)
    (out / "report.json").write_text(json.dumps(report, indent=1), encoding="utf-8")
    print(f"saved {out}/feedback_mask.pt and .npz")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
