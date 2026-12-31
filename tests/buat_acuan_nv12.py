"""Acuan PyTorch untuk tests/test_engine.cpp: NV12 -> RGB -> RIFE 4.22 lite asli -> NV12 (BT.709 limited).

Hitungan warnanya ditulis terpisah dari src/color_nets.cpp supaya kesalahan yang sama tidak lolos di dua tempat.
Jalankan: python tests/buat_acuan_nv12.py
"""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import rife_torch as R

torch, F = R.torch, R.F
KR, KB = 0.2126, 0.0722


def rgb_to_nv12(x):
    """1x3xHxW 0..1 -> uint8 [H*3/2, W]."""
    r, g, b = x.float().clamp(0, 1).unbind(1)
    y = KR * r + (1 - KR - KB) * g + KB * b
    c = torch.stack([(b - y) / (2 - 2 * KB), (r - y) / (2 - 2 * KR)], 1)
    c = (F.avg_pool2d(c, 2) * 224 + 128).round()[0].permute(1, 2, 0).reshape(-1, y.shape[-1])
    return torch.cat([(y[0] * 219 + 16).round(), c]).clamp(0, 255).byte()


def nv12_to_rgb(n):
    """uint8 [H*3/2, W] -> 1x3xHxW 0..1. Warna diulang 2x2, supaya bolak-balik tidak mengaburkannya."""
    h, w = n.shape[0] * 2 // 3, n.shape[1]
    y = (n[:h].float() - 16) / 219
    cb, cr = ((n[h:].reshape(h // 2, w // 2, 2)[..., i].float() - 128) / 224 for i in (0, 1))
    cb, cr = (c.repeat_interleave(2, 0).repeat_interleave(2, 1) for c in (cb, cr))
    r, b = y + (2 - 2 * KR) * cr, y + (2 - 2 * KB) * cb
    return torch.stack([r, (y - KR * r - KB * b) / (1 - KR - KB), b])[None]


if __name__ == "__main__":
    ref = R.ROOT / "data/ref"
    with torch.inference_mode():
        encode, flow = R.load("4.22.lite")
        for pair in ("hsin", "jing"):
            rgb = torch.from_numpy(np.load(R.ROOT / f"data/uji/pasangan_{pair}.npy")).cuda().permute(0, 3, 1, 2) / 255
            nv12 = [rgb_to_nv12(x[None]) for x in rgb]
            torch.stack(nv12).cpu().numpy().tofile(ref / f"{pair}_in.nv12")
            a, b = (F.pad(nv12_to_rgb(n), (0, R.PW - R.W, 0, R.PH - R.H), mode="replicate").half() for n in nv12)
            fa, fb = encode(a), encode(b)
            for t in R.TIMESTEPS:
                out = flow(a, b, fa, fb, torch.full((1, 1, 1, 1), t).half().cuda())
                rgb_to_nv12(out[:, :, :R.H]).cpu().numpy().tofile(ref / f"4.22.lite_{pair}_{t}.nv12")
    print("acuan NV12 tersimpan di data/ref")
