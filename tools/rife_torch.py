"""Pemuat model RIFE di PyTorch, dipakai untuk ekspor dan pembanding saja (bukan bagian aplikasi)."""
import importlib
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, r"E:\ai-cache\pylibs\torch")
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "third_party"))

import torch
import torch.nn.functional as F

MODELS = {"4.22.lite": "v4_22_lite", "4.25": "v4_25", "4.26": "v4_26"}
W, H, PW, PH = 1920, 1080, 1920, 1088          # RIFE 4.25/4.26 butuh kelipatan 64
SIZES = ((1280, 768), (1920, 1088), (1088, 1920), (2560, 1472), (1472, 2560), (3840, 2176), (2176, 3840))  # sama dengan src/rife_engine.cpp
TIMESTEPS = (0.125, 0.5, 0.875)


class Encode(torch.nn.Module):
    def __init__(self, head):
        super().__init__()
        self.head = head

    def forward(self, img):
        return self.head(img)


class Flow(torch.nn.Module):
    """IFNet dengan grid dan pembagi warp sebagai konstanta, dan t berupa satu angka."""

    def __init__(self, net, size=(PW, PH), half=False):
        super().__init__()
        self.net, self.size = net, size
        self.scales = [s * 2 for s in net.scale_list] if half else list(net.scale_list)  # half: gerakan dihitung di setengah ukuran
        PW, PH = size
        x = torch.linspace(-1.0, 1.0, PW).view(1, 1, 1, PW).expand(-1, -1, PH, -1)
        y = torch.linspace(-1.0, 1.0, PH).view(1, 1, PH, 1).expand(-1, -1, -1, PW)
        self.register_buffer("grid", torch.cat([x, y], 1), persistent=False)
        self.register_buffer("div", torch.tensor([(PW - 1.0) / 2.0, (PH - 1.0) / 2.0]), persistent=False)

    def forward(self, img0, img1, f0, f1, t):
        return self.net(img0, img1, t.expand(1, 1, *self.size[::-1]), self.div, self.grid, f0, f1)


class _Sample(torch.autograd.Function):
    """grid_sample fp16 di ONNX. Di PyTorch pembobotannya fp32, hanya koordinatnya yang dibulatkan ke fp16."""

    @staticmethod
    def forward(ctx, x, grid):
        return F.grid_sample(x.float(), grid.float(), mode="bilinear", padding_mode="border", align_corners=True).to(x.dtype)

    @staticmethod
    def symbolic(g, x, grid):
        out = g.op("GridSample", x, grid, align_corners_i=1, mode_s="bilinear", padding_mode_s="border")
        out.setType(x.type())
        return out


class FlowVariant(Flow):
    """Hitungan sama dengan IFNet, tetapi lebih sedikit perpindahan data.

    gabung: gambar dan ciri digeser dengan flow yang sama, jadi cukup satu grid_sample 7 kanal.
    dalam16 / akhir16: grid_sample fp16 di langkah antara / di langkah terakhir (lebih cepat, kurang teliti).
    garis: grid berupa satu baris dan satu kolom yang dibentangkan saat dijumlah. Hasilnya sama, berkasnya jauh lebih kecil.
    TensorRT mewajibkan gambar dan koordinat bertipe sama, jadi tidak ada pilihan campuran per grid_sample.
    """

    def __init__(self, net, gabung, dalam16, akhir16, garis=False, size=(PW, PH), half=False):
        super().__init__(net, size, half)
        self.gabung, self.dalam16, self.akhir16, self.garis = gabung, dalam16, akhir16, garis
        self.register_buffer("gx", self.grid[:, :1, :1].clone(), persistent=False)
        self.register_buffer("gy", self.grid[:, 1:, :, :1].clone(), persistent=False)

    def warp(self, x, flow, half):
        flow = flow.float()
        fx, fy = flow[:, 0:1] / self.div[0], flow[:, 1:2] / self.div[1]
        grid = torch.cat([self.gx + fx, self.gy + fy], 1) if self.garis else self.grid + torch.cat([fx, fy], 1)
        grid = grid.permute(0, 2, 3, 1)
        if half:
            return _Sample.apply(x, grid.half())
        return F.grid_sample(x.float(), grid, mode="bilinear", padding_mode="border", align_corners=True).to(x.dtype)

    def forward(self, img0, img1, f0, f1, t):
        n, t = self.net, t.expand(1, 1, *self.size[::-1])
        img0, img1 = img0.clamp(0.0, 1.0), img1.clamp(0.0, 1.0)
        blocks = [getattr(n, f"block{i}") for i in range(len(self.scales))]
        flow, mask, feat = blocks[0](torch.cat((img0, img1, f0, f1, t), 1), None, scale=self.scales[0])
        x0, x1 = torch.cat((img0, f0), 1), torch.cat((img1, f1), 1)
        for block, scale in zip(blocks[1:], self.scales[1:]):
            if self.gabung:
                a, b = self.warp(x0, flow[:, :2], self.dalam16), self.warp(x1, flow[:, 2:4], self.dalam16)
                parts = (a[:, :3], b[:, :3], a[:, 3:], b[:, 3:])
            else:
                parts = tuple(self.warp(x, f, self.dalam16) for x, f in ((img0, flow[:, :2]), (img1, flow[:, 2:4]),
                                                          (f0, flow[:, :2]), (f1, flow[:, 2:4])))
            fd, mask, feat = block(torch.cat((*parts, t, mask, feat), 1), flow, scale=scale)
            flow = flow + fd
        mask = torch.sigmoid(mask)
        return self.warp(img0, flow[:, :2], self.akhir16) * mask + self.warp(img1, flow[:, 2:4], self.akhir16) * (1 - mask)


VARIANTS = {                      # gabung, dalam16, akhir16, garis
    "asli": (False, False, False),
    "grid16": (False, True, True),
    "gabung": (True, False, False),
    "campur": (True, True, False),
    "campur-garis": (True, True, False, True),
}


def load(name, variant=None, size=(PW, PH), half=False):
    """(encode, flow) fp16 di GPU. Tanpa varian: grid_sample fp32, sama seperti vs-rife."""
    net = importlib.import_module(f"vsrife.IFNet_HDv3_{MODELS[name]}").IFNet()
    state = torch.load(ROOT / "models" / "weights" / f"flownet_v{name}.pkl", map_location="cpu", weights_only=True)
    missing = net.load_state_dict({k.replace("module.", ""): v for k, v in state.items()}, strict=False).missing_keys
    if missing:
        raise RuntimeError(f"RIFE {name}: bobot kurang {missing[:3]}")
    net = net.half().eval().cuda()
    if half and not variant:
        variant = "asli"  # Flow memakai net.scale_list, jadi setengah ukuran lewat FlowVariant dengan hitungan aslinya
    flow = FlowVariant(net, *VARIANTS[variant], size=size, half=half) if variant else Flow(net, size)
    return Encode(net.encode).eval(), flow.eval().cuda()


def to_input(rgb):
    """uint8 HWC 1080p -> fp16 1x3x1088x1920, 0..1."""
    t = torch.from_numpy(rgb.copy()).cuda().permute(2, 0, 1)[None].float() / 255
    return F.pad(t, (0, PW - W, 0, PH - H)).half()
