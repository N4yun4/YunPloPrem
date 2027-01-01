"""Uji folder siap pakai rilis/YunPloPrem dan uji akhir Tahap 2.

python tests/uji_rilis.py isi          berkas yang ikut dan ukurannya
python tests/uji_rilis.py pindah       disalin ke folder lain, lalu dijalankan tanpa bantuan folder proyek
python tests/uji_rilis.py kunci        folder program yang tidak bisa ditulisi
python tests/uji_rilis.py limapuluh    50 potongan berurutan (sekitar 5 menit)
python tests/uji_rilis.py laju         laju lewat aplikasi dan lewat baris perintah (sekitar 6 menit, jalankan sendirian)
"""
import os
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

import cv2
import psutil

ROOT = Path(__file__).resolve().parents[1]
REL = ROOT / "rilis/YunPloPrem"
OUT = ROOT / "out/uji-rilis"
FF = next((ROOT / "third_party/ffmpeg").glob("*/bin")) / "ffmpeg.exe"
AMV = ROOT / "data/klip/video_v12.mp4"
SIZES = ("", "_1088x1920", "_1280x768", "_2560x1472", "_3840x2176", "_1472x2560", "_2176x3840")
FILES = {"YunPloPrem.exe", "yunploprem-cli.exe", "BACA-DULU.txt", "READ-ME-FIRST.txt",
         "tensorrt_rtx_1_7.dll", "tensorrt_onnxparser_rtx_1_7.dll", "avformat-63.dll", "avcodec-63.dll", "avutil-61.dll", "swresample-7.dll",
         "msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll",
         *(f"vfg/{n}.dll" for n in ("cudart64_12", "NVCVImage", "NVVideoEffects", "nvVFXVideoFrameGeneration")),
         *(f"models/onnx-campur-garis/4.22.lite_{part}{size}.onnx" for part in ("encode", "flow", "flow-setengah") for size in SIZES)}
OWN = ("pengaturan/", "models/cache/")  # dibuat program saat dipakai
ENV = {**os.environ, "PATH": rf"{os.environ['SystemRoot']}\System32;{os.environ['SystemRoot']}"}
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print("lolos " if ok else "GAGAL ", what, flush=True)
    return ok


def inside(d):
    return {f.relative_to(d).as_posix(): f.stat().st_size for f in d.rglob("*") if f.is_file()}


def fresh(name):
    d = OUT / name
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    return d


def moved(d):
    to = d / "Yun Plo 音 Prem"
    shutil.copytree(REL, to, ignore=lambda folder, names: [n for n in names if (Path(folder).relative_to(REL) / n).as_posix() + "/" in OWN])
    return to


def cli(app, *args):
    return subprocess.run([app / "yunploprem-cli.exe", *map(str, args)], capture_output=True, text=True, encoding="utf-8", env=ENV, cwd=os.environ["SystemRoot"], timeout=400)


def window(app, d, script, *args, timeout=900):
    f = d / "skrip.txt"
    f.write_text(script, encoding="utf-8")
    r = subprocess.run([app / "YunPloPrem.exe", "--uji", f, *args], capture_output=True, text=True, encoding="utf-8", env=ENV, cwd=os.environ["SystemRoot"], timeout=timeout)
    if r.returncode or "GAGAL" in r.stdout:
        check(False, f"skrip keluar dengan kode {r.returncode}: {r.stdout[-500:]} {r.stderr[-300:]}")
    return [l.split("\t") for l in r.stdout.splitlines()]


def frames(f):
    v = cv2.VideoCapture(str(f))
    return int(v.get(cv2.CAP_PROP_FRAME_COUNT)), round(v.get(cv2.CAP_PROP_FPS))


def isi():
    have = inside(REL)
    plain = {n for n in have if not n.startswith((*OWN, "lisensi/"))}
    check(plain == FILES, f"{len(plain)} berkas; kurang {sorted(FILES - plain)}, lebih {sorted(plain - FILES)}")
    need = {"Perjanjian pengguna.txt", "User agreement.txt", "FFmpeg.txt", "FFmpeg, kode sumber.txt", "GPL-3.txt", "CUDA runtime.txt", "Dear ImGui.txt", "RIFE (vs-rife).txt", "Notice.txt",
            "TensorRT for RTX, perjanjian.txt", "TensorRT for RTX, pihak ketiga.txt", "NVIDIA VFX SDK.pdf", "NVIDIA VFX SDK, model.pdf", "NVIDIA VFX SDK, ketentuan produk AI.pdf", "NVIDIA VFX SDK, pihak ketiga.txt"}
    found = {n.removeprefix("lisensi/") for n in have if n.startswith("lisensi/")}
    check(found == need, f"{len(need)} berkas lisensi; kurang {sorted(need - found)}, lebih {sorted(found - need)}")
    check("Licensed by NVIDIA Corporation under the NVIDIA Open Model License" in (REL / "lisensi/Notice.txt").read_text(encoding="utf-8"), "kalimat Notice yang diminta lisensi model ada")
    bare = sum(s for n, s in have.items() if n in plain and not n.startswith("models/")) / 1e6
    check(bare < 600, f"tanpa model {bare:.0f} MB (batas 600), model {sum(s for n, s in have.items() if n.startswith('models/onnx')) / 1e6:.0f} MB")


def pindah():
    d = fresh("pindah")
    app = moved(d)
    clip = d / "klip uji.mp4"
    subprocess.run([FF, "-v", "error", "-ss", "4", "-t", "2", "-i", AMV, "-c:v", "h264_nvenc", "-cq", "18", clip], check=True)
    used = set()
    for engine in ("high", "medium", "rife"):
        out = d / f"hasil {engine}.mp4"
        t = time.time()
        p = psutil.Popen([app / "yunploprem-cli.exe", clip, "--out", out, "--mesin", engine, "--seconds", "1"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=ENV, cwd=os.environ["SystemRoot"])
        while p.poll() is None:
            try:
                used |= {m.path.lower() for m in p.memory_maps()}
            except psutil.Error:
                pass
            time.sleep(.3)
        text = p.stdout.read().decode("utf-8", "replace")
        check(p.returncode == 0 and frames(out) == (480, 480), f"{engine}: kode {p.returncode}, {frames(out)}, {time.time() - t:.1f} dtk {'' if p.returncode == 0 else text[-400:]}")
    lib = {Path(m) for m in used if m.endswith(".dll")}
    home, system = str(app).lower(), os.environ["SystemRoot"].lower()
    stray = sorted(str(m) for m in lib if not str(m).startswith((home, system)))
    check(not stray, f"semua DLL dari folder itu atau Windows; lainnya {stray}")
    own = {m.relative_to(home).as_posix() for m in lib if str(m).startswith(home)}
    idle = sorted(n for n in FILES if n.endswith(".dll") and n.lower() not in own)
    check(not idle, f"tiap DLL yang ikut memang dimuat; tidak dimuat {idle}")
    rows = window(app, d, f"seret {clip}\ntunggu gambar\nklik klip1\nklik mode.cepat\nklik waktu.30\ntunggu pratinjau\nklik mulai\ntunggu berhenti\ntunggu hasil\ncetak\n")
    seen = next(r for r in rows if r[0] == "pratinjau")
    check(seen[6:8] == ["1", "1"] and frames(d / "480fps" / "klip uji_480fps.mp4")[1] == 480, f"jendela: render lalu asli dan hasil tampil, {seen[1:]}")
    check((app / "pengaturan/antrean.txt").exists(), "pengaturan disimpan di samping program")
    new = {n for n in inside(app) if n not in FILES and not n.startswith((*OWN, "lisensi/"))}
    check(not new, f"tidak ada berkas lain yang dibuat di folder program: {sorted(new)}")


def kunci():
    d = fresh("kunci")
    app = moved(d)
    clip = d / "klip.mp4"
    shutil.copy(ROOT / "data/buatan/h264_60.mkv", clip)
    subprocess.run(["icacls", app, "/deny", "*S-1-1-0:(OI)(CI)(WD,AD,WA,WEA)"], check=True, capture_output=True)
    try:
        for engine in ("high", "rife"):
            r = cli(app, clip, "--out", d / f"{engine}.mp4", "--mesin", engine, "--seconds", .2)
            check(r.returncode == 0 and frames(d / f"{engine}.mp4")[0] > 0, f"{engine} di folder terkunci: kode {r.returncode} {r.stderr[-300:]}")
        rows = window(app, d, f"seret {clip}\ntunggu gambar\nklik klip1\nklik mode.cepat\nklik mulai\ntunggu berhenti\ntunggu hasil\ngambar {d / 'jendela.bmp'}\n")
        check(rows[-1] == ["skrip selesai"] and len(list(d.rglob("klip_480fps.mp4"))) == 1, "jendela di folder terkunci tetap merender")
        check(not (app / "models/cache").exists(), "folder itu memang tidak bisa ditulisi")
    finally:
        subprocess.run(["icacls", app, "/remove:d", "*S-1-1-0"], check=True, capture_output=True)


def limapuluh():
    d = fresh("limapuluh")
    src = d / "klip"
    src.mkdir()
    for i in range(50):
        subprocess.run([FF, "-v", "error", "-ss", f"{i * .5:.2f}", "-t", "0.75", "-i", AMV, "-an", "-c:v", "h264_nvenc", "-cq", "20", src / f"potongan {i + 1:02}.mp4"], check=True)
    script = f"seret {src}\ntunggu gambar\nklik klip1\ntekan Ctrl+A\nklik mode.cepat\nklik klip1\nklik mulai\n"
    for i in range(1, 51):  # selama render, hasil yang sudah jadi dibuka bergantian
        script += f"tunggu beres:{i}\nklik klip{(i - 1) % 4 + 1 if i > 4 else 1}\ntunggu hasil\ncetak-beban\n"
    script += "tunggu berhenti\n"
    t = time.time()
    rows = [list(map(float, r[1:])) for r in window(REL, d, script, "--data", d / "set") if r[0] == "beban"]
    print(f"{time.time() - t:.0f} detik")
    done = [l.split("\t")[2] for l in (d / "set/antrean.txt").read_text("utf-8").splitlines() if l.startswith("klip")]
    files = sorted((src / "480fps").glob("*.mp4"))
    check(len(rows) == 50 and done == ["3"] * 50, f"antrean: {done.count('3')} dari {len(done)} selesai")
    counts = [frames(f) for f in files]
    want = [frames(f)[0] * 8 for f in sorted(src.glob("*.mp4"))]
    check([c[0] for c in counts] == want and all(c[1] == 480 for c in counts), f"{len(files)} hasil, jumlah frame tepat")
    for name, at, unit in (("RAM", 1, 1e6), ("VRAM", 2, 1e6), ("pegangan", 3, 1)):
        v = [r[at] / unit for r in rows]
        early, late = statistics.median(v[9:14]), statistics.median(v[-5:])
        print(f"  {name}: " + " ".join(f"{x:.0f}" for x in v))
        check(late < early * 1.05 and max(v[10:]) < max(v[:14]) * 1.05, f"{name} jendela: klip 10-14 {early:.1f}, klip 46-50 {late:.1f} ({(late / early - 1) * 100:+.1f}%), tertinggi {max(v):.1f}")


def laju():
    d = fresh("laju")
    for mode, seconds in (("cepat", 10), ("kualitas", 3)):
        clip = d / f"{mode}.mp4"
        subprocess.run([FF, "-v", "error", "-i", AMV, "-t", str(seconds), "-c", "copy", clip], check=True)
        took = {"cli": [], "app": []}
        for n, how in enumerate(("cli", "app", "app", "cli", "cli", "app")):
            if how == "cli":
                t = time.perf_counter()
                r = cli(REL, clip, "--out", d / f"{mode}{n}.mp4", "--mesin", "medium" if mode == "cepat" else "high")
                took[how].append(time.perf_counter() - t)
                check(r.returncode == 0, f"{mode}, baris perintah: {took[how][-1]:.2f} dtk")
            else:
                rows = window(REL, d, f"seret {clip}\ntunggu gambar\nklik klip1\nklik mode.{mode}\ncetak-beban\nklik mulai\n" + "tunggu beres:1\n" + "cetak-beban\n", "--data", d / f"set{mode}{n}")
                a, b = (float(r[1]) for r in rows if r[0] == "beban")
                took[how].append(b - a)
                check(True, f"{mode}, aplikasi: {b - a:.2f} dtk")
        a, b = statistics.median(took["cli"]), statistics.median(took["app"])
        check(b < a * 1.03, f"{mode}: aplikasi {b:.2f} dtk, baris perintah {a:.2f} dtk, selisih {(b / a - 1) * 100:+.1f}% (batas 3%)")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    for part in sys.argv[1:] or ["isi", "pindah", "kunci"]:
        {f.__name__: f for f in (isi, pindah, kunci, limapuluh, laju)}[part]()
    print(f"ADA YANG GAGAL: {fails}" if fails else "SEMUA LOLOS")
    sys.exit(fails != 0)
