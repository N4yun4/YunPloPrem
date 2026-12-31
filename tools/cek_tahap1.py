"""Mengukur yunploprem-cli.exe di klip uji. Jalankan sendirian, laptop tersambung listrik.

python tools/cek_tahap1.py laju [mesin] [polos] [detik]   kecepatan di tiga klip; polos = --duplikat tidak --cut mati
python tools/cek_tahap1.py 4k                             kecepatan dan VRAM di 3840x2160, High dan Medium
python tools/cek_tahap1.py memori                         VRAM dan RAM selama 30 detik pertama mines jing
"""
import ctypes
import re
import subprocess
import sys
import threading
import time
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE, OUT = ROOT / "build/yunploprem-cli.exe", ROOT / "out/ukur"
CLIPS = {"hsin": ("h4_131_D_24m50_8s.mp4", 0), "amv": ("video_v12.mp4", 3), "jing": ("mines jing.mp4", 15)}
OUT.mkdir(parents=True, exist_ok=True)


def command(name, *args):
    clip, start = CLIPS[name]
    out = OUT / f"{name}.mp4"
    out.unlink(missing_ok=True)
    return [str(EXE), str(ROOT / "data/klip" / clip), "--start", str(start), "--out", str(out), *args]


def speed(engine="medium", plain=False, seconds=10):
    rates = []
    for name in CLIPS:
        begin = time.time()
        r = subprocess.run(command(name, "--seconds", str(seconds), "--mesin", engine, *(["--duplikat", "tidak", "--cut", "mati"] if plain else [])),
                           capture_output=True, text=True, encoding="utf8")
        if r.returncode:
            sys.exit(r.stderr)
        rate = float(re.search(r"([\d.]+) frame/dtk\s*$", r.stdout).group(1))
        rates.append(rate)
        made = re.search(r"Frame hasil: (\d+), (\d+)", r.stdout)
        size = re.search(r"([\d.]+) MB", r.stdout).group(1)
        print(f"{name:5} {rate:6.1f} frame/dtk, {made[2]} dari {made[1]} frame buatan AI, {size} MB, {time.time() - begin:.1f} dtk dari awal sampai selesai", flush=True)
    print(f"rata-rata {len(rates) / sum(1 / r for r in rates):.1f} frame/dtk")


class Counters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [(n, ctypes.c_size_t) for n in
                ("peak", "working", "a", "b", "c", "d", "pagefile", "peakPagefile", "private")]


def memory():
    p = subprocess.Popen(command("jing", "--start", "0", "--seconds", "30", "--mesin", "medium"), stdout=subprocess.PIPE, text=True, encoding="utf8")
    begin, rows = time.time(), []
    def watch():
        while p.poll() is None:
            m = Counters(cb=ctypes.sizeof(Counters))
            ctypes.windll.psapi.GetProcessMemoryInfo(wintypes.HANDLE(int(p._handle)), ctypes.byref(m), m.cb)
            v = subprocess.run(["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits"], capture_output=True, text=True).stdout
            rows.append((time.time() - begin, int(v), m.private >> 20))
            time.sleep(0.5)
    t = threading.Thread(target=watch)
    t.start()
    p.communicate()
    t.join()
    at5 = [r for r in rows if 5 <= r[0] <= 8]
    end = rows[-6:-1]  # baris terakhir bisa sudah menutup
    mid = lambda v: sorted(v)[len(v) // 2]
    for i, what in ((1, "VRAM seluruh kartu"), (2, "RAM program")):
        a, b = mid([r[i] for r in at5]), mid([r[i] for r in end])
        print(f"{'lolos' if b <= a * 1.05 else 'GAGAL'} {what}: detik ke-5 {a} MiB, akhir (detik ke-{rows[-2][0]:.0f}) {b} MiB, puncak {max(r[i] for r in rows)} MiB")


def big():
    src = OUT / "amv_4k.mp4"
    ff = next((ROOT / "third_party/ffmpeg").glob("*/bin/ffmpeg.exe"))
    subprocess.run([ff, "-v", "error", "-y", "-ss", "4.75", "-i", ROOT / "data/klip/video_v12.mp4", "-t", "1", "-an", "-vf", "scale=3840:2160:flags=lanczos",
                    "-c:v", "h264_nvenc", "-preset", "p4", "-qp", "16", src], check=True)
    vram = lambda: int(subprocess.run(["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits"], capture_output=True, text=True).stdout)
    for engine in ("high", "medium"):
        before, most = vram(), 0
        out = OUT / f"4k_{engine}.mp4"
        out.unlink(missing_ok=True)
        p = subprocess.Popen([str(EXE), str(src), "--out", str(out), "--mesin", engine, "--duplikat", "tidak", "--cut", "mati"], stdout=subprocess.PIPE, text=True, encoding="utf8")
        while p.poll() is None:
            most = max(most, vram())
            time.sleep(0.2)
        print(f"4K {engine}: {p.stdout.read().strip().splitlines()[-1]}, VRAM {most - before} MiB")


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["memori"]:
        memory()
    elif a[:1] == ["4k"]:
        big()
    elif a[:1] == ["laju"]:
        speed(next((x for x in a if x in ("high", "medium", "rife")), "medium"), "polos" in a, next((float(x) for x in a[1:] if x.replace(".", "").isdigit()), 10))
    else:
        sys.exit(__doc__)
