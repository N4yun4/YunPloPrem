"""Uji akhir Tahap 1 pada klip sungguhan: gerakan rata di bekas duplikat, cut tanpa campuran, suara, dan fps rendah.

python tests/uji_akhir.py siapkan                    render lengkap tiga klip dengan Medium ke out/akhir (sekitar 7 menit)
python tests/uji_akhir.py gerakan|cut|cut_high|suara|rendah
"""
import re
import subprocess
import sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
FF = next((ROOT / "third_party/ffmpeg").glob("*/bin")) / "ffmpeg.exe"
EXE, OUT, CLIPS = ROOT / "build/yunploprem-cli.exe", ROOT / "out/akhir", ROOT / "data/klip"
AMV, HSIN, JING = CLIPS / "video_v12.mp4", CLIPS / "h4_131_D_24m50_8s.mp4", CLIPS / "mines jing.mp4"
CUTS = [int(x) for l in open(ROOT / "data/cut_v12.txt", encoding="utf8") if not l.startswith("#") for x in l.split()]
W, H = 960, 540
fails = 0


def check(ok, what):
    global fails
    print("lolos " if ok else "GAGAL ", what, flush=True)
    fails += not ok


def render(src, out, *args):
    out.unlink(missing_ok=True)
    r = subprocess.run([str(EXE), str(src), "--out", str(out), *map(str, args)], capture_output=True, text=True, encoding="utf8")
    if r.returncode:
        raise RuntimeError(r.stderr)
    return r.stdout


def read(f, *pre, vf=""):
    """Luma setengah ukuran. Dibaca bertahap supaya klip panjang tidak memenuhi RAM."""
    p = subprocess.Popen([str(FF), "-v", "error", "-hwaccel", "cuda", *map(str, pre), "-i", str(f), "-an", "-fps_mode", "passthrough",
                          "-vf", f"{vf}scale={W}:{H}:flags=area", "-pix_fmt", "gray", "-f", "rawvideo", "-"], stdout=subprocess.PIPE)
    while len(b := p.stdout.read(W * H)) == W * H:
        yield np.frombuffer(b, np.uint8).reshape(H, W)
    p.wait()


def psnr(a, b):
    return float(10 * np.log10(65025 / (np.mean((a.astype(np.float32) - b) ** 2) + 1e-9)))


def plan(src, *args):
    """Isi tiap frame hasil menurut program: frame asli a, b, dan letak di antaranya."""
    p = subprocess.Popen([str(EXE), str(src), "--rencana", "--untuk-aplikasi", "--langkah", "--mesin", "medium", *map(str, args)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf8")
    rows = [l.split("\t") for l in p.stdout.read().splitlines()]
    return [(int(r[1]), int(r[2]), float(r[3])) for r in rows if r[0] == "langkah"]


def wide(steps):
    """Celah yang melewati 1 sampai 3 duplikat: a, b, dan frame hasil pertama sampai frame pertama celah berikutnya."""
    got, k = [], 0
    while k < len(steps):
        e = k + 1
        while e < len(steps) and steps[e][0] == steps[k][0] and (steps[e][1] == steps[e - 1][1] or steps[e - 1][0] == steps[e - 1][1]):
            e += 1
        a, b = steps[e - 1][:2]
        if 2 <= b - a <= 4 and e < len(steps):
            got.append((a, b, k, e))
        k = e
    return got


def steps(src, out, gaps):
    """Tiap celah bekas duplikat: jarak gerak antar frame hasil, dibanding jarak yang rata (1 = rata, 0 = diam)."""
    flow = cv2.DISOpticalFlow_create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM)
    least, off, n = [], [], 0
    for u, v, first, last in gaps:
        if last >= len(out) or last - first < 8 or np.mean(cv2.absdiff(src[u], src[v])) > 12:
            continue
        full = flow.calc(src[u], src[v], None)
        moving = np.hypot(full[..., 0], full[..., 1]) > 2
        if moving.sum() < 2000:
            continue
        seq = out[first:last + 1]
        k = len(seq) - 1
        change = np.array([np.mean(cv2.absdiff(a, b)[moving]) for a, b in zip(seq, seq[1:])])
        whole = (full[moving] ** 2).sum()
        at = np.array([(flow.calc(src[u], seq[k * i // 4], None)[moving] * full[moving]).sum() / whole for i in (1, 2, 3)])
        n += 1
        least.append(change.min() / np.median(change) if np.median(change) > .02 else 0)
        off.append(np.abs(at - np.array([k * i // 4 / k for i in (1, 2, 3)])).max())
    return n, np.array(least), np.array(off)


def gerakan():
    for name, clip, start in (("hsin", HSIN, 0.5), ("jing", JING, 15)):
        src = list(read(clip, "-ss", start, "-t", 2))
        gaps = wide(plan(clip, "--start", start, "--seconds", 2))
        for engine, extra in (("high", ()), ("medium", ()), ("medium", ("--duplikat", "tidak"))):
            f = OUT / f"gerak_{name}_{engine}{len(extra)}.mp4"
            render(clip, f, "--start", start, "--seconds", 2, "--mesin", engine, *extra)
            n, least, off = steps(src, list(read(f)), [(a, b, 8 * a, 8 * b) for a, b, *_ in gaps] if extra else gaps)
            still = int((least < .1).sum())
            text = f"{name} {engine}: {n} celah, {still} berisi frame diam; langkah terkecil {least.min():.2f} dari biasanya; posisi meleset median {np.median(off):.2f}, terbesar {off.max():.2f}"
            if extra:
                check(n > 5 and still > n * .8, "pembanding tanpa pembersih duplikat, harus terlihat diam: " + text)
            else:
                check(n > 5 and still == 0, text)


def judge(cut, src, got, first):
    """got[0] = frame hasil ke-first. Adegan lama terus bergerak sampai tepat sebelum cut, jadi yang dicari adalah bocoran dari adegan baru (0..1).
    Mengembalikan bocoran terbesar, kecocokan frame pertama adegan baru, dan kecocokan kedua adegan."""
    old, new = src[cut - 1].astype(np.float32), src[cut].astype(np.float32)
    gap = new - old
    leak = [float(((got[k - first] - old) * gap).sum() / (gap * gap).sum()) for k in range(8 * (cut - 1), 8 * cut)]
    return max(map(abs, leak)), psnr(got[8 * cut - first], new), psnr(old, new)


def cut():
    keep = {n for c in CUTS for n in (c - 1, c)}
    src = {i: f for i, f in enumerate(read(AMV)) if i in keep}
    want = {k for c in CUTS for k in range(8 * (c - 1), 8 * c + 1)}
    got = {k: f for k, f in enumerate(read(OUT / "v12_medium.mp4")) if k in want}
    bad, low, most = [], 99, 0
    for c in CUTS:
        a, b, other = judge(c, src, got, 0)
        low, most = min(low, b), max(most, a)
        if a > .1 or b < max(36, other + 6):
            bad.append(c)
    check(not bad, f"Medium, klip utuh: {len(CUTS) - len(bad)} dari {len(CUTS)} cut tanpa frame campuran, bocoran terbesar {most:.3f}, frame pertama adegan baru terendah {low:.1f} dB, gagal {bad}")


def cut_high():
    src = {i: f for i, f in enumerate(read(AMV)) if any(i in (c - 1, c) for c in CUTS)}
    bad, low, most = [], 99, 0
    for c in CUTS:
        first = max(0, c - 9)
        f = OUT / "cut_high.mp4"
        render(AMV, f, "--start", f"{first / 60:.4f}", "--seconds", 0.25, "--mesin", "high")
        a, b, other = judge(c, src, list(read(f)), 8 * first)
        low, most = min(low, b), max(most, a)
        if a > .1 or b < max(36, other + 6):
            bad.append(c)
    check(not bad, f"High, potongan di sekitar cut: {len(CUTS) - len(bad)} dari {len(CUTS)} tanpa frame campuran, bocoran terbesar {most:.3f}, frame pertama adegan baru terendah {low:.1f} dB, gagal {bad}")


def suara():
    def pcm(f):
        r = subprocess.run([str(FF), "-v", "error", "-i", str(f), "-vn", "-af", "aresample=48000:async=1:first_pts=0", "-ac", "1", "-f", "f32le", "-"], capture_output=True, check=True)
        return np.frombuffer(r.stdout, np.float32)
    for name, a, b in (("amv (suara buatan)", OUT / "v12_bersuara.mp4", OUT / "v12_medium.mp4"), ("hsin", HSIN, OUT / "hsin_medium.mp4"), ("jing", JING, OUT / "jing_medium.mp4")):
        x, y = pcm(a), pcm(b)
        n, size = min(len(x), len(y)), 48000 * 3
        for where, at in (("awal", 0), ("akhir", n - size)):
            p, q = x[at:at + size], y[at:at + size]
            c = np.fft.irfft(np.fft.rfft(q, 2 * size) * np.conj(np.fft.rfft(p, 2 * size)))
            lag = int(np.argmax(c))
            lag -= 2 * size if lag > size else 0
            like = c.max() / (np.linalg.norm(p) * np.linalg.norm(q) + 1e-9)
            check(like > .9 and abs(lag) < 800, f"{name}, {where}: selisih {lag / 48:.2f} ms (batas 16,67), kemiripan {like:.3f}")


def rendah():
    """Klip 15-30 fps dari AMV asli: jumlah frame tepat, frame asli di tempat yang direncanakan, tanpa frame diam, dan lebih dekat ke kenyataan daripada menahan atau mencampur."""
    pre = ("-ss", 4.75, "-t", 1)
    true = list(read(AMV, *pre))
    for fps, vf in (("15", "select='not(mod(n,4))',setpts=N/15/TB"), ("24000/1001", "fps=24000/1001"), ("24", "fps=24"), ("25", "fps=25"), ("30", "select='not(mod(n,2))',setpts=N/30/TB")):
        name = fps.replace("/", "-")
        src, out = OUT / f"rendah_{name}.mp4", OUT / f"rendah_{name}_480.mp4"
        subprocess.run([str(FF), "-v", "error", "-y", *map(str, pre), "-i", str(AMV), "-an", "-vf", vf, "-r", fps, "-c:v", "h264_nvenc", "-qp", "12", "-bf", "0", str(src)], check=True)
        render(src, out, "--mesin", "medium")
        a, b = list(read(src)), list(read(out))
        rate = 24000 / 1001 if "/" in fps else int(fps)
        target = 480000 / 1001 if "/" in fps else 480
        ratio = target / rate
        steps = plan(src)
        # Gambar terakhir digeser supaya klip tidak berakhir diam, jadi letak frame asli diambil dari rencananya.
        exact = [(s[0], k) for k, s in enumerate(steps) if s[0] == s[1]]
        low = min(psnr(a[i], b[k]) for i, k in exact)
        fit = sum(abs(i * ratio - round(i * ratio)) < 1e-6 for i in range(len(a)))  # yang bisa jatuh tepat di satu frame hasil
        still = sum(x == y for x, y in zip(steps, steps[1:]))
        check(len(b) == len(steps) == round(len(a) * ratio) and low > 40 and len(exact) > fit / 3 and not still, f"{fps} fps: {len(a)} -> {len(b)} frame, {len(exact)} frame asli tepat, terendah {low:.1f} dB, {still} frame berulang")
        if fps in ("15", "30"):
            st = 60 // int(fps)
            mid = range(st // 2, (len(true) - 1) // st * st, st)
            ai, mix, hold = (np.mean([psnr(true[i], f(i)) for i in mid]) for f in (lambda i: b[8 * i], lambda i: cv2.addWeighted(true[i - st // 2], .5, true[i + st // 2], .5, 0), lambda i: true[i - st // 2]))
            check(ai > max(mix, hold), f"{fps} fps, frame tengah dibanding aslinya: AI {ai:.1f} dB, dicampur {mix:.1f}, ditahan {hold:.1f}")


def siapkan():
    voiced = OUT / "v12_bersuara.mp4"  # klip ini tidak bersuara, jadi salinannya diberi derau bersela
    subprocess.run([str(FF), "-v", "error", "-y", "-i", str(AMV), "-f", "lavfi", "-i", "aevalsrc='(random(0)-0.5)*0.6*lt(mod(t,0.37),0.11)':s=48000:d=26.966667",
                    "-map", "0:v", "-map", "1:a", "-c:v", "copy", "-c:a", "aac", "-b:a", "160k", str(voiced)], check=True)
    for src, out in ((voiced, "v12"), (HSIN, "hsin"), (JING, "jing")):
        print(render(src, OUT / f"{out}_medium.mp4", "--mesin", "medium"))


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    for part in sys.argv[1:]:
        {f.__name__: f for f in (siapkan, gerakan, cut, cut_high, suara, rendah)}[part]()
    print("ADA YANG GAGAL: %d" % fails if fails else "SEMUA LOLOS")
    sys.exit(bool(fails))
