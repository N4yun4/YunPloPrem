"""Mengukur jendela YunPloPrem.exe yang sungguhan: waktu buka, RAM dan CPU saat diam, klip lewat buka kedua, dan menutup.

Jendelanya muncul di layar sekitar 15 detik. python tests/ukur_app.py [gambar.png [YunPloPrem.exe]]
"""
import ctypes as c
import shutil
import subprocess
import sys
import time
from ctypes import wintypes as w
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
EXE = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else ROOT / "build/YunPloPrem.exe"
D = ROOT / "out/ukur-app"
u, g, k, ps = c.windll.user32, c.windll.gdi32, c.windll.kernel32, c.windll.psapi
sys.stdout.reconfigure(encoding="utf-8")
u.SetProcessDpiAwarenessContext(c.c_void_p(-4))
for f, r, a in ((u.FindWindowW, w.HWND, [w.LPCWSTR, w.LPCWSTR]), (u.GetDC, w.HDC, [w.HWND]), (g.CreateCompatibleDC, w.HDC, [w.HDC]), (g.CreateCompatibleBitmap, w.HBITMAP, [w.HDC, c.c_int, c.c_int]),
                (g.SelectObject, w.HGDIOBJ, [w.HDC, w.HGDIOBJ]), (u.PrintWindow, w.BOOL, [w.HWND, w.HDC, w.UINT]), (g.GetDIBits, c.c_int, [w.HDC, w.HBITMAP, w.UINT, w.UINT, c.c_void_p, c.c_void_p, w.UINT]),
                (u.PostMessageW, w.BOOL, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]), (u.IsWindowVisible, w.BOOL, [w.HWND]), (u.GetWindowRect, w.BOOL, [w.HWND, c.c_void_p])):
    f.restype, f.argtypes = r, a


class Mem(c.Structure):
    _fields_ = [("cb", w.DWORD), ("faults", w.DWORD)] + [(n, c.c_size_t) for n in "peakWs ws a b c d pagefile peakPagefile private".split()]


def memory(p):
    m = Mem(cb=c.sizeof(Mem))
    ps.GetProcessMemoryInfo(w.HANDLE(int(p._handle)), c.byref(m), m.cb)
    return m.ws / 1e6, m.private / 1e6


def cpu(p):
    t = [w.FILETIME() for _ in range(4)]
    k.GetProcessTimes(w.HANDLE(int(p._handle)), *map(c.byref, t))
    return sum((x.dwHighDateTime << 32 | x.dwLowDateTime) for x in t[2:]) / 1e7


def picture(h, to):
    r = w.RECT()
    u.GetWindowRect(h, c.byref(r))
    x, y = r.right - r.left, r.bottom - r.top
    dc = u.GetDC(None)
    m = g.CreateCompatibleDC(dc)
    b = g.CreateCompatibleBitmap(dc, x, y)
    g.SelectObject(m, b)
    u.PrintWindow(h, m, 2)
    head = np.array([40, x, -y & 0xffffffff, 1 | 32 << 16, 0, 0, 0, 0, 0, 0], np.uint32)
    out = np.zeros((y, x, 4), np.uint8)
    g.GetDIBits(m, b, 0, y, out.ctypes.data, head.ctypes.data, 0)
    cv2.imwrite(str(to), out[:, :, :3])


shutil.rmtree(D, ignore_errors=True)
D.mkdir(parents=True)
clips = [D / f"{n}.mp4" for n in "abc"]
for f in clips:
    shutil.copy(ROOT / "data/klip/video_v12.mp4", f)
assert not u.FindWindowW("YunPloPrem", None), "YunPloPrem masih terbuka; tutup dulu."
start = time.perf_counter()
p = subprocess.Popen([EXE, "--data", D / "set", clips[0]])
while not ((h := u.FindWindowW("YunPloPrem", None)) and u.IsWindowVisible(h)):
    time.sleep(.005)
    assert p.poll() is None and time.perf_counter() - start < 20
print(f"jendela terlihat: {time.perf_counter() - start:.2f} dtk")
subprocess.run([EXE, "--data", D / "set", *clips[1:]], timeout=20, check=True)
time.sleep(5)
rows = [l for l in (D / "set/antrean.txt").read_text(encoding="utf-8").splitlines() if l.startswith("klip")]
print(f"buka kedua mengirim klipnya ke jendela pertama: {len(rows)} klip, seharusnya 3")
before = cpu(p)
time.sleep(5)
print(f"diam 5 detik: CPU {(cpu(p) - before) / 5 * 100:.2f}% dari satu inti, RAM {memory(p)[0]:.0f} MB (milik sendiri {memory(p)[1]:.0f} MB)")
picture(h, sys.argv[1] if len(sys.argv) > 1 else D / "jendela.png")
u.PostMessageW(h, 0x10, 0, 0)
print(f"ditutup dengan kode {p.wait(10)}")
assert len(rows) == 3
