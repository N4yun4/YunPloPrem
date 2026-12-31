"""Kecepatan RIFE di PyTorch fp16, pembanding untuk TensorRT. AI saja, tanpa baca/simpan video.

Satu pasang frame sumber = 1x encode + 7x flow, jadi AI = 7 / (t_encode + 7 * t_flow).
Jalankan: python tools/bench_torch.py 4.25
"""
import sys
import time

import numpy as np

import rife_torch as R

torch = R.torch
torch.backends.cudnn.benchmark = True


def ms(fn, n):
    for _ in range(5):
        fn()
    torch.cuda.synchronize()
    s = time.perf_counter()
    for i in range(n):
        fn()
        if i % 4 == 3:
            torch.cuda.synchronize()
    torch.cuda.synchronize()
    return (time.perf_counter() - s) / n * 1000


with torch.inference_mode():
    for name in sys.argv[1:] or R.MODELS:
        encode, flow = R.load(name)
        a, b = (R.to_input(x) for x in np.load(R.ROOT / "data" / "uji" / "pasangan_hsin.npy"))
        fa, fb = encode(a), encode(b)
        t = torch.full((1, 1, 1, 1), 0.5, device="cuda").half()
        e, f = ms(lambda: encode(a), 60), ms(lambda: flow(a, b, fa, fb, t), 100)
        print(f"RIFE {name}: {7000 / (e + 7 * f):.1f} frame/dtk (encode {e:.2f} ms, flow {f:.2f} ms, "
              f"VRAM puncak {torch.cuda.max_memory_allocated() / 2**20:.0f} MB)", flush=True)
