"""Uji jendela YunPloPrem.exe tanpa menampilkannya: tombol ditekan lewat skrip --uji, hasilnya diperiksa di berkas dan antrean.

python tests/uji_app.py [alur|kendali|atur|fps|rusak|gambar ...] [--exe build/YunPloPrem.exe]
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
MADE = ROOT / "data/buatan"
p = argparse.ArgumentParser()
p.add_argument("bagian", nargs="*")
p.add_argument("--exe", type=Path, default=ROOT / "build/YunPloPrem.exe")
args = p.parse_args()
sys.stdout.reconfigure(encoding="utf-8")
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print("lolos " if ok else "GAGAL ", what, flush=True)


def folder(name):
    d = ROOT / "out/uji-app" / f"{args.exe.stem}-{name}"
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    return d


def clip(d, name, source="h264_60.mkv"):
    to = d / name
    shutil.copy(MADE / source, to)
    return to


def play(d, script, code=0):
    """Menjalankan satu skrip dengan pengaturan di d/set; mengembalikan keluarannya."""
    f = d / "skrip.txt"
    f.write_text(script, encoding="utf-8")
    r = subprocess.run([args.exe, "--uji", f, "--data", d / "set"], capture_output=True, text=True, encoding="utf-8", timeout=240)
    if r.returncode != code or "GAGAL" in r.stdout or "leaks" in r.stdout:
        check(False, f"skrip keluar dengan kode {r.returncode}: {r.stdout[-700:]} {r.stderr[-300:]}")
    return r.stdout


def queue(d):
    """Isi antrean.txt; nama kolomnya mengikuti JobQueue::Impl::save()."""
    names = "id state source amv target engine slowmo codec dedupe maxGap cut limitMB folder message out part bytes total width height fps seconds perFrame".split()
    rows = [l.split("\t") for l in (d / "set/antrean.txt").read_text(encoding="utf-8").splitlines()]
    return [dict(zip(names, r[1:])) for r in rows if r[0] == "klip"]


def states(d):
    return "".join("WRPDFC"[int(j["state"])] for j in queue(d))


def frames(file):
    v = cv2.VideoCapture(str(file))
    return int(v.get(cv2.CAP_PROP_FRAME_COUNT)), round(v.get(cv2.CAP_PROP_FPS))


def flow():
    """Tiga klip dari folder, pengaturan, urutan, render, lalu dibuka lagi."""
    d = folder("alur")
    src = d / "klip"
    src.mkdir()
    for n in ("klip 10.mkv", "klip 2.mkv", "音楽 'a' 🎬.mkv"):
        clip(src, n)
    (src / "catatan.txt").write_text("bukan video")
    play(d, f"""seret {src}
tunggu gambar
klik mode.cepat
klik fps.240
klik semua
geser klip3 klip1
klik klip2
klik simpan.slowmo
""")
    q = queue(d)
    check([Path(j["source"]).name for j in q] == ["音楽 'a' 🎬.mkv", "klip 2.mkv", "klip 10.mkv"], f"folder diurutkan, klip terakhir digeser ke depan: {[Path(j['source']).name for j in q]}")
    check(all(j["engine"] == "1" and j["target"] == "240" for j in q), "Terapkan ke semua: Cepat dan 240 fps")
    check([j["slowmo"] for j in q] == ["0", "1", "0"], "slow-mo hanya di klip yang dipilih")
    check(all(j["width"] != "0" and float(j["seconds"]) > 0 for j in q), "ukuran dan panjang klip terbaca")
    out = play(d, """tunggu gambar
klik mulai
tunggu berhenti
klik klip1
klik lihat
""")
    q = queue(d)
    check(states(d) == "DDD", f"semua klip selesai: {states(d)}")
    made = [Path(j["out"]) for j in q]
    got = [frames(f) for f in made]
    check(all(f.exists() for f in made) and [g[1] for g in got] == [240, 60, 240], f"hasil: {[(f.name, *g) for f, g in zip(made, got)]}")
    check(f"buka {made[0]}" in out, "Buka folder hasil menunjuk berkas yang benar")
    check(not list(src.rglob("*.part")), "tidak ada .part tersisa")


def control():
    """Jeda, lanjut, batal, tutup saat merender, dan mati paksa."""
    d = folder("kendali")
    a, b = clip(d, "a.mkv"), clip(d, "b.mkv")
    long = d / "panjang.mp4"
    shutil.copy(sorted((ROOT / "data/klip").glob("*.mp4"), key=lambda f: f.stat().st_size)[0], long)
    out = play(d, f"""seret {long}
seret {a}
seret {b}
tunggu gambar
klik klip1
klik mode.cepat
klik mulai
tunggu maju
tunggu tanpa:mulai
klik klip1
tekan Delete
klik jeda
tunggu ada:lanjut
detik 1
klik lanjut
tunggu maju
tutup
klik tanya.tetap
detik 0.5
klik batalkan
tunggu berhenti
klik klip3
tekan Delete
arahkan klip2
klik hapus2
""")
    check(states(d) == "C", f"Delete tidak menghapus klip yang dirender; batal lalu hapus dua klip lain: {states(d)}")
    check("skrip selesai" in out, "Tetap render: jendela tidak ditutup")
    check(not list(d.rglob("*.part")), "batal: tidak ada .part")
    out = play(d, """klik mulai
tunggu maju
tutup
klik tanya.tutup
detik 5
""")
    check("ditutup" in out and states(d) == "W" and not list(d.rglob("*.part")), f"Tutup saat merender: klip kembali menunggu, {states(d)}")
    play(d, "klik mulai\ntunggu maju\nmati\n", code=9)
    play(d, "tunggu ada:mulai\n")
    check(states(d) == "W" and not list(d.rglob("*.part")), f"mati paksa lalu dibuka lagi: {states(d)}, tidak ada .part")


def options():
    """Semua pilihan sampai ke antrean, dan AMV jadi mengisi batas ukuran."""
    d = folder("atur")
    a = clip(d, "a.mkv")
    out = play(d, f"""klik tambah
klik pilih
klik fps.960
seret {a}
tunggu gambar
klik jenis.amv
klik lain
klik cut.tinggi
klik kembar.biarkan
klik kembar.haluskan
klik diam.2
klik codec.hevc
klik folder
klik batas
ketik 25
tekan Escape
tunggu tanpa:codec.h264
""")
    j = queue(d)[0]
    want = dict(target="960", amv="1", cut="3", dedupe="1", maxGap="2", codec="1", limitMB="25", folder=str(d / "set/hasil pilihan"))
    check(out.count("pilih klip") == 2, "tombol tambah dan pilih membuka kotak pilih klip")
    check(all(j[k] == v for k, v in want.items()), f"pilihan tersimpan: { {k: j[k] for k in want} }")
    play(d, "klik lain\nklik folder.asal\nklik batas\nketik 0\ntekan Escape\nklik jenis.mentah\nklik jenis.amv\n")
    j = queue(d)[0]
    check(j["folder"] == "" and j["limitMB"] == "60", f"folder bawaan dan batas AMV 60 MB: {j['folder']!r}, {j['limitMB']}")


def rates():
    """Fps hasil: digeser per 60, atau diketik; hanya klip yang dipilih yang berubah."""
    d = folder("fps")
    a, b = clip(d, "a.mkv"), clip(d, "b.mkv")
    got = []
    play(d, f"seret {a}\nseret {b}\ntunggu gambar\nklik mode.cepat\n")
    for script in ("klik fps.120", "klik fps.180", "klik fps.960", "geser fps.180 fps.900", "klik fps.angka\nketik 144", "klik fps.angka\nketik 5000", "klik fps.angka\nketik 3"):
        play(d, f"klik klip1\n{script}\n")
        got.append(int(queue(d)[0]["target"]))
    check(got == [120, 180, 960, 900, 144, 960, 24], f"digeser dan diketik: {got}")
    play(d, "klik klip1\nklik fps.angka\nisi 300\nklik klip2\n")
    check([j["target"] for j in queue(d)] == ["300", "480"], f"mengetik lalu pindah klip mengubah klip yang benar: {[j['target'] for j in queue(d)]}")
    play(d, "klik klip2\nklik fps.180\nklik simpan.slowmo\nklik mode.cepat\nklik klip1\nklik mode.cepat\nklik mulai\ntunggu berhenti\n")
    made = [(Path(j["out"]).relative_to(d).as_posix(), *frames(j["out"])) for j in queue(d)]
    check(made == [("300fps/a_300fps.mp4", 300, 300), ("180fps/b_slowmo3x.mp4", 180, 60)], f"hasil render: {made}")


def broken():
    """Klip rusak, bukan video, dan hilang tidak menghentikan yang lain."""
    d = folder("rusak")
    a, b = clip(d, "rusak.mp4", "rusak_tengah.mp4"), clip(d, "baik.mkv")
    bad = d / "palsu.mp4"
    bad.write_text("ini bukan video")
    gone = clip(d, "hilang.mkv")
    play(d, f"seret {a}\nseret {bad}\nseret {gone}\nseret {b}\ntunggu gambar\nklik mode.cepat\nklik semua\n")
    gone.unlink()
    play(d, "tunggu gambar\nklik mulai\ntunggu berhenti\nklik-kanan klip2\nklik menu.hapus\n")
    q = queue(d)
    check(states(d) == "FFD", f"yang rusak gagal, yang baik selesai: {states(d)}")
    check("rusak" in q[0]["message"] and "tidak ditemukan" in q[1]["message"], f"alasannya: {q[0]['message']} | {q[1]['message']}")
    play(d, "klik-kanan klip3\nklik menu.ulangi\n")
    check(states(d) == "FFW", f"Render ulang lewat klik kanan: {states(d)}")


def pictures():
    """Gambar jendela untuk dilihat, dan tidak ada tombol yang keluar layar atau bertumpuk pada ukuran kecil."""
    d = folder("gambar")
    clips = []
    for f in sorted((ROOT / "data/klip").glob("*.mp4"))[:3]:  # taut keras, supaya hasil render tidak masuk ke data/klip
        os.link(f, d / f.name)
        clips.append(d / f.name)
    lines = [f"ukuran 1600 900 1\ngambar {d / 'kosong.bmp'}"] + [f"seret {c}" for c in clips] + ["tunggu gambar", "klik klip1"]
    for name, size in (("biasa", "1600 900 1"), ("kecil", "960 640 1"), ("hd", "1920 1080 1"), ("skala150", "1920 1080 1.5")):
        lines += [f"ukuran {size}", f"gambar {d / name}.bmp"]
    lines += ["ukuran 1600 900 1", "klik lain", f"gambar {d / 'pilihan.bmp'}", "tekan Escape", "klik mode.cepat", "klik mulai", "tunggu maju", "detik 2", f"gambar {d / 'jalan.bmp'}",
              "tutup", f"gambar {d / 'tanya.bmp'}", "klik tanya.tetap", "klik batalkan", "tunggu berhenti"]
    play(d, "\n".join(lines) + "\n")
    for f in sorted(d.glob("*.bmp")):
        img = cv2.imdecode(np.fromfile(f, np.uint8), cv2.IMREAD_COLOR)
        check(img is not None and img.std() > 8, f"{f.stem}: {img.shape[1]}x{img.shape[0]}, isi tidak kosong")
        cv2.imwrite(str(f.with_suffix(".png")), img)


parts = {"alur": flow, "kendali": control, "atur": options, "fps": rates, "rusak": broken, "gambar": pictures}
for name in args.bagian or parts:
    parts[name]()
print(f"ADA YANG GAGAL: {fails}" if fails else "SEMUA LOLOS")
sys.exit(fails != 0)
