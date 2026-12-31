"""Periksa isi hasil fl_bench: frame ke-8i harus sama dengan frame sumber ke-i, dan frame buatan harus bergerak bertahap.

Jalankan: python tools/cek_hasil.py sumber.mp4 mulai hasil.mp4 [contoh.jpg]
"""
import subprocess
import sys

import cv2
import numpy as np

W, H, N = 960, 540, 40                       # setengah ukuran, 40 frame sumber pertama


def frames(path, pre, n):
    r = subprocess.run(["ffmpeg", "-v", "error", "-hwaccel", "cuda", *pre, "-i", path, "-frames:v", str(n), "-fps_mode", "passthrough",
                        "-vf", f"scale={W}:{H}:in_color_matrix=bt709", "-f", "rawvideo", "-pix_fmt", "bgr24", "-"], capture_output=True, check=True)
    return np.frombuffer(r.stdout, np.uint8).reshape(-1, H, W, 3)


src, start, out = sys.argv[1:4]
a, b = frames(src, ["-ss", start], N), frames(out, [], N * 8)
mse = lambda x, y: float(np.mean((x.astype(np.float32) - y) ** 2)) + 1e-9
db = [10 * np.log10(255**2 / mse(a[i], b[8 * i])) for i in range(N)]
print(f"frame asli: PSNR terendah {min(db):.1f} dB, geser satu frame {10 * np.log10(255**2 / np.mean([mse(a[i + 1], b[8 * i]) for i in range(N - 1)])):.1f} dB")
move = [i for i in range(N - 1) if mse(a[i], a[i + 1]) > 4]
good = 0
for i in move:                               # makin jauh dari frame awal, makin dekat ke frame akhir
    d0, d1 = ([mse(b[8 * i + k], b[8 * j]) for k in range(1, 8)] for j in (i, i + 1))
    good += d0[0] < d0[3] < d0[6] and d1[0] > d1[3] > d1[6]
print(f"gerakan bertahap: {good} dari {len(move)} pasangan yang bergerak")
if len(sys.argv) > 4 and move:
    i = max(move, key=lambda i: mse(a[i], a[i + 1]))
    cv2.imwrite(sys.argv[4], np.vstack([np.hstack([b[8 * i + k][90:450, 240:720] for k in r]) for r in ((0, 2, 4), (6, 7, 8))]))
