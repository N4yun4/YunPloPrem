"""Uji terjemahan jendela di src/bahasa.

python tests/uji_bahasa.py teks               semua teks dan pesan ada di tiap bahasa (1 detik, tanpa GPU)
python tests/uji_bahasa.py jendela [en ...]   tiap bahasa dibuka di jendela sungguhan: tidak ada tulisan yang terpotong, gambarnya di out/uji-bahasa
python tests/uji_bahasa.py pilih              memilih bahasa di Pengaturan, tersimpan, dan bahasa pertama kali
"""
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC, OUT = ROOT / "src", ROOT / "out/uji-bahasa"
EXE = ROOT / "build/YunPloPrem.exe"
STRING = r'"((?:[^"\\]|\\.)*)"'
NAMES = dict(re.findall(r'\{"(\w+)", "([^"]+)", (?:true|false)\}', (SRC / "bahasa.cpp").read_text("utf-8")))
CODES = [c for c in NAMES if c != "id"]
# Kesalahan pemrogram dan keterangan berkas uji; tidak pernah sampai ke pengguna.
INNER = ("tidak cocok dengan", "tidak sah", "harus", "oleh mesin lain", "tempat hasil salah", "ada di DLL", "Gambar kecil", "GAGAL", "tidak dikenal", "belum ada hasil uji", "terlalu lama menunggu",
         "sebab tidak diketahui", "menolak tensor", "Pembuat suara AAC", "angka salah", "tombol tidak ada", "Perintah salah", "NVIDIA VFG Medium",
         "memulai TensorRT", "membuka mesin", "memulai pembangun mesin", "membaca model", "membangun mesin")
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print("lolos " if ok else "GAGAL ", what, flush=True)


def read(code):
    """Dua kamus: teks jendela dan pesan."""
    parts, now, key = ({}, {}), 0, None
    for line in (SRC / f"bahasa/{code}.txt").read_text("utf-8").splitlines():
        if line.startswith("# "):
            now = int(line == "# pesan")
        elif line.startswith("= "):
            check(key is not None and key not in parts[now], f"{code}: terjemahan tanpa teks atau ganda: {line}") if key is None or key in parts[now] else None
            parts[now][key], key = line[2:], None
        elif line and not line.startswith("#"):
            key = line
    return parts


def used():
    """Semua teks yang dilewatkan ke tr() dan trf() di kode."""
    out = set()
    for f in ("ui.cpp", "ui_preview.cpp", "ui_pages.cpp", "ui_kit.h", "app.cpp"):
        s = (SRC / f).read_text("utf-8")
        for m in re.finditer(r"\btrf?\(", s):
            depth, i = 1, m.end() - 1
            while depth:
                i += 1
                depth += {"(": 1, ")": -1}.get(s[i], 0) if s[i - 1:i + 2] not in ("'('", "')'") else 0
            inside = s[m.end():i]
            out |= set(re.findall(STRING, inside)[:1] if inside.startswith('"') else re.findall(STRING, inside))
    return out | set(re.findall(STRING, re.search(r"kPages\[\] = \{([^}]*)\}", (SRC / "ui_pages.cpp").read_text("utf-8"))[1]))


def spoken():
    """Potongan pesan yang dikirim mesin, antrean, dan jendela kepada pengguna."""
    call = re.compile(r'(\bfail\(|runtime_error\(|OutOfVram\(|notices\.push_back|notes\.push_back|\bnote\(|notice = |problem_? = |message = |\bwhy = |return std::format\("Ruang|tries\.push_back)')
    for f in sorted(SRC.glob("*.cpp")) + sorted(SRC.glob("*.h")):
        for n, line in enumerate(f.read_text("utf-8").splitlines(), 1):
            m = call.search(line)
            if not m or line.lstrip().startswith("//") or f.name == "main.cpp" and "std::cerr" in line:
                continue
            for s in re.findall(STRING, line[m.start():]):
                for part in re.split(r"\{[^}]*\}", s.replace("\\n", " ")):
                    if len(part.strip()) > 11 and " " in part.strip() and not any(i in s for i in INNER):
                        yield f"{f.name}:{n}", part.strip()


def teks():
    want = used()
    files = {f.stem for f in (SRC / "bahasa").glob("*.txt")}
    check(files == set(CODES) and all(f'BAHASA_{c.upper()} RCDATA "bahasa/{c}.txt"' in (SRC / "app.rc").read_text("utf-8") for c in CODES), f"{len(CODES)} terjemahan, semuanya ikut di dalam program")
    first = None
    for c in CODES:
        window, messages = read(c)
        check(set(window) == want, f"{c}: {len(window)} teks jendela; kurang {sorted(want - set(window))}, tidak dipakai {sorted(set(window) - want)}")
        first = first or list(messages)
        check(list(messages) == first, f"{c}: {len(messages)} pesan, urutannya sama")
        bad = [t for s, t in {**window, **messages}.items() if not t.strip() or "{}" in t and re.search(r"\{\d\}", t) or t.count("{}") > s.count("{}") or any(int(n) >= s.count("{}") for n in re.findall(r"\{(\d)\}", t))]
        lost = [s for s, t in window.items() if s.count("{}") != (t.count("{}") or len(set(re.findall(r"\{(\d)\}", t))))]
        check(not bad and not lost, f"{c}: tempat isian cocok {bad + lost}")
    missing = [(at, s) for at, s in spoken() if not any(s in m for m in first)]
    check(not missing, f"semua pesan untuk pengguna punya terjemahan {missing}")


def run(name, script, prefs=None):
    d = OUT / name
    shutil.rmtree(d / "set", ignore_errors=True)
    (d / "set").mkdir(parents=True)
    if prefs is not None:
        (d / "set/pilihan.txt").write_text(prefs, encoding="utf-8")
    (d / "skrip.txt").write_text(script, encoding="utf-8")
    r = subprocess.run([EXE, "--uji", d / "skrip.txt", "--data", d / "set"], capture_output=True, text=True, encoding="utf-8", timeout=200)
    if r.returncode or "GAGAL" in r.stdout:
        check(False, f"{name}: kode {r.returncode} {r.stdout[-400:]}")
    return r.stdout


SAMPLES = ["Memori kartu grafis tidak cukup saat menjalankan RIFE. Diulang dengan RIFE dengan gerakan setengah ukuran.",
           "Memakai RIFE 4.22 lite karena VFG tidak bisa dipakai. NVIDIA VFG gagal saat memulai: kartu grafis ini tidak didukung (perlu RTX 40 atau 50) (kode -3).",
           "GPU menolak menyimpan HEVC 1920x1080 pada 960 fps. Turunkan fps, pakai codec lain, atau simpan sebagai slow-mo.",
           "Ruang disk kurang: perlu sekitar 12.5 GB, tersisa 3.0 GB.", "TensorRT gagal menyiapkan flow:\nbaris satu\nbaris dua", "Klip rusak di sekitar detik 3.2."]


def one(code):
    d = OUT / code
    d.mkdir(parents=True, exist_ok=True)
    clips = []
    for f in sorted((ROOT / "data/klip").glob("*.mp4"))[:3]:
        if not (d / f.name).exists():
            os.link(f, d / f.name)
        clips.append(d / f.name)
    shot = lambda n: [f"gambar {d / n}.bmp", f"terpotong {n}"]
    lines = [f"bahasa {code}", "ukuran 1360 820 1", *shot("kosong"), *(f"seret {c}" for c in clips), "tunggu gambar", "klik klip1", "klik waktu.50", "tunggu pratinjau", *shot("utama")]
    lines += ["klik lain", *shot("lain"), "tekan Escape", "klik preset", *shot("preset"), "tekan Escape", "klik urus", *shot("urus"), "tekan Escape", "klik-kanan klip2", *shot("menu"), "tekan Escape", "klik klip1"]
    for page in ("klip", "render", "tampilan", "pintasan", "tentang"):
        lines += ["tekan Ctrl+Koma", f"klik halaman.{page}", *shot(page), "ukuran 960 640 1", *shot(page + "-kecil"), "ukuran 1360 820 1", "tekan Ctrl+Koma"]
    lines += ["ukuran 960 640 1", *shot("utama-kecil"), "ukuran 1360 820 1", *(f"terjemah {s}" for s in SAMPLES if "\n" not in s)]
    out = run(code, "\n".join(lines) + "\n")
    own = {c.stem for c in clips}
    cut = [l.split("\t")[1:] for l in out.splitlines() if l.startswith("terpotong")]
    cut = [(where, t) for where, t in cut if not any(o in t for o in own) and ":\\" not in t and not where.endswith("-kecil")]
    small = len([l for l in out.splitlines() if l.startswith("terpotong") and "-kecil" in l])
    said = [l.split("\t")[1] for l in out.splitlines() if l.startswith("terjemah")]
    return code, cut, small, said


def jendela():
    import cv2
    import numpy as np
    todo = sys.argv[2:] or list(NAMES)
    with ThreadPoolExecutor(2) as pool:
        for code, cut, small, said in pool.map(one, todo):
            check(not cut, f"{NAMES[code]}: semua tulisan muat {cut} (di jendela paling kecil {small} dipotong dengan …)")
            left = [s for s, t in zip([s for s in SAMPLES if "\n" not in s], said) if s == t]
            check(len(said) == 5 and (not left if code != "id" else len(left) == 5), f"{NAMES[code]}: pesan mesin diterjemahkan: {said[1] if said else ''}")
            shots = [cv2.imdecode(np.fromfile(OUT / code / f"{n}.bmp", np.uint8), cv2.IMREAD_COLOR) for n in ("utama", "klip", "render", "tampilan", "lain", "kosong")]
            cv2.imencode(".png", cv2.vconcat([cv2.hconcat(shots[:3]), cv2.hconcat(shots[3:])]))[1].tofile(OUT / f"{code}.png")


def pilih():
    saved = lambda n: dict(l.split("\t", 1) for l in (OUT / n / "set/pilihan.txt").read_text("utf-8").splitlines()).get("bahasa")
    pick = lambda c: f"tekan Ctrl+Koma\nklik halaman.tampilan\nklik tampilan.bahasa\nklik bahasa.{c}\n"
    say = "terjemah Berkas ini bukan video.\n"
    out = run("pilih", pick("ja") + say + "klik tampilan.bahasa\nklik bahasa.de\n" + say + "klik tampilan.bahasa\n" + f"gambar {OUT / 'daftar-bahasa.bmp'}\n" + "tekan Escape\nklik halaman.tentang\nklik tentang.reset\nklik tentang.reset\n" + say)
    got = [l.split("\t")[1] for l in out.splitlines() if l.startswith("terjemah")]
    de, ja = read("de")[1]["Berkas ini bukan video."], read("ja")[1]["Berkas ini bukan video."]
    check(got == [ja, de, de] and saved("pilih") == "de", f"bahasa langsung berganti, tersimpan, dan bertahan setelah Kembalikan ke bawaan: {got}")
    check(run("lama", say, "bunyi\t0\n").strip().startswith("terjemah\tBerkas ini") and saved("lama") == "id", "pengaturan dari versi lama tetap bahasa Indonesia")
    check("terjemah\tBerkas ini" in run("aneh", say, "bahasa\txx\n"), "kode bahasa yang tidak dikenal: bahasa Indonesia, tidak berhenti")
    run("windows", pick("windows"))
    check(saved("windows") == "windows", "Ikuti Windows tersimpan")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    OUT.mkdir(parents=True, exist_ok=True)
    {"teks": teks, "jendela": jendela, "pilih": pilih}[sys.argv[1]]()
    print(f"ADA YANG GAGAL: {fails}" if fails else "SEMUA LOLOS")
    sys.exit(bool(fails))
