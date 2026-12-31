"""Kecepatan RIFE lewat TensorRT for RTX (alat bawaan SDK), AI saja, masukan frame asli.

AI = 7 / (t_encode + 7 * t_flow), memakai median GPU Compute Time.
Jalankan: python tools/bench_trt.py [--rounds 3] [--tag nama] [--onnx-dir models/onnx] [--models 4.25 ...] [-- opsi tensorrt_rtx]
Mesin yang sudah jadi disimpan di models/cache/<tag>, jadi putaran berikutnya tidak membangun ulang.
"""
import argparse
import re
import statistics
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / "third_party/tensorrt-rtx/TensorRT-RTX-1.7.1.116/bin/tensorrt_rtx.exe"
RAW = ROOT / "data" / "raw"
# Opsi yang hanya berlaku saat membangun mesin
BUILD_ONLY = ("--maxAuxStreams", "--avgTiming")


def inputs(model, part):
    """Tulis masukan mentah dari frame uji 'hsin'; kembalikan spesifikasi --loadInputs."""
    RAW.mkdir(parents=True, exist_ok=True)
    img = np.load(ROOT / "data/ref/hsin_in.npy")
    feat = np.load(ROOT / f"data/ref/{model}_hsin_feat.npy")
    data = {"img": img[:1]} if part == "encode" else {
        "img0": img[:1], "img1": img[1:], "f0": feat[:1], "f1": feat[1:], "t": np.full((1, 1, 1, 1), 0.5, np.float16)}
    spec = []
    for k, v in data.items():
        f = RAW / f"{model}_{k}.bin"
        if not f.exists():
            v.tofile(f)
        spec.append(f"{k}:{f.relative_to(ROOT).as_posix()}")
    return ",".join(spec)


def run(model, part, a, extra):
    cache = ROOT / "models" / "cache" / a.tag
    cache.mkdir(parents=True, exist_ok=True)
    engine = cache / f"{model}_{part}.engine"
    src = [f"--loadEngine={engine}"] if engine.exists() else [
        f"--onnx={ROOT / a.onnx_dir / f'{model}_{part}.onnx'}", f"--saveEngine={engine}"]
    opts = [o for o in extra if not (engine.exists() and o.startswith(BUILD_ONLY))]
    r = subprocess.run([str(EXE), *src, f"--runtimeCacheFile={cache / f'{model}_{part}.rtc'}", "--profilingVerbosity=none",
                        f"--loadInputs={inputs(model, part)}", f"--duration={a.duration}", "--warmUp=500", *opts],
                       cwd=ROOT, capture_output=True, text=True, errors="replace")
    log = r.stdout + r.stderr
    (ROOT / "out/trt").mkdir(parents=True, exist_ok=True)
    (ROOT / f"out/trt/{a.tag}_{model}_{part}.log").write_text(log, encoding="utf-8")
    m = re.search(r"GPU Compute Time: min = ([\d.]+) ms.*?median = ([\d.]+) ms", log)
    if r.returncode or not m:
        sys.exit(f"GAGAL {model} {part} (kode {r.returncode}):\n" + "\n".join(log.splitlines()[-12:]))
    mem = re.search(r"device memory size: ([\d.]+) MiB", log)
    return float(m[2]), float(mem[1]) if mem else 0.0


p = argparse.ArgumentParser()
p.add_argument("--rounds", type=int, default=3)
p.add_argument("--duration", type=int, default=2)
p.add_argument("--tag", default="dasar")
p.add_argument("--onnx-dir", default="models/onnx")
p.add_argument("--models", nargs="+", default=["4.22.lite", "4.25", "4.26"])
argv = sys.argv[1:]
cut = argv.index("--") if "--" in argv else len(argv)
a, extra = p.parse_args(argv[:cut]), argv[cut + 1:]

fps = {m: [] for m in a.models}
for i in range(a.rounds):
    for m in a.models:
        (e, _), (f, mem) = run(m, "encode", a, extra), run(m, "flow", a, extra)
        fps[m].append(7000 / (e + 7 * f))
        print(f"[{a.tag}] putaran {i + 1} RIFE {m}: {fps[m][-1]:.1f} frame/dtk (encode {e:.2f}, flow {f:.2f} ms, memori kerja {mem:.0f} MiB)", flush=True)
for m, v in fps.items():
    print(f"[{a.tag}] RIFE {m}: median {statistics.median(v):.1f} (rentang {min(v):.1f}-{max(v):.1f})")
