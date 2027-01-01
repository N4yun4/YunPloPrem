"""Acuan PyTorch RIFE 4.22 lite di beberapa ukuran video, utuh dan dengan gerakan setengah ukuran, untuk tests/test_engine.cpp ukuran.

Tepi yang ditambal berisi salinan piksel paling pinggir. Jalankan: python tests/buat_acuan_ukuran.py
"""
import sys

import numpy as np

from buat_acuan_nv12 import F, R, nv12_to_rgb, rgb_to_nv12, torch

VIDEOS = {(1280, 720): (1280, 768), (1000, 562): (1280, 768), (1920, 1080): (1920, 1088), (1080, 1920): (1088, 1920), (2560, 1440): (2560, 1472), (3840, 2160): (3840, 2176),
          (1440, 2560): (1472, 2560), (2160, 3840): (2176, 3840)}

if __name__ == "__main__":
    ref = R.ROOT / "data/ref"
    pair = torch.from_numpy(np.load(R.ROOT / "data/uji/pasangan_hsin.npy")).cuda().permute(0, 3, 1, 2).float() / 255
    with torch.inference_mode():
        for (w, h), size in VIDEOS.items():
            if sys.argv[1:] and f"{w}x{h}" not in sys.argv[1:]:
                continue
            # Potongan tengah dengan bentuk yang sama, lalu diubah ukurannya.
            k = min(1920 / w, 1080 / h)
            cw, ch = round(w * k), round(h * k)
            x, y = (1920 - cw) // 2, (1080 - ch) // 2
            rgb = F.interpolate(pair[:, :, y:y + ch, x:x + cw], (h, w), mode="bicubic", align_corners=False).clamp(0, 1)
            nv12 = [rgb_to_nv12(f[None]) for f in rgb]
            torch.stack(nv12).cpu().numpy().tofile(ref / f"ukuran_{w}x{h}_in.nv12")
            a, b = (F.pad(nv12_to_rgb(n), (0, size[0] - w, 0, size[1] - h), mode="replicate").half() for n in nv12)
            for half in (False, True):
                encode, flow = R.load("4.22.lite", None, size, half)
                out = flow(a, b, encode(a), encode(b), torch.full((1, 1, 1, 1), 0.5).half().cuda())
                rgb_to_nv12(out[:, :, :h, :w]).cpu().numpy().tofile(ref / f"ukuran_{w}x{h}{'_setengah' if half else ''}.nv12")
                del encode, flow, out
                torch.cuda.empty_cache()
            print(f"acuan {w}x{h} tersimpan", flush=True)
