"""GMFSS Fortuna (union), dengan arah gerakan dari GMFlow asli atau NeuFlow v2. Hanya untuk pembanding, bukan bagian aplikasi.

Kode dan bobot asli ada di third_party/gmfss (MIT) dan third_party/neuflow (Apache-2.0), tidak diubah.
"""
import importlib
import sys
import types

import rife_torch as R

torch, F = R.torch, R.F
TP = R.ROOT / "third_party"


def splat(x, flow, metric):
    """Softmax splatting: tiap piksel dilempar ke 4 piksel tujuan. Pengganti kernel CuPy di softsplat.py, rumusnya sama."""
    kind, x, flow, w = x.dtype, x.float(), flow.float(), metric.float().exp()
    n, c, h, wd = x.shape
    src = torch.cat((x * w, w), 1)
    px = torch.arange(wd, device=x.device).view(1, 1, wd) + flow[:, 0]
    py = torch.arange(h, device=x.device).view(1, h, 1) + flow[:, 1]
    ok = torch.isfinite(px) & torch.isfinite(py)
    px, py = torch.where(ok, px, -9.0).clamp(-9, wd + 9), torch.where(ok, py, -9.0).clamp(-9, h + 9)
    x0, y0 = px.floor(), py.floor()
    fx, fy = px - x0, py - y0
    out = src.new_zeros(n, c + 1, h * wd)
    for dx, dy, k in ((0, 0, (1 - fx) * (1 - fy)), (1, 0, fx * (1 - fy)), (0, 1, (1 - fx) * fy), (1, 1, fx * fy)):
        ix, iy = (x0 + dx).long(), (y0 + dy).long()
        good = (ix >= 0) & (ix < wd) & (iy >= 0) & (iy < h)
        at = torch.where(good, iy * wd + ix, 0)
        part = src * (k * good)[:, None]
        for b in range(n):
            out[b].index_add_(1, at[b].flatten(), part[b].flatten(1))
    out = out.view(n, c + 1, h, wd)
    return (out[:, :-1] / (out[:, -1:] + 1e-7)).to(kind)


def _gmfss():
    # Tanpa __init__.py aslinya, karena ia memuat VapourSynth dan TensorRT; softsplat.py aslinya memuat CuPy.
    if "vsgmfss_fortuna" not in sys.modules:
        pkg = types.ModuleType("vsgmfss_fortuna")
        pkg.__path__ = [str(TP / "gmfss" / "vsgmfss_fortuna")]
        soft = types.ModuleType("vsgmfss_fortuna.softsplat")
        soft.softsplat = lambda x, f, m, strMode: splat(x, f, m)
        sys.modules["vsgmfss_fortuna"], sys.modules["vsgmfss_fortuna.softsplat"] = pkg, soft
    real = torch.load
    torch.load = lambda f, **k: real(f, **{**k, "weights_only": True})       # bobot .pkl tidak boleh menjalankan kode
    try:
        return importlib.import_module("vsgmfss_fortuna.GMFSS").GMFSS(str(TP / "gmfss" / "vsgmfss_fortuna" / "models"), "union", 1.0, False)
    finally:
        torch.load = real


def _neuflow(half):
    if importlib.util.find_spec("huggingface_hub") is None:
        hub = types.ModuleType("huggingface_hub")
        hub.PyTorchModelHubMixin = type("PyTorchModelHubMixin", (), {"__init_subclass__": classmethod(lambda cls, **k: None)})
        sys.modules["huggingface_hub"] = hub
    if str(TP / "neuflow") not in sys.path:
        sys.path.insert(0, str(TP / "neuflow"))
    net = importlib.import_module("NeuFlow.neuflow").NeuFlow()
    net.load_state_dict(torch.load(R.ROOT / "data/unduhan/neuflow/neuflow_mixed.pth", map_location="cpu", weights_only=True)["model"])
    net = net.cuda().eval()
    net = net.half() if half else net
    net.init_bhwd(2, R.PH // 2, R.PW // 2, "cuda", half)

    def flows(a, b):
        a, b = a.flip(1) * 255, b.flip(1) * 255                              # NeuFlow memakai BGR 0-255
        return net(torch.cat((a, b)), torch.cat((b, a)))[-1].chunk(2)
    return flows


def load(flow, half=True):
    """Fungsi (a, b) -> fungsi t -> frame, seperti compare.load. flow: 'gmflow' atau 'neuflow'."""
    net = _gmfss().eval().cuda()
    net = net.half() if half else net
    if flow == "neuflow":
        both, net.flownet = _neuflow(half), None
    down = lambda x, s: F.interpolate(x, scale_factor=s, mode="bilinear")
    prep = lambda x: F.pad(x[:, :, :R.H].float(), (0, 0, 0, R.PH - R.H), mode="replicate").to(torch.half if half else torch.float)

    def pair(a, b):
        a, b = prep(a), prep(b)
        fa, fb = net.feat_ext(a), net.feat_ext(b)
        a, b = down(a, 0.5), down(b, 0.5)
        f01, f10 = both(a, b) if flow == "neuflow" else (net.flownet(a, b), net.flownet(b, a))
        ma, mb = net.metricnet(a, b, f01, f10)

        def at(t):
            t = float(t)
            fw = [(f01 * t, ma * t, a, fa), (f10 * (1 - t), mb * (1 - t), b, fb)]
            rife = net.ifnet(a, b, torch.tensor([t], device="cuda", dtype=a.dtype))
            img = [splat(i, f, m) for f, m, i, _ in fw]
            feat = [torch.cat([splat(x[k], down(f, s) * s if k else f, down(m, s) if k else m) for f, m, _, x in fw], 1)
                    for k, s in enumerate((1, 0.5, 0.25))]
            return net.fusionnet(torch.cat((img[0], rife, img[1]), 1), *feat).clamp(0, 1)
        return at
    return pair


if __name__ == "__main__":                                                   # uji splat terhadap hitungan lambat
    import math
    torch.manual_seed(1)
    x, f, m = torch.rand(2, 3, 14, 17), torch.randn(2, 2, 14, 17) * 6, torch.randn(2, 1, 14, 17) * 3
    f[0, 0, 3, 3] = float("nan")
    want, w = torch.zeros(2, 3, 14, 17, dtype=torch.double), torch.zeros(2, 1, 14, 17, dtype=torch.double)
    for n in range(2):
        for y in range(14):
            for q in range(17):
                px, py = q + float(f[n, 0, y, q]), y + float(f[n, 1, y, q])
                if not (math.isfinite(px) and math.isfinite(py)):
                    continue
                for iy in (math.floor(py), math.floor(py) + 1):
                    for ix in (math.floor(px), math.floor(px) + 1):
                        if 0 <= ix < 17 and 0 <= iy < 14:
                            k = (1 - abs(px - ix)) * (1 - abs(py - iy)) * math.exp(float(m[n, 0, y, q]))
                            want[n, :, iy, ix] += x[n, :, y, q].double() * k
                            w[n, 0, iy, ix] += k
    err = float((splat(x.cuda(), f.cuda(), m.cuda()).cpu() - want / (w + 1e-7)).abs().max())
    print("lolos" if err < 1e-4 else "GAGAL", f"splat sama dengan hitungan lambat, beda paling besar {err:.1e}")
