"""Mengompilasi src/soften.cu dan src/to420.cu menjadi src/*_ptx.h dengan NVRTC dari PyTorch. Driver NVIDIA mengubah PTX itu ke kode mesin saat program jalan.

Jalankan setiap kali salah satunya berubah: python tools/buat_kernel.py   (build.ps1 menolak kalau lupa)
"""
import ctypes
import hashlib
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIB = Path(r"E:\ai-cache\pylibs\torch\torch\lib")
OPTIONS = [b"--gpu-architecture=compute_75", b"--fmad=false"]  # RTX 20 ke atas; tanpa fmad supaya hasilnya sama dengan hitungan CPU di uji

os.add_dll_directory(LIB)
rtc = ctypes.CDLL(str(LIB / "nvrtc64_120_0.dll"))


def build(name):
    source = (ROOT / f"src/{name}.cu").read_bytes().replace(b"\r\n", b"\n")
    program = ctypes.c_void_p()
    assert rtc.nvrtcCreateProgram(ctypes.byref(program), source, f"{name}.cu".encode(), 0, None, None) == 0
    failed = rtc.nvrtcCompileProgram(program, len(OPTIONS), (ctypes.c_char_p * len(OPTIONS))(*OPTIONS))

    def text(what):
        size = ctypes.c_size_t()
        getattr(rtc, f"nvrtcGet{what}Size")(program, ctypes.byref(size))
        data = ctypes.create_string_buffer(size.value)
        getattr(rtc, f"nvrtcGet{what}")(program, data)
        return data.value.decode()

    print(text("ProgramLog").strip())
    if failed:
        raise SystemExit("gagal")
    lines = [l for l in text("PTX").splitlines() if l.strip() and not l.strip().startswith("//")]
    body = "\n".join('    "' + l.replace("\\", "\\\\").replace('"', '\\"').replace("\t", " ") + '\\n"' for l in lines)
    (ROOT / f"src/{name}_ptx.h").write_text(f"""// Dibuat oleh tools/buat_kernel.py dari {name}.cu; jangan diubah dengan tangan.
// sumber {hashlib.sha256(source).hexdigest()}
#pragma once

constexpr char k{name.capitalize()}Ptx[] =
{body};
""", encoding="utf8", newline="\n")
    print(f"{name}_ptx.h: {len(lines)} baris")


for name in ("soften", "to420"):
    build(name)
