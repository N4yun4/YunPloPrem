"""Ubah RIFE (PyTorch) menjadi ONNX fp16 bentuk tetap: {model}_encode.onnx dan {model}_flow.onnx.

encode: img[1,3,1088,1920] -> feat[1,4,1088,1920]          (sekali per frame sumber)
flow  : img0, img1, f0, f1, t[1,1,1,1] -> out[1,3,1088,1920] (sekali per frame buatan)
Jalankan: python tools/export_rife.py [varian]   (varian disimpan di models/onnx-<varian>)
"""
import sys
import warnings

import rife_torch as R

torch = R.torch
import torch.onnx._internal.torchscript_exporter.onnx_proto_utils as proto_utils

# Eksportir ini hanya butuh paket `onnx` untuk fungsi onnxscript khusus, yang tidak dipakai RIFE.
proto_utils._add_onnxscript_fn = lambda model_bytes, _custom_opsets: model_bytes
warnings.filterwarnings("ignore")


def export(module, args, path, inputs, output):
    tmp = path.with_suffix(".part")
    torch.onnx.export(module, args, str(tmp), opset_version=16, input_names=inputs, output_names=[output], dynamo=False)
    tmp.replace(path)
    print(f"{path.name}: {path.stat().st_size / 1e6:.1f} MB", flush=True)


variant = sys.argv[1] if len(sys.argv) > 1 else None
out = R.ROOT / "models" / (f"onnx-{variant}" if variant else "onnx")
out.mkdir(parents=True, exist_ok=True)
img = torch.rand(1, 3, R.PH, R.PW, device="cuda").half()
feat = torch.rand(1, 4, R.PH, R.PW, device="cuda").half()
t = torch.full((1, 1, 1, 1), 0.5, device="cuda").half()
with torch.inference_mode():
    for name in R.MODELS:
        encode, flow = R.load(name, variant)
        export(encode, (img,), out / f"{name}_encode.onnx", ["img"], "feat")
        export(flow, (img, img, feat, feat, t), out / f"{name}_flow.onnx", ["img0", "img1", "f0", "f1", "t"], "out")
