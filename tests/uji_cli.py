"""Uji yunploprem.exe dari luar, seperti dipakai pengguna. Acuannya ffprobe dan ffmpeg.

Jalankan dari mana saja: python tests/uji_cli.py [buatan|isi|salah|berkas|batal|ukuran|besar|vram] [--exe build/yunploprem.exe]
Bagian-bagiannya boleh berjalan bersamaan. Hasil ditulis ke out/uji-cli dan dihapus kalau semua lolos.
"""
import argparse
import hashlib
import json
import shutil
import signal
import subprocess
import sys
import time
from fractions import Fraction
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
BIN = next((ROOT / "third_party/ffmpeg").glob("*/bin"))
MADE, CLIPS = ROOT / "data/buatan", ROOT / "data/klip"
fails = 0


def check(ok, what):
    global fails
    print("lolos " if ok else "GAGAL ", what, flush=True)
    fails += not ok
    return ok


def run(*args, timeout=170):
    r = subprocess.run([EXE, *map(str, args)], capture_output=True, text=True, encoding="utf8", timeout=timeout, cwd=ROOT / "out")
    memory_ok(r.stderr)
    return r


def memory_ok(err):
    """Laporan pemeriksa memori di yunploprem_periksa.exe; program biasa tidak pernah menulisnya."""
    if any(w in err for w in ("memory leaks", "Assertion", "Run-Time Check", "HEAP CORRUPTION", "Debug Error")):
        check(False, "pemeriksa memori: " + err[-1500:])


def last(r):
    return (r.stderr.strip() or r.stdout.strip() or "(tidak ada pesan)").splitlines()[0]


def probe(f):
    r = subprocess.run([BIN / "ffprobe.exe", "-v", "error", "-show_streams", "-of", "json", f], capture_output=True, check=True)
    return {s["codec_type"]: s for s in reversed(json.loads(r.stdout)["streams"])}


def times(f):
    """Waktu tiap frame dan akhir klip, dari frame pertama."""
    r = subprocess.run([BIN / "ffprobe.exe", "-v", "error", "-select_streams", "v:0", "-show_entries", "packet=pts_time,duration_time",
                        "-of", "csv=p=0", f], capture_output=True, text=True, check=True)
    rows = sorted(tuple(map(float, l.split(",")[:2])) for l in r.stdout.split() if "N/A" not in l)
    return [t - rows[0][0] for t, _ in rows], rows[-1][0] + rows[-1][1] - rows[0][0]


def luma(f, frames=None, pre=()):
    p = probe(f)["video"]
    w, h = p["width"], p["height"]
    pick = ["-vf", "select='" + "+".join(f"eq(n,{n})" for n in frames) + "'"] if frames else []
    r = subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-noautorotate", *pre, "-i", f, "-map", "0:v:0", *pick, "-fps_mode", "passthrough",
                        "-pix_fmt", "gray", "-f", "rawvideo", "-"], capture_output=True, check=True)
    return np.frombuffer(r.stdout, np.uint8).reshape(-1, h, w).astype(np.float32)


def psnr(a, b):
    return float(10 * np.log10(255**2 / (np.mean((a - b) ** 2) + 1e-9)))


def files(d):
    return sorted(p.name for p in d.rglob("*") if p.is_file())


def made():
    """Semua klip buatan yang sah: durasi dan jumlah frame tepat."""
    for name in ("h264_5994.mp4", "h264_60.mkv", "hevc.mp4", "hevc10.mp4", "av1.mp4", "bt601.mp4", "bt709_full.mp4", "putar90.mp4", "suara_telat.mp4",
                 "suara_opus.mkv", "vfr.mp4", "ukuran_1000x562.mp4", "potong_kiri_atas.mp4", "tanpa_waktu.avi"):
        src, out = MADE / name, DIR / f"{name}.mp4"
        r = run(src, "--out", out, "--mesin", "medium")
        if not check(r.returncode == 0 and out.exists(), f"{name}: berhasil" + ("" if r.returncode == 0 else f": {last(r)}")):
            continue
        v, s = probe(out), probe(src)
        fps = Fraction(480000, 1001) if "5994" in name or name in ("putar90.mp4", "potong_kiri_atas.mp4") else Fraction(480)
        length = times(src)[1] if name != "tanpa_waktu.avi" else 1.0
        n, want = int(v["video"]["nb_frames"]), round(length * fps)
        check(n == want and Fraction(v["video"]["r_frame_rate"]) == fps, f"{name}: {n} frame, seharusnya {want}, pada {v['video']['r_frame_rate']} fps")
        check(abs(n / fps - length) <= 0.5 / fps + 1e-3, f"{name}: durasi {float(n / fps):.4f} dtk, aslinya {length:.4f}")
        check(("audio" in v) == ("audio" in s), f"{name}: suara {'ada' if 'audio' in v else 'tidak ada'}, seperti aslinya")


def content():
    """Isi hasil: frame asli di tempatnya, frame AI bergerak bertahap, cut bersih."""
    amv, start = CLIPS / "video_v12.mp4", 4.75  # tanpa cut
    a = luma(amv, pre=("-ss", str(start), "-t", "0.5"))
    for engine in ("high", "medium", "rife"):
        out = DIR / f"isi_{engine}.mp4"
        r = run(amv, "--out", out, "--start", start, "--seconds", 0.5, "--mesin", engine, "--duplikat", "tidak", "--cut", "mati")
        if not check(r.returncode == 0, f"{engine}: berhasil" + ("" if r.returncode == 0 else f": {last(r)}")):
            continue
        b = luma(out)
        check(len(b) == len(a) * 8, f"{engine}: {len(b)} frame dari {len(a)}")
        low = min(psnr(a[i], b[8 * i]) for i in range(len(a)))
        check(low >= 42, f"{engine}: frame asli tetap di tempatnya, terendah {low:.1f} dB")
        steps = [i for i in range(len(a) - 1) if psnr(a[i], a[i + 1]) < 38]
        good = sum(psnr(b[8 * i + 1], a[i]) > psnr(b[8 * i + 7], a[i]) and psnr(b[8 * i + 7], a[i + 1]) > psnr(b[8 * i + 1], a[i + 1]) for i in steps)
        check(steps and good >= 0.9 * len(steps), f"{engine}: gerakan bertahap di {good} dari {len(steps)} pasangan")
    # Setelan bawaan di sekitar satu cut: tidak ada frame campuran.
    n = 451  # frame pertama adegan baru menurut data/cut_v12.txt
    t = (n - 12) / 60
    out = DIR / "cut.mp4"
    r = run(amv, "--out", out, "--start", f"{t:.4f}", "--seconds", 0.4, "--mesin", "medium")
    if check(r.returncode == 0, "potongan di sekitar cut berhasil"):
        b, src = luma(out), luma(amv, frames=(n - 1, n))
        mixed = [k for k in range(88, 97) if max(psnr(b[k], src[0]), psnr(b[k], src[1])) < 38]
        check(not mixed and psnr(b[96], src[1]) > 40 and psnr(b[95], src[0]) > 40, f"cut bersih: frame campuran {mixed}")
    # --rencana tidak menulis apa pun.
    r = run(CLIPS / "h4_131_D_24m50_8s.mp4", "--seconds", 4, "--rencana", "--mesin", "medium")
    check(r.returncode == 0 and "kembar" in r.stdout and "cut" in r.stdout.lower() and not (CLIPS / "480fps").exists(), "--rencana: " + " | ".join(r.stdout.split("\n")[1:]).strip())


def wrong():
    """Perintah salah = kode 2, klip atau tempat yang tidak bisa dipakai = kode 1; keduanya dengan pesan dan tanpa berkas."""
    ok = MADE / "h264_60.mkv"
    for args, word in (((), "klip"), ((ok, "--target", 1000), "24"), ((ok, "--target", 10), "24"), ((ok, "--target", "empat"), "--target"), ((ok, "--target", 30), "60"),
                       ((ok, "--mesin", "gmfss"), "--mesin"), ((ok, "--codec", "vp9"), "--codec"), ((ok, "--diam", 9), "--diam"), ((ok, "--batas-mb", -1), "--batas-mb"),
                       ((ok, "--tidak-ada"), "--tidak-ada"), ((ok, "--out"), "--out"), ((ok, ok), "satu"), ((ok, "--start", "nan"), "--start"),
                       ((ok, "--out", DIR / "a.mkv"), ".mp4")):
        r = run(*args) if "--out" in map(str, args) or not args else run(*args, "--out", DIR / "salah.mp4")
        check(r.returncode == 2 and word in r.stderr, f"{' '.join(map(str, args[1:])) or '(tanpa klip)'}: kode {r.returncode}, {last(r)}")
    for src, word in ((MADE / "terpotong.mp4", "terpotong"), (MADE / "terpotong.mkv", "terpotong"), (MADE / "hdr.mp4", "HDR"), (MADE / "yuv444.mp4", "4:4:4"),
                      (MADE / "interlaced.mp4", "interlaced"), (MADE / "rusak_tengah.mp4", "rusak"), (DIR / "tidak ada.mp4", "tidak ditemukan"), (Path(__file__), "bukan video")):
        r = run(src, "--out", DIR / "salah.mp4", "--mesin", "medium")
        check(r.returncode == 1 and word in r.stderr, f"{src.name}: kode {r.returncode}, {last(r)}")
    r = run(ok, "--out", DIR / "penuh.mp4", "--mesin", "medium", "--uji-disk", 200_000)
    check(r.returncode == 1 and "Disk penuh" in r.stderr, f"disk penuh di tengah jalan: kode {r.returncode}, {last(r)}")
    r = run(ok, "--out", "Q:/tidak/ada.mp4")
    check(r.returncode == 1 and "Folder" in r.stderr, f"drive yang tidak ada: kode {r.returncode}, {last(r)}")
    (DIR / "berkas").write_text("x")
    r = run(ok, "--out", DIR / "berkas/a.mp4")
    check(r.returncode == 1 and "Folder" in r.stderr, f"folder yang ternyata berkas: kode {r.returncode}, {last(r)}")
    locked = DIR / "terkunci"
    locked.mkdir()
    subprocess.run(["icacls", locked, "/deny", "*S-1-1-0:(W,AD,WD)"], check=True, capture_output=True)
    try:
        r = run(ok, "--out", locked / "a.mp4")
        check(r.returncode == 1 and "Folder" in r.stderr, f"folder yang tidak bisa ditulis: kode {r.returncode}, {last(r)}")
    finally:
        subprocess.run(["icacls", locked, "/remove:d", "*S-1-1-0"], check=True, capture_output=True)
    check(files(DIR) == ["berkas"], f"tidak ada berkas hasil: {files(DIR)}")


def names():
    """Letak dan nama hasil bawaan; klip asli tidak berubah."""
    src = DIR / "klip 100% & 日本 'a'.mp4"
    shutil.copy(MADE / "suara_aac.mp4", src)
    before = hashlib.sha256(src.read_bytes()).hexdigest()
    made = DIR / "480fps"
    for args, name in (((), "_480fps.mp4"), ((), "_480fps_2.mp4"), (("--simpan", "slowmo"), "_slowmo8x.mp4"), (("--jenis", "amv", "--codec", "hevc"), "_480fps_3.mp4")):
        r = run(src, "--mesin", "medium", "--seconds", 0.5, *args)
        f = made / (src.stem + name)
        check(r.returncode == 0 and f.exists() and str(f) in r.stdout, f"{' '.join(args) or 'bawaan'}: {f.name}" + ("" if r.returncode == 0 else f": {last(r)}"))
    slow = probe(made / (src.stem + "_slowmo8x.mp4"))
    check(slow["video"]["r_frame_rate"] == "60/1" and "audio" not in slow, "slow-mo: 60 fps tanpa suara")
    check(probe(made / (src.stem + "_480fps_3.mp4"))["video"]["codec_name"] == "hevc", "codec HEVC dipakai")
    r = run(src, "--out", src, "--mesin", "medium", "--seconds", 0.2)
    check(r.returncode == 0 and (DIR / (src.stem + "_2.mp4")).exists(), "--out ke klip asli: klip asli tidak ditimpa")
    check(hashlib.sha256(src.read_bytes()).hexdigest() == before, "klip asli tidak berubah")
    for limit, warned in ((4, False), (2, True)):
        big = DIR / f"batas_{limit}.mp4"
        r = run(CLIPS / "video_v12.mp4", "--start", 3, "--seconds", 2, "--mesin", "medium", "--batas-mb", limit, "--out", big)
        size = big.stat().st_size if big.exists() else 0
        check(r.returncode == 0 and limit * 750_000 < size <= limit * 1_000_000 and ("Mbps" in r.stdout) == warned,
              f"--batas-mb {limit}: {size} byte, {'dengan' if warned else 'tanpa'} peringatan mutu")


def cancel():
    """Ctrl+Break memakai penangan yang sama dengan Ctrl+C; Ctrl+C tidak bisa dikirim ke satu proses saja."""
    for wait in (0.3, 4):
        out = DIR / f"batal_{wait}.mp4"
        p = subprocess.Popen([EXE, CLIPS / "video_v12.mp4", "--out", out], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf8",
                             creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
        time.sleep(wait)
        begun = files(DIR)
        p.send_signal(signal.CTRL_BREAK_EVENT)
        t = time.time()
        try:
            _, err = p.communicate(timeout=30)
        except subprocess.TimeoutExpired:
            p.kill()
            err = "tidak berhenti"
        memory_ok(err)
        check(p.returncode == 1 and "Dibatalkan" in err, f"dibatalkan setelah {wait} dtk: kode {p.returncode}, berhenti dalam {time.time() - t:.1f} dtk, sedang ditulis {begun}")
    check(files(DIR) == [], f"tidak ada sisa berkas: {files(DIR)}")


def resized(w, h):
    """Setengah detik AMV sungguhan yang dipotong dan diubah ke ukuran lain."""
    f = DIR / f"sumber_{w}x{h}.mp4"
    subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-y", "-ss", "4.75", "-i", CLIPS / "video_v12.mp4", "-t", "0.25", "-an", "-vf",
                    f"scale={w}:{h}:force_original_aspect_ratio=increase:flags=lanczos,crop={w}:{h}", "-c:v", "h264_nvenc", "-preset", "p4", "-qp", "14", "-bf", "0", f], check=True)
    return f


def one_size(w, h, engine):
    src, out = DIR / f"sumber_{w}x{h}.mp4", DIR / f"{engine}_{w}x{h}.mp4"
    r = run(src, "--out", out, "--mesin", engine, "--duplikat", "tidak", "--cut", "mati")
    if not check(r.returncode == 0, f"{w}x{h} {engine}: berhasil" + ("" if r.returncode == 0 else f": {last(r)}")):
        return
    p = probe(out)["video"]
    a, b = luma(src), luma(out)
    check((p["width"], p["height"], len(b)) == (w, h, 8 * len(a)), f"{w}x{h} {engine}: hasil {p['width']}x{p['height']}, {len(b)} frame")
    low = min(psnr(a[i], b[8 * i]) for i in range(len(a)))
    # Piksel di 12 baris dan kolom terpinggir yang jauh lebih gelap atau terang daripada semua sekitarnya di kedua frame sumber.
    edge = np.ones((h, w), bool)
    edge[12:-12, 12:-12] = False
    box, stripes = np.ones((81, 81), np.uint8), 0
    for i in range(0, len(a) - 1, 4):
        lo, hi = cv2.erode(np.minimum(a[i], a[i + 1]), box), cv2.dilate(np.maximum(a[i], a[i + 1]), box)
        for k in (2, 6):
            x = b[8 * i + k]
            stripes = max(stripes, int((((x < lo - 16) | (x > hi + 16)) & edge).sum()))
    check(low >= 40 and stripes == 0, f"{w}x{h} {engine}: frame asli {low:.1f} dB, {stripes} piksel bergaris di tepi")


def sizes(all_sizes=((1280, 720), (1080, 1920), (1000, 562))):
    for w, h in all_sizes:
        resized(w, h)
        for engine in ("high", "medium", "rife"):
            one_size(w, h, engine)


def large():
    sizes(((2560, 1440), (3840, 2160)))
    src = resized(2160, 3840)
    one_size(2160, 3840, "medium")
    r = run(src, "--out", DIR / "tegak.mp4", "--mesin", "rife")
    check(r.returncode == 1 and "1080x1920" in r.stderr and not (DIR / "tegak.mp4").exists(), f"2160x3840 dengan RIFE: kode {r.returncode}, {last(r)}")


def vram():
    """--uji-vram N: mesin yang butuh lebih dari N MB kehabisan memori GPU di tengah render, lewat permintaan yang benar-benar gagal."""
    src = CLIPS / "video_v12.mp4"
    for free, engine, chosen in ((1200, "high", "VFG Medium"), (800, "high", "RIFE 4.22 lite setengah"), (800, "rife", "RIFE 4.22 lite setengah"), (100, "high", None)):
        out = DIR / f"vram_{free}_{engine}.mp4"
        r = run(src, "--start", 4.75, "--seconds", 0.25, "--out", out, "--mesin", engine, "--uji-vram", free)
        if chosen:
            result = [l for l in r.stdout.splitlines() if l.startswith("Hasil:")][-1:] or [""]
            result = result[0]  # baris terakhir: mesin yang akhirnya dipakai
            check(r.returncode == 0 and chosen in result and "Diulang dengan" in r.stdout and int(probe(out)["video"]["nb_frames"]) == 120,
                  f"VRAM {free} MB, minta {engine}: {result} | {next((l for l in r.stdout.splitlines() if 'Diulang' in l), last(r))}")
        else:
            check(r.returncode == 1 and "Tutup game" in r.stderr, f"VRAM {free} MB: kode {r.returncode}, {last(r)}")
    check(len(files(DIR)) == 3, f"tidak ada sisa berkas: {files(DIR)}")
    # Peringatan VRAM mengikuti pemakaian semua program di kartu, jadi dibandingkan dengan nvidia-smi pada saat itu.
    for clip, need in ((src, 1571), (resized(3840, 2160), 2834)):
        free = int(subprocess.run(["nvidia-smi", "--query-gpu=memory.free", "--format=csv,noheader,nounits"], capture_output=True, text=True).stdout)
        r = run(clip, "--seconds", 0.05, "--out", DIR / f"peringatan_{need}.mp4", "--mesin", "high")
        if abs(free - need) < 200:
            print(f"dilewati: VRAM bebas {free} MB terlalu dekat dengan batas {need} MB")
        else:
            check(r.returncode == 0 and ("yang bebas hanya" in r.stdout) == (free < need), f"VRAM bebas {free} MB, perlu {need} MB: {'ada' if free < need else 'tidak ada'} peringatan")


PARTS = {"ukuran": sizes, "besar": large, "vram": vram, "buatan": made, "isi": content, "salah": wrong, "berkas": names, "batal": cancel}

if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf8")
    ap = argparse.ArgumentParser()
    ap.add_argument("bagian", nargs="*", choices=[*PARTS, []])
    ap.add_argument("--exe", default=ROOT / "build/yunploprem.exe")
    a = ap.parse_args()
    EXE = str(Path(a.exe).resolve())
    for name in a.bagian or PARTS:
        DIR = ROOT / "out/uji-cli" / (Path(EXE).stem + "-" + name)
        shutil.rmtree(DIR, ignore_errors=True)
        DIR.mkdir(parents=True)
        before = fails
        try:
            PARTS[name]()
        except Exception as e:  # satu bagian yang macet tidak menutupi bagian lain
            check(False, f"{name}: {type(e).__name__}: {e}")
        if fails == before:
            shutil.rmtree(DIR)
    print("ADA YANG GAGAL: %d" % fails if fails else "SEMUA LOLOS")
    sys.exit(bool(fails))
