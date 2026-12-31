"""Keluaran TensorRT harus sama dengan PyTorch asli: PSNR >= 45 dB, 2 pasangan frame x 3 waktu.

Jalankan setelah tests/test_export.py: python tests/test_trt.py <varian|dasar> [model ...]
"""
import json
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / "third_party/tensorrt-rtx/TensorRT-RTX-1.7.1.116/bin/tensorrt_rtx.exe"
REF = ROOT / "data" / "ref"
MIN_DB = 45.0


def trt(engine, inputs, root):
    tmp = Path(tempfile.mkdtemp(dir=root))
    for k, v in inputs.items():
        v.tofile(tmp / f"{k}.bin")
    out = tmp / "out.json"
    r = subprocess.run([str(EXE), f"--loadEngine={engine}", f"--runtimeCacheFile={engine.with_suffix('.rtc')}",
                        "--loadInputs=" + ",".join(f"{k}:{k}.bin" for k in inputs), "--iterations=1", "--duration=0",
                        "--warmUp=0", "--exportOutput=out.json"], cwd=tmp, capture_output=True, text=True, errors="replace")
    if r.returncode or not out.exists():
        sys.exit("GAGAL menjalankan TensorRT:\n" + "\n".join((r.stdout + r.stderr).splitlines()[-10:]))
    text = out.read_text()
    out.unlink()
    start = text.index("[", text.index('"values"'))
    return np.asarray(json.loads(text[start:text.index("]", start) + 1]), np.float32)


def psnr(a, b):
    a, b = (np.clip(x[:, :, :1080].astype(np.float32), 0, 1) for x in (a, b))
    return float(-10 * np.log10(np.mean((a - b) ** 2) + 1e-12))


tag, models = sys.argv[1], sys.argv[2:] or ["4.22.lite", "4.25", "4.26"]


def check(job):
    m, p, root = job
    cache = ROOT / "models" / "cache" / tag
    x = np.load(REF / f"{p}_in.npy")
    f = [trt(cache / f"{m}_encode.engine", {"img": x[i:i + 1]}, root).reshape(1, 4, 1088, 1920).astype(np.float16) for i in (0, 1)]
    db = {t: psnr(trt(cache / f"{m}_flow.engine", {"img0": x[:1], "img1": x[1:], "f0": f[0], "f1": f[1],
                                                 "t": np.full((1, 1, 1, 1), t, np.float16)}, root).reshape(1, 3, 1088, 1920),
                  np.load(REF / f"{m}_{p}_{t}.npy")) for t in (0.125, 0.5, 0.875)}
    ok = min(db.values()) >= MIN_DB
    print(f"{'lolos' if ok else 'GAGAL'} [{tag}] {m} {p}: " + ", ".join(f"t={t} {v:.1f} dB" for t, v in db.items()), flush=True)
    return ok


# Empat proses sekaligus aman: ini uji ketepatan, bukan kecepatan, dan VRAM-nya di bawah 1 GB per proses.
with tempfile.TemporaryDirectory(dir=ROOT / "data") as d, ThreadPoolExecutor(4) as pool:
    results = list(pool.map(check, [(m, p, d) for m in models for p in ("hsin", "jing")]))
sys.exit(0 if all(results) else 1)
