"""Bandingkan RIFE dengan teknologi lain di potongan klip yang sama seperti compare.py.

python tools/compare_lain.py skor  <klip> [model ...]   tebak frame yang disembunyikan -> out/lain/skor_<klip>_<model>.json
python tools/compare_lain.py waktu <model>              milidetik GPU per frame hasil, 1080p 8x (jalankan satu per satu)
python tools/compare_lain.py potong <klip> [model ...]  slow-mo 4x per model, tanpa rugi -> out/lain/potong_<klip>_<model>.mkv
python tools/compare_lain.py gabung <klip>              video 2x2 berlabel A-D dari potongan itu -> out/lain/banding_<klip>.mp4
python tools/compare_lain.py lihat <klip> [model ...]   frame tersulit berdampingan -> out/lain/lihat_<klip>.png
Kunci huruf ada di out/lain/kunci.json. Hasil pilihan ada di docs/riset-selain-rife.md.
Hasil ukur NVIDIA VFG tidak boleh diterbitkan tanpa izin NVIDIA (lisensinya).
"""
import json
import random
import subprocess
import sys
import time

import cv2
import numpy as np

import compare as C
import gmfss_torch as G

R, torch, F = C.R, C.torch, C.F
VFX = R.ROOT / "third_party" / "nvidia-vfx"
OUT = R.ROOT / "out" / "lain"
BANDING = ("rife-4.22.lite", "vfg-medium", "gmfss", "gmfss-neuflow")
CROP = {"hsin": (500, 140), "jing": (580, 220), "amv": (480, 100)}          # potongan 960x540: wajah dan gerakan, ditentukan sebelum melihat hasil


def vfg(mode):
    """NVIDIA Video Frame Generation. Penjaga cut bawaannya dimatikan, karena garis waktu kita sudah mengurusnya."""
    if str(VFX) not in sys.path:
        sys.path.insert(0, str(VFX))
    from nvvfx import VideoFrameGeneration as V
    e = V(getattr(V.Mode, mode))
    e.input_width, e.input_height = R.W, R.H
    e.automatic_shot_change_detection_enabled = False
    e.load()
    cut = lambda x: x[0, :, :R.H, :R.W].float().clamp(0, 1).contiguous()

    def pair(a, b):
        a, b = cut(a), cut(b)
        return lambda t: torch.from_dlpack(e.run_at_timestep(a, b, float(t)).image).clone()[None]
    return pair


LOAD = {
    "rife-4.22.lite": lambda: C.load("4.22.lite"),
    "rife-4.26": lambda: C.load("4.26"),
    "campur-rata": lambda: lambda a, b: lambda t: a.float() * (1 - t) + b.float() * t,      # batas bawah: tanpa AI
    "vfg-low": lambda: vfg("LOW"),
    "vfg-medium": lambda: vfg("MEDIUM"),
    "vfg-high": lambda: vfg("HIGH"),
    "gmfss": lambda: G.load("gmflow"),
    "gmfss-neuflow": lambda: G.load("neuflow"),
}


def triples(v):
    uniq, cut = C.analyze(v)
    return [(a, b, c) for a, b, c in zip(uniq, uniq[1:], uniq[2:]) if b - a == c - b and not cut & set(range(a, c))]


def ssim(x, y):
    """SSIM luma, jendela rata 8x8."""
    w = torch.tensor([0.2126, 0.7152, 0.0722], device="cuda").view(1, 3, 1, 1)
    x, y = (x * w).sum(1, True), (y * w).sum(1, True)
    m = lambda z: F.avg_pool2d(z, 8, 4)
    mx, my = m(x), m(y)
    vx, vy, xy = m(x * x) - mx * mx, m(y * y) - my * my, m(x * y) - mx * my
    return (((2 * mx * my + 1e-4) * (2 * xy + 9e-4)) / ((mx * mx + my * my + 1e-4) * (vx + vy + 9e-4))).mean()


def score(name, models):
    v = C.frames(name)
    use = triples(v)
    for m in models:
        net, db, ss = LOAD[m](), [], []
        for ids in use:
            a, want, b = (R.to_input(v[k]) for k in ids)
            got, want = C.crop(net(a, b)(0.5)), C.crop(want)
            db.append(float(-10 * torch.log10(((got - want) ** 2).mean())))
            ss.append(float(ssim(got, want)))
        worst = sorted(db)[:max(1, len(db) // 10)]
        r = {"psnr": round(float(np.mean(db)), 2), "psnr_10%_tersulit": round(float(np.mean(worst)), 2),
             "ssim": round(float(np.mean(ss)), 4), "jumlah": len(use), "tiap_frame": [round(d, 2) for d in db]}
        (OUT / f"skor_{name}_{m}.json").write_text(json.dumps(r))
        print(f"{name:5s} {m:16s} PSNR {r['psnr']:.2f}  tersulit {r['psnr_10%_tersulit']:.2f}  SSIM {r['ssim']:.4f}  ({len(use)} frame)", flush=True)
        del net
        torch.cuda.empty_cache()


def speed(m):
    v = C.frames("amv")
    ab = [R.to_input(v[k]) for k in range(20, 30)]
    net, per = LOAD[m](), []
    for k in range(40):
        a, b = ab[k % 9], ab[k % 9 + 1]
        torch.cuda.synchronize()
        s = time.perf_counter()
        g = net(a, b)
        for i in range(1, 8):
            g(i / 8)
        torch.cuda.synchronize()
        per.append((time.perf_counter() - s) * 1000 / 7)
    print(f"{m}: median {np.median(per[8:]):.2f} ms per frame hasil, VRAM {torch.cuda.max_memory_reserved() / 2**20:.0f} MB di PyTorch")


def look(name, models):
    v = C.frames(name)
    use = triples(v)
    d = np.array(json.loads((OUT / f"skor_{name}_rife-4.22.lite.json").read_text())["tiap_frame"])
    rows = []
    for k in np.argsort(d)[[1, 4, 8]]:
        a, want, b = (R.to_input(v[i]) for i in use[k])
        cells = [("asli", want)] + [(m, LOAD[m]()(a, b)(0.5)) for m in models]
        err = F.avg_pool2d((C.crop(cells[1][1]) - C.crop(want)).abs().mean(1, True), (360, 480), stride=40)[0, 0]
        y, x = (int(q) * 40 for q in divmod(int(err.argmax()), err.shape[1]))
        row = []
        for n, c in cells:
            i = (C.crop(c)[0, :, y:y + 360, x:x + 480] * 255).round().byte().permute(1, 2, 0).cpu().numpy()[..., ::-1].copy()
            cv2.putText(i, f"{n} #{use[k][1]}", (8, 26), 0, 0.7, (0, 0, 0), 5)
            cv2.putText(i, f"{n} #{use[k][1]}", (8, 26), 0, 0.7, (0, 255, 255), 2)
            row.append(i)
        rows.append(np.hstack(row))
    cv2.imwrite(str(OUT / f"lihat_{name}.png"), np.vstack(rows))


def encoder(path, w, h, *codec):
    return subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}", "-r", "60", "-i", "-", *codec,
                             "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv", str(path)], stdin=subprocess.PIPE)


def pieces(name, models):
    v = C.frames(name)
    uniq, cut = C.analyze(v)
    x, y = CROP[name]
    for m in models:
        net, n = LOAD[m](), 0
        enc = encoder(OUT / f"potong_{name}_{m}.mkv", C.CW, C.CH, "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv444p",
                      "-c:v", "hevc_nvenc", "-tune", "lossless", "-profile:v", "rext")

        def put(f):
            enc.stdin.write((f[0, :, y:y + C.CH, x:x + C.CW].float().clamp(0, 1) * 255).round().byte().permute(1, 2, 0).cpu().numpy().tobytes())
        for i, j in zip(uniq, uniq[1:]):
            a, b, steps = R.to_input(v[i]), R.to_input(v[j]), (j - i) * C.SLOW
            hold = bool(cut & set(range(i, j)))
            at = None if hold else net(a, b)
            for k in range(steps):
                put(a if hold or not k else at(k / steps))
            n += steps
        enc.stdin.close()
        assert enc.wait() == 0
        print(name, m, n, "frame", flush=True)
        del net, at
        torch.cuda.empty_cache()


def merge(name, _):
    keyfile = OUT / "kunci.json"
    if not keyfile.exists():
        names = list(BANDING)
        random.SystemRandom().shuffle(names)
        keyfile.write_text(json.dumps(dict(zip("ABCD", names))))
    key = json.loads(keyfile.read_text())
    size = C.CW * C.CH * 3
    src = [subprocess.Popen(["ffmpeg", "-v", "error", "-hwaccel", "cuda", "-i", str(OUT / f"potong_{name}_{key[c]}.mkv"), "-vf", "scale=in_color_matrix=bt709",
                             "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], stdout=subprocess.PIPE, bufsize=size) for c in "ABCD"]
    enc = encoder(OUT / f"banding_{name}.mp4", C.CW * 2, C.CH * 2, "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p",
                  "-c:v", "h264_nvenc", "-preset", "p6", "-rc", "vbr", "-cq", "17", "-b:v", "0", "-movflags", "+faststart")
    n = 0
    while True:
        cell = [p.stdout.read(size) for p in src]
        if any(len(c) < size for c in cell):
            break
        img = [np.frombuffer(c, np.uint8).reshape(C.CH, C.CW, 3).copy() for c in cell]
        for c, i in zip("ABCD", img):
            cv2.putText(i, c, (24, 76), cv2.FONT_HERSHEY_DUPLEX, 2.2, (0, 0, 0), 14, cv2.LINE_AA)
            cv2.putText(i, c, (24, 76), cv2.FONT_HERSHEY_DUPLEX, 2.2, (255, 255, 255), 4, cv2.LINE_AA)
        full = np.vstack((np.hstack(img[:2]), np.hstack(img[2:])))
        full[C.CH - 1:C.CH + 1] = full[:, C.CW - 1:C.CW + 1] = 90
        enc.stdin.write(full.tobytes())
        n += 1
    enc.stdin.close()
    assert enc.wait() == 0 and not any(cell), "panjang potongan tidak sama"
    print(name, n, "frame")


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    torch.backends.cudnn.benchmark = True
    mode, first, *rest = sys.argv[1:]
    with torch.inference_mode():
        speed(first) if mode == "waktu" else {"skor": score, "lihat": look, "potong": pieces, "gabung": merge}[mode](first, rest or list(BANDING if mode == "potong" else LOAD))
