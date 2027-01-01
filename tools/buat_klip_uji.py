"""Membuat klip uji kecil di data/buatan. Jalankan: python tools/buat_klip_uji.py [nama berkas ...]

Semua dikodekan di GPU (NVENC), kecuali `interlaced` dan format yang memang hanya ada di prosesor (AVI RGB, ProRes, dan sejenisnya).
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FFMPEG = next((ROOT / "third_party/ffmpeg").glob("*/bin/ffmpeg.exe"))
OUT = ROOT / "data/buatan"

H264 = "-c:v h264_nvenc -preset p4 -qp 18 -bf 2 -g 30"
HEVC = "-c:v hevc_nvenc -preset p4 -qp 18 -bf 2 -g 30"


def colour(space, full=False):
    """Tanda warna; `out_range` membuat nilai pikselnya ikut rentang itu."""
    rng = "pc" if full else "tv"
    return f"-vf scale=out_range={rng}:out_color_matrix={space},format=nv12 -colorspace {space} -color_range {rng}"


def pattern(size="1280x720", rate="60", seconds=1):
    return f"-f lavfi -i testsrc2=size={size}:rate={rate}:duration={seconds}"


BT709 = colour("bt709")
CLIPS = {
    "h264_5994.mp4": f"{pattern(rate='60000/1001')} {BT709} {H264}",
    "h264_60.mkv": f"{pattern()} {BT709} {H264}",  # MKV mencatat milidetik bulat
    "hevc.mp4": f"{pattern(seconds=2)} {BT709} {HEVC}",
    "hevc10.mp4": f"{pattern()} -vf format=p010le -colorspace bt709 {HEVC} -profile:v main10",
    "av1.mp4": f"{pattern(size='1920x1080')} {BT709} -c:v av1_nvenc -preset p4 -qp 60 -g 30",
    "bt601.mp4": f"{pattern(size='640x480')} {colour('smpte170m')} {H264}",
    "bt709_full.mp4": f"{pattern()} {colour('bt709', full=True)} {H264}",
    "bt2020.mp4": f"{pattern()} {colour('bt2020')} -colorspace bt2020nc -color_primaries bt2020 -color_trc bt709 {HEVC}",
    "anamorf.mp4": f"{pattern(size='1440x1080')} {BT709.replace('-vf ', '-vf setsar=4/3,')} {H264}",
    "tanpa_tanda_sd.mp4": f"{pattern(size='640x480')} -vf format=nv12,setparams=colorspace=unknown:range=unknown {H264}",
    "ukuran_1000x562.mp4": f"{pattern(size='1000x562')} {BT709} {H264}",
    # Jarak antar frame berganti 10, 30, dan 20 ms.
    "vfr.mp4": f"{pattern()} -vf settb=1/1000,setpts='floor(N/3)*60+eq(mod(N\\,3)\\,1)*10+eq(mod(N\\,3)\\,2)*40',format=nv12"
               f" -fps_mode vfr -enc_time_base 1/1000 {H264}",
    "hdr.mp4": f"{pattern()} -vf format=p010le,setparams=color_trc=smpte2084:color_primaries=bt2020:colorspace=bt2020nc"
               f" {HEVC} -profile:v main10",
    "yuv444.mp4": f"{pattern()} -vf format=yuv444p {H264} -profile:v high444p",
    "interlaced.mp4": f"{pattern(size='720x576', rate='50')} -vf format=yuv420p,setfield=tff -c:v mpeg2video -q:v 3 -flags +ildct+ilme",
    "suara_telat.mp4": f"{pattern(seconds=2)} -itsoffset 0.5 -f lavfi -i sine=frequency=440:duration=1.5:sample_rate=48000"
                       f" {BT709} {H264} -c:a aac -b:a 128k",
    # Suara berbunyi mulai detik 0,7 supaya letaknya bisa diukur. PCM dan Opus tidak bisa disalin ke MP4 untuk program edit.
    **{f"suara_{name}": f"{pattern(seconds=2)} -f lavfi -i sine=frequency=440:duration=2:sample_rate={rate} -af volume=0:enable='lt(t\\,0.7)'"
                        f" {BT709} {H264} {codec}"
       for name, rate, codec in (("pcm.mov", 48000, "-c:a pcm_s16le"), ("opus.mkv", 48000, "-c:a libopus -b:a 128k"),
                                 ("pcm96.mov", 96000, "-c:a pcm_s24le -ac 1"), ("aac.mp4", 44100, "-c:a aac -b:a 128k -ac 2"))},
}
# Format yang tidak bisa dibuka NVDEC. Ukurannya tidak habis dibagi 4 supaya baris AVI berisi ganjalan.
SMALL = pattern(size="642x362", seconds=0.5)
TO709 = "-vf scale=out_color_matrix=bt709:out_range=tv:flags=accurate_rnd+full_chroma_int,format={} -colorspace bt709 -color_range tv"
CLIPS |= {
    "mentah_rgb.avi": f"{SMALL} -f lavfi -i sine=frequency=440:duration=0.5:sample_rate=48000 -c:v rawvideo -pix_fmt bgr24 -c:a pcm_s16le",
    "mentah_rgba.avi": f"{SMALL} -c:v rawvideo -pix_fmt bgra",
    "mentah_yuyv.avi": f"{SMALL} {TO709.format('yuyv422')} -c:v rawvideo",
    "ut_rgb.avi": f"{SMALL} -c:v utvideo -pix_fmt gbrp",
    "ut_422.avi": f"{SMALL} {TO709.format('yuv422p')} -c:v utvideo",
    "huffyuv.avi": f"{SMALL} -c:v huffyuv -pix_fmt rgb24",
    "mjpeg444.avi": f"{SMALL} -vf scale=out_color_matrix=bt601:out_range=pc,format=yuvj444p -c:v mjpeg -q:v 2",
    "prores.mov": f"{SMALL} {TO709.format('yuv422p10le')} -c:v prores_ks -profile:v 3",
    "prores4444.mov": f"{SMALL} {TO709.format('yuva444p10le')} -c:v prores_ks -profile:v 4",
    "animasi.mov": f"{SMALL} -c:v qtrle -pix_fmt argb",
    "png48.mov": f"{SMALL} -c:v png -pix_fmt rgb48be",
    "abu.avi": f"{SMALL} -c:v ffv1 -pix_fmt gray",
    "hevc444.mp4": f"{SMALL} {TO709.format('yuv444p')} -c:v hevc_nvenc -qp 12",
    "av1_kecil.mp4": f"{pattern(size='96x64', seconds=0.5)} {TO709.format('yuv420p')} -c:v librav1e -qp 40 -speed 10",  # di bawah ukuran terkecil NVDEC
}
# Dibuat dari klip di atas tanpa mengodekan ulang.
COPIES = {
    "putar90.mp4": "-display_rotation 90 -i @h264_5994.mp4 -c copy",
    "potong_kiri_atas.mp4": "-i @h264_5994.mp4 -c copy -bsf:v h264_metadata=crop_left=8:crop_top=6",
    "tanpa_waktu.avi": "-i @bt601.mp4 -c copy",  # AVI tidak mencatat waktu tampil tiap frame
    "faststart.mp4": "-i @hevc.mp4 -c copy -movflags +faststart",
}


def run(name, args):
    words = [str(OUT / w[1:]) if w[0] == "@" else w for w in args.replace("'", "").split()]
    subprocess.run([FFMPEG, "-hide_banner", "-loglevel", "error", "-y", *words, OUT / name], check=True)
    print("dibuat", name)


OUT.mkdir(parents=True, exist_ok=True)
only = sys.argv[1:]
for name, args in {**CLIPS, **COPIES}.items():
    if not only or name in only:
        run(name, args)
if only:
    sys.exit()

for source, name in (("faststart.mp4", "terpotong.mp4"), ("h264_60.mkv", "terpotong.mkv"), ("mentah_rgb.avi", "terpotong.avi")):
    data = (OUT / source).read_bytes()
    (OUT / name).write_bytes(data[: len(data) * 6 // 10])
    print("dibuat", name)

# Rusak di tengah: 40% isi klip diganti angka acak yang tetap, kepala berkasnya utuh.
data = bytearray((OUT / "faststart.mp4").read_bytes())
n = len(data)
state = 1
for i in range(n * 4 // 10, n * 8 // 10):
    state = state * 1103515245 + 12345 & 0x7FFFFFFF
    data[i] = state >> 16 & 255
(OUT / "rusak_tengah.mp4").write_bytes(data)
print("dibuat rusak_tengah.mp4")
