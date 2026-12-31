"""Ambil sepasang frame berurutan yang bergerak cepat (bukan cut) dari tiap klip uji. Klip asli hanya dibaca."""
import subprocess
import sys
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
KLIP = {
    "hsin": r"E:\video edit\wuwa\Hsin\clips4\h4_131_D_24m50_8s.mp4",
    "jing": r"E:\video edit\akwoakwkoa\mines jing.mp4",
    "amv": str(ROOT / "data/klip/video_v12.mp4"),
}
if len(sys.argv) > 1:                                      # python tools/ambil_pasangan.py [klip ...]
    KLIP = {k: KLIP[k] for k in sys.argv[1:]}
W, H, w, h = 1920, 1080, 160, 90



for nama, klip in KLIP.items():
    d = subprocess.run(["ffmpeg", "-v", "error", "-hwaccel", "cuda", "-t", "14", "-i", klip, "-vf",
                        f"scale={w}:{h},format=gray", "-f", "rawvideo", "-"], capture_output=True, check=True).stdout
    g = np.frombuffer(d, np.uint8).reshape(-1, h, w).astype(np.float32)
    beda = np.abs(np.diff(g, axis=0)).mean((1, 2))
    i = int(np.argsort(beda)[int(len(beda) * 0.9)])       # persentil 90: cepat, tetapi bukan cut
    raw = subprocess.run(["ffmpeg", "-v", "error", "-hwaccel", "cuda", "-t", "14", "-i", klip, "-vf",
                          f"select='between(n,{i},{i+1})'", "-fps_mode", "passthrough", "-pix_fmt", "rgb24",
                          "-f", "rawvideo", "-"], capture_output=True, check=True).stdout
    f = np.frombuffer(raw, np.uint8).reshape(-1, H, W, 3)
    assert len(f) == 2, len(f)
    np.save(ROOT / "data" / "uji" / f"pasangan_{nama}.npy", f)
    print(f"{nama}: frame {i}/{i+1}, beda {beda[i]:.2f} (median {np.median(beda):.2f}, maks {beda.max():.2f})")
