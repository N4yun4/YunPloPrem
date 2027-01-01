"""Uji yunploprem-cli.exe dari luar, seperti dipakai pengguna. Acuannya ffprobe dan ffmpeg.

Jalankan dari mana saja: python tests/uji_cli.py [buatan|isi|salah|berkas|suara|batal|aplikasi|intip|fps|khusus|mentah|ukuran|besar|vram] [--exe build/yunploprem-cli.exe]
Bagian-bagiannya boleh berjalan bersamaan. Hasil ditulis ke out/uji-cli dan dihapus kalau semua lolos.
"""
import argparse
import hashlib
import json
import shutil
import signal
import subprocess
import sys
import threading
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
    """Laporan pemeriksa memori di yunploprem-cli_periksa.exe; program biasa tidak pernah menulisnya."""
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
        # Adegan lama terus bergerak sampai tepat sebelum cut; yang dicari adalah bocoran dari adegan baru.
        old, gap = src[0].astype(float), src[1].astype(float) - src[0]
        leak = {k: float(((b[k] - old) * gap).sum() / (gap * gap).sum()) for k in range(88, 96)}
        mixed = {k: round(v, 3) for k, v in leak.items() if abs(v) > .05}
        check(all(not np.array_equal(b[k], b[k + 1]) for k in range(88, 95)), "tidak ada frame mati sebelum cut")
        check(not mixed and psnr(b[96], src[1]) > 40 and psnr(b[95], src[0]) > 40, f"cut bersih: frame campuran {mixed}")
    # Peredam: potongan dengan ekor sama dengan render yang lebih panjang, walau celah terakhirnya terpotong; mati bersama irama.
    got = {}
    for name, extra in {"penuh": ("--seconds", 0.8), "potongan": ("--seconds", 0.51, "--ekor", 1), "mati": ("--seconds", 0.51, "--ekor", 1, "--redam", "tidak"),
                        "tanpa_irama": ("--seconds", 0.51, "--irama", "tidak"), "tanpa_keduanya": ("--seconds", 0.51, "--irama", "tidak", "--redam", "tidak")}.items():
        out = DIR / f"redam_{name}.mp4"
        r = run(CLIPS / "tarung_hiyuki.mp4", "--out", out, "--start", 2, "--mesin", "medium", "--suara", "tidak", *extra)
        if not check(r.returncode == 0, f"redam {name}: berhasil" + ("" if r.returncode == 0 else f": {last(r)}")):
            return
        got[name] = luma(out)
    n = len(got["potongan"])
    near, far = (min(psnr(a, b) for a, b in zip(got["potongan"], got[k])) for k in ("penuh", "mati"))
    check(n == len(got["mati"]) and near > 40 and far < near - 5, f"redam: {n} frame, terendah {near:.1f} dB terhadap render panjang dan {far:.1f} dB terhadap tanpa redam")
    check(np.array_equal(got["tanpa_irama"], got["tanpa_keduanya"]), "redam mati kalau irama dimatikan")
    # --rencana tidak menulis apa pun.
    r = run(CLIPS / "h4_131_D_24m50_8s.mp4", "--seconds", 4, "--rencana", "--mesin", "medium")
    check(r.returncode == 0 and "kembar" in r.stdout and "cut" in r.stdout.lower() and not (CLIPS / "480fps").exists(), "--rencana: " + " | ".join(r.stdout.split("\n")[1:]).strip())


def wrong():
    """Perintah salah = kode 2, klip atau tempat yang tidak bisa dipakai = kode 1; keduanya dengan pesan dan tanpa berkas."""
    ok = MADE / "h264_60.mkv"
    for args, word in (((), "klip"), ((ok, "--target", 1000), "24"), ((ok, "--target", 10), "24"), ((ok, "--target", "empat"), "--target"), ((ok, "--target", 30), "60"),
                       ((ok, "--mesin", "gmfss"), "--mesin"), ((ok, "--codec", "vp9"), "--codec"), ((ok, "--diam", 9), "--diam"), ((ok, "--irama", "mungkin"), "--irama"), ((ok, "--redam", "kuat"), "--redam"), ((ok, "--batas-mb", -1), "--batas-mb"),
                       ((ok, "--tidak-ada"), "--tidak-ada"), ((ok, "--out"), "--out"), ((ok, ok), "satu"), ((ok, "--start", "nan"), "--start"),
                       ((ok, "--out", DIR / "a.mkv"), ".mp4")):
        r = run(*args) if "--out" in map(str, args) or not args else run(*args, "--out", DIR / "salah.mp4")
        check(r.returncode == 2 and word in r.stderr, f"{' '.join(map(str, args[1:])) or '(tanpa klip)'}: kode {r.returncode}, {last(r)}")
    for src, word in ((MADE / "terpotong.mp4", "terpotong"), (MADE / "terpotong.mkv", "terpotong"), (MADE / "hdr.mp4", "HDR"),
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
        p = probe(big)
        check(abs(float(p["video"]["duration"]) - 2) < 1e-3 and "audio" not in p, f"--batas-mb {limit}: 2 detik")
        check(r.returncode == 0 and limit * 750_000 < size <= limit * 1_000_000 and ("Mbps" in r.stdout) == warned,
              f"--batas-mb {limit}: {size} byte, {'dengan' if warned else 'tanpa'} peringatan mutu")


def sound_end():
    """Suara potongan klip tidak lebih panjang daripada gambarnya: program edit memperlihatkannya sebagai frame diam."""
    for start, seconds in ((0.5, 2), (3, 1.23), (0, 0.7)):
        out = DIR / f"suara_{start}.mp4"
        r = run(CLIPS / "h4_131_D_24m50_8s.mp4", "--start", start, "--seconds", seconds, "--mesin", "medium", "--out", out)
        p = probe(out)
        v, a = float(p["video"]["duration"]), float(p["audio"]["duration"])
        check(r.returncode == 0 and v - 0.022 < a <= v + 1e-3, f"mulai {start}: gambar {v:.4f} dtk, suara {a:.4f} dtk")
    out = DIR / "tanpa.mp4"
    r = run(CLIPS / "h4_131_D_24m50_8s.mp4", "--start", 1, "--seconds", 1, "--mesin", "medium", "--suara", "tidak", "--out", out)
    check(r.returncode == 0 and len(times(out)[0]) == 480 and "audio" not in probe(out), "--suara tidak: berkas tanpa suara")


def cancel():
    """Ctrl+Break memakai penangan yang sama dengan Ctrl+C; Ctrl+C tidak bisa dikirim ke satu proses saja."""
    for clip, wait in (("video_v12.mp4", 0.3), ("video_v12.mp4", 4), ("coco_pv.mp4", 4)):  # coco: celahnya lebar, dibuat sekaligus
        out = DIR / f"batal_{clip[:4]}_{wait}.mp4"
        p = subprocess.Popen([EXE, CLIPS / clip, "--out", out], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf8",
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


def app_mode():
    """--untuk-aplikasi: satu kejadian per baris, dan jeda, lanjut, batal lewat stdin."""
    src = DIR / "音楽 'a' 🎬.mp4"
    shutil.copy(CLIPS / "video_v12.mp4", src)

    class Worker:
        def __init__(self, out, *args):
            self.p = subprocess.Popen([EXE, src, "--out", out, "--mesin", "medium", "--untuk-aplikasi", *map(str, args)], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf8", bufsize=1)
            self.rows = []
            self.reader = threading.Thread(target=self.read)
            self.reader.start()

        def read(self):
            for l in self.p.stdout:
                self.rows.append(l.rstrip("\n").split("\t"))

        def say(self, word):
            self.p.stdin.write(word + "\n")
            self.p.stdin.flush()

        def of(self, kind):
            return [r[1:] for r in list(self.rows) if r[0] == kind]

        def until(self, done, seconds=20):
            end = time.time() + seconds
            while time.time() < end and self.p.poll() is None and not (self.of("maju") and int(self.of("maju")[-1][0]) >= done):
                time.sleep(0.02)

        def end(self, seconds=30):
            t = time.time()
            try:
                self.p.wait(seconds)
            except subprocess.TimeoutExpired:
                self.p.kill()
            self.reader.join()
            memory_ok(self.p.stderr.read())
            return time.time() - t

    cut = ("--start", 4, "--seconds", 3)
    plain = Worker(DIR / "biasa.mp4", *cut, "--langkah")
    plain.end()
    n = [int(a) for a, _ in plain.of("maju")]
    clip, steps, result = plain.of("klip"), plain.of("langkah"), plain.of("hasil")
    check(plain.p.returncode == 0 and len(clip) == 1 and clip[0][:3] == ["1920", "1080", "60"] and float(clip[0][5]) == 480 and "VFG Medium" in clip[0][4], f"klip: {clip}")
    check(n == sorted(set(n)) and n[-1] == 1440 and plain.of("maju")[-1][1] == "1440", f"maju: {len(n)} baris, naik sampai {n[-1:]}")
    check(len(steps) == 1440 and steps[0] == ["0", "0", "0"] and all(int(a) <= int(b) for a, b, _ in steps), f"langkah: {len(steps)}, awal {steps[:2]}")
    tail = Worker(DIR / "ekor.mp4", "--start", 4, "--seconds", 1, "--ekor", 1, "--langkah")
    tail.end()
    s = tail.of("langkah")
    check(tail.p.returncode == 0 and len(tail.of("asli")) == 60 and s[:400] == steps[:400] and len(s) == 480 and s == steps[:480] and len(times(DIR / "ekor.mp4")[0]) == 480 and tail.of("maju")[-1] == ["480", "480"], f"ekor: {len(s)} frame, sama dengan potongan yang lebih panjang, akhir {s[-1:]}")
    source = plain.of("asli")
    check(len(source) == 180 and all(abs(float(t) - i / 60) < 1e-4 and s in "01" for i, (t, s) in enumerate(source)), f"asli: {len(source)} frame klip, {sum(s == '1' for _, s in source)} kembar")
    check(result and result[0][0] == str(DIR / "biasa.mp4") and int(result[0][1]) == (DIR / "biasa.mp4").stat().st_size, f"hasil: {result}")
    check(plain.of("tulis") == [[str(DIR / "biasa.mp4.part")]], f"tulis: {plain.of('tulis')}")
    check({r[0] for r in plain.rows} <= {"klip", "tulis", "catatan", "maju", "langkah", "asli", "hasil", "gambar", "gpu"}, "tidak ada baris lain")
    g = plain.of("gpu")
    check(len(plain.of("gambar")) == 1 and g and all(0 <= int(r[0]) <= 100 and 0 < int(r[1]) < int(r[2]) and 20 < int(r[3]) < 110 for r in g), f"gambar langsung {plain.of('gambar')} dan GPU {g[:2]}")

    held = Worker(DIR / "jeda.mp4", *cut)
    held.until(100)
    held.say("jeda")
    time.sleep(1)
    a = held.of("maju")[-1]
    time.sleep(1.5)
    b = held.of("maju")[-1]
    check(a == b and held.p.poll() is None and int(a[0]) < 1440, f"jeda: berhenti di {a} lalu {b}")
    held.say("lanjut")
    held.end()
    x, y = luma(DIR / "biasa.mp4", frames=range(0, 1440, 90)), luma(DIR / "jeda.mp4", frames=range(0, 1440, 90))
    check(held.p.returncode == 0 and int(probe(DIR / "jeda.mp4")["video"]["nb_frames"]) == 1440 and np.array_equal(x, y), "lanjut: hasilnya sama dengan tanpa jeda")

    for name, how in (("batal saat berjalan", ["batal"]), ("batal saat dijeda", ["jeda", "batal"]), ("jendelanya mati", None), ("jendelanya mati saat dijeda", ["jeda", None])):
        w = Worker(DIR / "batal.mp4")
        w.until(50)
        for word in how or [None]:
            w.say(word) if word else w.p.stdin.close()
            time.sleep(0.3 if word == "jeda" else 0)
        took = w.end()
        check(w.p.returncode == 1 and w.rows[-1] == ["batal"] and took < 5 and not list(DIR.glob("batal*")), f"{name}: kode {w.p.returncode}, {took:.1f} dtk, baris terakhir {w.rows[-1]}")
    w = Worker(DIR / "a.mp4", "--target", 5)
    w.end()
    check(w.p.returncode == 2 and w.rows[-1][0] == "gagal" and "24" in w.rows[-1][1], f"pilihan salah: {w.rows}")
    src.unlink()
    w = Worker(DIR / "a.mp4")
    w.end()
    check(w.p.returncode == 1 and w.rows[-1][0] == "gagal" and "tidak ditemukan" in w.rows[-1][1], f"klip hilang: {w.rows}")


def peeks():
    """--intip: data klip dan satu gambar, untuk daftar antrean."""
    # vfr.mp4 tidak menyebutkan warnanya: kita menganggap video HD memakai bt709, ffmpeg bt601.
    for name, ok in (("h264_60.mkv", True), ("hevc10.mp4", True), ("bt601.mp4", True), ("bt709_full.mp4", True), ("putar90.mp4", True), ("vfr.mp4", True), ("hdr.mp4", False), ("terpotong.mp4", False)):
        out = DIR / "音 gambar.bmp"
        out.unlink(missing_ok=True)
        r = run("--intip", MADE / name, out)
        rows = [l.split("\t") for l in r.stdout.splitlines()]
        if not ok:
            check(r.returncode == 1 and rows[-1][0] == "gagal" and not out.exists(), f"{name}: {rows}")
            continue
        got = cv2.imdecode(np.fromfile(out, np.uint8), cv2.IMREAD_COLOR).astype(np.float32)
        t = float(rows[0][4]) / 3
        h, w = got.shape[:2]
        ref = min((float(np.abs(got - np.frombuffer(subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-ss", f"{max(0, t + d):.4f}", "-i", MADE / name, "-frames:v", "1", "-vf",
              f"scale={w}:{h}:flags=area+accurate_rnd+full_chroma_int" + (":in_color_matrix=bt709" if name == "vfr.mp4" else ""), "-pix_fmt", "bgr24", "-f", "rawvideo", "-"], capture_output=True, check=True).stdout, np.uint8).reshape(h, w, 3)).mean()), d) for d in (0, -0.008, 0.008, -0.02, 0.02))
        check(r.returncode == 0 and rows[0][0] == "klip" and ref[0] < 3 and max(w, h) <= 960, f"{name}: {w}x{h}, beda warna rata-rata {ref[0]:.2f} dari 255")


def rates():
    """Fps hasil selain 240, 480, dan 960."""
    low = DIR / "f15.mp4"
    subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-y", "-i", MADE / "h264_60.mkv", "-an", "-vf", "select='not(mod(n,4))',setpts=N/15/TB", "-r", "15", "-c:v", "h264_nvenc", low], check=True)
    for src, targets in ((MADE / "h264_60.mkv", (60, 120, 144, 180, 300, 360, 420, 540, 600, 720, 840, 900)), (low, (60, 180, 900))):
        for t in targets:
            out = DIR / f"{src.stem}_{t}.mp4"
            r = run(src, "--mesin", "medium", "--target", t, "--out", out)
            v = cv2.VideoCapture(str(out))
            n, fps = int(v.get(cv2.CAP_PROP_FRAME_COUNT)), v.get(cv2.CAP_PROP_FPS)
            want = t  # kedua klip panjangnya 1 detik
            check(r.returncode == 0 and n == want and abs(fps - t) < .01, f"{src.name} ke {t} fps: {n} frame, seharusnya {want}, tercatat {fps:g} fps")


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
    for w, h in ((1440, 2560), (2160, 3840)):
        resized(w, h)
        one_size(w, h, "medium")
        one_size(w, h, "rife")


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


def special():
    """Klip yang jarang: rasio piksel, warna BT.2020, beberapa jalur suara, dan jalur folder yang panjang."""
    d = DIR / "khusus"
    d.mkdir(parents=True)
    ff = lambda *a: subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-y", *map(str, a)], check=True)
    pic = lambda size, t=1: ("-f", "lavfi", "-i", f"testsrc2=s={size}:r=30:d={t}")
    nv = ("-c:v", "h264_nvenc", "-pix_fmt", "yuv420p")
    go = lambda f, *a: run(f, "--target", 120, "--mesin", "medium", *a)

    for sar, want in (("4:3", "16:9"), ("32:27", "128:81")):
        f, out = d / f"sar{sar[0]}.mp4", d / f"sar{sar[0]}_hasil.mp4"
        ff(*pic("1440x1080"), "-vf", "setsar=" + sar.replace(":", "/"), *nv, f)
        for codec in ("h264", "hevc", "av1"):
            r = go(f, "--codec", codec, "--out", out)
            v = probe(out)["video"] if r.returncode == 0 else {}
            check(v.get("sample_aspect_ratio") == sar and v.get("display_aspect_ratio") == want, f"rasio piksel {sar} tetap di {codec}: {v.get('sample_aspect_ratio')}, tampil {v.get('display_aspect_ratio')}")
            out.unlink(missing_ok=True)
        run("--intip", f, d / "intip.bmp")
        h, w = cv2.imread(str(d / "intip.bmp")).shape[:2]
        x, y = map(int, want.split(":"))
        check(abs(w / h - x / y) < .01, f"gambar kecil tampil {want}: {w}x{h}")

    for color in ("0xC02020", "0x20A040"):
        f, out = d / f"{color}.mp4", d / f"{color}_hasil.mp4"
        ff("-f", "lavfi", "-i", f"color={color}:s=1280x720:r=30:d=1", "-vf", "scale=out_color_matrix=bt2020:out_range=tv,format=yuv420p", "-c:v", "hevc_nvenc",
           "-colorspace", "bt2020nc", "-color_primaries", "bt2020", "-color_trc", "bt709", f)
        r = go(f, "--out", out)
        v = probe(out)["video"] if r.returncode == 0 else {}
        check(v.get("color_space") == "bt2020nc" and v.get("color_primaries") == "bt2020", f"tanda warna BT.2020 tetap: {v.get('color_space')}, {v.get('color_primaries')}")
        rgb = lambda g, m: np.frombuffer(subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-i", g, "-frames:v", "1", "-vf", f"select=eq(n\\,1),scale=in_color_matrix={m}:in_range=tv,format=rgb24", "-f", "rawvideo", "-"],
                                         capture_output=True, check=True).stdout, np.uint8).reshape(720, 1280, 3)[360, 640].astype(int)
        a, b = rgb(f, "bt2020"), rgb(out, "bt2020" if v.get("color_space") == "bt2020nc" else "bt709")
        check(abs(a - b).max() <= 2, f"warna BT.2020 sama: {a} dan {b}")
        run("--intip", f, d / "intip.bmp")
        c = cv2.imread(str(d / "intip.bmp"))[100, 100, ::-1].astype(int)
        check(abs(a - c).max() <= 2, f"gambar kecil BT.2020 sama: {c}")

    f, out = d / "suara.mkv", d / "suara_hasil.mp4"
    ff(*pic("1280x720", 2), *(x for hz in (440, 880, 1320) for x in ("-f", "lavfi", "-i", f"sine={hz}:d=2")), *(x for i in range(4) for x in ("-map", i)),
       *nv, "-c:a:0", "aac", "-c:a:1", "libopus", "-c:a:2", "pcm_s16le", "-metadata:s:a:1", "title=Mikrofon", "-disposition:a:1", "default", "-disposition:a:0", "0", f)
    r = go(f, "--out", out)
    s = json.loads(subprocess.run([BIN / "ffprobe.exe", "-v", "error", "-show_streams", "-of", "json", out], capture_output=True).stdout).get("streams", [])
    a = [x for x in s if x["codec_type"] == "audio"]
    check(len(a) == 3 and all(x["codec_name"] == "aac" and abs(float(x["duration"]) - 2) < .03 for x in a), f"tiga jalur suara ikut, masing-masing 2 detik: {[(x['codec_name'], x['duration']) for x in a]}")
    tones = []
    for i in range(len(a)):
        raw = np.frombuffer(subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-i", out, "-map", f"0:a:{i}", "-ac", "1", "-ar", "48000", "-f", "f32le", "-"], capture_output=True).stdout, np.float32)[24000:72000]
        tones.append(int(round(np.abs(np.fft.rfft(raw)).argmax() * 48000 / len(raw), -1)))
    check(sorted(tones) == [440, 880, 1320] and tones[:1] == [880], f"isi tiap jalur benar, jalur utama di depan: {tones}")
    check([x["disposition"]["default"] for x in a] == [1, 0, 0], "hanya jalur utama yang diputar sendiri")
    check("3 jalur suara" in r.stdout, "pengguna diberi tahu soal jalur suaranya")
    r = go(f, "--out", d / "batas.mp4", "--batas-mb", 1)
    check(r.returncode == 0 and (d / "batas.mp4").stat().st_size <= 1e6, "batas ukuran menghitung semua jalur suara")
    r = go(f, "--start", .5, "--seconds", 1, "--out", d / "potong.mp4")
    s = json.loads(subprocess.run([BIN / "ffprobe.exe", "-v", "error", "-show_streams", "-of", "json", d / "potong.mp4"], capture_output=True).stdout).get("streams", [])
    check(len(s) == 4 and all(abs(float(x["duration"]) - 1) < .03 for x in s), f"potongan: semua jalur 1 detik: {[x['duration'] for x in s]}")

    deep = d
    while len(str(deep)) < 280:
        deep /= "folder-panjang-" * 3
    long = lambda p: "\\\\?\\" + str(p)
    Path(long(deep)).mkdir(parents=True)
    shutil.copy(MADE / "h264_60.mkv", long(deep / "klip.mkv"))
    for what, r in (("jalur lebih dari 260 huruf", run(deep / "klip.mkv", "--target", 120, "--mesin", "medium", "--seconds", .5)),
                    ("lagi, diberi nomor", run(deep / "klip.mkv", "--target", 120, "--mesin", "medium", "--seconds", .5))):
        check(r.returncode == 0 and "\\\\?\\" not in r.stdout, f"{what}: {last(r)}")
    got = sorted(x.name for x in Path(long(deep / "120fps")).glob("*")) if r.returncode == 0 else []
    check(got == ["klip_120fps.mp4", "klip_120fps_2.mp4"], f"hasil di folder panjang: {got}")
    r = run(MADE / "h264_60.mkv", "--target", 120, "--mesin", "medium", "--seconds", .2, "--out", d / ("x" * 252 + ".mp4"))
    check(r.returncode == 1 and "terlalu panjang" in last(r), f"nama terlalu panjang dijelaskan: {last(r)}")
    shutil.rmtree(long(d), ignore_errors=True)


def raw():
    """AVI tanpa kompresi dan format lain yang dibuka prosesor: hasilnya sama dengan render dari klip biasa."""
    src, got = MADE / "suara_aac.mp4", {}
    ff = lambda *a: subprocess.run([BIN / "ffmpeg.exe", "-v", "error", "-y", *map(str, a)], check=True)
    tv = ("-vf", "scale=out_color_matrix=bt709:out_range=tv:flags=accurate_rnd+full_chroma_int,format=yuv422p10le", "-colorspace", "bt709", "-color_range", "tv")
    for name, how in (("asli.mp4", ("-c", "copy")), ("rgb.avi", ("-vf", "scale=in_color_matrix=bt709:flags=accurate_rnd+full_chroma_int,format=bgr24", "-c:v", "rawvideo", "-c:a", "pcm_s16le")),
                      ("prores.mov", (*tv, "-c:v", "prores_ks", "-c:a", "pcm_s16le"))):
        f, out = DIR / name, DIR / f"hasil_{name}.mp4"
        ff("-i", src, *how, f)
        r = run(f, "--target", 240, "--mesin", "medium", "--out", out)
        if not check(r.returncode == 0, f"{name}: {last(r)}"):
            continue
        v = probe(out)
        check(v["video"]["pix_fmt"] == "yuv420p" and v["video"]["color_space"] == "bt709" and "audio" in v, f"{name}: {v['video']['pix_fmt']}, {v['video']['color_space']}, suara ikut")
        got[name] = luma(out)
        r = run("--intip", f, DIR / "intip.bmp")
        check(r.returncode == 0, f"{name}: gambar kecil")
    for name in ("rgb.avi", "prores.mov"):
        same = len(got[name]) == len(got["asli.mp4"])
        low = min(psnr(a, b) for a, b in zip(got[name], got["asli.mp4"]))
        check(same and low > 35, f"{name}: {len(got[name])} frame, terendah {low:.1f} dB terhadap render klip aslinya")


PARTS = {"ukuran": sizes, "besar": large, "vram": vram, "buatan": made, "isi": content, "salah": wrong, "berkas": names, "suara": sound_end, "batal": cancel, "aplikasi": app_mode, "intip": peeks, "fps": rates, "khusus": special, "mentah": raw}

if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf8")
    ap = argparse.ArgumentParser()
    ap.add_argument("bagian", nargs="*", choices=[*PARTS, []])
    ap.add_argument("--exe", default=ROOT / "build/yunploprem-cli.exe")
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
