"""Bandingkan empat model RIFE untuk dinilai pengguna tanpa tahu nama modelnya.

python tools/compare.py skor  <klip>    sembunyikan tiap frame kedua, tebak, catat PSNR ke out/banding/skor_<klip>.json
python tools/compare.py video <klip>    video slow-mo 4x, 2x2, berlabel A-D -> out/banding/<klip>.mp4
Kunci huruf ada di out/kunci.json. Jangan dibuka atau disebut sebelum pengguna memilih.
"""
import importlib
import json
import random
import subprocess
import sys
import types

import cv2
import numpy as np

import rife_torch as R

torch, F = R.torch, R.F
W, H, N = R.W, R.H, 120                               # 2 detik pada 60 fps
CW, CH, SLOW = 960, 540, 4                            # potongan 1:1 per model
KLIP = {                                              # klip, mulai (detik), potongan layar (x, y) kalau ditentukan
    "hsin": (r"E:\video edit\wuwa\Hsin\clips4\h4_131_D_24m50_8s.mp4", 0.2, None),
    "jing": (r"E:\video edit\akwoakwkoa\mines jing.mp4", 15.4, None),
    "amv": (r"E:\video edit\wuwa\carte\edit\video_v12.mp4", 19.2, (480, 100)),
}
OUT = R.ROOT / "out" / "banding"
MODELS = ("4.0", *R.MODELS)


def frames(name):
    """121 frame asli; disimpan tanpa rugi di data/klip supaya klip asli cukup dibaca sekali."""
    f = R.ROOT / "data" / "klip" / f"{name}.mkv"
    if not f.exists():
        path, start, _ = KLIP[name]
        subprocess.run(["ffmpeg", "-v", "error", "-hwaccel", "cuda", "-ss", str(start), "-i", path, "-an", "-frames:v", str(N + 1),
                        "-c:v", "hevc_nvenc", "-tune", "lossless", str(f)], check=True)
    raw = subprocess.run(["ffmpeg", "-v", "error", "-hwaccel", "cuda", "-i", str(f), "-fps_mode", "passthrough", "-vf",
                          "scale=in_color_matrix=bt709", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], capture_output=True, check=True).stdout
    v = np.frombuffer(raw, np.uint8).reshape(-1, H, W, 3)
    assert len(v) == N + 1, len(v)
    return v


def rife40():
    """RIFE 4.0 dari pemasangan Flowframes pengguna: hanya dimuat, tidak disalin ke proyek."""
    root = r"E:\Flowframes\FlowframesData\pkgs\rife-cuda"
    sys.path.insert(0, root)
    loss = types.ModuleType("model.loss")
    for n in ("EPE", "SOBEL", "VGGPerceptualLoss", "Ternary", "MeanShift"):
        setattr(loss, n, type(n, (), {"__init__": lambda self, *a, **k: None}))
    sys.modules["model.loss"] = loss
    arch = importlib.import_module("arch.IFNet_HDv3")
    warp = arch.warp
    arch.warp = lambda x, f: warp(x.float(), f.float()).to(x.dtype)      # sama dengan model lain: geser dalam fp32
    net = arch.IFNet().cuda().eval().half()
    sd = torch.load(root + r"\RIFE40\flownet.pkl", map_location="cuda", weights_only=True)
    missing = net.load_state_dict({k.replace("module.", ""): v for k, v in sd.items()}, strict=False).missing_keys
    assert not missing, missing[:3]
    t = lambda v: torch.full((1, 1, 1, 1), v, device="cuda").half()
    return lambda a, b: (lambda v: net(torch.cat((a, b), 1), t(v), [8, 4, 2, 1])[2][3])


def load(name):
    """Fungsi (a, b) -> fungsi t -> frame. Model baru memakai varian yang dipakai TensorRT."""
    if name == "4.0":
        return rife40()
    encode, flow = R.load(name, "campur")

    def pair(a, b):
        fa, fb = encode(a), encode(b)
        return lambda v: flow(a, b, fa, fb, torch.full((1, 1, 1, 1), v, device="cuda").half())
    return pair


def analyze(v):
    """Beda antar frame, daftar frame unik, dan frame awal tiap pergantian adegan.

    Frame kembar dibuang seperti rancangan F2: waktunya memakai kemunculan pertama.
    """
    g = np.stack([cv2.resize(cv2.cvtColor(f, cv2.COLOR_RGB2GRAY), (480, 270), interpolation=cv2.INTER_AREA) for f in v]).astype(np.float32)
    d = np.abs(np.diff(g, axis=0)).mean((1, 2))
    m = np.array([np.median(d[max(0, i - 8):i + 9]) for i in range(len(d))])
    uniq = [0] + [i + 1 for i in range(len(d)) if d[i] > 0.25]
    return uniq, set(np.where((d > 12) & (d > 4 * m + 2))[0].tolist())


def crop(x):
    return x[:, :, :H, :W].float().clamp(0, 1)


def score(name, v, nets):
    uniq, cut = analyze(v)
    # Tiga frame unik berjarak sama tanpa cut: frame tengah adalah jawaban yang adil untuk t = 0,5.
    use = [(a, b, c) for a, b, c in zip(uniq, uniq[1:], uniq[2:]) if b - a == c - b and not cut & set(range(a, c))]
    res = {}
    for m, net in nets.items():
        db = []
        for ids in use:
            a, want, b = (R.to_input(v[k]) for k in ids)
            db.append(float(-10 * torch.log10(((crop(net(a, b)(0.5)) - crop(want)) ** 2).mean())))
        res[m] = {"rata": round(float(np.mean(db)), 2), "terendah": round(min(db), 2)}
    res["jumlah_frame"] = len(use)
    (OUT / f"skor_{name}.json").write_text(json.dumps(res, indent=1))
    print(name, json.dumps(res))


def video(name, v, nets):
    uniq, cut = analyze(v)
    pairs = [(a, b) for a, b in zip(uniq, uniq[1:])]
    # Potongan layar tempat keempat model paling berbeda, dari 12 pasangan contoh.
    diff = torch.zeros(1, 1, H, W, device="cuda")
    for i, j in pairs[4::max(1, len(pairs) // 12)]:
        if cut & set(range(i, j)):
            continue
        a, b = R.to_input(v[i]), R.to_input(v[j])
        diff += torch.cat([crop(n(a, b)(0.5)) for n in nets.values()]).std(0).mean(0)[None, None]
    s = F.avg_pool2d(diff, (CH, CW), stride=20)[0, 0]
    y, x = (int(k) * 20 for k in divmod(int(s.argmax()), s.shape[1]))
    x, y = KLIP[name][2] or (x, y)
    print(f"{name}: potongan x={x} y={y}, cut di frame {sorted(cut)}, frame unik {len(uniq)} dari {len(v)}", flush=True)

    keyfile = R.ROOT / "out" / "kunci.json"
    if not keyfile.exists():
        names = list(MODELS)
        random.SystemRandom().shuffle(names)
        keyfile.write_text(json.dumps(dict(zip("ABCD", names))))
    key = json.loads(keyfile.read_text())
    label = np.zeros((CH * 2, CW * 2, 3), np.uint8)
    for i, c in enumerate("ABCD"):
        o = (CW * (i % 2) + 24, CH * (i // 2) + 76)
        cv2.putText(label, c, o, cv2.FONT_HERSHEY_DUPLEX, 2.2, (1, 1, 1), 14, cv2.LINE_AA)
        cv2.putText(label, c, o, cv2.FONT_HERSHEY_DUPLEX, 2.2, (255, 255, 255), 4, cv2.LINE_AA)
    label = torch.from_numpy(label).cuda()
    label[CH - 1:CH + 1] = label[:, CW - 1:CW + 1] = 90
    enc = subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{CW * 2}x{CH * 2}", "-r", "60", "-i", "-",
                            "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p", "-c:v", "h264_nvenc", "-preset", "p6", "-rc", "vbr", "-cq", "17",
                            "-b:v", "0", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv",
                            "-movflags", "+faststart", str(OUT / f"{name}.mp4")], stdin=subprocess.PIPE)

    def put(cells):
        c = [(k[0, :, y:y + CH, x:x + CW].float().clamp(0, 1) * 255).round().byte().permute(1, 2, 0) for k in cells]
        img = torch.cat((torch.cat(c[:2], 1), torch.cat(c[2:], 1)), 0)
        enc.stdin.write(torch.where(label > 0, label, img).cpu().numpy().tobytes())

    order = [nets[key[c]] for c in "ABCD"]
    for i, j in pairs:
        a, b, n = R.to_input(v[i]), R.to_input(v[j]), (j - i) * SLOW
        put([a] * 4)
        if cut & set(range(i, j)):                      # seperti F3: tahan frame terakhir
            for _ in range(n - 1):
                put([a] * 4)
            continue
        at = [net(a, b) for net in order]
        for k in range(1, n):
            put([g(k / n) for g in at])
    enc.stdin.close()
    assert enc.wait() == 0


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    torch.backends.cudnn.benchmark = True
    mode, name = sys.argv[1:3]
    with torch.inference_mode():
        nets = {m: load(m) for m in MODELS}
        {"skor": score, "video": video}[mode](name, frames(name), nets)
