"""Mengompilasi src/soften.cu menjadi src/soften_ptx.h dengan NVRTC dari PyTorch. Driver NVIDIA mengubah PTX itu ke kode mesin saat program jalan.

Jalankan setiap kali soften.cu berubah: python tools/buat_kernel.py   (build.ps1 menolak kalau lupa)
"""
import ctypes
import hashlib
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIB = Path(r"E:\ai-cache\pylibs\torch\torch\lib")
OPTIONS = [b"--gpu-architecture=compute_75", b"--fmad=false"]  # RTX 20 ke atas; tanpa fmad supaya hasilnya sama dengan hitungan CPU di uji

source = (ROOT / "src/soften.cu").read_bytes().replace(b"\r\n", b"\n")
os.add_dll_directory(LIB)
rtc = ctypes.CDLL(str(LIB / "nvrtc64_120_0.dll"))
program = ctypes.c_void_p()
assert rtc.nvrtcCreateProgram(ctypes.byref(program), source, b"soften.cu", 0, None, None) == 0
failed = rtc.nvrtcCompileProgram(program, len(OPTIONS), (ctypes.c_char_p * len(OPTIONS))(*OPTIONS))


def text(name):
    size = ctypes.c_size_t()
    getattr(rtc, f"nvrtcGet{name}Size")(program, ctypes.byref(size))
    data = ctypes.create_string_buffer(size.value)
    getattr(rtc, f"nvrtcGet{name}")(program, data)
    return data.value.decode()


print(text("ProgramLog").strip())
if failed:
    raise SystemExit("gagal")
lines = [l for l in text("PTX").splitlines() if l.strip() and not l.strip().startswith("//")]
body = "\n".join('    "' + l.replace("\\", "\\\\").replace('"', '\\"').replace("\t", " ") + '\\n"' for l in lines)
(ROOT / "src/soften_ptx.h").write_text(f"""// Dibuat oleh tools/buat_kernel.py dari soften.cu; jangan diubah dengan tangan.
// sumber {hashlib.sha256(source).hexdigest()}
#pragma once

constexpr char kSoftenPtx[] =
{body};
""", encoding="utf8", newline="\n")
print(f"soften_ptx.h: {len(lines)} baris")
