"""Uji file setup: pasang, render, perbarui, tolak saat dipakai, dan copot. Semua di out/uji-setup.

python tests/uji_setup.py           sekitar 1 menit
python tests/uji_setup.py kartu     peringatan untuk kartu grafis lain, tanpa memasang
python tests/uji_setup.py gambar [id ja ...]   gambar tiap halaman setup, lalu keluar tanpa memasang
python tests/uji_setup.py bahasa    setup dalam tiap bahasa: peringatannya diterjemahkan, tanpa memasang
"""
import ctypes
import os
import shutil
import subprocess
import sys
import time
import winreg
from pathlib import Path

import psutil

ROOT = Path(__file__).resolve().parents[1]
REL, OUT = ROOT / "rilis/YunPloPrem", ROOT / "out/uji-setup"
VERSION = (ROOT / "src/version.h").read_text(encoding="utf-8").split('APP_VERSION "')[1].split('"')[0]
SETUP = ROOT / f"rilis/YunPloPrem-{VERSION}-setup.exe"
KEY = r"Software\Microsoft\Windows\CurrentVersion\Uninstall\{6B0E6C0B-3C57-4B0E-9E0B-7C1B6D0F5A48}_is1"
LINK = Path(os.environ["APPDATA"]) / "Microsoft/Windows/Start Menu/Programs/YunPloPrem.lnk"
ENV = {**os.environ, "PATH": rf"{os.environ['SystemRoot']}\System32;{os.environ['SystemRoot']}"}
LANGS = [l.split('"')[1] for l in (ROOT / "setup/yunploprem.iss").read_text("utf-8").splitlines() if l.startswith('Name: "') and "MessagesFile" in l]
fails = 0


def check(ok, what):
    global fails
    fails += not ok
    print("lolos " if ok else "GAGAL ", what, flush=True)


def installed():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, KEY) as k:
            return winreg.QueryValueEx(k, "InstallLocation")[0], winreg.QueryValueEx(k, "DisplayVersion")[0]
    except FileNotFoundError:
        return None


def files(d):
    return {f.relative_to(d).as_posix(): f.stat().st_size for f in d.rglob("*") if f.is_file()}


def words(code):
    """Pesan setup dalam satu bahasa: teks Inno, lalu teks YunPloPrem (kuncinya diawali titik)."""
    inno = ROOT / "third_party/innosetup"
    line = next(l for l in (ROOT / "setup/yunploprem.iss").read_text("utf-8").splitlines() if l.startswith(f'Name: "{code}"'))
    out = {}
    for name in line.split('MessagesFile: "')[1].split('"')[0].split(","):
        f = inno / name[9:] if name.startswith("compiler:") else ROOT / "setup" / name
        out |= dict(l.split("=", 1) for l in f.read_text("utf-8-sig").splitlines() if "=" in l and not l.startswith(";"))
    for l in (ROOT / "setup/pesan.iss").read_text("utf-8-sig").splitlines():
        if l.startswith(code + "."):
            k, v = l[len(code):].split("=", 1)
            out[k] = v
    return out


def stop(pid):
    """Setup.exe dan jendelanya, yang berjalan sebagai proses anak."""
    top = psutil.Process(pid)
    every = [*top.children(recursive=True), top]
    for p in every:
        try:
            p.kill()
        except psutil.NoSuchProcess:
            pass
    psutil.wait_procs(every, 5)


def install(app, *more):
    log = OUT / "pasang.txt"
    t = time.time()
    code = subprocess.run([SETUP, "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/TASKS=", f"/DIR={app}", f"/LOG={log}", *more], timeout=300).returncode
    return code, time.time() - t, log.read_text(encoding="utf-8", errors="replace")


def uninstall(app):
    code = subprocess.run([app / "unins000.exe", "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"], timeout=120).returncode
    for _ in range(50):  # pencopot menghapus dirinya sesudah selesai
        if not (app / "unins000.exe").exists():
            break
        time.sleep(.1)
    return code


def semua():
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir(parents=True, exist_ok=True)  # catatan dari bagian bahasa bisa masih terkunci sebentar
    app = OUT / "Yun Plo 音 Prem"
    want = {n: s for n, s in files(REL).items() if not n.startswith(("pengaturan/", "models/cache/"))}

    code, took, log = install(app, "/LANG=ja")
    have = {n: s for n, s in files(app).items() if not n.startswith("unins") and n != "bahasa.txt"}
    check(code == 0 and have == want, f"terpasang dalam {took:.0f} dtk, {len(have)} berkas sama persis dengan folder siap pakai")
    check("Kartu NVIDIA: NVIDIA GeForce RTX" in log, "kartu grafis dikenali: " + log.split("Kartu NVIDIA: ")[1].split("\n")[0].strip())
    got = installed()
    check(got and Path(got[0]) == app and got[1] == VERSION, f"terdaftar di Windows sebagai versi {got and got[1]}")
    check(LINK.exists(), "pintasan di menu Start")

    clip = OUT / "klip.mp4"
    os.link(ROOT / "data/klip/video_v12.mp4", clip)
    r = subprocess.run([app / "yunploprem-cli.exe", clip, "--seconds", "0.5", "--out", OUT / "hasil.mp4"], capture_output=True, text=True, encoding="utf-8", env=ENV, cwd=os.environ["SystemRoot"], timeout=200)
    check(r.returncode == 0 and "Frame hasil: 240" in r.stdout and "VFG High" in r.stdout, f"render mode Kualitas dari folder terpasang, kode {r.returncode} {r.stderr[-200:]}")
    check(any((app / "models/cache").rglob("*.*")), "mesin AI tersimpan di folder terpasang")

    (app / "vfg").rename(app / "vfg-disimpan")  # seperti di kartu yang tidak didukung VFG
    r = subprocess.run([app / "yunploprem-cli.exe", clip, "--seconds", "0.5", "--out", OUT / "hasil-rife.mp4"], capture_output=True, text=True, encoding="utf-8", env=ENV, cwd=os.environ["SystemRoot"], timeout=200)
    (app / "vfg-disimpan").rename(app / "vfg")
    check(r.returncode == 0 and "Frame hasil: 240" in r.stdout and "RIFE" in r.stdout, f"tanpa VFG, render pindah sendiri ke RIFE, kode {r.returncode} {r.stderr[-200:]}")

    (app / "pengaturan").mkdir(exist_ok=True)
    (app / "pengaturan/penanda.txt").write_text("milik pengguna")
    data = OUT / "data jendela"
    check((app / "bahasa.txt").read_text() == "ja", "bahasa setup dicatat untuk aplikasi")
    window = subprocess.Popen([app / "YunPloPrem.exe", "--data", data], env=ENV)
    try:
        time.sleep(3)
        check(window.poll() is None, "jendela terbuka dari folder terpasang")
        before = files(app)
        code = install(app)[0]
        check(code != 0 and files(app) == before, f"memasang saat aplikasi terbuka ditolak (kode {code}) tanpa mengubah apa pun")
        code = uninstall_refused(app)
        check(code != 0 and files(app) == before, f"mencopot saat aplikasi terbuka ditolak (kode {code}) tanpa mengubah apa pun")
    finally:
        subprocess.run(["taskkill", "/PID", str(window.pid)], capture_output=True)  # ditutup seperti biasa
        try:
            window.wait(10)
        except subprocess.TimeoutExpired:
            window.kill()
    check("bahasa\tja" in (data / "pilihan.txt").read_text("utf-8"), "aplikasi dibuka pertama kali dalam bahasa yang dipilih di setup")

    (app / "BACA-DULU.txt").write_text("versi lama")
    code = install(app)[0]
    now = files(app)
    check(code == 0 and now["BACA-DULU.txt"] == want["BACA-DULU.txt"], "memasang lagi memperbarui berkas lama")
    check("pengaturan/penanda.txt" in now and not any(n.startswith("models/cache/") for n in now), "pengaturan tetap ada, mesin lama dibuang")

    code = uninstall(app)
    left = files(app) if app.exists() else {}
    check(code == 0 and list(left) == ["pengaturan/penanda.txt"], f"dicopot; yang tersisa hanya pengaturan: {sorted(left)}")
    check(installed() is None and not LINK.exists(), "pintasan dan catatan di Windows ikut hilang")
    check((OUT / "hasil.mp4").exists() and clip.exists(), "klip dan hasil render tidak tersentuh")


def uninstall_refused(app):
    return subprocess.run([app / "unins000.exe", "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"], timeout=60).returncode


def kartu():
    OUT.mkdir(parents=True, exist_ok=True)
    cases = {"NVIDIA GeForce RTX 3060": "RTX 40 atau 50", "Quadro RTX 4000": "RTX 40 atau 50", "NVIDIA GeForce GTX 1650": "tidak ditemukan",
             "AMD Radeon RX 7800 XT": "tidak ditemukan", "NVIDIA GeForce RTX 5070": "", "NVIDIA GeForce RTX 4060 Laptop GPU": ""}
    for i, (name, want) in enumerate(cases.items()):
        log = OUT / f"kartu{i}.txt"
        p = subprocess.Popen([SETUP, "/LANG=id", f"/UJIKARTU={name}", f"/LOG={log}", f"/DIR={OUT / 'tidak dipasang'}"])  # dimatikan sebelum sempat memasang
        got = None
        for _ in range(100):
            text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
            if "Peringatan:" in text:
                got = text.split("Peringatan:")[1].split("\n")[0]
                break
            time.sleep(.1)
        stop(p.pid)
        check(got is not None and (want in got if want else not got.strip()), f"{name}: {(got or '').strip() or 'tanpa peringatan'}")


def bahasa():
    OUT.mkdir(parents=True, exist_ok=True)
    started = []
    for code in LANGS:
        log = OUT / f"bahasa-{code}.txt"
        log.unlink(missing_ok=True)
        started.append((code, log, subprocess.Popen([SETUP, f"/LANG={code}", "/UJIKARTU=AMD Radeon RX 7800 XT", f"/LOG={log}", f"/DIR={OUT / 'tidak dipasang'}"])))
    for code, log, p in started:
        text = ""
        for _ in range(150):
            text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
            if "Peringatan:" in text:
                break
            time.sleep(.1)
        stop(p.pid)
        check(words(code)[".TanpaRtx"] in text, f"{code}: {words(code)['.TanpaRtx'][:60]}")


def gambar(code="id"):
    from PIL import ImageGrab
    say = words(code)
    u = ctypes.windll.user32
    u.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    OUT.mkdir(parents=True, exist_ok=True)
    p = subprocess.Popen([SETUP, f"/LANG={code}", f"/DIR={OUT / 'tidak dipasang'}"])
    proc = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)

    def text(h):
        b = ctypes.create_unicode_buffer(300)
        u.GetWindowTextW(ctypes.c_void_p(h), b, 300)
        return b.value

    def find(test, parent=None):
        got = []
        cb = proc(lambda h, _: (got.append(h) if u.IsWindowVisible(ctypes.c_void_p(h)) and test(text(h)) else None) or True)
        u.EnumChildWindows(ctypes.c_void_p(parent), cb, None) if parent else u.EnumWindows(cb, None)
        return got

    def click(win, name):
        for h in find(lambda t: t.replace("&", "") == name.replace("&", ""), win):
            u.PostMessageW(ctypes.c_void_p(h), 0xF5, None, None)
            return True

    before, after = say["SetupWindowTitle"].split("%1")
    win = None
    for _ in range(100):
        if got := find(lambda t: t.startswith(before + "YunPloPrem") and t.endswith(after)):
            win = got[0]
            break
        time.sleep(.2)
    check(win, "jendela setup terbuka")
    if not win:  # tanpa jendela, gambarnya akan berisi layar pengguna
        return stop(p.pid)
    try:
        for page, press in (("1-perjanjian", say["LicenseAccepted"]), ("2-lokasi", None), ("3-tugas", None), ("4-siap", "")):
            time.sleep(1)
            if press:
                check(click(win, press), press)
                time.sleep(.5)
            u.SetForegroundWindow(ctypes.c_void_p(win))
            ImageGrab.grab(window=win).save(OUT / f"{code}-{page}.png")
            if press != "":
                check(click(win, say["ButtonNext"].strip(" >")), f"{code}: Lanjut dari {page}")
    finally:
        stop(p.pid)


if __name__ == "__main__":
    if sys.argv[1:2] == ["gambar"]:
        for c in sys.argv[2:] or ["id"]:
            gambar(c)
    elif sys.argv[1:] == ["bahasa"]:
        bahasa()
    elif sys.argv[1:] == ["kartu"]:
        kartu()
    elif (old := installed()) and not Path(old[0]).is_relative_to(OUT):
        sys.exit(f"YunPloPrem sudah terpasang di {old[0]}. Uji ini akan menggantinya, jadi tidak dijalankan.")
    else:
        semua()
    print("ADA YANG GAGAL" if fails else "SEMUA LOLOS")
    sys.exit(bool(fails))
