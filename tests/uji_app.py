"""Uji jendela YunPloPrem.exe tanpa menampilkannya: tombol ditekan lewat skrip --uji, hasilnya diperiksa di berkas dan antrean.

python tests/uji_app.py [alur|kendali|atur|folder|fps|rusak|pratinjau|putar|antrean|jalur|setelan|uji|ujilain|gambar ...] [--exe build/YunPloPrem.exe]
"""
import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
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


def play(d, script, code=0, cwd=None):
    """Menjalankan satu skrip dengan pengaturan di d/set; mengembalikan keluarannya."""
    f = d / "skrip.txt"
    f.write_text(script, encoding="utf-8")
    r = subprocess.run([args.exe, "--uji", f, "--data", d / "set"], capture_output=True, text=True, encoding="utf-8", timeout=240, cwd=cwd)
    if r.returncode != code or "GAGAL" in r.stdout or "leaks" in r.stdout:
        check(False, f"skrip keluar dengan kode {r.returncode}: {r.stdout[-700:]} {r.stderr[-300:]}")
    return r.stdout


def queue(d):
    """Isi antrean.txt; nama kolomnya mengikuti JobQueue::Impl::save()."""
    names = "id state source amv target engine slowmo codec dedupe maxGap cut limitMB folder message out part bytes total width height fps seconds perFrame from to audio even".split()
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
klik klip1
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
klik kembar.rata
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
    want = dict(target="960", amv="1", cut="3", dedupe="1", even="0", maxGap="2", codec="1", limitMB="25", folder=str(d / "set/hasil pilihan"))
    check(out.count("pilih klip") == 2, "tombol tambah dan pilih membuka kotak pilih klip")
    check(all(j[k] == v for k, v in want.items()), f"pilihan tersimpan: { {k: j[k] for k in want} }")
    play(d, "klik lain\nklik folder.asal\nklik batas\nketik 0\ntekan Escape\nklik jenis.mentah\nklik jenis.amv\n")
    j = queue(d)[0]
    check(j["folder"] == "" and j["limitMB"] == "60", f"folder bawaan dan batas AMV 60 MB: {j['folder']!r}, {j['limitMB']}")


def source():
    """Satu folder dimasukkan lewat tombol: hanya videonya, urut nama, tanpa dobel, dan semuanya terpilih."""
    d = folder("masuk")
    (d / "sumber/dalam").mkdir(parents=True)
    for n in ("klip 10.mkv", "klip 2.mkv", "klip 1.mkv"):
        clip(d / "sumber", n)
    clip(d / "sumber/dalam", "lain.mkv")
    (d / "sumber/catatan.txt").write_text("bukan video")
    play(d, "klik pilih.folder\nklik fps.240\n")
    q = queue(d)
    check([Path(j["source"]).name for j in q] == ["klip 1.mkv", "klip 2.mkv", "klip 10.mkv"], f"isi folder masuk antrean: {[Path(j['source']).name for j in q]}")
    check([j["target"] for j in q] == ["240"] * 3 and all(j["even"] == "1" for j in q), "semua video dari folder itu terpilih, jadi sekali atur berlaku untuk semuanya")
    clip(d / "sumber", "baru.mkv")
    play(d, "klik tambah.folder\nklik tambah.folder\n")
    check(len(queue(d)) == 4, f"folder yang sama dimasukkan lagi: hanya video barunya ({len(queue(d))})")
    for f in (d / "sumber").glob("*.mkv"):
        f.unlink()
    play(d, "klik tambah.folder\n")
    check(len(queue(d)) == 4, "folder tanpa video: antrean tidak berubah")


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


def raw():
    """AVI RGB tanpa kompresi dan ProRes: diseret, dipratinjau, digeser, diuji sedetik, lalu dirender."""
    d = folder("mentah")
    a, b = clip(d, "tes1.avi", "mentah_rgb.avi"), clip(d, "b.mov", "prores.mov")
    v = views(play(d, f"seret {a}\nseret {b}\ntunggu gambar\nklik klip1\nklik mode.cepat\nklik fps.240\nklik waktu.50\ntunggu pratinjau\ncetak\ngambar {d / 'avi.bmp'}\nklik klip2\nklik waktu.50\ntunggu pratinjau\ncetak\n"))
    check(len(v) == 2 and all(x[3] == 30 and x[5] and not x[7] for x in v), f"pratinjau AVI dan ProRes: {v}")
    play(d, "tunggu gambar\nklik mulai\ntunggu berhenti\n")
    check(states(d) == "DD", f"dua-duanya selesai: {states(d)} {[j['message'] for j in queue(d)]}")


def views(out):
    """Baris `cetak`: waktu, panjang, frame, jumlah frame, diputar, ada asli, ada hasil, masalah."""
    return [(float(x[1]), float(x[2]), *map(int, x[3:8]), x[8]) for x in (l.split("\t") for l in out.splitlines() if l.startswith("pratinjau\t"))]


def preview():
    """Putar, geser waktu, per frame, titik potong, hasil di samping aslinya, dan klip yang dibuang."""
    d = folder("pratinjau")
    a, b = clip(d, "a.mkv"), clip(d, "b.mkv")
    v = views(play(d, f"""seret {a}
seret {b}
tunggu gambar
klik klip1
klik mode.cepat
klik fps.240
detik 0.6
cetak
klik waktu.50
tunggu pratinjau
cetak
tekan Kanan
tunggu pratinjau
cetak
tekan Shift+Kiri
tunggu pratinjau
cetak
tekan End
tunggu pratinjau
cetak
tekan Home
tunggu pratinjau
cetak
klik laju.1
tekan Spasi
detik 0.7
cetak
tekan Spasi
tunggu pratinjau
cetak
"""))
    n = v[1][3]
    length = v[1][1]
    check(v[0][5] == 0, "klip yang belum dirender: pembaca belum dibuka sebelum dipakai")
    check(abs(v[1][0] - length / 2) < .02 and v[1][5] == 1 and abs(v[1][2] - n / 2) <= 1, f"klik tengah garis waktu: {v[1]}")
    check(v[2][2] == v[1][2] + 1 and v[3][2] == v[2][2] - 10, f"panah satu frame, Shift sepuluh: {[x[2] for x in v[1:4]]}")
    check(v[4][2] == n - 1 and v[5][2] == 0, f"End dan Home: {v[4][2]} dari {n}, {v[5][2]}")
    check(v[6][4] == 1 and .3 < v[6][0] < .8 and v[7][4] == 0, f"Spasi memutar 1x: {v[6][0]:.2f} dtk setelah 0,7 dtk, lalu berhenti")
    play(d, """klik klip1
klik waktu.20
tunggu pratinjau
tekan I
klik waktu.60
tunggu pratinjau
tekan O
""")
    q = queue(d)[0]
    f, t = float(q["from"]), float(q["to"])
    check(abs(f - length * .2) < .02 and abs(t - length * .6) < .04, f"I dan O memasang potongan: {f:.3f} sampai {t:.3f} dari {length:.3f}")
    v = views(play(d, """klik klip1
klik waktu.40
tunggu pratinjau
klik mulai
tunggu berhenti
tunggu hasil
cetak
"""))
    check(v[0][6] == 1 and abs(v[0][0] - length * .4) < .02, f"render selesai saat klipnya sedang dilihat: hasilnya langsung tampil di tempat yang sama, {v[0]}")
    v = views(play(d, """klik klip1
tunggu hasil
cetak
klik waktu.40
tunggu hasil
cetak
geser geser.50 geser.25
cetak
tekan Kanan
tunggu pratinjau
cetak
klik waktu.90
tunggu pratinjau
cetak
"""))
    q = queue(d)[0]
    made = frames(q["out"])
    check(states(d) == "DD" and abs(made[0] - (t - f) * 240) <= 4, f"hanya potongannya yang dirender: {made}")
    check(v[0][6] == 1 and v[0][3] == made[0] and abs(v[0][0] - f) < .02, f"klip selesai: hasil langsung tampil di awal potongan, {v[0]}")
    check(abs(v[1][2] - (length * .4 - f) * 240) <= 3, f"hasil di waktu yang sama dengan aslinya: frame {v[1][2]}")
    check(v[2][:3] == v[1][:3] and v[3][2] == v[1][2] + 1 and abs(v[3][0] - v[1][0] - 1 / 240) < 1 / 240 + 1e-4, "garis geser tidak memindah waktu; panah maju satu frame hasil")
    check(v[4][6] == 0 and v[4][5] == 1, "di luar potongan hanya aslinya")
    Path(q["out"]).unlink()
    a.unlink()
    v = views(play(d, "tunggu gambar\nklik klip1\ndetik 1.5\ncetak\n"))
    check(bool(v[0][7]) and not v[0][5], f"klip dihapus: {v[0][7]}")


def smooth():
    """Asli dan hasil 1080p diputar bersama seirama layar 180 Hz: waktunya tidak boleh tertinggal."""
    d = folder("putar")
    a = d / "a.mp4"
    shutil.copy(ROOT / "data/klip/video_v12.mp4", a)
    out = play(d, f"""seret {a}
tunggu gambar
klik mode.cepat
klik waktu.10
tunggu pratinjau
tekan I
klik waktu.30
tunggu pratinjau
tekan O
klik mulai
tunggu berhenti
tekan Home
tunggu hasil
klik laju.1
putar-ukur 180
tekan Home
tunggu hasil
klik laju.8
putar-ukur 180
klik laju.16
putar-ukur 180
""")
    for ratio, rate, shown in (map(float, l.split("\t")[1:]) for l in out.splitlines() if l.startswith("putar\t")):
        want = min(180, 480 * rate)
        check(.97 < ratio < 1.03 and shown > want * .6, f"laju 1/{1 / rate:.0f}: berjalan {ratio * 100:.1f}% dari seharusnya, {shown:.0f} gambar berbeda per detik (paling banyak {want:.0f})")
    check(out.count("putar\t") == 3, "ketiga laju terukur")


def paths():
    """Jalur relatif, seperti `YunPloPrem.exe klip.mkv` dari folder klipnya, dan folder yang jalurnya lebih dari 260 huruf."""
    d = folder("jalur")
    clip(d, "klip.mkv")
    out = play(d, "seret klip.mkv\ntunggu gambar\nklik klip1\nklik mode.cepat\nklik fps.120\nklik mulai\ntunggu berhenti\n", cwd=d)
    check(states(d) == "D" and (d / "120fps/klip_120fps.mp4").exists(), f"jalur relatif dirender: {states(d)}, {queue(d)[0]['message']}")
    d = folder("jalur-panjang")
    deep = d
    while len(str(deep)) < 280:
        deep /= "folder-panjang-" * 3
    long = Path("\\\\?\\" + str(deep))
    long.mkdir(parents=True)
    for n in (1, 2):
        shutil.copy(MADE / "h264_60.mkv", long / f"klip {n}.mkv")
    play(d, f"seret {deep}\ntunggu gambar\nklik klip1\ntekan Ctrl+A\nklik mode.cepat\nklik fps.120\nklik mulai\ntunggu berhenti\n")
    made = sorted(x.name for x in (long / "120fps").glob("*")) if (long / "120fps").exists() else []
    check(states(d) == "DD" and made == ["klip 1_120fps.mp4", "klip 2_120fps.mp4"], f"folder panjang: {states(d)}, {made}")
    shutil.rmtree("\\\\?\\" + str(d), ignore_errors=True)


def lists():
    """Pilih beberapa klip, gandakan, urutkan, hapus yang selesai, preset, dan tanpa suara."""
    d = folder("antrean")
    a, b, c = clip(d, "klip 3.mkv"), clip(d, "klip 1.mkv"), clip(d, "klip 2.mkv")
    name = lambda: [Path(j["source"]).stem for j in queue(d)]
    play(d, f"seret {a}\nseret {b}\nseret {c}\ntunggu gambar\nklik klip1\nklik-ctrl klip3\nklik mode.cepat\nklik fps.120\n")
    check([(j["engine"], j["target"]) for j in queue(d)] == [("1", "120"), ("0", "480"), ("1", "120")], "Ctrl+klik: dua klip diatur bersamaan")
    play(d, "klik klip1\nklik-shift klip2\nklik simpan.slowmo\n")
    check([j["slowmo"] for j in queue(d)] == ["1", "1", "0"], "Shift+klik: rentang klip")
    play(d, "klik urus\nklik urus.urut\n")
    check(name() == ["klip 1", "klip 2", "klip 3"], f"urutkan menurut nama: {name()}")
    play(d, "klik klip2\ntekan Ctrl+D\nklik fps.240\n")
    check(name() == ["klip 1", "klip 2", "klip 2", "klip 3"] and [j["target"] for j in queue(d)][1:3] == ["120", "240"], "gandakan: klip yang sama dengan pengaturan lain")
    play(d, "klik klip2\ntekan Ctrl+A\ntekan Delete\n")
    check(name() == [], "Ctrl+A lalu Delete mengosongkan antrean")
    play(d, f"""seret {a}
seret {b}
tunggu gambar
klik klip1
klik mode.cepat
klik fps.180
klik lain
klik suara.tanpa
tekan Escape
klik preset
klik preset.nama
isi 音 cepat
klik preset.simpan
tekan Escape
klik klip2
klik preset
klik preset.音 cepat
""")
    q = queue(d)
    check([(j["engine"], j["target"], j["audio"]) for j in q] == [("1", "180", "0")] * 2, f"preset disimpan lalu dipakai: {[(j['engine'], j['target'], j['audio']) for j in q]}")
    play(d, "klik klip2\nklik preset\nklik preset.bawaan\n")
    check(queue(d)[1]["target"] == "480" and queue(d)[1]["audio"] == "1", "preset Bawaan")
    play(d, "klik klip2\nklik mode.cepat\nklik-kanan klip2\nklik menu.dulu\nklik mulai\ntunggu berhenti\nklik preset\nklik preset.hapus.音 cepat\ntekan Escape\n")
    check(name() == ["klip 1", "klip 3"] and "preset" not in (d / "set/pilihan.txt").read_text("utf-8"), "Render berikutnya memindah ke depan; preset dihapus")
    log = (d / "set/catatan.txt").read_text("utf-8").splitlines()
    check(len(log) == 2 and all("selesai" in l.lower() for l in log) and "klip 1" in log[0], f"catatan render: {log[:1]}")
    play(d, "klik urus\nklik urus.selesai\n")
    check(name() == [], "Hapus yang selesai")


def prefs():
    """Halaman Pengaturan: tersimpan, dipakai klip baru, dan setelah selesai."""
    d = folder("setelan")
    a, b = clip(d, "a.mkv"), clip(d, "b.mkv")
    read = lambda: dict(l.split("\t", 1) for l in (d / "set/pilihan.txt").read_text("utf-8").splitlines())
    play(d, f"""tekan Ctrl+Koma
klik baru.mode.cepat
klik fps.240
klik baru.codec.hevc
klik baru.suara
klik halaman.render
klik render.disk.10
klik render.bunyi
klik render.otomatis
klik halaman.tampilan
klik tampilan.ukuran.125
klik tampilan.ulang
klik halaman.pintasan
klik halaman.tentang
klik tentang.folder
klik halaman.tutup
seret {a}
tunggu berhenti
tunggu selesai
""")
    q, s = queue(d)[0], read()
    check((q["engine"], q["target"], q["codec"], q["audio"]) == ("1", "240", "1", "0"), "klip baru memakai pilihan di Pengaturan")
    check(states(d) == "D", "render mulai sendiri begitu klip ditambahkan")
    check((s["sisa_disk_gb"], s["bunyi"], s["ukuran_tampilan"], s["putar_berulang"], s["mulai_otomatis"]) == ("10", "0", "125", "0", "1"), "pilihan tersimpan")
    out = play(d, f"""tekan Ctrl+Koma
klik halaman.render
klik render.otomatis
klik render.lalu.tutup
klik render.bersih
klik halaman.tutup
seret {b}
tunggu gambar
klik mulai
tunggu ada:nanti.batal
klik nanti.batal
detik 0.3
klik-kanan klip2
klik menu.ulangi
klik mulai
tunggu berhenti
detik 0.3
""")
    check("skrip selesai" in out and "akhir" not in out and out.count("kabar Semua klip selesai") == 2, "Tutup setelah selesai bisa dibatalkan, dan hanya untuk sekali")
    check(queue(d) == [], "klip selesai dihapus dari antrean saat ditutup")
    out = play(d, f"seret {b}\ntunggu gambar\ntekan Ctrl+Koma\nklik halaman.render\nklik render.lalu.mati\nklik halaman.tutup\nklik mulai\ntunggu maju\nklik batalkan\ntunggu berhenti\ndetik 0.5\nklik klip1\n")
    check("akhir" not in out and "kabar" not in out, "dibatalkan pengguna: PC tidak dimatikan")
    out = play(d, "klik-kanan klip1\nklik menu.ulangi\ntekan Ctrl+Koma\nklik halaman.render\nklik render.lalu.mati\nklik halaman.tutup\nklik mulai\ntunggu ada:nanti.sekarang\nklik nanti.sekarang\n")
    check("akhir 3" in out, "Matikan PC diminta setelah semua selesai")
    play(d, "tekan Ctrl+Koma\nklik halaman.tentang\nklik tentang.reset\nklik tentang.reset\n")
    s = read()
    check((s["sisa_disk_gb"], s["ukuran_tampilan"], s["klip_baru"].split("\t")[:3]) == ("5", "100", ["0", "480", "0"]), "Kembalikan ke bawaan")
    (d / "set/pilihan.txt").write_text("klip_baru\trusak\nukuran_tampilan\t9999\nbunyi\t0\nentah\tapa\n", encoding="utf-8")
    play(d, "detik 0.1\n")
    s = read()
    check((s["bunyi"], s["ukuran_tampilan"]) == ("0", "100"), "baris rusak diabaikan, yang benar tetap dipakai")


def decode(file, first, count):
    """Kecerahan frame first sampai first + count, dibaca ffmpeg."""
    tool = next((ROOT / "third_party/ffmpeg").glob("*/bin/ffmpeg.exe"))
    v = cv2.VideoCapture(str(file))
    w, h = int(v.get(cv2.CAP_PROP_FRAME_WIDTH)), int(v.get(cv2.CAP_PROP_FRAME_HEIGHT))
    r = subprocess.run([tool, "-v", "error", "-i", file, "-vf", f"select='between(n,{first},{first + count - 1})'", "-fps_mode", "passthrough", "-pix_fmt", "gray", "-f", "rawvideo", "-"], capture_output=True, check=True)
    return np.frombuffer(r.stdout, np.uint8).reshape(-1, h, w)


def kinds(rows):
    """Jenis tiap frame hasil menurut mesin, dihitung ulang di sini: a asli, b buatan AI, d ditahan."""
    source = [r[2] == "1" for r in rows if r[0] == "asli"]
    out, last = "", None
    for a, b in ((int(r[1]), int(r[2])) for r in rows if r[0] == "langkah"):
        out += "b" if a != b else "a" if a != last and not source[a] else "d"
        last = a if a == b else last
    return out


def trial():
    """Uji 1 detik: sama dengan render penuh, pita frame, batal, dan dibuang saat pengaturan berubah."""
    d = folder("uji")
    a = d / "a.mp4"
    os.link(ROOT / "data/klip/video_v12.mp4", a)
    out = play(d, f"""seret {a}
tunggu gambar
klik mode.cepat
klik waktu.10
tunggu pratinjau
tekan I
klik waktu.30
tunggu pratinjau
tekan O
klik waktu.20
tunggu pratinjau
arahkan uji
gambar {d / 'tawar.bmp'}
klik uji
tunggu ada:uji.batal
tunggu maju-uji
gambar {d / 'jalan.bmp'}
tunggu hasil
detik 0.4
cetak
klik putar
tunggu pratinjau
cetak-pita
gambar {d / 'pita.bmp'}
klik pita
tunggu pratinjau
cetak
ukuran 960 640 1
gambar {d / 'pita_kecil.bmp'}
ukuran 1600 900 1
salin-uji {d / 'uji.mp4'}
klik mulai
tunggu berhenti
tunggu hasil
cetak
""")
    v = views(out)
    strip = next(l.split("\t")[1:] for l in out.splitlines() if l.startswith("pita\t"))
    full, short = Path(queue(d)[0]["out"]), d / "uji.mp4"
    start, first = float(strip[0]), float(queue(d)[0]["from"])
    check(v[0][4] == 1 and v[0][6] == 1 and v[0][3] == 480 and start <= v[0][0] < start + 1, f"uji selesai: satu detiknya langsung diputar, {v[0]}")
    at = round((start - first) * 480)
    check(frames(short) == (480, 480) and abs(at / 480 - (start - first)) < 1e-4, f"uji: {frames(short)}, mulai di frame {at} dari render penuh")
    # Isinya dibandingkan persis lewat langkah mesin; gambarnya lewat hasil yang sudah dikompres. Dua kompresi dari gambar yang sama
    # berbeda sekitar 45 dB di adegan yang penuh butiran, jadi mutunya juga dibandingkan dengan frame klip aslinya.
    plan = lambda *cut: subprocess.Popen([ROOT / "build/yunploprem-cli.exe", a, "--start", *cut, "--rencana", "--untuk-aplikasi", "--langkah"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8")
    runs = [plan(f"{start:.6f}", "--seconds", "1", "--ekor", "0.166667"), plan(queue(d)[0]["from"], "--seconds", f"{float(queue(d)[0]['to']) - first:.6f}")]
    rows = [[l.rstrip("\n").split("\t") for l in r.stdout] for r in runs]
    want = kinds(rows[0])
    steps = [[(int(r[1]), int(r[2]), round(float(r[3]), 4)) for r in x if r[0] == "langkah"] for x in rows]
    skip = at // 8
    check(at % 8 == 0 and steps[0][48:] == [(p - skip, q - skip, t) for p, q, t in steps[1][at + 48:at + 480]], "isi tiap frame persis sama dengan render penuh, setelah 6 frame klip pertama")
    with ThreadPoolExecutor() as pool:
        x, y, z = pool.map(lambda w: decode(*w), [(short, 0, 480), (full, at, 480), (a, round(start * 60), 60)])
    db = [cv2.PSNR(p, q) for p, q in zip(x, y)][48:]
    both = [(cv2.PSNR(x[i], z[i // 8]), cv2.PSNR(y[i], z[i // 8])) for i in range(48, 480, 8)]
    (mean, low), (mean2, low2) = ((np.mean(k), min(k)) for k in zip(*both))
    check(min(db) >= 44.9 and np.mean(db) > 46 and abs(mean - mean2) < .5 and low > low2 - 1, f"gambarnya: paling rendah {min(db):.2f} dB, rata-rata {np.mean(db):.1f}; dibanding klip asli, uji {mean:.1f} (terendah {low:.1f}) dan render penuh {mean2:.1f} ({low2:.1f})")
    check(strip[1] == want and len(want) == 480, f"pita: {len(strip[1])} kotak, asli {want.count('a')}, AI {want.count('b')}, ditahan {want.count('d')}")
    img = cv2.imdecode(np.fromfile(d / "pita.bmp", np.uint8), cv2.IMREAD_COLOR).astype(int)
    drawn = [b.split(",") for b in strip[3].split()]
    def named(c):  # BGR di layar
        return "b" if c[0] > c[2] + 25 else "a" if c.min() > 215 else "d"
    got = "".join(named(img[int(float(y)), int(float(x))]) for _, x, y in drawn)
    n0 = int(drawn[0][0])
    check(len(drawn) > 50 and got == want[n0:n0 + len(drawn)], f"warna di layar sesuai untuk {len(drawn)} kotak yang tampil")
    check(abs(v[1][0] - start - .5 * len(drawn) / 480 - n0 / 480) < 3 / 480, f"klik di tengah pita memindah posisi putar: {v[1][0]:.4f}")
    check(v[2][6] == 1 and v[2][3] == frames(full)[0] and not list((d / "set/uji").glob("*")), "setelah dirender: hasil penuh yang tampil, hasil uji dibuang")

    b = clip(d, "b.mkv")
    out = play(d, f"""seret {b}
tunggu gambar
klik klip2
klik mode.cepat
tekan U
tunggu maju-uji
klik uji.batal
tunggu tanpa:uji.batal
detik 0.3
cetak
klik uji
tunggu hasil
klik fps.240
tunggu tanpa:pita
""")
    check(views(out)[0][6] == 0, "uji dibatalkan: tidak ada hasil")
    play(d, "klik klip2\nklik uji\ntunggu ada:uji.batal\ntunggu maju-uji\nmati\n", code=9)
    play(d, "detik 0.1\n")
    check(states(d) == "DW" and not list((d / "set/uji").glob("*")), "mati paksa saat menguji: sisanya dibuang saat dibuka lagi")
    out = play(d, f"""seret {b}
seret {a}
tunggu gambar
klik klip3
klik mode.cepat
klik fps.120
klik waktu.70
tunggu pratinjau
klik uji
tunggu hasil
klik klip4
klik klip3
tunggu hasil
cetak
cetak-pita
klik mulai
tunggu tanpa:uji
klik batalkan
tunggu berhenti
""")
    check(views(out)[0][6] == 1 and views(out)[0][3] == 120, "pindah klip lalu kembali: hasil uji masih ada")
    for f in sorted(d.glob("*.bmp")):
        cv2.imwrite(str(f.with_suffix(".png")), cv2.imdecode(np.fromfile(f, np.uint8), cv2.IMREAD_COLOR))


def others():
    """Uji 1 detik untuk klip tersendat, slow-mo, 59,94 fps, batas ukuran, dan perkiraan waktu Kualitas."""
    d = folder("ujilain")
    tool = next((ROOT / "third_party/ffmpeg").glob("*/bin/ffmpeg.exe"))
    a, b = d / "sendat.mp4", clip(d, "b.mp4", "h264_5994.mp4")
    # Gerakan 30 fps di berkas 60 fps: tiap gambar muncul dua kali.
    subprocess.run([tool, "-v", "error", "-ss", "5.5", "-t", "3", "-i", ROOT / "data/klip/video_v12.mp4", "-vf", "fps=30,fps=60", "-an", "-c:v", "h264_nvenc", "-cq", "18", a], check=True)
    out = play(d, f"""seret {a}
tunggu gambar
klik mode.cepat
klik simpan.slowmo
klik waktu.40
tunggu pratinjau
klik uji
tunggu hasil
klik putar
tunggu pratinjau
cetak
cetak-pita
gambar {d / 'sendat.bmp'}
salin-uji {d / 'slowmo.mp4'}
ukuran 1920 1080 1
gambar {d / 'besar.bmp'}
ukuran 1440 960 1.5
gambar {d / 'skala150.bmp'}
ukuran 1600 900 1
tekan Kanan
tunggu pratinjau
cetak
""")
    v, strip = views(out), out.split("pita\t")[1].split("\n")[0].split("\t")
    holds = strip[2].split()
    check(frames(d / "slowmo.mp4") == (480, 60) and v[0][3] == 480 and v[1][2] == v[0][2] + 1 and abs(v[1][0] - v[0][0]) < 2 / 480, f"slow-mo: {frames(d / 'slowmo.mp4')}, satu panah satu frame hasil")
    check(holds.count("2") >= 28 and len(holds) <= 32 and strip[1].count("d") < 30, f"klip 30 fps di berkas 60 fps: {holds.count('2')} gambar bertahan dua frame, {strip[1].count('d')} ditahan (awal potongan dan satu cut)")
    img = cv2.imdecode(np.fromfile(d / "sendat.bmp", np.uint8), cv2.IMREAD_COLOR).astype(int)
    _, x, y = strip[3].split()[12].split(",")  # delapan kotak pertama: uji bisa mulai di tengah gambar kembar
    c = img[int(float(y)) - 26, int(float(x))]
    check(c[2] > c[0] + 60, f"kotak atasnya kuning: {c}")
    out = play(d, f"""seret {b}
tunggu gambar
klik klip2
klik mode.cepat
klik jenis.amv
klik uji
tunggu hasil
cetak
salin-uji {d / 'ntsc.mp4'}
""")
    v, n = views(out)[0], frames(d / "ntsc.mp4")
    length = float(queue(d)[1]["seconds"])
    most = 60e6 * 1.25 / (length + .25) if length > 1 else 60e6
    size = (d / "ntsc.mp4").stat().st_size
    check(v[6] == 1 and n[1] in (479, 480) and abs(n[0] - min(1, length) * 479.52) <= 8 and size <= most, f"59,94 fps dengan batas ukuran: {n}, {size / 1e6:.1f} MB dari paling banyak {most / 1e6:.1f}")
    os.link(ROOT / "data/klip/video_v12.mp4", d / "c.mp4")
    script = f"seret {d / 'c.mp4'}\ntunggu gambar\nklik klip3\nklik jenis.amv\nklik waktu.50\ntunggu pratinjau\ncetak-kira\nklik uji\ntunggu hasil\ncetak-kira\nsalin-uji {d / 'amv.mp4'}\n"
    t = [tuple(map(float, l.split("\t")[1:])) for l in play(d, script).splitlines() if l.startswith("kira\t")]
    took = t[1][1] - t[0][1]
    check(.6 < t[0][0] / took < 1.6, f"Kualitas: diperkirakan {t[0][0]:.1f} detik, sebenarnya {took:.1f}")
    size, most = (d / "amv.mp4").stat().st_size, 60e6 * 1.25 / (float(queue(d)[2]["seconds"]) + .25)
    check(.6 * most < size <= most, f"batas 60 MB dibagi menurut lama klip: satu detik {size / 1e6:.2f} MB dari paling banyak {most / 1e6:.2f}")
    for f in d.glob("*.bmp"):
        cv2.imwrite(str(f.with_suffix(".png")), cv2.imdecode(np.fromfile(f, np.uint8), cv2.IMREAD_COLOR))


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
    lines += ["ukuran 1600 900 1", "klik lain", f"gambar {d / 'pilihan.bmp'}", "tekan Escape", "klik preset", f"gambar {d / 'preset.bmp'}", "tekan Escape"]
    for page in ("klip", "render", "tampilan", "pintasan", "tentang"):
        lines += ["tekan Ctrl+Koma", f"klik halaman.{page}", f"gambar {d / page}.bmp", "tekan Ctrl+Koma"]
    lines += ["ukuran 960 640 1", "tekan Ctrl+Koma", f"gambar {d / 'klip_kecil.bmp'}", "tekan Ctrl+Koma", "ukuran 1600 900 1",
              "klik-kanan klip2", f"gambar {d / 'menu.bmp'}", "tekan Escape", "klik klip1", "klik waktu.30", "tunggu pratinjau", "tekan I", "klik waktu.40", "tunggu pratinjau", "tekan O", f"gambar {d / 'potong.bmp'}",
              "klik mode.cepat", "klik mulai", "tunggu langsung", "detik 1.2", f"gambar {d / 'jalan.bmp'}",
              "tutup", f"gambar {d / 'tanya.bmp'}", "klik tanya.tetap", "tunggu selesai", "klik batalkan", "tunggu berhenti", "klik klip1", "tunggu hasil", f"gambar {d / 'banding.bmp'}", "tekan F", f"gambar {d / 'lebar.bmp'}", "tekan F", "ukuran 960 640 1", f"gambar {d / 'banding_kecil.bmp'}"]
    play(d, "\n".join(lines) + "\n")
    for f in sorted(d.glob("*.bmp")):
        img = cv2.imdecode(np.fromfile(f, np.uint8), cv2.IMREAD_COLOR)
        check(img is not None and img.std() > 8, f"{f.stem}: {img.shape[1]}x{img.shape[0]}, isi tidak kosong")
        cv2.imwrite(str(f.with_suffix(".png")), img)


parts = {"alur": flow, "kendali": control, "atur": options, "folder": source, "fps": rates, "rusak": broken, "mentah": raw, "pratinjau": preview, "putar": smooth, "antrean": lists, "jalur": paths, "setelan": prefs, "uji": trial, "ujilain": others, "gambar": pictures}
for name in args.bagian or parts:
    parts[name]()
print(f"ADA YANG GAGAL: {fails}" if fails else "SEMUA LOLOS")
sys.exit(fails != 0)
