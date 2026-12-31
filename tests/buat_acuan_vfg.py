"""Acuan untuk tests/test_vfg.cpp: NV12 -> RGB -> NVIDIA VFG lewat Python -> NV12 (BT.709 limited).

Sumber 10 bit memakai isi yang sama, tetapi lewat RGB10A2. Jalankan: python tests/buat_acuan_vfg.py
"""
import sys

import numpy as np

from buat_acuan_nv12 import R, nv12_to_rgb, rgb_to_nv12

torch = R.torch
sys.path.insert(0, str(R.ROOT / "third_party/nvidia-vfx"))
from nvvfx import VideoFrameGeneration as V
from nvvfx.effects.image_encoding import ImageEncoding as IE

REF = R.ROOT / "data/ref"
SHIFT = (0, 10, 20)


def pack(x):
    x = (x[0].clamp(0, 1) * 1023).round().to(torch.int64)
    return (sum(x[i] << s for i, s in enumerate(SHIFT)) | 3 << 30).to(torch.uint32).contiguous()


def unpack(x):
    x = x.to(torch.int64)
    return torch.stack([x >> s & 1023 for s in SHIFT])[None] / 1023


def make(name, mode, ten, pairs):
    e = V(mode, image_encoding=IE.RGB10A2 if ten else IE.RGB8)
    e.input_width, e.input_height = R.W, R.H
    e.automatic_shot_change_detection_enabled = False
    e.load()
    for pair in pairs:
        raw = torch.from_numpy(np.fromfile(REF / f"{pair}_in.nv12", np.uint8).reshape(2, -1, R.W)).cuda()
        a, b = (nv12_to_rgb(n) for n in raw)
        a, b = (pack(x) if ten else x[0].clamp(0, 1).contiguous() for x in (a, b))
        for t in R.TIMESTEPS:
            out = torch.from_dlpack(e.run_at_timestep(a, b, t).image).clone()
            rgb_to_nv12(unpack(out) if ten else out[None]).cpu().numpy().tofile(REF / f"{name}_{pair}_{t}.nv12")
    e.close()


if __name__ == "__main__":
    with torch.inference_mode():
        source = R.ROOT / "data/uji/pasangan_amv.npy"
        if source.exists():
            rgb = torch.from_numpy(np.load(source)).cuda().permute(0, 3, 1, 2) / 255
            torch.stack([rgb_to_nv12(x[None]) for x in rgb]).cpu().numpy().tofile(REF / "amv_in.nv12")
        pairs = [p for p in ("hsin", "jing", "amv") if (REF / f"{p}_in.nv12").exists()]
        make("vfg-high", V.Mode.HIGH, False, pairs)
        make("vfg-high-10", V.Mode.HIGH, True, pairs[:1])
        make("vfg-medium", V.Mode.MEDIUM, False, pairs[:1])
    print("acuan VFG tersimpan:", pairs)
