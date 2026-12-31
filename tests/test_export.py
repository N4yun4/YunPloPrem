"""ONNX (ONNX Runtime CUDA) harus sama dengan PyTorch: PSNR >= 45 dB, 3 model x 2 pasangan frame x 3 waktu.

Jalankan: python tests/test_export.py
PyTorch dan ONNX Runtime memakai versi CUDA berbeda, jadi masing-masing berjalan di prosesnya sendiri.
"""
import subprocess
import sys
from pathlib import Path

import numpy as np

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
REF, ONNX = ROOT / "data" / "ref", ROOT / "models" / "onnx"
MODELS, PAIRS, TS = ("4.22.lite", "4.25", "4.26"), ("hsin", "jing"), (0.125, 0.5, 0.875)
MIN_DB = 45.0


def psnr(a, b):
    a, b = (np.clip(x[:, :, :1080].astype(np.float32), 0, 1) for x in (a, b))
    return float(-10 * np.log10(np.mean((a - b) ** 2) + 1e-12))


def torch_side():
    sys.path.insert(0, str(ROOT / "tools"))
    import rife_torch as R
    REF.mkdir(parents=True, exist_ok=True)
    with R.torch.inference_mode():
        for m in MODELS:
            encode, flow = R.load(m)
            for p in PAIRS:
                a, b = (R.to_input(x) for x in np.load(ROOT / "data" / "uji" / f"pasangan_{p}.npy"))
                fa, fb = encode(a), encode(b)
                np.save(REF / f"{p}_in.npy", R.torch.cat([a, b]).cpu().numpy())
                np.save(REF / f"{m}_{p}_feat.npy", R.torch.cat([fa, fb]).cpu().numpy())
                for t in TS:
                    out = flow(a, b, fa, fb, R.torch.full((1, 1, 1, 1), t).half().cuda())
                    np.save(REF / f"{m}_{p}_{t}.npy", out.cpu().numpy())


def onnx_side():
    sys.path.insert(0, r"E:\video edit\_amv_toolkit\scripts")
    import gpuenv  # noqa: F401  (jalur DLL CUDA 13)
    import onnxruntime as ort
    fails = 0
    for m in MODELS:
        s = {}
        for part in ("encode", "flow"):
            f = ONNX / f"{m}_{part}.onnx"
            if not f.exists():
                print(f"GAGAL {m} {part}: {f.name} belum ada")
                fails += 1
                break
            s[part] = ort.InferenceSession(str(f), providers=["CUDAExecutionProvider"])
            assert s[part].get_providers()[0] == "CUDAExecutionProvider"
        else:
            for p in PAIRS:
                x = np.load(REF / f"{p}_in.npy")
                fa, fb = (s["encode"].run(None, {"img": x[i:i + 1]})[0] for i in (0, 1))
                ref = np.load(REF / f"{m}_{p}_feat.npy")
                d_feat = float(np.abs(np.concatenate([fa, fb]).astype(np.float32) - ref).mean() / np.abs(ref.astype(np.float32)).mean())
                outs = {t: s["flow"].run(None, {"img0": x[:1], "img1": x[1:], "f0": fa, "f1": fb,
                                               "t": np.full((1, 1, 1, 1), t, np.float16)})[0] for t in TS}
                db = {t: psnr(o, np.load(REF / f"{m}_{p}_{t}.npy")) for t, o in outs.items()}
                # t harus benar-benar berpengaruh, dan hasil bukan sekadar salinan masukan
                moves = psnr(outs[0.125], outs[0.875]) < 45 and psnr(outs[0.5], x[:1]) < 45
                ok = min(db.values()) >= MIN_DB and moves and all(np.isfinite(o).all() for o in outs.values())
                fails += not ok
                print(f"{'lolos' if ok else 'GAGAL'} {m} {p}: " + ", ".join(f"t={t} {v:.1f} dB" for t, v in db.items())
                      + f" | beda ciri {d_feat * 100:.2f}%")
    return fails


if __name__ == "__main__":
    if sys.argv[1:] == ["torch"]:
        torch_side()
    elif sys.argv[1:] == ["onnx"]:
        sys.exit(1 if onnx_side() else 0)
    else:
        subprocess.run([sys.executable, __file__, "torch"], check=True)
        r = subprocess.run([sys.executable, __file__, "onnx"]).returncode
        print("SEMUA LOLOS" if r == 0 else "ADA YANG GAGAL")
        sys.exit(r)
